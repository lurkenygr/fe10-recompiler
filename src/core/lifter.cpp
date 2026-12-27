#include "recomp/lifter.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <unordered_map>

namespace fs = std::filesystem;

namespace recomp {

namespace {

std::string hex32(uint32_t v) {
    std::ostringstream oss;
    oss << "0x" << std::hex << std::setw(8) << std::setfill('0') << v << "u";
    return oss.str();
}

std::string bb_label(uint32_t addr) {
    std::ostringstream oss;
    oss << "bb_" << std::hex << std::setw(8) << std::setfill('0') << addr;
    return oss.str();
}

std::string c_escape_string(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        if (c == '\\') out += "\\\\";
        else if (c == '"') out += "\\\"";
        else if (c == '\n') out += "\\n";
        else out += c;
    }
    return out;
}

uint32_t compute_ppc_mask(uint32_t mb, uint32_t me) {
    uint32_t m1 = 0xFFFFFFFFu >> mb;
    uint32_t m2 = 0xFFFFFFFFu << (31u - me);
    return (mb <= me) ? (m1 & m2) : (m1 | m2);
}

std::string ea_disp_expr(uint8_t ra, int32_t simm) {
    std::ostringstream oss;
    if (ra == 0) {
        oss << "(uint32_t)(" << simm << ")";
    } else if (simm == 0) {
        oss << "cpu->gpr[" << int(ra) << "]";
    } else if (simm > 0) {
        oss << "(cpu->gpr[" << int(ra) << "] + " << simm << "u)";
    } else {
        oss << "(cpu->gpr[" << int(ra) << "] + (uint32_t)(" << simm << "))";
    }
    return oss.str();
}

std::string ea_idx_expr(uint8_t ra, uint8_t rb) {
    std::ostringstream oss;
    if (ra == 0) {
        oss << "cpu->gpr[" << int(rb) << "]";
    } else {
        oss << "(cpu->gpr[" << int(ra) << "] + cpu->gpr[" << int(rb) << "])";
    }
    return oss.str();
}

std::string cond_expr(uint8_t bo, uint8_t bi) {
    // Emit fast readable C condition for common CR-only / unconditional patterns
    if ((bo & 0x14u) == 0x14u) return "1";
    if ((bo & 0x04u) != 0) {
        uint32_t want = (bo >> 3) & 1u;
        std::ostringstream oss;
        oss << "(((cpu->cr >> " << (31 - int(bi)) << ") & 1u) == " << want << "u)";
        return oss.str();
    }
    std::ostringstream oss;
    oss << "ppc_cond_ok(cpu, " << int(bo) << "u, " << int(bi) << "u)";
    return oss.str();
}

void emit_insn(std::ostream& out,
               const DecodedInsn& insn,
               const FunctionCFG& fcfg,
               const ProgramCFG& cfg,
               const std::unordered_map<uint32_t, const JumpTable*>& jt_map,
               bool comments) {
    if (comments) {
        out << "    /* " << std::hex << std::setw(8) << std::setfill('0') << insn.pc
            << std::dec << ": " << PpcDecoder::format(insn) << " */ ";
    } else {
        out << "    ";
    }

    const int rd = insn.rd;
    const int ra = insn.ra;
    const int rb = insn.rb;
    const int rc_reg = insn.rc_reg;

    auto emit_rc0 = [&](int reg) {
        if (insn.rc) out << "ppc_set_cr0(cpu, cpu->gpr[" << reg << "]); ";
    };

    switch (insn.id) {
        case PpcInsnId::Invalid:
            out << "/* invalid opcode " << hex32(insn.raw) << " */;\n";
            break;

        // --- Branches ---
        case PpcInsnId::B: {
            uint32_t target = insn.branch_target();
            if (insn.lk) {
                out << "cpu->lr = " << hex32(insn.pc + 4u) << "; ";
                auto fit = cfg.functions.find(target);
                if (fit != cfg.functions.end()) {
                    out << fit->second.name << "(cpu); ";
                } else {
                    out << "cpu->pc = " << hex32(insn.pc) << "; recomp_dispatch_call(cpu, " << hex32(target) << "); ";
                }
                out << "if (cpu->halted) return;\n";
            } else {
                out << "cpu->pc = " << hex32(target) << "; wii_tick(cpu); if (cpu->halted) return; ";
                if (fcfg.blocks.count(target)) {
                    out << "goto " << bb_label(target) << ";\n";
                } else {
                    auto fit = cfg.functions.find(target);
                    if (fit != cfg.functions.end()) {
                        out << fit->second.name << "(cpu); return;\n";
                    } else {
                        out << "cpu->pc = " << hex32(insn.pc) << "; recomp_dispatch_jump(cpu, " << hex32(target) << "); return;\n";
                    }
                }
            }
            break;
        }

        case PpcInsnId::BC: {
            uint32_t target = insn.branch_target();
            if (insn.lk) {
                out << "if (" << cond_expr(insn.bo, insn.bi) << ") { "
                    << "cpu->lr = " << hex32(insn.pc + 4u) << "; ";
                auto fit = cfg.functions.find(target);
                if (fit != cfg.functions.end()) out << fit->second.name << "(cpu); ";
                else out << "cpu->pc = " << hex32(insn.pc) << "; recomp_dispatch_call(cpu, " << hex32(target) << "); ";
                out << "if (cpu->halted) return; }\n";
            } else if (insn.is_unconditional_branch()) {
                out << "cpu->pc = " << hex32(target) << "; wii_tick(cpu); if (cpu->halted) return; ";
                if (fcfg.blocks.count(target)) {
                    out << "goto " << bb_label(target) << ";\n";
                } else {
                    auto fit = cfg.functions.find(target);
                    if (fit != cfg.functions.end()) out << fit->second.name << "(cpu); return;\n";
                    else out << "cpu->pc = " << hex32(insn.pc) << "; recomp_dispatch_jump(cpu, " << hex32(target) << "); return;\n";
                }
            } else {
                out << "if (" << cond_expr(insn.bo, insn.bi) << ") { "
                    << "cpu->pc = " << hex32(target) << "; wii_tick(cpu); if (cpu->halted) return; ";
                if (fcfg.blocks.count(target)) {
                    out << "goto " << bb_label(target) << "; }\n";
                } else {
                    auto fit = cfg.functions.find(target);
                    if (fit != cfg.functions.end()) out << fit->second.name << "(cpu); return; }\n";
                    else out << "cpu->pc = " << hex32(insn.pc) << "; recomp_dispatch_jump(cpu, " << hex32(target) << "); return; }\n";
                }
            }
            break;
        }

        case PpcInsnId::BCLR: {
            if (insn.lk) {
                out << "if (" << cond_expr(insn.bo, insn.bi) << ") { "
                    << "tmp = cpu->lr & ~3u; cpu->lr = " << hex32(insn.pc + 4u) << "; "
                    << "cpu->pc = " << hex32(insn.pc) << "; recomp_dispatch_call(cpu, tmp); if (cpu->halted) return; }\n";
            } else if (insn.is_unconditional_branch()) {
                out << "cpu->pc = cpu->lr & ~3u; wii_tick(cpu); return;\n";
            } else {
                out << "if (" << cond_expr(insn.bo, insn.bi) << ") { cpu->pc = cpu->lr & ~3u; wii_tick(cpu); return; }\n";
            }
            break;
        }

        case PpcInsnId::BCCTR: {
            if (insn.lk) {
                out << "if (" << cond_expr(insn.bo, insn.bi) << ") { "
                    << "cpu->lr = " << hex32(insn.pc + 4u) << "; "
                    << "cpu->pc = " << hex32(insn.pc) << "; recomp_dispatch_call(cpu, cpu->ctr & ~3u); if (cpu->halted) return; }\n";
            } else {
                auto jtit = jt_map.find(insn.pc);
                if (jtit != jt_map.end() && jtit->second) {
                    const JumpTable* jt = jtit->second;
                    out << "if (" << cond_expr(insn.bo, insn.bi) << ") { "
                        << "cpu->pc = cpu->ctr & ~3u; wii_tick(cpu); if (cpu->halted) return; "
                        << "switch (cpu->ctr & ~3u) { ";
                    std::vector<uint32_t> uniq = jt->targets;
                    std::sort(uniq.begin(), uniq.end());
                    uniq.erase(std::unique(uniq.begin(), uniq.end()), uniq.end());
                    for (uint32_t t : uniq) {
                        if (fcfg.blocks.count(t)) {
                            out << "case " << hex32(t) << ": goto " << bb_label(t) << "; ";
                        }
                    }
                    out << "default: cpu->pc = " << hex32(insn.pc) << "; recomp_dispatch_jump(cpu, cpu->ctr & ~3u); return; } }\n";
                } else {
                    out << "if (" << cond_expr(insn.bo, insn.bi) << ") { "
                        << "cpu->pc = cpu->ctr & ~3u; wii_tick(cpu); if (cpu->halted) return; "
                        << "cpu->pc = " << hex32(insn.pc) << "; recomp_dispatch_jump(cpu, cpu->ctr & ~3u); return; }\n";
                }
            }
            break;
        }

        case PpcInsnId::SC:
            out << "wii_handle_syscall(cpu, " << hex32(insn.pc) << "); if (cpu->halted) return;\n";
            break;
        case PpcInsnId::RFI:
            out << "wii_handle_rfi(cpu, " << hex32(insn.pc) << "); return;\n";
            break;
        case PpcInsnId::TW:
            if (insn.to == 31) {
                out << "wii_handle_trap(cpu, " << hex32(insn.pc) << ", 31); return;\n";
            } else {
                out << "/* tw " << int(insn.to) << " */;\n";
            }
            break;
        case PpcInsnId::TWI:
            if (insn.to == 31) {
                out << "wii_handle_trap(cpu, " << hex32(insn.pc) << ", 31); return;\n";
            } else {
                out << "/* twi " << int(insn.to) << " */;\n";
            }
            break;
        case PpcInsnId::ISYNC:
        case PpcInsnId::SYNC:
        case PpcInsnId::EIEIO:
        case PpcInsnId::DCBF:
        case PpcInsnId::DCBI:
        case PpcInsnId::DCBST:
        case PpcInsnId::DCBT:
        case PpcInsnId::DCBTST:
        case PpcInsnId::ICBI:
        case PpcInsnId::TLBIE:
        case PpcInsnId::TLBSYNC:
            out << "(void)0;\n";
            break;
        case PpcInsnId::DCBZ:
        case PpcInsnId::DCBZ_L:
            out << "wii_dcbz(cpu, " << ea_idx_expr(insn.ra, insn.rb) << ");\n";
            break;
        case PpcInsnId::ECIWX:
            out << "cpu->gpr[" << rd << "] = wii_read32(cpu, " << ea_idx_expr(insn.ra, insn.rb) << ");\n";
            break;
        case PpcInsnId::ECOWX:
            out << "wii_write32(cpu, " << ea_idx_expr(insn.ra, insn.rb) << ", cpu->gpr[" << rd << "]);\n";
            break;

        // --- CR operations ---
        case PpcInsnId::CRAND:
        case PpcInsnId::CRANDC:
        case PpcInsnId::CREQV:
        case PpcInsnId::CRNAND:
        case PpcInsnId::CRNOR:
        case PpcInsnId::CROR:
        case PpcInsnId::CRORC:
        case PpcInsnId::CRXOR: {
            out << "{ uint32_t a = (cpu->cr >> " << (31 - ra) << ") & 1u; "
                << "uint32_t b = (cpu->cr >> " << (31 - rb) << ") & 1u; uint32_t r = ";
            switch (insn.id) {
                case PpcInsnId::CRAND:  out << "(a & b)"; break;
                case PpcInsnId::CRANDC: out << "(a & (b ^ 1u))"; break;
                case PpcInsnId::CREQV:  out << "((a ^ b) ^ 1u)"; break;
                case PpcInsnId::CRNAND: out << "((a & b) ^ 1u)"; break;
                case PpcInsnId::CRNOR:  out << "((a | b) ^ 1u)"; break;
                case PpcInsnId::CROR:   out << "(a | b)"; break;
                case PpcInsnId::CRORC:  out << "(a | (b ^ 1u))"; break;
                case PpcInsnId::CRXOR:  out << "(a ^ b)"; break;
                default: break;
            }
            out << "; cpu->cr = (cpu->cr & ~(1u << " << (31 - rd) << ")) | (r << " << (31 - rd) << "); }\n";
            break;
        }
        case PpcInsnId::MCRF:
            out << "ppc_set_cr_field(cpu, " << int(insn.crfd) << ", ppc_get_cr_field(cpu, " << int(insn.crfs) << "));\n";
            break;
        case PpcInsnId::MCRXR:
            out << "ppc_set_cr_field(cpu, " << int(insn.crfd) << ", cpu->xer >> 28); cpu->xer &= 0x0FFFFFFFu;\n";
            break;
        case PpcInsnId::MFCR:
            out << "cpu->gpr[" << rd << "] = cpu->cr;\n";
            break;
        case PpcInsnId::MTCRF: {
            uint32_t mask = 0;
            for (int i = 0; i < 8; ++i) {
                if (insn.crm & (1u << (7 - i))) mask |= (0xFu << (28 - 4 * i));
            }
            out << "cpu->cr = (cpu->cr & ~" << hex32(mask) << ") | (cpu->gpr[" << rd << "] & " << hex32(mask) << ");\n";
            break;
        }

        // --- SPR / MSR / TB / SR ---
        case PpcInsnId::MFSPR:
            out << "cpu->gpr[" << rd << "] = ppc_read_spr(cpu, " << insn.spr << "u);\n";
            break;
        case PpcInsnId::MTSPR:
            out << "ppc_write_spr(cpu, " << insn.spr << "u, cpu->gpr[" << rd << "]);\n";
            break;
        case PpcInsnId::MFTB:
            out << "cpu->gpr[" << rd << "] = "
                << ((insn.spr == 269) ? "(uint32_t)(cpu->tb >> 32)" : "(uint32_t)(cpu->tb & 0xFFFFFFFFu)")
                << ";\n";
            break;
        case PpcInsnId::MFMSR:
            out << "cpu->gpr[" << rd << "] = cpu->msr;\n";
            break;
        case PpcInsnId::MTMSR:
            out << "cpu->msr = cpu->gpr[" << rd << "];\n";
            break;
        case PpcInsnId::MFSR:
            out << "cpu->gpr[" << rd << "] = cpu->sr[" << int(insn.sr) << "];\n";
            break;
        case PpcInsnId::MTSR:
            out << "cpu->sr[" << int(insn.sr) << "] = cpu->gpr[" << rd << "];\n";
            break;
        case PpcInsnId::MFSRIN:
            out << "cpu->gpr[" << rd << "] = cpu->sr[(cpu->gpr[" << rb << "] >> 28) & 0xFu];\n";
            break;
        case PpcInsnId::MTSRIN:
            out << "cpu->sr[(cpu->gpr[" << rb << "] >> 28) & 0xFu] = cpu->gpr[" << rd << "];\n";
            break;

        // --- Integer Arithmetic ---
        case PpcInsnId::ADDI:
            if (ra == 0) out << "cpu->gpr[" << rd << "] = (uint32_t)(" << insn.simm << ");\n";
            else out << "cpu->gpr[" << rd << "] = cpu->gpr[" << ra << "] + (uint32_t)(" << insn.simm << ");\n";
            break;
        case PpcInsnId::ADDIS: {
            uint32_t val = static_cast<uint32_t>(insn.simm) << 16;
            if (ra == 0) out << "cpu->gpr[" << rd << "] = " << hex32(val) << ";\n";
            else out << "cpu->gpr[" << rd << "] = cpu->gpr[" << ra << "] + " << hex32(val) << ";\n";
            break;
        }
        case PpcInsnId::ADDIC:
        case PpcInsnId::ADDIC_DOT:
            out << "u64 = (uint64_t)cpu->gpr[" << ra << "] + (uint64_t)(uint32_t)(" << insn.simm << "); "
                << "cpu->gpr[" << rd << "] = (uint32_t)u64; ppc_xer_set_ca(cpu, (u64 >> 32) != 0); ";
            if (insn.id == PpcInsnId::ADDIC_DOT) out << "ppc_set_cr0(cpu, cpu->gpr[" << rd << "]);";
            out << "\n";
            break;
        case PpcInsnId::SUBFIC:
            out << "u64 = (uint64_t)(~cpu->gpr[" << ra << "]) + (uint64_t)(uint32_t)(" << insn.simm << ") + 1ULL; "
                << "cpu->gpr[" << rd << "] = (uint32_t)u64; ppc_xer_set_ca(cpu, (u64 >> 32) != 0);\n";
            break;
        case PpcInsnId::MULLI:
            out << "cpu->gpr[" << rd << "] = (uint32_t)((int32_t)cpu->gpr[" << ra << "] * (" << insn.simm << "));\n";
            break;
        case PpcInsnId::ADD:
            out << "cpu->gpr[" << rd << "] = cpu->gpr[" << ra << "] + cpu->gpr[" << rb << "]; ";
            emit_rc0(rd);
            out << "\n";
            break;
        case PpcInsnId::ADDC:
            out << "u64 = (uint64_t)cpu->gpr[" << ra << "] + (uint64_t)cpu->gpr[" << rb << "]; "
                << "cpu->gpr[" << rd << "] = (uint32_t)u64; ppc_xer_set_ca(cpu, (u64 >> 32) != 0); ";
            emit_rc0(rd);
            out << "\n";
            break;
        case PpcInsnId::ADDE:
            out << "u64 = (uint64_t)cpu->gpr[" << ra << "] + (uint64_t)cpu->gpr[" << rb << "] + ppc_xer_ca(cpu); "
                << "cpu->gpr[" << rd << "] = (uint32_t)u64; ppc_xer_set_ca(cpu, (u64 >> 32) != 0); ";
            emit_rc0(rd);
            out << "\n";
            break;
        case PpcInsnId::ADDME:
            out << "u64 = (uint64_t)cpu->gpr[" << ra << "] + ppc_xer_ca(cpu) + 0xFFFFFFFFULL; "
                << "cpu->gpr[" << rd << "] = (uint32_t)u64; ppc_xer_set_ca(cpu, (u64 >> 32) != 0); ";
            emit_rc0(rd);
            out << "\n";
            break;
        case PpcInsnId::ADDZE:
            out << "u64 = (uint64_t)cpu->gpr[" << ra << "] + ppc_xer_ca(cpu); "
                << "cpu->gpr[" << rd << "] = (uint32_t)u64; ppc_xer_set_ca(cpu, (u64 >> 32) != 0); ";
            emit_rc0(rd);
            out << "\n";
            break;
        case PpcInsnId::SUBF:
            out << "cpu->gpr[" << rd << "] = cpu->gpr[" << rb << "] - cpu->gpr[" << ra << "]; ";
            emit_rc0(rd);
            out << "\n";
            break;
        case PpcInsnId::SUBFC:
            out << "u64 = (uint64_t)(~cpu->gpr[" << ra << "]) + (uint64_t)cpu->gpr[" << rb << "] + 1ULL; "
                << "cpu->gpr[" << rd << "] = (uint32_t)u64; ppc_xer_set_ca(cpu, (u64 >> 32) != 0); ";
            emit_rc0(rd);
            out << "\n";
            break;
        case PpcInsnId::SUBFE:
            out << "u64 = (uint64_t)(~cpu->gpr[" << ra << "]) + (uint64_t)cpu->gpr[" << rb << "] + ppc_xer_ca(cpu); "
                << "cpu->gpr[" << rd << "] = (uint32_t)u64; ppc_xer_set_ca(cpu, (u64 >> 32) != 0); ";
            emit_rc0(rd);
            out << "\n";
            break;
        case PpcInsnId::SUBFME:
            out << "u64 = (uint64_t)(~cpu->gpr[" << ra << "]) + ppc_xer_ca(cpu) + 0xFFFFFFFFULL; "
                << "cpu->gpr[" << rd << "] = (uint32_t)u64; ppc_xer_set_ca(cpu, (u64 >> 32) != 0); ";
            emit_rc0(rd);
            out << "\n";
            break;
        case PpcInsnId::SUBFZE:
            out << "u64 = (uint64_t)(~cpu->gpr[" << ra << "]) + ppc_xer_ca(cpu); "
                << "cpu->gpr[" << rd << "] = (uint32_t)u64; ppc_xer_set_ca(cpu, (u64 >> 32) != 0); ";
            emit_rc0(rd);
            out << "\n";
            break;
        case PpcInsnId::NEG:
            out << "cpu->gpr[" << rd << "] = (uint32_t)(-(int32_t)cpu->gpr[" << ra << "]); ";
            emit_rc0(rd);
            out << "\n";
            break;
        case PpcInsnId::MULLW:
            out << "cpu->gpr[" << rd << "] = (uint32_t)((int64_t)(int32_t)cpu->gpr[" << ra << "] * (int64_t)(int32_t)cpu->gpr[" << rb << "]); ";
            emit_rc0(rd);
            out << "\n";
            break;
        case PpcInsnId::MULHW:
            out << "cpu->gpr[" << rd << "] = (uint32_t)ppc_mulhw((int32_t)cpu->gpr[" << ra << "], (int32_t)cpu->gpr[" << rb << "]); ";
            emit_rc0(rd);
            out << "\n";
            break;
        case PpcInsnId::MULHWU:
            out << "cpu->gpr[" << rd << "] = ppc_mulhwu(cpu->gpr[" << ra << "], cpu->gpr[" << rb << "]); ";
            emit_rc0(rd);
            out << "\n";
            break;
        case PpcInsnId::DIVW:
            out << "cpu->gpr[" << rd << "] = ppc_divw(cpu, (int32_t)cpu->gpr[" << ra << "], (int32_t)cpu->gpr[" << rb << "], "
                << (insn.oe ? 1 : 0) << ", " << (insn.rc ? 1 : 0) << ");\n";
            break;
        case PpcInsnId::DIVWU:
            out << "cpu->gpr[" << rd << "] = ppc_divwu(cpu, cpu->gpr[" << ra << "], cpu->gpr[" << rb << "], "
                << (insn.oe ? 1 : 0) << ", " << (insn.rc ? 1 : 0) << ");\n";
            break;

        // --- Compare ---
        case PpcInsnId::CMPI:
            out << "ppc_cmp_s32(cpu, " << int(insn.crfd) << ", (int32_t)cpu->gpr[" << ra << "], " << insn.simm << ");\n";
            break;
        case PpcInsnId::CMPLI:
            out << "ppc_cmp_u32(cpu, " << int(insn.crfd) << ", cpu->gpr[" << ra << "], " << hex32(insn.uimm) << ");\n";
            break;
        case PpcInsnId::CMP:
            out << "ppc_cmp_s32(cpu, " << int(insn.crfd) << ", (int32_t)cpu->gpr[" << ra << "], (int32_t)cpu->gpr[" << rb << "]);\n";
            break;
        case PpcInsnId::CMPL:
            out << "ppc_cmp_u32(cpu, " << int(insn.crfd) << ", cpu->gpr[" << ra << "], cpu->gpr[" << rb << "]);\n";
            break;

        // --- Logical / Shift / Rotate (NOTE: rS is rd, rA is ra) ---
        case PpcInsnId::ORI:
            if (insn.raw == 0x60000000u) out << "(void)0;\n";
            else out << "cpu->gpr[" << ra << "] = cpu->gpr[" << rd << "] | " << hex32(insn.uimm) << ";\n";
            break;
        case PpcInsnId::ORIS:
            out << "cpu->gpr[" << ra << "] = cpu->gpr[" << rd << "] | " << hex32(uint32_t(insn.uimm) << 16) << ";\n";
            break;
        case PpcInsnId::XORI:
            out << "cpu->gpr[" << ra << "] = cpu->gpr[" << rd << "] ^ " << hex32(insn.uimm) << ";\n";
            break;
        case PpcInsnId::XORIS:
            out << "cpu->gpr[" << ra << "] = cpu->gpr[" << rd << "] ^ " << hex32(uint32_t(insn.uimm) << 16) << ";\n";
            break;
        case PpcInsnId::ANDI_DOT:
            out << "cpu->gpr[" << ra << "] = cpu->gpr[" << rd << "] & " << hex32(insn.uimm) << "; ppc_set_cr0(cpu, cpu->gpr[" << ra << "]);\n";
            break;
        case PpcInsnId::ANDIS_DOT:
            out << "cpu->gpr[" << ra << "] = cpu->gpr[" << rd << "] & " << hex32(uint32_t(insn.uimm) << 16) << "; ppc_set_cr0(cpu, cpu->gpr[" << ra << "]);\n";
            break;
        case PpcInsnId::AND:
            out << "cpu->gpr[" << ra << "] = cpu->gpr[" << rd << "] & cpu->gpr[" << rb << "]; "; emit_rc0(ra); out << "\n";
            break;
        case PpcInsnId::ANDC:
            out << "cpu->gpr[" << ra << "] = cpu->gpr[" << rd << "] & ~cpu->gpr[" << rb << "]; "; emit_rc0(ra); out << "\n";
            break;
        case PpcInsnId::OR:
            out << "cpu->gpr[" << ra << "] = cpu->gpr[" << rd << "] | cpu->gpr[" << rb << "]; "; emit_rc0(ra); out << "\n";
            break;
        case PpcInsnId::ORC:
            out << "cpu->gpr[" << ra << "] = cpu->gpr[" << rd << "] | ~cpu->gpr[" << rb << "]; "; emit_rc0(ra); out << "\n";
            break;
        case PpcInsnId::XOR:
            out << "cpu->gpr[" << ra << "] = cpu->gpr[" << rd << "] ^ cpu->gpr[" << rb << "]; "; emit_rc0(ra); out << "\n";
            break;
        case PpcInsnId::NAND:
            out << "cpu->gpr[" << ra << "] = ~(cpu->gpr[" << rd << "] & cpu->gpr[" << rb << "]); "; emit_rc0(ra); out << "\n";
            break;
        case PpcInsnId::NOR:
            out << "cpu->gpr[" << ra << "] = ~(cpu->gpr[" << rd << "] | cpu->gpr[" << rb << "]); "; emit_rc0(ra); out << "\n";
            break;
        case PpcInsnId::EQV:
            out << "cpu->gpr[" << ra << "] = ~(cpu->gpr[" << rd << "] ^ cpu->gpr[" << rb << "]); "; emit_rc0(ra); out << "\n";
            break;
        case PpcInsnId::EXTSB:
            out << "cpu->gpr[" << ra << "] = (uint32_t)(int32_t)(int8_t)(cpu->gpr[" << rd << "] & 0xFFu); "; emit_rc0(ra); out << "\n";
            break;
        case PpcInsnId::EXTSH:
            out << "cpu->gpr[" << ra << "] = (uint32_t)(int32_t)(int16_t)(cpu->gpr[" << rd << "] & 0xFFFFu); "; emit_rc0(ra); out << "\n";
            break;
        case PpcInsnId::CNTLZW:
            out << "cpu->gpr[" << ra << "] = ppc_cntlzw(cpu->gpr[" << rd << "]); "; emit_rc0(ra); out << "\n";
            break;
        case PpcInsnId::SLW:
            out << "tmp = cpu->gpr[" << rb << "] & 0x3Fu; cpu->gpr[" << ra << "] = (tmp < 32u) ? (cpu->gpr[" << rd << "] << tmp) : 0u; ";
            emit_rc0(ra); out << "\n";
            break;
        case PpcInsnId::SRW:
            out << "tmp = cpu->gpr[" << rb << "] & 0x3Fu; cpu->gpr[" << ra << "] = (tmp < 32u) ? (cpu->gpr[" << rd << "] >> tmp) : 0u; ";
            emit_rc0(ra); out << "\n";
            break;
        case PpcInsnId::SRAW:
            out << "cpu->gpr[" << ra << "] = ppc_sraw(cpu, (int32_t)cpu->gpr[" << rd << "], cpu->gpr[" << rb << "] & 0x3Fu); ";
            emit_rc0(ra); out << "\n";
            break;
        case PpcInsnId::SRAWI:
            out << "cpu->gpr[" << ra << "] = ppc_sraw(cpu, (int32_t)cpu->gpr[" << rd << "], " << int(insn.sh) << "u); ";
            emit_rc0(ra); out << "\n";
            break;
        case PpcInsnId::RLWIMI: {
            uint32_t mask = compute_ppc_mask(insn.mb, insn.me);
            out << "tmp = ppc_rotl32(cpu->gpr[" << rd << "], " << int(insn.sh) << "u); "
                << "cpu->gpr[" << ra << "] = (tmp & " << hex32(mask) << ") | (cpu->gpr[" << ra << "] & " << hex32(~mask) << "); ";
            emit_rc0(ra); out << "\n";
            break;
        }
        case PpcInsnId::RLWINM: {
            uint32_t mask = compute_ppc_mask(insn.mb, insn.me);
            out << "cpu->gpr[" << ra << "] = ppc_rotl32(cpu->gpr[" << rd << "], " << int(insn.sh) << "u) & " << hex32(mask) << "; ";
            emit_rc0(ra); out << "\n";
            break;
        }
        case PpcInsnId::RLWNM: {
            uint32_t mask = compute_ppc_mask(insn.mb, insn.me);
            out << "cpu->gpr[" << ra << "] = ppc_rotl32(cpu->gpr[" << rd << "], cpu->gpr[" << rb << "] & 31u) & " << hex32(mask) << "; ";
            emit_rc0(ra); out << "\n";
            break;
        }

        // --- Integer Load & Store ---
        case PpcInsnId::LBZ:   out << "cpu->gpr[" << rd << "] = wii_read8(cpu, " << ea_disp_expr(insn.ra, insn.simm) << ");\n"; break;
        case PpcInsnId::LBZU:  out << "ea = " << ea_disp_expr(insn.ra, insn.simm) << "; cpu->gpr[" << rd << "] = wii_read8(cpu, ea); cpu->gpr[" << ra << "] = ea;\n"; break;
        case PpcInsnId::LBZX:  out << "cpu->gpr[" << rd << "] = wii_read8(cpu, " << ea_idx_expr(insn.ra, insn.rb) << ");\n"; break;
        case PpcInsnId::LBZUX: out << "ea = " << ea_idx_expr(insn.ra, insn.rb) << "; cpu->gpr[" << rd << "] = wii_read8(cpu, ea); cpu->gpr[" << ra << "] = ea;\n"; break;
        case PpcInsnId::LHZ:   out << "cpu->gpr[" << rd << "] = wii_read16(cpu, " << ea_disp_expr(insn.ra, insn.simm) << ");\n"; break;
        case PpcInsnId::LHZU:  out << "ea = " << ea_disp_expr(insn.ra, insn.simm) << "; cpu->gpr[" << rd << "] = wii_read16(cpu, ea); cpu->gpr[" << ra << "] = ea;\n"; break;
        case PpcInsnId::LHZX:  out << "cpu->gpr[" << rd << "] = wii_read16(cpu, " << ea_idx_expr(insn.ra, insn.rb) << ");\n"; break;
        case PpcInsnId::LHZUX: out << "ea = " << ea_idx_expr(insn.ra, insn.rb) << "; cpu->gpr[" << rd << "] = wii_read16(cpu, ea); cpu->gpr[" << ra << "] = ea;\n"; break;
        case PpcInsnId::LHA:   out << "cpu->gpr[" << rd << "] = (uint32_t)(int32_t)(int16_t)wii_read16(cpu, " << ea_disp_expr(insn.ra, insn.simm) << ");\n"; break;
        case PpcInsnId::LHAU:  out << "ea = " << ea_disp_expr(insn.ra, insn.simm) << "; cpu->gpr[" << rd << "] = (uint32_t)(int32_t)(int16_t)wii_read16(cpu, ea); cpu->gpr[" << ra << "] = ea;\n"; break;
        case PpcInsnId::LHAX:  out << "cpu->gpr[" << rd << "] = (uint32_t)(int32_t)(int16_t)wii_read16(cpu, " << ea_idx_expr(insn.ra, insn.rb) << ");\n"; break;
        case PpcInsnId::LHAUX: out << "ea = " << ea_idx_expr(insn.ra, insn.rb) << "; cpu->gpr[" << rd << "] = (uint32_t)(int32_t)(int16_t)wii_read16(cpu, ea); cpu->gpr[" << ra << "] = ea;\n"; break;
        case PpcInsnId::LWZ:   out << "cpu->gpr[" << rd << "] = wii_read32(cpu, " << ea_disp_expr(insn.ra, insn.simm) << ");\n"; break;
        case PpcInsnId::LWZU:  out << "ea = " << ea_disp_expr(insn.ra, insn.simm) << "; cpu->gpr[" << rd << "] = wii_read32(cpu, ea); cpu->gpr[" << ra << "] = ea;\n"; break;
        case PpcInsnId::LWZX:  out << "cpu->gpr[" << rd << "] = wii_read32(cpu, " << ea_idx_expr(insn.ra, insn.rb) << ");\n"; break;
        case PpcInsnId::LWZUX: out << "ea = " << ea_idx_expr(insn.ra, insn.rb) << "; cpu->gpr[" << rd << "] = wii_read32(cpu, ea); cpu->gpr[" << ra << "] = ea;\n"; break;
        case PpcInsnId::LHBRX: out << "cpu->gpr[" << rd << "] = ppc_bswap16(wii_read16(cpu, " << ea_idx_expr(insn.ra, insn.rb) << "));\n"; break;
        case PpcInsnId::LWBRX: out << "cpu->gpr[" << rd << "] = ppc_bswap32(wii_read32(cpu, " << ea_idx_expr(insn.ra, insn.rb) << "));\n"; break;
        case PpcInsnId::LWARX:
            out << "ea = " << ea_idx_expr(insn.ra, insn.rb) << "; cpu->gpr[" << rd << "] = wii_read32(cpu, ea); cpu->reserve_addr = ea; cpu->reserve_valid = 1;\n";
            break;
        case PpcInsnId::LMW:
            out << "ea = " << ea_disp_expr(insn.ra, insn.simm) << "; for (int r = " << rd << "; r < 32; ++r, ea += 4u) cpu->gpr[r] = wii_read32(cpu, ea);\n";
            break;
        case PpcInsnId::LSWI: {
            uint32_t nb = (insn.rb == 0) ? 32u : insn.rb;
            out << "ea = " << (ra ? ("cpu->gpr[" + std::to_string(ra) + "]") : "0u") << "; "
                << "for (uint32_t i = 0; i < " << nb << "u; ++i) { "
                << "uint32_t r = (" << rd << "u + (i >> 2)) & 31u; uint32_t sh = 24u - (i & 3u) * 8u; "
                << "if ((i & 3u) == 0) cpu->gpr[r] = 0; "
                << "cpu->gpr[r] |= ((uint32_t)wii_read8(cpu, ea + i)) << sh; }\n";
            break;
        }
        case PpcInsnId::LSWX:
            out << "ea = " << ea_idx_expr(insn.ra, insn.rb) << "; tmp = cpu->xer & 0x7Fu; "
                << "for (uint32_t i = 0; i < tmp; ++i) { "
                << "uint32_t r = (" << rd << "u + (i >> 2)) & 31u; uint32_t sh = 24u - (i & 3u) * 8u; "
                << "if ((i & 3u) == 0) cpu->gpr[r] = 0; "
                << "cpu->gpr[r] |= ((uint32_t)wii_read8(cpu, ea + i)) << sh; }\n";
            break;

        case PpcInsnId::STB:   out << "wii_write8(cpu, " << ea_disp_expr(insn.ra, insn.simm) << ", (uint8_t)cpu->gpr[" << rd << "]);\n"; break;
        case PpcInsnId::STBU:  out << "ea = " << ea_disp_expr(insn.ra, insn.simm) << "; wii_write8(cpu, ea, (uint8_t)cpu->gpr[" << rd << "]); cpu->gpr[" << ra << "] = ea;\n"; break;
        case PpcInsnId::STBX:  out << "wii_write8(cpu, " << ea_idx_expr(insn.ra, insn.rb) << ", (uint8_t)cpu->gpr[" << rd << "]);\n"; break;
        case PpcInsnId::STBUX: out << "ea = " << ea_idx_expr(insn.ra, insn.rb) << "; wii_write8(cpu, ea, (uint8_t)cpu->gpr[" << rd << "]); cpu->gpr[" << ra << "] = ea;\n"; break;
        case PpcInsnId::STH:   out << "wii_write16(cpu, " << ea_disp_expr(insn.ra, insn.simm) << ", (uint16_t)cpu->gpr[" << rd << "]);\n"; break;
        case PpcInsnId::STHU:  out << "ea = " << ea_disp_expr(insn.ra, insn.simm) << "; wii_write16(cpu, ea, (uint16_t)cpu->gpr[" << rd << "]); cpu->gpr[" << ra << "] = ea;\n"; break;
        case PpcInsnId::STHX:  out << "wii_write16(cpu, " << ea_idx_expr(insn.ra, insn.rb) << ", (uint16_t)cpu->gpr[" << rd << "]);\n"; break;
        case PpcInsnId::STHUX: out << "ea = " << ea_idx_expr(insn.ra, insn.rb) << "; wii_write16(cpu, ea, (uint16_t)cpu->gpr[" << rd << "]); cpu->gpr[" << ra << "] = ea;\n"; break;
        case PpcInsnId::STW:   out << "wii_write32(cpu, " << ea_disp_expr(insn.ra, insn.simm) << ", cpu->gpr[" << rd << "]);\n"; break;
        case PpcInsnId::STWU:  out << "ea = " << ea_disp_expr(insn.ra, insn.simm) << "; wii_write32(cpu, ea, cpu->gpr[" << rd << "]); cpu->gpr[" << ra << "] = ea;\n"; break;
        case PpcInsnId::STWX:  out << "wii_write32(cpu, " << ea_idx_expr(insn.ra, insn.rb) << ", cpu->gpr[" << rd << "]);\n"; break;
        case PpcInsnId::STWUX: out << "ea = " << ea_idx_expr(insn.ra, insn.rb) << "; wii_write32(cpu, ea, cpu->gpr[" << rd << "]); cpu->gpr[" << ra << "] = ea;\n"; break;
        case PpcInsnId::STHBRX: out << "wii_write16(cpu, " << ea_idx_expr(insn.ra, insn.rb) << ", (uint16_t)ppc_bswap16((uint16_t)cpu->gpr[" << rd << "]));\n"; break;
        case PpcInsnId::STWBRX: out << "wii_write32(cpu, " << ea_idx_expr(insn.ra, insn.rb) << ", ppc_bswap32(cpu->gpr[" << rd << "]));\n"; break;
        case PpcInsnId::STWCX_DOT:
            out << "ea = " << ea_idx_expr(insn.ra, insn.rb) << "; "
                << "if (cpu->reserve_valid && cpu->reserve_addr == ea) { wii_write32(cpu, ea, cpu->gpr[" << rd << "]); ppc_set_cr_field(cpu, 0, 2u | (cpu->xer >> 31)); } "
                << "else { ppc_set_cr_field(cpu, 0, (cpu->xer >> 31)); } cpu->reserve_valid = 0;\n";
            break;
        case PpcInsnId::STMW:
            out << "ea = " << ea_disp_expr(insn.ra, insn.simm) << "; for (int r = " << rd << "; r < 32; ++r, ea += 4u) wii_write32(cpu, ea, cpu->gpr[r]);\n";
            break;
        case PpcInsnId::STSWI: {
            uint32_t nb = (insn.rb == 0) ? 32u : insn.rb;
            out << "ea = " << (ra ? ("cpu->gpr[" + std::to_string(ra) + "]") : "0u") << "; "
                << "for (uint32_t i = 0; i < " << nb << "u; ++i) { "
                << "uint32_t r = (" << rd << "u + (i >> 2)) & 31u; uint32_t sh = 24u - (i & 3u) * 8u; "
                << "wii_write8(cpu, ea + i, (uint8_t)(cpu->gpr[r] >> sh)); }\n";
            break;
        }
        case PpcInsnId::STSWX:
            out << "ea = " << ea_idx_expr(insn.ra, insn.rb) << "; tmp = cpu->xer & 0x7Fu; "
                << "for (uint32_t i = 0; i < tmp; ++i) { "
                << "uint32_t r = (" << rd << "u + (i >> 2)) & 31u; uint32_t sh = 24u - (i & 3u) * 8u; "
                << "wii_write8(cpu, ea + i, (uint8_t)(cpu->gpr[r] >> sh)); }\n";
            break;

        // --- Floating Point Load & Store ---
        case PpcInsnId::LFS:   out << "ftmp = ppc_load_f32(cpu, " << ea_disp_expr(insn.ra, insn.simm) << "); cpu->fpr[" << rd << "].ps0 = ftmp; cpu->fpr[" << rd << "].ps1 = ftmp;\n"; break;
        case PpcInsnId::LFSU:  out << "ea = " << ea_disp_expr(insn.ra, insn.simm) << "; ftmp = ppc_load_f32(cpu, ea); cpu->fpr[" << rd << "].ps0 = ftmp; cpu->fpr[" << rd << "].ps1 = ftmp; cpu->gpr[" << ra << "] = ea;\n"; break;
        case PpcInsnId::LFSX:  out << "ftmp = ppc_load_f32(cpu, " << ea_idx_expr(insn.ra, insn.rb) << "); cpu->fpr[" << rd << "].ps0 = ftmp; cpu->fpr[" << rd << "].ps1 = ftmp;\n"; break;
        case PpcInsnId::LFSUX: out << "ea = " << ea_idx_expr(insn.ra, insn.rb) << "; ftmp = ppc_load_f32(cpu, ea); cpu->fpr[" << rd << "].ps0 = ftmp; cpu->fpr[" << rd << "].ps1 = ftmp; cpu->gpr[" << ra << "] = ea;\n"; break;
        case PpcInsnId::LFD:   out << "cpu->fpr[" << rd << "].ps0 = ppc_load_f64(cpu, " << ea_disp_expr(insn.ra, insn.simm) << ");\n"; break;
        case PpcInsnId::LFDU:  out << "ea = " << ea_disp_expr(insn.ra, insn.simm) << "; cpu->fpr[" << rd << "].ps0 = ppc_load_f64(cpu, ea); cpu->gpr[" << ra << "] = ea;\n"; break;
        case PpcInsnId::LFDX:  out << "cpu->fpr[" << rd << "].ps0 = ppc_load_f64(cpu, " << ea_idx_expr(insn.ra, insn.rb) << ");\n"; break;
        case PpcInsnId::LFDUX: out << "ea = " << ea_idx_expr(insn.ra, insn.rb) << "; cpu->fpr[" << rd << "].ps0 = ppc_load_f64(cpu, ea); cpu->gpr[" << ra << "] = ea;\n"; break;
        case PpcInsnId::STFS:  out << "ppc_store_f32(cpu, " << ea_disp_expr(insn.ra, insn.simm) << ", cpu->fpr[" << rd << "].ps0);\n"; break;
        case PpcInsnId::STFSU: out << "ea = " << ea_disp_expr(insn.ra, insn.simm) << "; ppc_store_f32(cpu, ea, cpu->fpr[" << rd << "].ps0); cpu->gpr[" << ra << "] = ea;\n"; break;
        case PpcInsnId::STFSX: out << "ppc_store_f32(cpu, " << ea_idx_expr(insn.ra, insn.rb) << ", cpu->fpr[" << rd << "].ps0);\n"; break;
        case PpcInsnId::STFSUX:out << "ea = " << ea_idx_expr(insn.ra, insn.rb) << "; ppc_store_f32(cpu, ea, cpu->fpr[" << rd << "].ps0); cpu->gpr[" << ra << "] = ea;\n"; break;
        case PpcInsnId::STFD:  out << "ppc_store_f64(cpu, " << ea_disp_expr(insn.ra, insn.simm) << ", cpu->fpr[" << rd << "].ps0);\n"; break;
        case PpcInsnId::STFDU: out << "ea = " << ea_disp_expr(insn.ra, insn.simm) << "; ppc_store_f64(cpu, ea, cpu->fpr[" << rd << "].ps0); cpu->gpr[" << ra << "] = ea;\n"; break;
        case PpcInsnId::STFDX: out << "ppc_store_f64(cpu, " << ea_idx_expr(insn.ra, insn.rb) << ", cpu->fpr[" << rd << "].ps0);\n"; break;
        case PpcInsnId::STFDUX:out << "ea = " << ea_idx_expr(insn.ra, insn.rb) << "; ppc_store_f64(cpu, ea, cpu->fpr[" << rd << "].ps0); cpu->gpr[" << ra << "] = ea;\n"; break;
        case PpcInsnId::STFIWX:out << "wii_write32(cpu, " << ea_idx_expr(insn.ra, insn.rb) << ", (uint32_t)(ppc_f64_to_u64(cpu->fpr[" << rd << "].ps0) & 0xFFFFFFFFu));\n"; break;

        // --- Scalar Floating Point Arithmetic ---
        case PpcInsnId::FMR:    out << "cpu->fpr[" << rd << "].ps0 = cpu->fpr[" << rb << "].ps0;\n"; break;
        case PpcInsnId::FNEG:   out << "cpu->fpr[" << rd << "].ps0 = -cpu->fpr[" << rb << "].ps0;\n"; break;
        case PpcInsnId::FABS:   out << "cpu->fpr[" << rd << "].ps0 = fabs(cpu->fpr[" << rb << "].ps0);\n"; break;
        case PpcInsnId::FNABS:  out << "cpu->fpr[" << rd << "].ps0 = -fabs(cpu->fpr[" << rb << "].ps0);\n"; break;
        case PpcInsnId::FADD:   out << "cpu->fpr[" << rd << "].ps0 = cpu->fpr[" << ra << "].ps0 + cpu->fpr[" << rb << "].ps0;\n"; break;
        case PpcInsnId::FADDS:  out << "ftmp = (double)(float)(cpu->fpr[" << ra << "].ps0 + cpu->fpr[" << rb << "].ps0); cpu->fpr[" << rd << "].ps0 = ftmp; cpu->fpr[" << rd << "].ps1 = ftmp;\n"; break;
        case PpcInsnId::FSUB:   out << "cpu->fpr[" << rd << "].ps0 = cpu->fpr[" << ra << "].ps0 - cpu->fpr[" << rb << "].ps0;\n"; break;
        case PpcInsnId::FSUBS:  out << "ftmp = (double)(float)(cpu->fpr[" << ra << "].ps0 - cpu->fpr[" << rb << "].ps0); cpu->fpr[" << rd << "].ps0 = ftmp; cpu->fpr[" << rd << "].ps1 = ftmp;\n"; break;
        case PpcInsnId::FMUL:   out << "cpu->fpr[" << rd << "].ps0 = cpu->fpr[" << ra << "].ps0 * cpu->fpr[" << rc_reg << "].ps0;\n"; break;
        case PpcInsnId::FMULS:  out << "ftmp = (double)(float)(cpu->fpr[" << ra << "].ps0 * cpu->fpr[" << rc_reg << "].ps0); cpu->fpr[" << rd << "].ps0 = ftmp; cpu->fpr[" << rd << "].ps1 = ftmp;\n"; break;
        case PpcInsnId::FDIV:   out << "cpu->fpr[" << rd << "].ps0 = cpu->fpr[" << ra << "].ps0 / cpu->fpr[" << rb << "].ps0;\n"; break;
        case PpcInsnId::FDIVS:  out << "ftmp = (double)(float)(cpu->fpr[" << ra << "].ps0 / cpu->fpr[" << rb << "].ps0); cpu->fpr[" << rd << "].ps0 = ftmp; cpu->fpr[" << rd << "].ps1 = ftmp;\n"; break;
        case PpcInsnId::FMADD:  out << "cpu->fpr[" << rd << "].ps0 = cpu->fpr[" << ra << "].ps0 * cpu->fpr[" << rc_reg << "].ps0 + cpu->fpr[" << rb << "].ps0;\n"; break;
        case PpcInsnId::FMADDS: out << "ftmp = (double)(float)(cpu->fpr[" << ra << "].ps0 * cpu->fpr[" << rc_reg << "].ps0 + cpu->fpr[" << rb << "].ps0); cpu->fpr[" << rd << "].ps0 = ftmp; cpu->fpr[" << rd << "].ps1 = ftmp;\n"; break;
        case PpcInsnId::FMSUB:  out << "cpu->fpr[" << rd << "].ps0 = cpu->fpr[" << ra << "].ps0 * cpu->fpr[" << rc_reg << "].ps0 - cpu->fpr[" << rb << "].ps0;\n"; break;
        case PpcInsnId::FMSUBS: out << "ftmp = (double)(float)(cpu->fpr[" << ra << "].ps0 * cpu->fpr[" << rc_reg << "].ps0 - cpu->fpr[" << rb << "].ps0); cpu->fpr[" << rd << "].ps0 = ftmp; cpu->fpr[" << rd << "].ps1 = ftmp;\n"; break;
        case PpcInsnId::FNMADD: out << "cpu->fpr[" << rd << "].ps0 = -(cpu->fpr[" << ra << "].ps0 * cpu->fpr[" << rc_reg << "].ps0 + cpu->fpr[" << rb << "].ps0);\n"; break;
        case PpcInsnId::FNMADDS:out << "ftmp = (double)(float)(-(cpu->fpr[" << ra << "].ps0 * cpu->fpr[" << rc_reg << "].ps0 + cpu->fpr[" << rb << "].ps0)); cpu->fpr[" << rd << "].ps0 = ftmp; cpu->fpr[" << rd << "].ps1 = ftmp;\n"; break;
        case PpcInsnId::FNMSUB: out << "cpu->fpr[" << rd << "].ps0 = -(cpu->fpr[" << ra << "].ps0 * cpu->fpr[" << rc_reg << "].ps0 - cpu->fpr[" << rb << "].ps0);\n"; break;
        case PpcInsnId::FNMSUBS:out << "ftmp = (double)(float)(-(cpu->fpr[" << ra << "].ps0 * cpu->fpr[" << rc_reg << "].ps0 - cpu->fpr[" << rb << "].ps0)); cpu->fpr[" << rd << "].ps0 = ftmp; cpu->fpr[" << rd << "].ps1 = ftmp;\n"; break;
        case PpcInsnId::FSEL:   out << "cpu->fpr[" << rd << "].ps0 = (cpu->fpr[" << ra << "].ps0 >= 0.0) ? cpu->fpr[" << rc_reg << "].ps0 : cpu->fpr[" << rb << "].ps0;\n"; break;
        case PpcInsnId::FRES:   out << "ftmp = (double)(1.0f / (float)cpu->fpr[" << rb << "].ps0); cpu->fpr[" << rd << "].ps0 = ftmp; cpu->fpr[" << rd << "].ps1 = ftmp;\n"; break;
        case PpcInsnId::FRSQRTE:out << "cpu->fpr[" << rd << "].ps0 = 1.0 / sqrt(cpu->fpr[" << rb << "].ps0);\n"; break;
        case PpcInsnId::FSQRT:  out << "cpu->fpr[" << rd << "].ps0 = sqrt(cpu->fpr[" << rb << "].ps0);\n"; break;
        case PpcInsnId::FSQRTS: out << "ftmp = (double)sqrtf((float)cpu->fpr[" << rb << "].ps0); cpu->fpr[" << rd << "].ps0 = ftmp; cpu->fpr[" << rd << "].ps1 = ftmp;\n"; break;
        case PpcInsnId::FRSP:   out << "cpu->fpr[" << rd << "].ps0 = (double)(float)cpu->fpr[" << rb << "].ps0;\n"; break;
        case PpcInsnId::FCTIW:  out << "cpu->fpr[" << rd << "].ps0 = ppc_u64_to_f64(ppc_fctiw(cpu->fpr[" << rb << "].ps0));\n"; break;
        case PpcInsnId::FCTIWZ: out << "cpu->fpr[" << rd << "].ps0 = ppc_u64_to_f64(ppc_fctiwz(cpu->fpr[" << rb << "].ps0));\n"; break;
        case PpcInsnId::FCMPU:
        case PpcInsnId::FCMPO:
            out << "ppc_cmp_f64(cpu, " << int(insn.crfd) << ", cpu->fpr[" << ra << "].ps0, cpu->fpr[" << rb << "].ps0);\n";
            break;
        case PpcInsnId::MFFS:   out << "cpu->fpr[" << rd << "].ps0 = ppc_u64_to_f64((uint64_t)cpu->fpscr);\n"; break;
        case PpcInsnId::MTFSF:  out << "cpu->fpscr = (uint32_t)(ppc_f64_to_u64(cpu->fpr[" << rb << "].ps0) & 0xFFFFFFFFu);\n"; break;
        case PpcInsnId::MTFSFI: out << "cpu->fpscr = (cpu->fpscr & ~(0xFu << (28 - 4 * " << int(insn.crfd) << "))) | (((uint32_t)" << int(insn.rb >> 1) << "u) << (28 - 4 * " << int(insn.crfd) << "));\n"; break;
        case PpcInsnId::MTFSB0: out << "cpu->fpscr &= ~(1u << " << (31 - rd) << ");\n"; break;
        case PpcInsnId::MTFSB1: out << "cpu->fpscr |= (1u << " << (31 - rd) << ");\n"; break;
        case PpcInsnId::MCRFS:  out << "ppc_set_cr_field(cpu, " << int(insn.crfd) << ", (cpu->fpscr >> (28 - 4 * " << int(insn.crfs) << ")) & 0xFu);\n"; break;

        // --- Wii Broadway Paired Singles ---
        case PpcInsnId::PSQ_L:   out << "ppc_psq_load(cpu, " << ea_disp_expr(insn.ra, insn.simm) << ", " << rd << ", " << int(insn.ps_w) << ", " << int(insn.ps_i) << ");\n"; break;
        case PpcInsnId::PSQ_LU:  out << "ea = " << ea_disp_expr(insn.ra, insn.simm) << "; ppc_psq_load(cpu, ea, " << rd << ", " << int(insn.ps_w) << ", " << int(insn.ps_i) << "); cpu->gpr[" << ra << "] = ea;\n"; break;
        case PpcInsnId::PSQ_LX:  out << "ppc_psq_load(cpu, " << ea_idx_expr(insn.ra, insn.rb) << ", " << rd << ", " << int(insn.ps_w) << ", " << int(insn.ps_i) << ");\n"; break;
        case PpcInsnId::PSQ_LUX: out << "ea = " << ea_idx_expr(insn.ra, insn.rb) << "; ppc_psq_load(cpu, ea, " << rd << ", " << int(insn.ps_w) << ", " << int(insn.ps_i) << "); cpu->gpr[" << ra << "] = ea;\n"; break;
        case PpcInsnId::PSQ_ST:  out << "ppc_psq_store(cpu, " << ea_disp_expr(insn.ra, insn.simm) << ", " << rd << ", " << int(insn.ps_w) << ", " << int(insn.ps_i) << ");\n"; break;
        case PpcInsnId::PSQ_STU: out << "ea = " << ea_disp_expr(insn.ra, insn.simm) << "; ppc_psq_store(cpu, ea, " << rd << ", " << int(insn.ps_w) << ", " << int(insn.ps_i) << "); cpu->gpr[" << ra << "] = ea;\n"; break;
        case PpcInsnId::PSQ_STX: out << "ppc_psq_store(cpu, " << ea_idx_expr(insn.ra, insn.rb) << ", " << rd << ", " << int(insn.ps_w) << ", " << int(insn.ps_i) << ");\n"; break;
        case PpcInsnId::PSQ_STUX:out << "ea = " << ea_idx_expr(insn.ra, insn.rb) << "; ppc_psq_store(cpu, ea, " << rd << ", " << int(insn.ps_w) << ", " << int(insn.ps_i) << "); cpu->gpr[" << ra << "] = ea;\n"; break;

        case PpcInsnId::PS_ADD:
            out << "cpu->fpr[" << rd << "].ps0 = (double)(float)(cpu->fpr[" << ra << "].ps0 + cpu->fpr[" << rb << "].ps0); "
                << "cpu->fpr[" << rd << "].ps1 = (double)(float)(cpu->fpr[" << ra << "].ps1 + cpu->fpr[" << rb << "].ps1);\n";
            break;
        case PpcInsnId::PS_SUB:
            out << "cpu->fpr[" << rd << "].ps0 = (double)(float)(cpu->fpr[" << ra << "].ps0 - cpu->fpr[" << rb << "].ps0); "
                << "cpu->fpr[" << rd << "].ps1 = (double)(float)(cpu->fpr[" << ra << "].ps1 - cpu->fpr[" << rb << "].ps1);\n";
            break;
        case PpcInsnId::PS_MUL:
            out << "cpu->fpr[" << rd << "].ps0 = (double)(float)(cpu->fpr[" << ra << "].ps0 * cpu->fpr[" << rc_reg << "].ps0); "
                << "cpu->fpr[" << rd << "].ps1 = (double)(float)(cpu->fpr[" << ra << "].ps1 * cpu->fpr[" << rc_reg << "].ps1);\n";
            break;
        case PpcInsnId::PS_DIV:
            out << "cpu->fpr[" << rd << "].ps0 = (double)(float)(cpu->fpr[" << ra << "].ps0 / cpu->fpr[" << rb << "].ps0); "
                << "cpu->fpr[" << rd << "].ps1 = (double)(float)(cpu->fpr[" << ra << "].ps1 / cpu->fpr[" << rb << "].ps1);\n";
            break;
        case PpcInsnId::PS_MADD:
            out << "{ float p0 = (float)(cpu->fpr[" << ra << "].ps0 * cpu->fpr[" << rc_reg << "].ps0 + cpu->fpr[" << rb << "].ps0); "
                << "float p1 = (float)(cpu->fpr[" << ra << "].ps1 * cpu->fpr[" << rc_reg << "].ps1 + cpu->fpr[" << rb << "].ps1); "
                << "cpu->fpr[" << rd << "].ps0 = (double)p0; cpu->fpr[" << rd << "].ps1 = (double)p1; }\n";
            break;
        case PpcInsnId::PS_MSUB:
            out << "{ float p0 = (float)(cpu->fpr[" << ra << "].ps0 * cpu->fpr[" << rc_reg << "].ps0 - cpu->fpr[" << rb << "].ps0); "
                << "float p1 = (float)(cpu->fpr[" << ra << "].ps1 * cpu->fpr[" << rc_reg << "].ps1 - cpu->fpr[" << rb << "].ps1); "
                << "cpu->fpr[" << rd << "].ps0 = (double)p0; cpu->fpr[" << rd << "].ps1 = (double)p1; }\n";
            break;
        case PpcInsnId::PS_NMADD:
            out << "{ float p0 = (float)(-(cpu->fpr[" << ra << "].ps0 * cpu->fpr[" << rc_reg << "].ps0 + cpu->fpr[" << rb << "].ps0)); "
                << "float p1 = (float)(-(cpu->fpr[" << ra << "].ps1 * cpu->fpr[" << rc_reg << "].ps1 + cpu->fpr[" << rb << "].ps1)); "
                << "cpu->fpr[" << rd << "].ps0 = (double)p0; cpu->fpr[" << rd << "].ps1 = (double)p1; }\n";
            break;
        case PpcInsnId::PS_NMSUB:
            out << "{ float p0 = (float)(-(cpu->fpr[" << ra << "].ps0 * cpu->fpr[" << rc_reg << "].ps0 - cpu->fpr[" << rb << "].ps0)); "
                << "float p1 = (float)(-(cpu->fpr[" << ra << "].ps1 * cpu->fpr[" << rc_reg << "].ps1 - cpu->fpr[" << rb << "].ps1)); "
                << "cpu->fpr[" << rd << "].ps0 = (double)p0; cpu->fpr[" << rd << "].ps1 = (double)p1; }\n";
            break;
        case PpcInsnId::PS_MADDS0:
            out << "{ float c0 = (float)cpu->fpr[" << rc_reg << "].ps0; "
                << "float p0 = (float)(cpu->fpr[" << ra << "].ps0 * c0 + cpu->fpr[" << rb << "].ps0); "
                << "float p1 = (float)(cpu->fpr[" << ra << "].ps1 * c0 + cpu->fpr[" << rb << "].ps1); "
                << "cpu->fpr[" << rd << "].ps0 = (double)p0; cpu->fpr[" << rd << "].ps1 = (double)p1; }\n";
            break;
        case PpcInsnId::PS_MADDS1:
            out << "{ float c1 = (float)cpu->fpr[" << rc_reg << "].ps1; "
                << "float p0 = (float)(cpu->fpr[" << ra << "].ps0 * c1 + cpu->fpr[" << rb << "].ps0); "
                << "float p1 = (float)(cpu->fpr[" << ra << "].ps1 * c1 + cpu->fpr[" << rb << "].ps1); "
                << "cpu->fpr[" << rd << "].ps0 = (double)p0; cpu->fpr[" << rd << "].ps1 = (double)p1; }\n";
            break;
        case PpcInsnId::PS_MULS0:
            out << "{ float c0 = (float)cpu->fpr[" << rc_reg << "].ps0; "
                << "cpu->fpr[" << rd << "].ps0 = (double)(float)(cpu->fpr[" << ra << "].ps0 * c0); "
                << "cpu->fpr[" << rd << "].ps1 = (double)(float)(cpu->fpr[" << ra << "].ps1 * c0); }\n";
            break;
        case PpcInsnId::PS_MULS1:
            out << "{ float c1 = (float)cpu->fpr[" << rc_reg << "].ps1; "
                << "cpu->fpr[" << rd << "].ps0 = (double)(float)(cpu->fpr[" << ra << "].ps0 * c1); "
                << "cpu->fpr[" << rd << "].ps1 = (double)(float)(cpu->fpr[" << ra << "].ps1 * c1); }\n";
            break;
        case PpcInsnId::PS_SUM0:
            out << "{ float s0 = (float)(cpu->fpr[" << ra << "].ps0 + cpu->fpr[" << rb << "].ps1); "
                << "cpu->fpr[" << rd << "].ps1 = cpu->fpr[" << rc_reg << "].ps1; cpu->fpr[" << rd << "].ps0 = (double)s0; }\n";
            break;
        case PpcInsnId::PS_SUM1:
            out << "{ float s1 = (float)(cpu->fpr[" << ra << "].ps0 + cpu->fpr[" << rb << "].ps1); "
                << "cpu->fpr[" << rd << "].ps0 = cpu->fpr[" << rc_reg << "].ps0; cpu->fpr[" << rd << "].ps1 = (double)s1; }\n";
            break;
        case PpcInsnId::PS_SEL:
            out << "{ double p0 = (cpu->fpr[" << ra << "].ps0 >= 0.0) ? cpu->fpr[" << rc_reg << "].ps0 : cpu->fpr[" << rb << "].ps0; "
                << "double p1 = (cpu->fpr[" << ra << "].ps1 >= 0.0) ? cpu->fpr[" << rc_reg << "].ps1 : cpu->fpr[" << rb << "].ps1; "
                << "cpu->fpr[" << rd << "].ps0 = p0; cpu->fpr[" << rd << "].ps1 = p1; }\n";
            break;
        case PpcInsnId::PS_RES:
            out << "cpu->fpr[" << rd << "].ps0 = (double)(1.0f / (float)cpu->fpr[" << rb << "].ps0); "
                << "cpu->fpr[" << rd << "].ps1 = (double)(1.0f / (float)cpu->fpr[" << rb << "].ps1);\n";
            break;
        case PpcInsnId::PS_RSQRTE:
            out << "cpu->fpr[" << rd << "].ps0 = (double)(1.0f / sqrtf((float)cpu->fpr[" << rb << "].ps0)); "
                << "cpu->fpr[" << rd << "].ps1 = (double)(1.0f / sqrtf((float)cpu->fpr[" << rb << "].ps1));\n";
            break;
        case PpcInsnId::PS_NEG:
            out << "cpu->fpr[" << rd << "].ps0 = -cpu->fpr[" << rb << "].ps0; cpu->fpr[" << rd << "].ps1 = -cpu->fpr[" << rb << "].ps1;\n";
            break;
        case PpcInsnId::PS_MR:
            out << "cpu->fpr[" << rd << "] = cpu->fpr[" << rb << "];\n";
            break;
        case PpcInsnId::PS_NABS:
            out << "cpu->fpr[" << rd << "].ps0 = -fabs(cpu->fpr[" << rb << "].ps0); cpu->fpr[" << rd << "].ps1 = -fabs(cpu->fpr[" << rb << "].ps1);\n";
            break;
        case PpcInsnId::PS_ABS:
            out << "cpu->fpr[" << rd << "].ps0 = fabs(cpu->fpr[" << rb << "].ps0); cpu->fpr[" << rd << "].ps1 = fabs(cpu->fpr[" << rb << "].ps1);\n";
            break;
        case PpcInsnId::PS_CMPU0:
        case PpcInsnId::PS_CMPO0:
            out << "ppc_cmp_f64(cpu, " << int(insn.crfd) << ", cpu->fpr[" << ra << "].ps0, cpu->fpr[" << rb << "].ps0);\n";
            break;
        case PpcInsnId::PS_CMPU1:
        case PpcInsnId::PS_CMPO1:
            out << "ppc_cmp_f64(cpu, " << int(insn.crfd) << ", cpu->fpr[" << ra << "].ps1, cpu->fpr[" << rb << "].ps1);\n";
            break;
        case PpcInsnId::PS_MERGE00:
            out << "{ double a0 = cpu->fpr[" << ra << "].ps0, b0 = cpu->fpr[" << rb << "].ps0; cpu->fpr[" << rd << "].ps0 = a0; cpu->fpr[" << rd << "].ps1 = b0; }\n";
            break;
        case PpcInsnId::PS_MERGE01:
            out << "{ double a0 = cpu->fpr[" << ra << "].ps0, b1 = cpu->fpr[" << rb << "].ps1; cpu->fpr[" << rd << "].ps0 = a0; cpu->fpr[" << rd << "].ps1 = b1; }\n";
            break;
        case PpcInsnId::PS_MERGE10:
            out << "{ double a1 = cpu->fpr[" << ra << "].ps1, b0 = cpu->fpr[" << rb << "].ps0; cpu->fpr[" << rd << "].ps0 = a1; cpu->fpr[" << rd << "].ps1 = b0; }\n";
            break;
        case PpcInsnId::PS_MERGE11:
            out << "{ double a1 = cpu->fpr[" << ra << "].ps1, b1 = cpu->fpr[" << rb << "].ps1; cpu->fpr[" << rd << "].ps0 = a1; cpu->fpr[" << rd << "].ps1 = b1; }\n";
            break;
    }
}

void emit_function(std::ostream& out,
                   const FunctionCFG& fcfg,
                   const ProgramCFG& cfg,
                   bool comments) {
    out << "void " << fcfg.name << "(CPUState* cpu) {\n";
    out << "    wii_on_func_enter(cpu, " << hex32(fcfg.entry_addr) << ", \"" << c_escape_string(fcfg.name) << "\");\n";
    out << "    uint32_t ea = 0, tmp = 0;\n";
    out << "    uint64_t u64 = 0;\n";
    out << "    double ftmp = 0.0;\n";
    out << "    (void)ea; (void)tmp; (void)u64; (void)ftmp;\n";

    std::unordered_map<uint32_t, const JumpTable*> jt_map;
    for (const auto& jt : fcfg.jump_tables) {
        jt_map[jt.branch_addr] = &jt;
    }

    for (auto bit = fcfg.blocks.begin(); bit != fcfg.blocks.end(); ++bit) {
        const BasicBlock& bb = bit->second;
        out << bb_label(bb.start_addr) << ":;\n";
        for (const auto& insn : bb.insns) {
            emit_insn(out, insn, fcfg, cfg, jt_map, comments);
        }

        if (bb.insns.empty()) continue;
        const auto& last = bb.insns.back();

        if (bb.ends_with_tail_call && last.id != PpcInsnId::B && !last.is_terminator()) {
            auto fit = cfg.functions.find(bb.tail_call_target);
            if (fit != cfg.functions.end()) {
                out << "    " << fit->second.name << "(cpu); return;\n";
            } else {
                out << "    recomp_dispatch_jump(cpu, " << hex32(bb.tail_call_target) << "); return;\n";
            }
        } else if (!last.is_terminator()) {
            // Check fallthrough block
            auto next_it = std::next(bit);
            uint32_t expected_fallthrough = bb.end_addr;
            if (fcfg.blocks.count(expected_fallthrough)) {
                if (next_it == fcfg.blocks.end() || next_it->first != expected_fallthrough) {
                    out << "    goto " << bb_label(expected_fallthrough) << ";\n";
                }
            } else if (!bb.successors.empty()) {
                uint32_t succ = bb.successors.back();
                if (next_it == fcfg.blocks.end() || next_it->first != succ) {
                    out << "    goto " << bb_label(succ) << ";\n";
                }
            } else {
                out << "    return;\n";
            }
        }
    }

    out << "}\n\n";
}

bool copy_runtime_tree(const std::string& src_runtime_dir,
                       const fs::path& dst_runtime_dir,
                       std::string& out_error) {
    std::error_code ec;
    fs::path src = utf8_path(src_runtime_dir);
    if (!fs::exists(src, ec)) {
        out_error = "Runtime source directory does not exist: " + src_runtime_dir;
        return false;
    }
    fs::create_directories(dst_runtime_dir / "include", ec);
    fs::create_directories(dst_runtime_dir / "src", ec);

    for (const char* h : {"wii_runtime.h", "wii_memory.h", "wii_hw.h"}) {
        fs::copy_file(src / "include" / h, dst_runtime_dir / "include" / h,
                      fs::copy_options::overwrite_existing, ec);
        if (ec) {
            out_error = "Failed to copy runtime header " + std::string(h) + ": " + ec.message();
            return false;
        }
    }
    for (const char* c : {"wii_memory.c", "wii_hw_sdl_gl.c", "wii_hle.c", "wii_entry.c"}) {
        fs::copy_file(src / "src" / c, dst_runtime_dir / "src" / c,
                      fs::copy_options::overwrite_existing, ec);
        if (ec) {
            out_error = "Failed to copy runtime source " + std::string(c) + ": " + ec.message();
            return false;
        }
    }
    return true;
}

} // namespace

