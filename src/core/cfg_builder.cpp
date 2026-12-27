#include "recomp/cfg_builder.hpp"

#include <algorithm>
#include <cctype>
#include <deque>
#include <iomanip>
#include <sstream>
#include <unordered_map>
#include <unordered_set>

namespace recomp {

namespace {

std::string hex_addr(uint32_t addr) {
    std::ostringstream oss;
    oss << std::hex << std::setw(8) << std::setfill('0') << addr;
    return oss.str();
}

// Track simple lis/addi/ori constant propagation inside a short instruction window
// to recover jump table base address and optional bounds check.
bool try_recover_jump_table(const LoadedBinary& binary,
                            uint32_t func_entry,
                            const std::vector<DecodedInsn>& recent_insns,
                            const DecodedInsn& bctr_insn,
                            const std::set<uint32_t>& known_funcs,
                            JumpTable& out_jt) {
    if (recent_insns.empty()) return false;

    const MemorySection* code_sec = binary.find_code_section(func_entry);
    if (!code_sec) return false;

    // 1. Find mtctr rX right before bctr
    int mtctr_idx = -1;
    uint8_t ctr_src_reg = 255;
    for (int i = static_cast<int>(recent_insns.size()) - 1; i >= 0 && i >= static_cast<int>(recent_insns.size()) - 12; --i) {
        const auto& ins = recent_insns[i];
        if (ins.id == PpcInsnId::MTSPR && ins.spr == 9) { // CTR = 9
            mtctr_idx = i;
            ctr_src_reg = ins.rd;
            break;
        }
    }
    if (mtctr_idx < 0) return false;

    // 2. Check if ctr_src_reg came from `add rT, rBase, rOffset` (PIC / relative jump table)
    // or `lwzx rT, rTable, rIndex` (absolute jump table)
    uint8_t table_reg_a = 255;
    uint8_t table_reg_b = 255;
    int lwzx_idx = -1;
    bool is_relative_offset_table = false;
    uint32_t relative_base = 0;

    uint8_t tracked = ctr_src_reg;
    for (int i = mtctr_idx - 1; i >= 0 && i >= mtctr_idx - 10; --i) {
        const auto& ins = recent_insns[i];
        if (ins.id == PpcInsnId::ADD && ins.rd == tracked) {
            is_relative_offset_table = true;
            // One operand is loaded from table, the other is a constant base in code
            // We'll resolve constants in step 3
            tracked = ins.ra;
            continue;
        }
        if ((ins.id == PpcInsnId::LWZX || ins.id == PpcInsnId::LWZUX ||
             ins.id == PpcInsnId::LHAX) && ins.rd == tracked) {
            lwzx_idx = i;
            table_reg_a = ins.ra;
            table_reg_b = ins.rb;
            break;
        }
    }
    if (lwzx_idx < 0) return false;

    // Evaluate register constants across decoded function (falls back to decoded_map if lis was hoisted)
    // and scan recent window for bounds checks.
    uint32_t reg_val[32] = {};
    bool reg_known[32] = {};
    uint32_t max_cases = 0;

    for (int i = 0; i < lwzx_idx; ++i) {
        const auto& ins = recent_insns[i];
        if (ins.id == PpcInsnId::ADDIS && ins.ra == 0) {
            reg_val[ins.rd] = static_cast<uint32_t>(ins.simm) << 16;
            reg_known[ins.rd] = true;
        } else if (ins.id == PpcInsnId::ADDI && ins.ra != 0 && reg_known[ins.ra]) {
            reg_val[ins.rd] = static_cast<uint32_t>(static_cast<int32_t>(reg_val[ins.ra]) + ins.simm);
            reg_known[ins.rd] = true;
        } else if (ins.id == PpcInsnId::ORI && reg_known[ins.rd]) {
            reg_val[ins.ra] = reg_val[ins.rd] | ins.uimm; // Note: in ori rA, rS, uimm -> ra is dst, rd is src!
            reg_known[ins.ra] = true;
        } else if (ins.id == PpcInsnId::ORIS && reg_known[ins.rd]) {
            reg_val[ins.ra] = reg_val[ins.rd] | (static_cast<uint32_t>(ins.uimm) << 16);
            reg_known[ins.ra] = true;
        } else if (ins.id == PpcInsnId::CMPLI) {
            if (ins.uimm >= 1 && ins.uimm <= 512) {
                max_cases = ins.uimm + 1;
            }
        } else if (ins.id == PpcInsnId::CMPI && ins.simm >= 1 && ins.simm <= 512) {
            max_cases = static_cast<uint32_t>(ins.simm + 1);
        }
    }

    uint32_t table_addr = 0;
    if (table_reg_a != 0 && reg_known[table_reg_a] && binary.find_section(reg_val[table_reg_a])) {
        table_addr = reg_val[table_reg_a];
    } else if (reg_known[table_reg_b] && binary.find_section(reg_val[table_reg_b])) {
        table_addr = reg_val[table_reg_b];
    } else {
        // Fallback: check hoisted `lis` earlier in function (`func_entry .. lwzx_pc`) paired with ADDI/ORI in recent_insns
        for (int i = lwzx_idx - 1; i >= 0; --i) {
            const auto& ins = recent_insns[i];
            if ((ins.id == PpcInsnId::ADDI && ins.ra != 0 && (ins.rd == table_reg_a || ins.rd == table_reg_b)) ||
                (ins.id == PpcInsnId::ORI && (ins.ra == table_reg_a || ins.ra == table_reg_b))) {
                uint8_t base_r = (ins.id == PpcInsnId::ADDI) ? ins.ra : ins.rd;
                for (uint32_t scan = func_entry; scan < ins.pc; scan += 4) {
                    uint32_t rw = 0;
                    if (!binary.read_u32(scan, rw)) continue;
                    DecodedInsn di = PpcDecoder::decode(scan, rw);
                    if (di.id == PpcInsnId::ADDIS && di.ra == 0 && di.rd == base_r) {
                        uint32_t hi = static_cast<uint32_t>(di.simm) << 16;
                        uint32_t cand = (ins.id == PpcInsnId::ADDI)
                                            ? static_cast<uint32_t>(static_cast<int32_t>(hi) + ins.simm)
                                            : (hi | ins.uimm);
                        if (binary.find_section(cand)) {
                            table_addr = cand;
                        }
                    }
                }
                if (table_addr != 0) break;
            }
        }
        if (table_addr == 0) return false;
    }

    if (is_relative_offset_table) {
        for (int r = 0; r < 32; ++r) {
            if (reg_known[r] && code_sec->contains(reg_val[r])) {
                relative_base = reg_val[r];
                break;
            }
        }
        if (relative_base == 0) return false;
    }

    uint32_t limit = (max_cases >= 2 && max_cases <= 512) ? max_cases : 256;
    std::vector<uint32_t> targets;
    for (uint32_t idx = 0; idx < limit; ++idx) {
        uint32_t entry_val = 0;
        if (!binary.read_u32(table_addr + idx * 4, entry_val)) break;
        uint32_t target = is_relative_offset_table
                              ? static_cast<uint32_t>(static_cast<int32_t>(relative_base) + static_cast<int32_t>(entry_val))
                              : entry_val;
        if ((target & 3u) != 0) break;
        if (!code_sec->contains(target)) break;
        if (target < func_entry || target - func_entry > 0x40000u) break;
        if (target != func_entry && known_funcs.count(target)) break;
        targets.push_back(target);
    }

    if (targets.size() < 2) return false;

    out_jt.branch_addr = bctr_insn.pc;
    out_jt.table_addr = table_addr;
    out_jt.targets = std::move(targets);
    return true;
}

} // namespace

std::string CfgBuilder::sanitize_c_identifier(const std::string& raw_name, uint32_t addr) {
    std::string out = "fn_" + hex_addr(addr);
    if (raw_name.empty()) return out;

    std::string clean;
    clean.reserve(raw_name.size());
    for (unsigned char c : raw_name) {
        if (std::isalnum(c) || c == '_') {
            clean.push_back(static_cast<char>(c));
        } else if (!clean.empty() && clean.back() != '_') {
            clean.push_back('_');
        }
    }
    while (!clean.empty() && clean.back() == '_') clean.pop_back();
    if (clean.empty()) return out;
    if (clean.size() > 48) clean.resize(48);
    return out + "_" + clean;
}

bool CfgBuilder::build(const LoadedBinary& binary,
                       const CfgOptions& opts,
                       ProgramCFG& out_cfg,
                       const LogCallback& log,
                       const ProgressCallback& progress) {
    out_cfg = ProgramCFG{};

    std::set<uint32_t> known_funcs;
    std::deque<uint32_t> discovery_queue;

    auto add_func_seed = [&](uint32_t addr) {
        if ((addr & 3u) != 0) return;
        if (!binary.find_code_section(addr)) return;
        if (known_funcs.insert(addr).second) {
            discovery_queue.push_back(addr);
        }
    };

    if (binary.entry_point != 0) {
        add_func_seed(binary.entry_point);
    }
    for (const auto& sym : binary.symbols) {
        if (sym.is_function) {
            add_func_seed(sym.addr);
        }
    }

    // Forced indirect-call targets for Fire Emblem: Radiant Dawn (RFEP01)
    // that lack standard stack prologues or are virtual thunks/leaf setters.
    uint32_t probe_w = 0;
    if (binary.game_id == "RFEP01" ||
        (binary.read_u32(0x800887F4u, probe_w) && probe_w == 0x3D008038u)) {
        static const uint32_t kForcedRfep01Entries[] = {
            0x80006DACu,
            0x80007310u,
            0x800483B4u,
            0x8005BAA0u,
            0x8006C4A0u,
            0x8006C4BCu,
            0x800887F4u,
            0x80225814u,
            0x80232934u,
            0x80232970u,
            0x80271B3Cu,
            0x80271B4Cu,
            0x802E831Cu,
            0x802E8464u,
            0x800B9E10u,
            0x80245AA0u,
            0x802A7C9Cu,
            0x802BA01Cu,
            0x802E85B4u,
            0x8032CF6Cu,
            0x8033F79Cu,
            0x8035960Cu,
            0x80359618u,
        };
        for (uint32_t addr : kForcedRfep01Entries) {
            add_func_seed(addr);
        }
    }

    if (progress) progress(10, "Seeding function entries & vtables");

    // Scan initialized data/rodata for aligned function pointers (vtables/callbacks)
    if (opts.enable_vtable_scan) {
        for (const auto& sec : binary.sections) {
            if (sec.kind != SectionKind::Data && sec.kind != SectionKind::ReadOnlyData) continue;
            for (size_t off = 0; off + 4 <= sec.bytes.size(); off += 4) {
                uint32_t ptr = read_be32(sec.bytes.data() + off);
                if ((ptr & 3u) != 0) continue;
                if (!binary.find_code_section(ptr)) continue;
                uint32_t w0 = 0, w1 = 0, prev = 0;
                if (binary.read_u32(ptr, w0) && binary.read_u32(ptr + 4, w1)) {
                    bool prev_boundary = binary.read_u32(ptr - 4, prev) &&
                                         (prev == 0u || prev == 0x4E800020u || prev == 0x4C000064u);
                    if (PpcDecoder::looks_like_prologue(w0, w1) || w0 == 0x4E800020u || prev_boundary) {
                        add_func_seed(ptr);
                    }
                }
            }
        }
    }

    // Phase 1: Recursive call-target discovery + optional prologue gap scan
    std::unordered_set<uint32_t> visited_code;
    auto explore_calls_from = [&](uint32_t start) {
        std::deque<uint32_t> bb_q;
        std::unordered_set<uint32_t> local_vis;
        bb_q.push_back(start);
        const MemorySection* sec = binary.find_code_section(start);
        if (!sec) return;

        size_t steps = 0;
        uint32_t reg_const[32] = {};
        bool reg_is_const[32] = {};
        while (!bb_q.empty() && steps < opts.max_insns_per_function) {
            uint32_t pc = bb_q.front();
            bb_q.pop_front();
            std::fill(std::begin(reg_is_const), std::end(reg_is_const), false);
            while (sec->contains(pc) && !local_vis.count(pc) && steps < opts.max_insns_per_function) {
                local_vis.insert(pc);
                visited_code.insert(pc);
                uint32_t raw = 0;
                if (!binary.read_u32(pc, raw)) break;
                if (raw == 0) break;
                DecodedInsn insn = PpcDecoder::decode(pc, raw);
                ++steps;
                if (!insn.is_valid()) break;

                // Track lis + addi/ori constant code pointers (mtlr/mtctr/rfi/callback/thread entries)
                if (insn.id == PpcInsnId::ADDIS && insn.ra == 0) {
                    reg_const[insn.rd] = static_cast<uint32_t>(insn.simm) << 16;
                    reg_is_const[insn.rd] = true;
                } else if (insn.id == PpcInsnId::ADDI && insn.ra != 0 && reg_is_const[insn.ra]) {
                    uint32_t v = static_cast<uint32_t>(static_cast<int32_t>(reg_const[insn.ra]) + insn.simm);
                    reg_const[insn.rd] = v;
                    reg_is_const[insn.rd] = true;
                    if ((v & 3u) == 0 && binary.find_code_section(v)) {
                        uint32_t prev = 0, w0 = 0, w1 = 0;
                        binary.read_u32(v - 4, prev);
                        bool tail_b = ((prev >> 26) == 18 && (prev & 3u) == 0 &&
                                       static_cast<uint32_t>(static_cast<int32_t>(v - 4) + PpcDecoder::decode(v - 4, prev).branch_disp) < v - 0x400u);
                        bool boundary = (prev == 0u || prev == 0x4E800020u || prev == 0x4C000064u || tail_b);
                        if (boundary || (binary.read_u32(v, w0) && binary.read_u32(v + 4, w1) &&
                                         PpcDecoder::looks_like_prologue(w0, w1))) {
                            add_func_seed(v);
                        }
                    }
                } else if (insn.id == PpcInsnId::ORI && reg_is_const[insn.rd]) {
                    uint32_t v = reg_const[insn.rd] | insn.uimm;
                    reg_const[insn.ra] = v;
                    reg_is_const[insn.ra] = true;
                    if ((v & 3u) == 0 && binary.find_code_section(v)) {
                        uint32_t prev = 0, w0 = 0, w1 = 0;
                        binary.read_u32(v - 4, prev);
                        bool boundary = (prev == 0u || prev == 0x4E800020u || prev == 0x4C000064u);
                        if (boundary || (binary.read_u32(v, w0) && binary.read_u32(v + 4, w1) &&
                                         PpcDecoder::looks_like_prologue(w0, w1))) {
                            add_func_seed(v);
                        }
                    }
                } else if (insn.id == PpcInsnId::MTSPR && (insn.spr == 8 || insn.spr == 9) && reg_is_const[insn.rd]) {
                    uint32_t maybe_fn = reg_const[insn.rd] & ~3u;
                    if (binary.find_code_section(maybe_fn)) {
                        add_func_seed(maybe_fn);
                    }
                }

                if (insn.has_direct_branch_target()) {
                    uint32_t target = insn.branch_target();
                    if (insn.is_call()) {
                        add_func_seed(target);
                    } else if (sec->contains(target)) {
                        // Intra-function branch (only follow if within sensible function span)
                        if (target >= start && target - start < 0x40000u && !known_funcs.count(target)) {
                            bb_q.push_back(target);
                        } else if (insn.id == PpcInsnId::B && !insn.lk &&
                                   (target < start || target - start >= 0x40000u)) {
                            // Probable tail call
                            add_func_seed(target);
                        }
                    }
                }

                if (insn.is_terminator()) break;
                pc += 4;
            }
        }
    };

    while (!discovery_queue.empty()) {
        uint32_t fn = discovery_queue.front();
        discovery_queue.pop_front();
        explore_calls_from(fn);
    }

    if (progress) progress(35, "Scanning code sections for unreferenced prologues");

    if (opts.enable_prologue_scan) {
        for (const auto& sec : binary.sections) {
            if (sec.kind != SectionKind::Code) continue;
            for (size_t off = 0; off + 8 <= sec.bytes.size(); off += 4) {
                uint32_t addr = sec.virtual_addr + static_cast<uint32_t>(off);
                if (visited_code.count(addr) || known_funcs.count(addr)) continue;
                uint32_t w0 = read_be32(sec.bytes.data() + off);
                uint32_t w1 = read_be32(sec.bytes.data() + off + 4);
                if (PpcDecoder::looks_like_prologue(w0, w1)) {
                    add_func_seed(addr);
                }
            }
        }
        while (!discovery_queue.empty()) {
            uint32_t fn = discovery_queue.front();
            discovery_queue.pop_front();
            explore_calls_from(fn);
        }
    }

    if (progress) progress(60, "Recovering intra-function CFGs and jump tables");

    // Phase 2: Build exact FunctionCFG for every discovered function.
    // Repeat if jump-table recovery reveals new direct callees or tail-call targets.
    for (int cfg_pass = 0; cfg_pass < 4; ++cfg_pass) {
        out_cfg = ProgramCFG{};
        std::vector<uint32_t> sorted_funcs(known_funcs.begin(), known_funcs.end());
        std::sort(sorted_funcs.begin(), sorted_funcs.end());

        // Compute approximate upper bound for each function using next function entry in the same section
        std::unordered_map<uint32_t, uint32_t> func_upper_bound;
        for (size_t i = 0; i < sorted_funcs.size(); ++i) {
            uint32_t f = sorted_funcs[i];
            const MemorySection* sec = binary.find_code_section(f);
            uint32_t sec_end = sec ? (sec->virtual_addr + sec->size) : (f + 4);
            uint32_t ub = sec_end;
            if (i + 1 < sorted_funcs.size() && sec && sec->contains(sorted_funcs[i + 1])) {
                ub = std::min(ub, sorted_funcs[i + 1]);
            }
            func_upper_bound[f] = ub;
        }

        size_t func_idx = 0;
        for (uint32_t fn_addr : sorted_funcs) {
            ++func_idx;
            if (progress && (func_idx % 500 == 0)) {
                int pct = 60 + static_cast<int>((func_idx * 35) / std::max<size_t>(1, sorted_funcs.size()));
                progress(pct, "Building CFGs (" + std::to_string(func_idx) + "/" + std::to_string(sorted_funcs.size()) + ")");
            }

            const MemorySection* sec = binary.find_code_section(fn_addr);
            if (!sec) continue;

            FunctionCFG fcfg;
            fcfg.entry_addr = fn_addr;
            auto sym_it = binary.symbol_by_addr.find(fn_addr);
            if (sym_it != binary.symbol_by_addr.end()) {
                fcfg.name = sanitize_c_identifier(sym_it->second.name, fn_addr);
                fcfg.from_symbol_map = true;
            } else {
                fcfg.name = "fn_" + hex_addr(fn_addr);
            }

            uint32_t upper = func_upper_bound[fn_addr];
            // Allow branches within [fn_addr, upper) OR into a shared epilogue tail if not another function
            std::set<uint32_t> leaders;
            std::map<uint32_t, DecodedInsn> decoded_map;
            std::map<uint32_t, std::vector<uint32_t>> raw_succs;
            std::map<uint32_t, JumpTable> jt_by_branch;
            std::deque<uint32_t> work;

            leaders.insert(fn_addr);
            work.push_back(fn_addr);

            while (!work.empty() && decoded_map.size() < opts.max_insns_per_function) {
                uint32_t pc = work.front();
                work.pop_front();

                std::vector<DecodedInsn> recent_window;
                // Seed recent_window with preceding decoded instruction(s) if sequential
                for (int back = 16; back >= 1; --back) {
                    auto prev_it = decoded_map.find(pc - static_cast<uint32_t>(back * 4));
                    if (prev_it != decoded_map.end()) {
                        recent_window.push_back(prev_it->second);
                    }
                }

                while (sec->contains(pc) && !decoded_map.count(pc) && decoded_map.size() < opts.max_insns_per_function) {
                    if (pc != fn_addr && known_funcs.count(pc)) {
                        // Reached start of the next function -> treat fallthrough as tail call
                        break;
                    }
                    uint32_t raw = 0;
                    if (!binary.read_u32(pc, raw) || raw == 0) {
                        break;
                    }
                    DecodedInsn insn = PpcDecoder::decode(pc, raw);
                    decoded_map[pc] = insn;
                    recent_window.push_back(insn);
                    if (recent_window.size() > 32) {
                        recent_window.erase(recent_window.begin());
                    }

                    if (!insn.is_valid()) {
                        ++out_cfg.invalid_instructions;
                        break;
                    }

                    if (insn.id == PpcInsnId::B) {
                        uint32_t target = insn.branch_target();
                        if (insn.lk) {
                            fcfg.direct_callees.insert(target);
                        } else {
                            bool is_tail = (target != fn_addr && known_funcs.count(target)) ||
                                           !sec->contains(target) ||
                                           (target >= upper && target - fn_addr > 0x10000u);
                            if (!is_tail) {
                                leaders.insert(target);
                                raw_succs[pc].push_back(target);
                                if (!decoded_map.count(target)) work.push_back(target);
                            }
                            break;
                        }
                    } else if (insn.id == PpcInsnId::BC) {
                        uint32_t target = insn.branch_target();
                        if (insn.lk) {
                            fcfg.direct_callees.insert(target);
                        } else {
                            bool is_tail = (target != fn_addr && known_funcs.count(target)) || !sec->contains(target);
                            if (!is_tail) {
                                leaders.insert(target);
                                raw_succs[pc].push_back(target);
                                if (!decoded_map.count(target)) work.push_back(target);
                            }
                            if (!insn.is_unconditional_branch()) {
                                uint32_t fallthrough = pc + 4;
                                leaders.insert(fallthrough);
                                raw_succs[pc].push_back(fallthrough);
                                if (!decoded_map.count(fallthrough)) work.push_back(fallthrough);
                            } else {
                                break;
                            }
                        }
                    } else if (insn.id == PpcInsnId::BCLR) {
                        if (!insn.lk) {
                            if (!insn.is_unconditional_branch()) {
                                uint32_t fallthrough = pc + 4;
                                leaders.insert(fallthrough);
                                raw_succs[pc].push_back(fallthrough);
                                if (!decoded_map.count(fallthrough)) work.push_back(fallthrough);
                            } else {
                                break;
                            }
                        }
                    } else if (insn.id == PpcInsnId::BCCTR) {
                        if (!insn.lk) {
                            JumpTable jt;
                            if (opts.enable_jump_table_recovery &&
                                try_recover_jump_table(binary, fn_addr, recent_window, insn, known_funcs, jt)) {
                                jt_by_branch[pc] = jt;
                                fcfg.jump_tables.push_back(jt);
                                out_cfg.jump_table_addresses.insert(jt.table_addr);
                                for (uint32_t t : jt.targets) {
                                    leaders.insert(t);
                                    raw_succs[pc].push_back(t);
                                    if (!decoded_map.count(t)) work.push_back(t);
                                }
                            } else {
                                fcfg.has_unresolved_indirect = true;
                                ++out_cfg.unresolved_indirect_jumps;
                            }
                            if (insn.is_unconditional_branch()) break;
                            uint32_t fallthrough = pc + 4;
                            leaders.insert(fallthrough);
                            raw_succs[pc].push_back(fallthrough);
                            if (!decoded_map.count(fallthrough)) work.push_back(fallthrough);
                        }
                    } else if (insn.is_terminator()) {
                        break;
                    }

                    pc += 4;
                }
            }

            if (decoded_map.empty()) continue;

            // Materialize BasicBlocks from leaders & decoded_map
            uint32_t max_end = fn_addr;
            for (auto it = decoded_map.begin(); it != decoded_map.end();) {
                uint32_t bb_start = it->first;
                BasicBlock bb;
                bb.start_addr = bb_start;

                while (it != decoded_map.end()) {
                    if (it->first != bb_start && leaders.count(it->first)) break;
                    if (!bb.insns.empty() && it->first != bb.insns.back().pc + 4) break;
                    const DecodedInsn& insn = it->second;
                    bb.insns.push_back(insn);
                    uint32_t next_pc = insn.pc + 4;
                    max_end = std::max(max_end, next_pc);
                    ++it;

                    if (insn.id == PpcInsnId::B && !insn.lk) {
                        uint32_t target = insn.branch_target();
                        if ((target != fn_addr && known_funcs.count(target)) || !sec->contains(target) ||
                            (target >= upper && target - fn_addr > 0x10000u)) {
                            bb.ends_with_tail_call = true;
                            bb.tail_call_target = target;
                        }
                        break;
                    }
                    if (insn.id == PpcInsnId::BC && !insn.lk) break;
                    if (insn.id == PpcInsnId::BCLR && !insn.lk) {
                        if (insn.is_unconditional_branch()) bb.ends_with_return = true;
                        break;
                    }
                    if (insn.id == PpcInsnId::BCCTR && !insn.lk) {
                        if (!jt_by_branch.count(insn.pc)) bb.ends_with_indirect_jump = true;
                        break;
                    }
                    if (insn.is_terminator()) break;
                    // If the next instruction exists and is a leader, fall through explicitly
                    if (it != decoded_map.end() && it->first == next_pc && leaders.count(next_pc)) {
                        bb.successors.push_back(next_pc);
                        break;
                    }
                    // Check fallthrough into adjacent function
                    if (next_pc != fn_addr && known_funcs.count(next_pc)) {
                        bb.ends_with_tail_call = true;
                        bb.tail_call_target = next_pc;
                        break;
                    }
                }

                if (!bb.insns.empty()) {
                    const auto& last = bb.insns.back();
                    bb.end_addr = last.pc + 4;
                    auto rs_it = raw_succs.find(last.pc);
                    if (rs_it != raw_succs.end()) {
                        for (uint32_t s : rs_it->second) {
                            if (decoded_map.count(s) &&
                                std::find(bb.successors.begin(), bb.successors.end(), s) == bb.successors.end()) {
                                bb.successors.push_back(s);
                            }
                        }
                    }
                    fcfg.blocks[bb.start_addr] = std::move(bb);
                }
            }

            // Link predecessors
            for (const auto& [b_addr, bb] : fcfg.blocks) {
                for (uint32_t succ : bb.successors) {
                    auto sit = fcfg.blocks.find(succ);
                    if (sit != fcfg.blocks.end()) {
                        sit->second.predecessors.push_back(b_addr);
                    }
                }
            }

            fcfg.end_addr = max_end;
            fcfg.instruction_count = static_cast<uint32_t>(decoded_map.size());

            out_cfg.total_basic_blocks += fcfg.blocks.size();
            out_cfg.total_instructions += fcfg.instruction_count;
            out_cfg.total_jump_tables += fcfg.jump_tables.size();
            out_cfg.functions[fn_addr] = std::move(fcfg);
        }

        size_t before = known_funcs.size();
        for (const auto& [fn_addr, fcfg] : out_cfg.functions) {
            (void)fn_addr;
            for (uint32_t callee : fcfg.direct_callees) {
                add_func_seed(callee);
            }
            for (const auto& [b_addr, bb] : fcfg.blocks) {
                (void)b_addr;
                if (bb.ends_with_tail_call && bb.tail_call_target != 0) {
                    add_func_seed(bb.tail_call_target);
                }
            }
        }
        if (known_funcs.size() == before) {
            break;
        }
        while (!discovery_queue.empty()) {
            uint32_t fn = discovery_queue.front();
            discovery_queue.pop_front();
            explore_calls_from(fn);
        }
    }

    if (progress) progress(100, "CFG recovery complete");

    if (log) {
        std::ostringstream oss;
        oss << "[CFG] Recovered " << out_cfg.functions.size() << " function(s), "
            << out_cfg.total_basic_blocks << " basic block(s), "
            << out_cfg.total_instructions << " instruction(s), "
            << out_cfg.total_jump_tables << " jump table(s), "
            << out_cfg.unresolved_indirect_jumps << " unresolved indirect jump(s)";
        log(oss.str());
    }

    return !out_cfg.functions.empty();
}

} // namespace recomp