bool StaticLifter::lift_and_emit(const LoadedBinary& binary,
                                 const ProgramCFG& cfg,
                                 const LiftOptions& opts,
                                 LiftResult& out_result,
                                 std::string& out_error,
                                 const LogCallback& log,
                                 const ProgressCallback& progress) {
    if (opts.output_dir.empty()) {
        out_error = "Output directory must not be empty";
        return false;
    }
    if (cfg.functions.empty()) {
        out_error = "ProgramCFG contains no functions to lift";
        return false;
    }

    std::error_code ec;
    fs::path out_dir = utf8_path(opts.output_dir);
    fs::path inc_dir = out_dir / "include";
    fs::path src_dir = out_dir / "src";
    fs::path rt_dir = out_dir / "runtime";

    fs::create_directories(inc_dir, ec);
    fs::create_directories(src_dir, ec);
    if (ec) {
        out_error = "Failed to create output directories: " + ec.message();
        return false;
    }

    out_result = LiftResult{};
    out_result.output_dir = opts.output_dir;

    if (progress) progress(5, "Copying hardware runtime layer");
    if (!copy_runtime_tree(opts.runtime_source_dir, rt_dir, out_error)) {
        return false;
    }

    // 1. Emit master header include/recomp_functions.h
    fs::path master_h = inc_dir / "recomp_functions.h";
    {
        std::ofstream hfs(master_h);
        if (!hfs) {
            out_error = "Failed to write " + master_h.string();
            return false;
        }
        hfs << "#ifndef RECOMP_FUNCTIONS_H\n#define RECOMP_FUNCTIONS_H\n\n";
        hfs << "#include \"wii_runtime.h\"\n\n";
        for (const auto& [addr, fcfg] : cfg.functions) {
            hfs << "void " << fcfg.name << "(CPUState* cpu);\n";
        }
        hfs << "\n#endif // RECOMP_FUNCTIONS_H\n";
    }
    out_result.generated_h_files.push_back(path_to_utf8(master_h));

    // 2. Partition functions into modules (or 1 function per file for small programs)
    std::vector<const FunctionCFG*> funcs;
    funcs.reserve(cfg.functions.size());
    for (const auto& [addr, fcfg] : cfg.functions) {
        funcs.push_back(&fcfg);
    }

    uint32_t per_mod = opts.functions_per_module;
    if (funcs.size() <= 24) per_mod = 1;
    if (per_mod == 0) per_mod = 128;

    size_t num_modules = (funcs.size() + per_mod - 1) / per_mod;
    std::vector<std::string> module_c_relpaths;

    for (size_t m = 0; m < num_modules; ++m) {
        size_t start_idx = m * per_mod;
        size_t end_idx = std::min(start_idx + per_mod, funcs.size());

        std::ostringstream mod_name;
        if (per_mod == 1) {
            mod_name << funcs[start_idx]->name;
        } else {
            mod_name << "module_" << std::setw(4) << std::setfill('0') << m;
        }

        fs::path mh_path = inc_dir / (mod_name.str() + ".h");
        fs::path mc_path = src_dir / (mod_name.str() + ".c");

        {
            std::ofstream mh(mh_path);
            mh << "#ifndef RECOMP_" << mod_name.str() << "_H\n#define RECOMP_" << mod_name.str() << "_H\n"
               << "#include \"wii_runtime.h\"\n";
            for (size_t i = start_idx; i < end_idx; ++i) {
                mh << "void " << funcs[i]->name << "(CPUState* cpu);\n";
            }
            mh << "#endif\n";
        }
        out_result.generated_h_files.push_back(path_to_utf8(mh_path));

        {
            std::ofstream mc(mc_path);
            if (!mc) {
                out_error = "Failed to write module source " + path_to_utf8(mc_path);
                return false;
            }
            mc << "#include \"wii_runtime.h\"\n"
               << "#include \"recomp_functions.h\"\n"
               << "#include \"" << mod_name.str() << ".h\"\n\n";
            for (size_t i = start_idx; i < end_idx; ++i) {
                emit_function(mc, *funcs[i], cfg, opts.emit_disassembly_comments);
                out_result.functions_lifted += 1;
                out_result.instructions_lifted += funcs[i]->instruction_count;
            }
        }
        out_result.generated_c_files.push_back(path_to_utf8(mc_path));
        module_c_relpaths.push_back("src/" + mod_name.str() + ".c");

        if (progress && ((m + 1) % 4 == 0 || m + 1 == num_modules)) {
            int pct = 10 + static_cast<int>(((m + 1) * 70) / num_modules);
            progress(pct, "Emitted C module " + std::to_string(m + 1) + "/" + std::to_string(num_modules));
        }
    }

    // 3. Emit src/recomp_dispatch.c
    fs::path dispatch_c = src_dir / "recomp_dispatch.c";
    {
        std::ofstream dfs(dispatch_c);
        dfs << "#include \"wii_runtime.h\"\n#include \"recomp_functions.h\"\n\n";
        dfs << "const RecompFuncEntry g_recomp_func_table[] = {\n";
        for (const FunctionCFG* f : funcs) {
            dfs << "    { " << hex32(f->entry_addr) << ", \"" << c_escape_string(f->name)
                << "\", " << f->name << " },\n";
        }
        dfs << "};\n\n";
        dfs << "const size_t g_recomp_func_count = sizeof(g_recomp_func_table) / sizeof(g_recomp_func_table[0]);\n";
    }
    out_result.generated_c_files.push_back(path_to_utf8(dispatch_c));
    module_c_relpaths.push_back("src/recomp_dispatch.c");

    // 4. Emit game_image.bin + src/recomp_image.c
    if (progress) progress(85, "Writing normalized guest image & metadata");
    fs::path image_bin_path = out_dir / "game_image.bin";
    struct ImgSec {
        std::string name;
        uint32_t vaddr;
        uint32_t foff;
        uint32_t size;
        bool is_bss;
    };
    std::vector<ImgSec> img_secs;
    {
        std::ofstream bfs(image_bin_path, std::ios::binary);
        if (!bfs) {
            out_error = "Failed to create " + image_bin_path.string();
            return false;
        }
        uint32_t cur_off = 0;
        for (const auto& sec : binary.sections) {
            if (sec.size == 0) continue;
            if (sec.kind == SectionKind::Bss) {
                img_secs.push_back({sec.name, sec.virtual_addr, 0, sec.size, true});
            } else {
                img_secs.push_back({sec.name, sec.virtual_addr, cur_off,
                                    static_cast<uint32_t>(sec.bytes.size()), false});
                if (!sec.bytes.empty()) {
                    bfs.write(reinterpret_cast<const char*>(sec.bytes.data()),
                              static_cast<std::streamsize>(sec.bytes.size()));
                    cur_off += static_cast<uint32_t>(sec.bytes.size());
                }
            }
        }
    }

    fs::path image_c = src_dir / "recomp_image.c";
    {
        std::ofstream ifs(image_c);
        ifs << "#include \"wii_memory.h\"\n\n";
        ifs << "static const WiiImageSection g_sections[] = {\n";
        for (const auto& s : img_secs) {
            ifs << "    { \"" << c_escape_string(s.name) << "\", "
                << hex32(s.vaddr) << ", " << hex32(s.foff) << ", "
                << hex32(s.size) << ", " << (s.is_bss ? 1 : 0) << " },\n";
        }
        ifs << "};\n\n";
        ifs << "const WiiImageDescriptor g_wii_image_desc = {\n"
            << "    \"" << c_escape_string(binary.game_id) << "\",\n"
            << "    \"" << c_escape_string(binary.game_title) << "\",\n"
            << "    \"" << c_escape_string(binary.data_files_dir.empty() ? "" : "files") << "\",\n"
            << "    \"" << c_escape_string(binary.fst_path.empty() ? "" : "sys/fst.bin") << "\",\n"
            << "    \"game_image.bin\",\n"
            << "    " << hex32(binary.entry_point) << ",\n"
            << "    " << hex32(binary.bss_addr) << ",\n"
            << "    " << hex32(binary.bss_size) << ",\n"
            << "    " << hex32(binary.sda_base) << ",\n"
            << "    " << hex32(binary.sda2_base) << ",\n"
            << "    g_sections,\n"
            << "    " << img_secs.size() << "\n"
            << "};\n";
    }
    out_result.generated_c_files.push_back(path_to_utf8(image_c));
    module_c_relpaths.push_back("src/recomp_image.c");

    // 5. Generate cross-platform CMakeLists.txt
    if (progress) progress(95, "Generating CMakeLists.txt, Makefile, build_windows.bat, and controls.ini");
    fs::path cmake_path = out_dir / "CMakeLists.txt";
    {
        std::ofstream cm(cmake_path);
        cm << "cmake_minimum_required(VERSION 3.16)\n"
           << "project(" << opts.target_binary_name << " C)\n\n"
           << "set(CMAKE_C_STANDARD 11)\n"
           << "set(CMAKE_C_STANDARD_REQUIRED ON)\n\n"
           << "add_executable(" << opts.target_binary_name << "\n"
           << "    runtime/src/wii_entry.c\n"
           << "    runtime/src/wii_memory.c\n"
           << "    runtime/src/wii_hw_sdl_gl.c\n"
           << "    runtime/src/wii_hle.c\n";
        for (const auto& p : module_c_relpaths) {
            cm << "    " << p << "\n";
        }
        cm << ")\n\n"
           << "if(WIN32)\n"
           << "    find_package(SDL2 REQUIRED)\n"
           << "    target_include_directories(" << opts.target_binary_name << " PRIVATE\n"
           << "        ${CMAKE_CURRENT_SOURCE_DIR}/include\n"
           << "        ${CMAKE_CURRENT_SOURCE_DIR}/runtime/include\n"
           << "        ${SDL2_INCLUDE_DIRS}\n"
           << "    )\n"
           << "    target_compile_definitions(" << opts.target_binary_name << " PRIVATE SDL_MAIN_HANDLED)\n"
           << "    target_compile_options(" << opts.target_binary_name << " PRIVATE " << opts.opt_level << ")\n"
           << "    target_link_libraries(" << opts.target_binary_name << " PRIVATE\n"
           << "        ${SDL2_LIBRARIES}\n"
           << "        opengl32\n"
           << "        m\n"
           << "    )\n"
           << "else()\n"
           << "    find_package(PkgConfig REQUIRED)\n"
           << "    pkg_check_modules(SDL2 REQUIRED sdl2)\n"
           << "    pkg_check_modules(GL REQUIRED gl)\n"
           << "    target_include_directories(" << opts.target_binary_name << " PRIVATE\n"
           << "        ${CMAKE_CURRENT_SOURCE_DIR}/include\n"
           << "        ${CMAKE_CURRENT_SOURCE_DIR}/runtime/include\n"
           << "        ${SDL2_INCLUDE_DIRS}\n"
           << "        ${GL_INCLUDE_DIRS}\n"
           << "    )\n"
           << "    target_compile_options(" << opts.target_binary_name << " PRIVATE "
           << opts.opt_level << " -Wno-unused-label -Wno-unused-variable)\n"
           << "    target_link_libraries(" << opts.target_binary_name << " PRIVATE\n"
           << "        ${SDL2_LIBRARIES}\n"
           << "        ${GL_LIBRARIES}\n"
           << "        m\n"
           << "        pthread\n"
           << "    )\n"
           << "    target_link_options(" << opts.target_binary_name << " PRIVATE \"-Wl,--disable-new-dtags,-rpath,\\$ORIGIN/lib\")\n"
           << "endif()\n";
    }
    out_result.cmake_path = path_to_utf8(cmake_path);

    // 6. Generate dual-target parallel Makefile (Linux ELF + Windows x86_64 .exe)
    fs::path mk_path = out_dir / "Makefile";
    {
        std::ofstream mf(mk_path);
        mf << "PLATFORM ?= linux\n"
           << "CC ?= " << opts.compiler << "\n"
           << "OPT ?= " << opts.opt_level << "\n"
           << "WIN_SDL2_DIR ?=\n\n"
           << "ifeq ($(OS),Windows_NT)\n"
           << "WIN_CC ?= gcc\n"
           << "MKDIR_TARGET = @(if not exist \"$(subst /,\\,$(patsubst %/,%,$(dir $@)))\" mkdir \"$(subst /,\\,$(patsubst %/,%,$(dir $@)))\" 2>NUL || ver >NUL)\n"
           << "CLEAN_CMD = @(if exist build rmdir /s /q build & if exist build_win rmdir /s /q build_win & del /q "
           << opts.target_binary_name << " " << opts.target_binary_name << ".exe 2>NUL || ver >NUL)\n"
           << "else\n"
           << "WIN_CC ?= x86_64-w64-mingw32-gcc\n"
           << "MKDIR_TARGET = @mkdir -p $(dir $@)\n"
           << "CLEAN_CMD = rm -rf build build_win " << opts.target_binary_name << " " << opts.target_binary_name << ".exe\n"
           << "endif\n\n"
           << "ifeq ($(PLATFORM),windows)\n"
           << "CC := $(WIN_CC)\n"
           << "TARGET = " << opts.target_binary_name << ".exe\n"
           << "ifneq ($(WIN_SDL2_DIR),)\n"
           << "WIN_CFLAGS = -I\"$(WIN_SDL2_DIR)/include\" -I\"$(WIN_SDL2_DIR)/include/SDL2\"\n"
           << "WIN_LDFLAGS = -L\"$(WIN_SDL2_DIR)/lib\"\n"
           << "else ifeq ($(OS),Windows_NT)\n"
           << "WIN_CFLAGS = -IC:/msys64/mingw64/include -IC:/msys64/mingw64/include/SDL2 -IC:/mingw64/include -IC:/mingw64/include/SDL2\n"
           << "WIN_LDFLAGS = -LC:/msys64/mingw64/lib -LC:/mingw64/lib\n"
           << "else\n"
           << "WIN_CFLAGS = $(shell x86_64-w64-mingw32-pkg-config --cflags sdl2 2>/dev/null || echo \"-I/usr/x86_64-w64-mingw32/include/SDL2\")\n"
           << "WIN_LDFLAGS = $(shell x86_64-w64-mingw32-pkg-config --libs sdl2 2>/dev/null || echo \"-L/usr/x86_64-w64-mingw32/lib\")\n"
           << "endif\n"
           << "CFLAGS = -std=c11 $(OPT) -DSDL_MAIN_HANDLED -Iinclude -Iruntime/include $(WIN_CFLAGS) -Wall -Wno-unused-label\n"
           << "LDFLAGS = $(WIN_LDFLAGS) -lSDL2 -lopengl32 -lm\n"
           << "BUILD_DIR = build_win\n"
           << "else\n"
           << "CFLAGS = -std=c11 $(OPT) -Iinclude -Iruntime/include $(shell pkg-config --cflags sdl2 gl) -Wall -Wno-unused-label\n"
           << "LDFLAGS = $(shell pkg-config --libs sdl2 gl) -lm -lpthread -Wl,--disable-new-dtags,-rpath,'$$ORIGIN/lib'\n"
           << "TARGET = " << opts.target_binary_name << "\n"
           << "BUILD_DIR = build\n"
           << "endif\n\n"
           << "SRCS = runtime/src/wii_entry.c \\\n"
           << "       runtime/src/wii_memory.c \\\n"
           << "       runtime/src/wii_hw_sdl_gl.c \\\n"
           << "       runtime/src/wii_hle.c";
        for (const auto& p : module_c_relpaths) {
            mf << " \\\n       " << p;
        }
        mf << "\n\n"
           << "OBJS = $(patsubst %.c,$(BUILD_DIR)/%.o,$(SRCS))\n\n"
           << ".PHONY: all linux windows clean\n\n"
           << "all: $(TARGET)\n\n"
           << "linux:\n\t$(MAKE) PLATFORM=linux\n\n"
           << "windows:\n\t$(MAKE) PLATFORM=windows\n\n"
           << "$(TARGET): $(OBJS)\n"
           << "\t$(CC) $(OBJS) -o $@ $(LDFLAGS)\n\n"
           << "$(BUILD_DIR)/%.o: %.c\n"
           << "\t$(MKDIR_TARGET)\n"
           << "\t$(CC) $(CFLAGS) -c $< -o $@\n\n"
           << "clean:\n"
           << "\t$(CLEAN_CMD)\n";
    }
    out_result.makefile_path = path_to_utf8(mk_path);
    out_result.binary_path = path_to_utf8(out_dir / opts.target_binary_name);

    // 6b. Generate 1-click Windows build script
    fs::path winbat_path = out_dir / "build_windows.bat";
    {
        std::ofstream bf(winbat_path);
        bf << "@echo off\n"
           << "setlocal\n"
           << "echo === Building " << opts.target_binary_name << " for Windows x86_64 ===\n"
           << "if \"%SDL2_DIR%\"==\"\" (\n"
           << "  if exist \"C:\\msys64\\mingw64\\include\\SDL2\\SDL.h\" set SDL2_DIR=C:/msys64/mingw64\n"
           << ")\n"
           << "if \"%SDL2_DIR%\"==\"\" (\n"
           << "  if exist \"C:\\mingw64\\include\\SDL2\\SDL.h\" set SDL2_DIR=C:/mingw64\n"
           << ")\n"
           << "if \"%SDL2_DIR%\"==\"\" set SDL2_DIR=C:/msys64/mingw64\n"
           << "set MAKE_CMD=\n"
           << "where mingw32-make >nul 2>nul && set MAKE_CMD=mingw32-make\n"
           << "if \"%MAKE_CMD%\"==\"\" where make >nul 2>nul && set MAKE_CMD=make\n"
           << "if not \"%MAKE_CMD%\"==\"\" (\n"
           << "  if not exist build_win\\runtime\\src mkdir build_win\\runtime\\src\n"
           << "  if not exist build_win\\src mkdir build_win\\src\n"
           << "  %MAKE_CMD% PLATFORM=windows WIN_CC=gcc WIN_SDL2_DIR=\"%SDL2_DIR%\" -j\n"
           << "  if exist \"%SDL2_DIR%\\bin\\SDL2.dll\" copy /Y \"%SDL2_DIR%\\bin\\SDL2.dll\" . >nul\n"
           << "  exit /b %ERRORLEVEL%\n"
           << ")\n"
           << "where cmake >nul 2>nul && (\n"
           << "  cmake -S . -B build_win -DCMAKE_BUILD_TYPE=Release\n"
           << "  cmake --build build_win --config Release -j\n"
           << "  exit /b %ERRORLEVEL%\n"
           << ")\n"
           << "echo [Error] Install MSYS2 MinGW-w64 (mingw-w64-x86_64-gcc, make, mingw-w64-x86_64-SDL2).\n"
           << "exit /b 1\n";
    }

    // 7. Write default controller / keyboard & mouse mapping file if missing
    fs::path controls_path = out_dir / "controls.ini";
    if (!fs::exists(controls_path)) {
        std::ofstream cf(controls_path);
        cf << "# Wii Static Recompiler Controller & Keyboard/Mouse Configuration\n"
           << "# Values use SDL2 key names (e.g. Z, X, C, V, Q, E, Tab, Return, Up, Down, Left, Right).\n"
           << "[controls]\n"
           << "key_a = Z\n"
           << "key_b = X\n"
           << "key_x = C\n"
           << "key_y = V\n"
           << "key_l = Q\n"
           << "key_r = E\n"
           << "key_z = R\n"
           << "key_zl = Tab\n"
           << "key_zr = F\n"
           << "key_start = Return\n"
           << "key_plus = =\n"
           << "key_minus = -\n"
           << "key_home = H\n"
           << "key_dpad_up = Up\n"
           << "key_dpad_down = Down\n"
           << "key_dpad_left = Left\n"
           << "key_dpad_right = Right\n"
           << "key_stick_up = W\n"
           << "key_stick_down = S\n"
           << "key_stick_left = A\n"
           << "key_stick_right = D\n"
           << "deadzone = 0.18\n"
           << "mouse_ir = 1\n"
           << "right_stick_ir = 1\n"
           << "mouse_buttons = 1\n"
           << "button_layout = modern\n";
    }

    if (progress) progress(100, "C emission complete");
    if (log) {
        std::ostringstream oss;
        oss << "[Lifter] Generated " << num_modules << " C module(s), "
            << out_result.functions_lifted << " function(s), "
            << out_result.instructions_lifted << " instruction(s) -> " << opts.output_dir;
        log(oss.str());
    }
    return true;
}

} // namespace recomp
