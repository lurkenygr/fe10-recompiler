#include "recomp/ppc_decoder.hpp"

#include <sstream>
#include <iomanip>

namespace recomp {

namespace {

inline int32_t sign_extend(uint32_t val, int bits) {
    uint32_t shift = 32u - static_cast<uint32_t>(bits);
    return static_cast<int32_t>(val << shift) >> shift;
}

} // namespace

DecodedInsn PpcDecoder::decode(uint32_t pc, uint32_t raw) {
    DecodedInsn d;
    d.pc = pc;
    d.raw = raw;
    d.opcode = static_cast<uint8_t>((raw >> 26) & 0x3Fu);

    d.rd = static_cast<uint8_t>((raw >> 21) & 0x1Fu);
    d.ra = static_cast<uint8_t>((raw >> 16) & 0x1Fu);
    d.rb = static_cast<uint8_t>((raw >> 11) & 0x1Fu);
    d.rc_reg = static_cast<uint8_t>((raw >> 6) & 0x1Fu);
    d.sh = d.rb;
    d.mb = static_cast<uint8_t>((raw >> 6) & 0x1Fu);
    d.me = static_cast<uint8_t>((raw >> 1) & 0x1Fu);
    d.uimm = static_cast<uint16_t>(raw & 0xFFFFu);
    d.simm = sign_extend(raw & 0xFFFFu, 16);
    d.rc = (raw & 1u) != 0;
    d.lk = (raw & 1u) != 0;
    d.aa = (raw & 2u) != 0;
    d.bo = d.rd;
    d.bi = d.ra;
    d.crfd = static_cast<uint8_t>((raw >> 23) & 0x7u);
    d.crfs = static_cast<uint8_t>((raw >> 18) & 0x7u);
    d.l_bit = ((raw >> 21) & 1u) != 0;
    d.to = d.rd;
    d.sr = static_cast<uint8_t>((raw >> 16) & 0xFu);
    d.crm = static_cast<uint8_t>((raw >> 12) & 0xFFu);
    d.fm = static_cast<uint8_t>((raw >> 17) & 0xFFu);
    d.spr = static_cast<uint16_t>((((raw >> 11) & 0x1Fu) << 5) | ((raw >> 16) & 0x1Fu));

    switch (d.opcode) {
        case 3:
            d.id = PpcInsnId::TWI;
            break;

        case 4: { // Paired Singles (Gekko / Broadway)
            uint32_t xo6 = (raw >> 1) & 0x3Fu;
            if (xo6 == 6 || xo6 == 7 || xo6 == 38 || xo6 == 39) {
                d.ps_w = static_cast<uint8_t>((raw >> 10) & 1u);
                d.ps_i = static_cast<uint8_t>((raw >> 7) & 7u);
                d.rc = false;
                if (xo6 == 6) d.id = PpcInsnId::PSQ_LX;
                else if (xo6 == 7) d.id = PpcInsnId::PSQ_STX;
                else if (xo6 == 38) d.id = PpcInsnId::PSQ_LUX;
                else d.id = PpcInsnId::PSQ_STUX;
                break;
            }
            uint32_t xo5 = (raw >> 1) & 0x1Fu;
            switch (xo5) {
                case 10: d.id = PpcInsnId::PS_SUM0; break;
                case 11: d.id = PpcInsnId::PS_SUM1; break;
                case 12: d.id = PpcInsnId::PS_MULS0; break;
                case 13: d.id = PpcInsnId::PS_MULS1; break;
                case 14: d.id = PpcInsnId::PS_MADDS0; break;
                case 15: d.id = PpcInsnId::PS_MADDS1; break;
                case 18: d.id = PpcInsnId::PS_DIV; break;
                case 20: d.id = PpcInsnId::PS_SUB; break;
                case 21: d.id = PpcInsnId::PS_ADD; break;
                case 23: d.id = PpcInsnId::PS_SEL; break;
                case 24: d.id = PpcInsnId::PS_RES; break;
                case 25: d.id = PpcInsnId::PS_MUL; break;
                case 26: d.id = PpcInsnId::PS_RSQRTE; break;
                case 28: d.id = PpcInsnId::PS_MSUB; break;
                case 29: d.id = PpcInsnId::PS_MADD; break;
                case 30: d.id = PpcInsnId::PS_NMSUB; break;
                case 31: d.id = PpcInsnId::PS_NMADD; break;
                default: {
                    uint32_t xo10 = (raw >> 1) & 0x3FFu;
                    switch (xo10) {
                        case 0: d.id = PpcInsnId::PS_CMPU0; break;
                        case 32: d.id = PpcInsnId::PS_CMPO0; break;
                        case 40: d.id = PpcInsnId::PS_NEG; break;
                        case 64: d.id = PpcInsnId::PS_CMPU1; break;
                        case 72: d.id = PpcInsnId::PS_MR; break;
                        case 96: d.id = PpcInsnId::PS_CMPO1; break;
                        case 136: d.id = PpcInsnId::PS_NABS; break;
                        case 264: d.id = PpcInsnId::PS_ABS; break;
                        case 528: d.id = PpcInsnId::PS_MERGE00; break;
                        case 560: d.id = PpcInsnId::PS_MERGE01; break;
                        case 592: d.id = PpcInsnId::PS_MERGE10; break;
                        case 624: d.id = PpcInsnId::PS_MERGE11; break;
                        case 1014: d.id = PpcInsnId::DCBZ_L; break;
                        default: break;
                    }
                    break;
                }
            }
            break;
        }

        case 7: d.id = PpcInsnId::MULLI; break;
        case 8: d.id = PpcInsnId::SUBFIC; break;
        case 10: d.id = PpcInsnId::CMPLI; break;
        case 11: d.id = PpcInsnId::CMPI; break;
        case 12: d.id = PpcInsnId::ADDIC; break;
        case 13: d.id = PpcInsnId::ADDIC_DOT; d.rc = true; break;
        case 14: d.id = PpcInsnId::ADDI; break;
        case 15: d.id = PpcInsnId::ADDIS; break;

        case 16:
            d.id = PpcInsnId::BC;
            d.branch_disp = sign_extend(raw & 0xFFFCu, 16);
            break;

        case 17:
            d.id = PpcInsnId::SC;
            break;

        case 18:
            d.id = PpcInsnId::B;
            d.branch_disp = sign_extend(raw & 0x03FFFFFCu, 26);
            break;

        case 19: {
            uint32_t xo = (raw >> 1) & 0x3FFu;
            switch (xo) {
                case 0: d.id = PpcInsnId::MCRF; break;
                case 16: d.id = PpcInsnId::BCLR; break;
                case 33: d.id = PpcInsnId::CRNOR; break;
                case 50: d.id = PpcInsnId::RFI; break;
                case 129: d.id = PpcInsnId::CRANDC; break;
                case 150: d.id = PpcInsnId::ISYNC; break;
                case 193: d.id = PpcInsnId::CRXOR; break;
                case 225: d.id = PpcInsnId::CRNAND; break;
                case 257: d.id = PpcInsnId::CRAND; break;
                case 289: d.id = PpcInsnId::CREQV; break;
                case 417: d.id = PpcInsnId::CRORC; break;
                case 449: d.id = PpcInsnId::CROR; break;
                case 528: d.id = PpcInsnId::BCCTR; break;
                default: break;
            }
            break;
        }

        case 20: d.id = PpcInsnId::RLWIMI; break;
        case 21: d.id = PpcInsnId::RLWINM; break;
        case 23: d.id = PpcInsnId::RLWNM; break;
        case 24: d.id = PpcInsnId::ORI; break;
        case 25: d.id = PpcInsnId::ORIS; break;
        case 26: d.id = PpcInsnId::XORI; break;
        case 27: d.id = PpcInsnId::XORIS; break;
        case 28: d.id = PpcInsnId::ANDI_DOT; d.rc = true; break;
        case 29: d.id = PpcInsnId::ANDIS_DOT; d.rc = true; break;

        case 31: {
            uint32_t xo10 = (raw >> 1) & 0x3FFu;
            uint32_t xo9 = xo10 & 0x1FFu;
            bool oe_bit = (xo10 & 0x200u) != 0;

            // Check OE-capable XO-9 arithmetic instructions first
            bool matched_oe = true;
            switch (xo9) {
                case 8:   d.id = PpcInsnId::SUBFC; d.oe = oe_bit; break;
                case 10:  d.id = PpcInsnId::ADDC; d.oe = oe_bit; break;
                case 40:  d.id = PpcInsnId::SUBF; d.oe = oe_bit; break;
                case 104: d.id = PpcInsnId::NEG; d.oe = oe_bit; break;
                case 136: d.id = PpcInsnId::SUBFE; d.oe = oe_bit; break;
                case 138: d.id = PpcInsnId::ADDE; d.oe = oe_bit; break;
                case 200: d.id = PpcInsnId::SUBFZE; d.oe = oe_bit; break;
                case 202: d.id = PpcInsnId::ADDZE; d.oe = oe_bit; break;
                case 232: d.id = PpcInsnId::SUBFME; d.oe = oe_bit; break;
                case 234: d.id = PpcInsnId::ADDME; d.oe = oe_bit; break;
                case 235: d.id = PpcInsnId::MULLW; d.oe = oe_bit; break;
                case 266: d.id = PpcInsnId::ADD; d.oe = oe_bit; break;
                case 459: d.id = PpcInsnId::DIVWU; d.oe = oe_bit; break;
                case 491: d.id = PpcInsnId::DIVW; d.oe = oe_bit; break;
                default: matched_oe = false; break;
            }
            if (matched_oe) break;

            switch (xo10) {
                case 0:   d.id = PpcInsnId::CMP; break;
                case 4:   d.id = PpcInsnId::TW; break;
                case 11:  d.id = PpcInsnId::MULHWU; break;
                case 19:  d.id = PpcInsnId::MFCR; break;
                case 20:  d.id = PpcInsnId::LWARX; break;
                case 23:  d.id = PpcInsnId::LWZX; break;
                case 24:  d.id = PpcInsnId::SLW; break;
                case 26:  d.id = PpcInsnId::CNTLZW; break;
                case 28:  d.id = PpcInsnId::AND; break;
                case 32:  d.id = PpcInsnId::CMPL; break;
                case 54:  d.id = PpcInsnId::DCBST; break;
                case 55:  d.id = PpcInsnId::LWZUX; break;
                case 60:  d.id = PpcInsnId::ANDC; break;
                case 75:  d.id = PpcInsnId::MULHW; break;
                case 83:  d.id = PpcInsnId::MFMSR; break;
                case 86:  d.id = PpcInsnId::DCBF; break;
                case 87:  d.id = PpcInsnId::LBZX; break;
                case 119: d.id = PpcInsnId::LBZUX; break;
                case 124: d.id = PpcInsnId::NOR; break;
                case 144: d.id = PpcInsnId::MTCRF; break;
                case 146: d.id = PpcInsnId::MTMSR; break;
                case 150: d.id = PpcInsnId::STWCX_DOT; d.rc = true; break;
                case 151: d.id = PpcInsnId::STWX; break;
                case 183: d.id = PpcInsnId::STWUX; break;
                case 210: d.id = PpcInsnId::MTSR; break;
                case 215: d.id = PpcInsnId::STBX; break;
                case 242: d.id = PpcInsnId::MTSRIN; break;
                case 246: d.id = PpcInsnId::DCBTST; break;
                case 247: d.id = PpcInsnId::STBUX; break;
                case 278: d.id = PpcInsnId::DCBT; break;
                case 279: d.id = PpcInsnId::LHZX; break;
                case 284: d.id = PpcInsnId::EQV; break;
                case 306: d.id = PpcInsnId::TLBIE; break;
                case 310: d.id = PpcInsnId::ECIWX; break;
                case 311: d.id = PpcInsnId::LHZUX; break;
                case 316: d.id = PpcInsnId::XOR; break;
                case 339: d.id = PpcInsnId::MFSPR; break;
                case 343: d.id = PpcInsnId::LHAX; break;
                case 371: d.id = PpcInsnId::MFTB; break;
                case 375: d.id = PpcInsnId::LHAUX; break;
                case 407: d.id = PpcInsnId::STHX; break;
                case 412: d.id = PpcInsnId::ORC; break;
                case 438: d.id = PpcInsnId::ECOWX; break;
                case 439: d.id = PpcInsnId::STHUX; break;
                case 444: d.id = PpcInsnId::OR; break;
                case 467: d.id = PpcInsnId::MTSPR; break;
                case 470: d.id = PpcInsnId::DCBI; break;
                case 476: d.id = PpcInsnId::NAND; break;
                case 512: d.id = PpcInsnId::MCRXR; break;
                case 533: d.id = PpcInsnId::LSWX; break;
                case 534: d.id = PpcInsnId::LWBRX; break;
                case 535: d.id = PpcInsnId::LFSX; break;
                case 536: d.id = PpcInsnId::SRW; break;
                case 566: d.id = PpcInsnId::TLBSYNC; break;
                case 567: d.id = PpcInsnId::LFSUX; break;
                case 595: d.id = PpcInsnId::MFSR; break;
                case 597: d.id = PpcInsnId::LSWI; break;
                case 598: d.id = PpcInsnId::SYNC; break;
                case 599: d.id = PpcInsnId::LFDX; break;
                case 631: d.id = PpcInsnId::LFDUX; break;
                case 659: d.id = PpcInsnId::MFSRIN; break;
                case 661: d.id = PpcInsnId::STSWX; break;
                case 662: d.id = PpcInsnId::STWBRX; break;
                case 663: d.id = PpcInsnId::STFSX; break;
                case 695: d.id = PpcInsnId::STFSUX; break;
                case 725: d.id = PpcInsnId::STSWI; break;
                case 727: d.id = PpcInsnId::STFDX; break;
                case 759: d.id = PpcInsnId::STFDUX; break;
                case 790: d.id = PpcInsnId::LHBRX; break;
                case 792: d.id = PpcInsnId::SRAW; break;
                case 824: d.id = PpcInsnId::SRAWI; break;
                case 854: d.id = PpcInsnId::EIEIO; break;
                case 918: d.id = PpcInsnId::STHBRX; break;
                case 922: d.id = PpcInsnId::EXTSH; break;
                case 954: d.id = PpcInsnId::EXTSB; break;
                case 982: d.id = PpcInsnId::ICBI; break;
                case 983: d.id = PpcInsnId::STFIWX; break;
                case 1014: d.id = PpcInsnId::DCBZ; break;
                default: break;
            }
            break;
        }

        case 32: d.id = PpcInsnId::LWZ; break;
        case 33: d.id = PpcInsnId::LWZU; break;
        case 34: d.id = PpcInsnId::LBZ; break;
        case 35: d.id = PpcInsnId::LBZU; break;
        case 36: d.id = PpcInsnId::STW; break;
        case 37: d.id = PpcInsnId::STWU; break;
        case 38: d.id = PpcInsnId::STB; break;
        case 39: d.id = PpcInsnId::STBU; break;
        case 40: d.id = PpcInsnId::LHZ; break;
        case 41: d.id = PpcInsnId::LHZU; break;
        case 42: d.id = PpcInsnId::LHA; break;
        case 43: d.id = PpcInsnId::LHAU; break;
        case 44: d.id = PpcInsnId::STH; break;
        case 45: d.id = PpcInsnId::STHU; break;
        case 46: d.id = PpcInsnId::LMW; break;
        case 47: d.id = PpcInsnId::STMW; break;
        case 48: d.id = PpcInsnId::LFS; break;
        case 49: d.id = PpcInsnId::LFSU; break;
        case 50: d.id = PpcInsnId::LFD; break;
        case 51: d.id = PpcInsnId::LFDU; break;
        case 52: d.id = PpcInsnId::STFS; break;
        case 53: d.id = PpcInsnId::STFSU; break;
        case 54: d.id = PpcInsnId::STFD; break;
        case 55: d.id = PpcInsnId::STFDU; break;

        case 56:
        case 57:
        case 60:
        case 61:
            d.ps_w = static_cast<uint8_t>((raw >> 15) & 1u);
            d.ps_i = static_cast<uint8_t>((raw >> 12) & 7u);
            d.simm = sign_extend(raw & 0xFFFu, 12);
            d.rc = false;
            if (d.opcode == 56) d.id = PpcInsnId::PSQ_L;
            else if (d.opcode == 57) d.id = PpcInsnId::PSQ_LU;
            else if (d.opcode == 60) d.id = PpcInsnId::PSQ_ST;
            else d.id = PpcInsnId::PSQ_STU;
            break;

        case 59: {
            uint32_t xo5 = (raw >> 1) & 0x1Fu;
            switch (xo5) {
                case 18: d.id = PpcInsnId::FDIVS; break;
                case 20: d.id = PpcInsnId::FSUBS; break;
                case 21: d.id = PpcInsnId::FADDS; break;
                case 22: d.id = PpcInsnId::FSQRTS; break;
                case 24: d.id = PpcInsnId::FRES; break;
                case 25: d.id = PpcInsnId::FMULS; break;
                case 28: d.id = PpcInsnId::FMSUBS; break;
                case 29: d.id = PpcInsnId::FMADDS; break;
                case 30: d.id = PpcInsnId::FNMSUBS; break;
                case 31: d.id = PpcInsnId::FNMADDS; break;
                default: break;
            }
            break;
        }

        case 63: {
            uint32_t xo5 = (raw >> 1) & 0x1Fu;
            switch (xo5) {
                case 18: d.id = PpcInsnId::FDIV; break;
                case 20: d.id = PpcInsnId::FSUB; break;
                case 21: d.id = PpcInsnId::FADD; break;
                case 22: d.id = PpcInsnId::FSQRT; break;
                case 23: d.id = PpcInsnId::FSEL; break;
                case 25: d.id = PpcInsnId::FMUL; break;
                case 26: d.id = PpcInsnId::FRSQRTE; break;
                case 28: d.id = PpcInsnId::FMSUB; break;
                case 29: d.id = PpcInsnId::FMADD; break;
                case 30: d.id = PpcInsnId::FNMSUB; break;
                case 31: d.id = PpcInsnId::FNMADD; break;
                default: {
                    uint32_t xo10 = (raw >> 1) & 0x3FFu;
                    switch (xo10) {
                        case 0:   d.id = PpcInsnId::FCMPU; break;
                        case 12:  d.id = PpcInsnId::FRSP; break;
                        case 14:  d.id = PpcInsnId::FCTIW; break;
                        case 15:  d.id = PpcInsnId::FCTIWZ; break;
                        case 32:  d.id = PpcInsnId::FCMPO; break;
                        case 38:  d.id = PpcInsnId::MTFSB1; break;
                        case 40:  d.id = PpcInsnId::FNEG; break;
                        case 64:  d.id = PpcInsnId::MCRFS; break;
                        case 70:  d.id = PpcInsnId::MTFSB0; break;
                        case 72:  d.id = PpcInsnId::FMR; break;
                        case 134: d.id = PpcInsnId::MTFSFI; break;
                        case 136: d.id = PpcInsnId::FNABS; break;
                        case 264: d.id = PpcInsnId::FABS; break;
                        case 583: d.id = PpcInsnId::MFFS; break;
                        case 711: d.id = PpcInsnId::MTFSF; break;
                        default: break;
                    }
                    break;
                }
            }
            break;
        }

        default:
            break;
    }

    return d;
}

const char* PpcDecoder::mnemonic(const DecodedInsn& insn) {
    switch (insn.id) {
        case PpcInsnId::Invalid: return ".word";
        case PpcInsnId::B: return insn.lk ? (insn.aa ? "bla" : "bl") : (insn.aa ? "ba" : "b");
        case PpcInsnId::BC: return insn.lk ? "bcl" : "bc";
        case PpcInsnId::BCLR:
            if ((insn.bo & 0x14u) == 0x14u) return insn.lk ? "blrl" : "blr";
            return insn.lk ? "bclrl" : "bclr";
        case PpcInsnId::BCCTR:
            if ((insn.bo & 0x14u) == 0x14u) return insn.lk ? "bctrl" : "bctr";
            return insn.lk ? "bcctrl" : "bcctr";
        case PpcInsnId::SC: return "sc";
        case PpcInsnId::RFI: return "rfi";
        case PpcInsnId::TW: return "tw";
        case PpcInsnId::TWI: return "twi";
        case PpcInsnId::ISYNC: return "isync";
        case PpcInsnId::SYNC: return "sync";
        case PpcInsnId::EIEIO: return "eieio";
        case PpcInsnId::CRAND: return "crand";
        case PpcInsnId::CRANDC: return "crandc";
        case PpcInsnId::CREQV: return "creqv";
        case PpcInsnId::CRNAND: return "crnand";
        case PpcInsnId::CRNOR: return "crnor";
        case PpcInsnId::CROR: return "cror";
        case PpcInsnId::CRORC: return "crorc";
        case PpcInsnId::CRXOR: return "crxor";
        case PpcInsnId::MCRF: return "mcrf";
        case PpcInsnId::MCRXR: return "mcrxr";
        case PpcInsnId::MFCR: return "mfcr";
        case PpcInsnId::MTCRF: return "mtcrf";
        case PpcInsnId::MFSPR: return "mfspr";
        case PpcInsnId::MTSPR: return "mtspr";
        case PpcInsnId::MFTB: return "mftb";
        case PpcInsnId::MFMSR: return "mfmsr";
        case PpcInsnId::MTMSR: return "mtmsr";
        case PpcInsnId::MFSR: return "mfsr";
        case PpcInsnId::MTSR: return "mtsr";
        case PpcInsnId::MFSRIN: return "mfsrin";
        case PpcInsnId::MTSRIN: return "mtsrin";
        case PpcInsnId::ADDI: return insn.ra == 0 ? "li" : "addi";
        case PpcInsnId::ADDIS: return insn.ra == 0 ? "lis" : "addis";
        case PpcInsnId::ADDIC: return "addic";
        case PpcInsnId::ADDIC_DOT: return "addic.";
        case PpcInsnId::SUBFIC: return "subfic";
        case PpcInsnId::MULLI: return "mulli";
        case PpcInsnId::ADD: return insn.rc ? "add." : "add";
        case PpcInsnId::ADDC: return insn.rc ? "addc." : "addc";
        case PpcInsnId::ADDE: return insn.rc ? "adde." : "adde";
        case PpcInsnId::ADDME: return insn.rc ? "addme." : "addme";
        case PpcInsnId::ADDZE: return insn.rc ? "addze." : "addze";
        case PpcInsnId::SUBF: return insn.rc ? "subf." : "subf";
        case PpcInsnId::SUBFC: return insn.rc ? "subfc." : "subfc";
        case PpcInsnId::SUBFE: return insn.rc ? "subfe." : "subfe";
        case PpcInsnId::SUBFME: return insn.rc ? "subfme." : "subfme";
        case PpcInsnId::SUBFZE: return insn.rc ? "subfze." : "subfze";
        case PpcInsnId::NEG: return insn.rc ? "neg." : "neg";
        case PpcInsnId::MULLW: return insn.rc ? "mullw." : "mullw";
        case PpcInsnId::MULHW: return insn.rc ? "mulhw." : "mulhw";
        case PpcInsnId::MULHWU: return insn.rc ? "mulhwu." : "mulhwu";
        case PpcInsnId::DIVW: return insn.rc ? "divw." : "divw";
        case PpcInsnId::DIVWU: return insn.rc ? "divwu." : "divwu";
        case PpcInsnId::CMPI: return "cmpwi";
        case PpcInsnId::CMPLI: return "cmplwi";
        case PpcInsnId::CMP: return "cmpw";
        case PpcInsnId::CMPL: return "cmplw";
        case PpcInsnId::ORI: return insn.raw == 0x60000000u ? "nop" : "ori";
        case PpcInsnId::ORIS: return "oris";
        case PpcInsnId::XORI: return "xori";
        case PpcInsnId::XORIS: return "xoris";
        case PpcInsnId::ANDI_DOT: return "andi.";
        case PpcInsnId::ANDIS_DOT: return "andis.";
        case PpcInsnId::AND: return insn.rc ? "and." : "and";
        case PpcInsnId::ANDC: return insn.rc ? "andc." : "andc";
        case PpcInsnId::OR: return (insn.rd == insn.rb && !insn.rc) ? "mr" : (insn.rc ? "or." : "or");
        case PpcInsnId::ORC: return insn.rc ? "orc." : "orc";
        case PpcInsnId::XOR: return insn.rc ? "xor." : "xor";
        case PpcInsnId::NAND: return insn.rc ? "nand." : "nand";
        case PpcInsnId::NOR: return insn.rc ? "nor." : "nor";
        case PpcInsnId::EQV: return insn.rc ? "eqv." : "eqv";
        case PpcInsnId::EXTSB: return insn.rc ? "extsb." : "extsb";
        case PpcInsnId::EXTSH: return insn.rc ? "extsh." : "extsh";
        case PpcInsnId::CNTLZW: return insn.rc ? "cntlzw." : "cntlzw";
        case PpcInsnId::SLW: return insn.rc ? "slw." : "slw";
        case PpcInsnId::SRW: return insn.rc ? "srw." : "srw";
        case PpcInsnId::SRAW: return insn.rc ? "sraw." : "sraw";
        case PpcInsnId::SRAWI: return insn.rc ? "srawi." : "srawi";
        case PpcInsnId::RLWIMI: return insn.rc ? "rlwimi." : "rlwimi";
        case PpcInsnId::RLWINM: return insn.rc ? "rlwinm." : "rlwinm";
        case PpcInsnId::RLWNM: return insn.rc ? "rlwnm." : "rlwnm";
        case PpcInsnId::LBZ: return "lbz";
        case PpcInsnId::LBZU: return "lbzu";
        case PpcInsnId::LBZX: return "lbzx";
        case PpcInsnId::LBZUX: return "lbzux";
        case PpcInsnId::LHZ: return "lhz";
        case PpcInsnId::LHZU: return "lhzu";
        case PpcInsnId::LHZX: return "lhzx";
        case PpcInsnId::LHZUX: return "lhzux";
        case PpcInsnId::LHA: return "lha";
        case PpcInsnId::LHAU: return "lhau";
        case PpcInsnId::LHAX: return "lhax";
        case PpcInsnId::LHAUX: return "lhaux";
        case PpcInsnId::LWZ: return "lwz";
        case PpcInsnId::LWZU: return "lwzu";
        case PpcInsnId::LWZX: return "lwzx";
        case PpcInsnId::LWZUX: return "lwzux";
        case PpcInsnId::LHBRX: return "lhbrx";
        case PpcInsnId::LWBRX: return "lwbrx";
        case PpcInsnId::LWARX: return "lwarx";
        case PpcInsnId::LSWI: return "lswi";
        case PpcInsnId::LSWX: return "lswx";
        case PpcInsnId::LMW: return "lmw";
        case PpcInsnId::STB: return "stb";
        case PpcInsnId::STBU: return "stbu";
        case PpcInsnId::STBX: return "stbx";
        case PpcInsnId::STBUX: return "stbux";
        case PpcInsnId::STH: return "sth";
        case PpcInsnId::STHU: return "sthu";
        case PpcInsnId::STHX: return "sthx";
        case PpcInsnId::STHUX: return "sthux";
        case PpcInsnId::STW: return "stw";
        case PpcInsnId::STWU: return "stwu";
        case PpcInsnId::STWX: return "stwx";
        case PpcInsnId::STWUX: return "stwux";
        case PpcInsnId::STHBRX: return "sthbrx";
        case PpcInsnId::STWBRX: return "stwbrx";
        case PpcInsnId::STWCX_DOT: return "stwcx.";
        case PpcInsnId::STSWI: return "stswi";
        case PpcInsnId::STSWX: return "stswx";
        case PpcInsnId::STMW: return "stmw";
        case PpcInsnId::DCBF: return "dcbf";
        case PpcInsnId::DCBI: return "dcbi";
        case PpcInsnId::DCBST: return "dcbst";
        case PpcInsnId::DCBT: return "dcbt";
        case PpcInsnId::DCBTST: return "dcbtst";
        case PpcInsnId::DCBZ: return "dcbz";
        case PpcInsnId::DCBZ_L: return "dcbz_l";
        case PpcInsnId::ICBI: return "icbi";
        case PpcInsnId::TLBIE: return "tlbie";
        case PpcInsnId::TLBSYNC: return "tlbsync";
        case PpcInsnId::ECIWX: return "eciwx";
        case PpcInsnId::ECOWX: return "ecowx";
        case PpcInsnId::LFS: return "lfs";
        case PpcInsnId::LFSU: return "lfsu";
        case PpcInsnId::LFSX: return "lfsx";
        case PpcInsnId::LFSUX: return "lfsux";
        case PpcInsnId::LFD: return "lfd";
        case PpcInsnId::LFDU: return "lfdu";
        case PpcInsnId::LFDX: return "lfdx";
        case PpcInsnId::LFDUX: return "lfdux";
        case PpcInsnId::STFS: return "stfs";
        case PpcInsnId::STFSU: return "stfsu";
        case PpcInsnId::STFSX: return "stfsx";
        case PpcInsnId::STFSUX: return "stfsux";
        case PpcInsnId::STFD: return "stfd";
        case PpcInsnId::STFDU: return "stfdu";
        case PpcInsnId::STFDX: return "stfdx";
        case PpcInsnId::STFDUX: return "stfdux";
        case PpcInsnId::STFIWX: return "stfiwx";
        case PpcInsnId::FMR: return "fmr";
        case PpcInsnId::FNEG: return "fneg";
        case PpcInsnId::FABS: return "fabs";
        case PpcInsnId::FNABS: return "fnabs";
        case PpcInsnId::FADD: return "fadd";
        case PpcInsnId::FADDS: return "fadds";
        case PpcInsnId::FSUB: return "fsub";
        case PpcInsnId::FSUBS: return "fsubs";
        case PpcInsnId::FMUL: return "fmul";
        case PpcInsnId::FMULS: return "fmuls";
        case PpcInsnId::FDIV: return "fdiv";
        case PpcInsnId::FDIVS: return "fdivs";
        case PpcInsnId::FMADD: return "fmadd";
        case PpcInsnId::FMADDS: return "fmadds";
        case PpcInsnId::FMSUB: return "fmsub";
        case PpcInsnId::FMSUBS: return "fmsubs";
        case PpcInsnId::FNMADD: return "fnmadd";
        case PpcInsnId::FNMADDS: return "fnmadds";
        case PpcInsnId::FNMSUB: return "fnmsub";
        case PpcInsnId::FNMSUBS: return "fnmsubs";
        case PpcInsnId::FSEL: return "fsel";
        case PpcInsnId::FRES: return "fres";
        case PpcInsnId::FRSQRTE: return "frsqrte";
        case PpcInsnId::FSQRT: return "fsqrt";
        case PpcInsnId::FSQRTS: return "fsqrts";
        case PpcInsnId::FRSP: return "frsp";
        case PpcInsnId::FCTIW: return "fctiw";
        case PpcInsnId::FCTIWZ: return "fctiwz";
        case PpcInsnId::FCMPU: return "fcmpu";
        case PpcInsnId::FCMPO: return "fcmpo";
        case PpcInsnId::MFFS: return "mffs";
        case PpcInsnId::MTFSF: return "mtfsf";
        case PpcInsnId::MTFSFI: return "mtfsfi";
        case PpcInsnId::MTFSB0: return "mtfsb0";
        case PpcInsnId::MTFSB1: return "mtfsb1";
        case PpcInsnId::MCRFS: return "mcrfs";
        case PpcInsnId::PSQ_L: return "psq_l";
        case PpcInsnId::PSQ_LU: return "psq_lu";
        case PpcInsnId::PSQ_LX: return "psq_lx";
        case PpcInsnId::PSQ_LUX: return "psq_lux";
        case PpcInsnId::PSQ_ST: return "psq_st";
        case PpcInsnId::PSQ_STU: return "psq_stu";
        case PpcInsnId::PSQ_STX: return "psq_stx";
        case PpcInsnId::PSQ_STUX: return "psq_stux";
        case PpcInsnId::PS_ADD: return "ps_add";
        case PpcInsnId::PS_SUB: return "ps_sub";
        case PpcInsnId::PS_MUL: return "ps_mul";
        case PpcInsnId::PS_DIV: return "ps_div";
        case PpcInsnId::PS_MADD: return "ps_madd";
        case PpcInsnId::PS_MSUB: return "ps_msub";
        case PpcInsnId::PS_NMADD: return "ps_nmadd";
        case PpcInsnId::PS_NMSUB: return "ps_nmsub";
        case PpcInsnId::PS_MADDS0: return "ps_madds0";
        case PpcInsnId::PS_MADDS1: return "ps_madds1";
        case PpcInsnId::PS_MULS0: return "ps_muls0";
        case PpcInsnId::PS_MULS1: return "ps_muls1";
        case PpcInsnId::PS_SUM0: return "ps_sum0";
        case PpcInsnId::PS_SUM1: return "ps_sum1";
        case PpcInsnId::PS_SEL: return "ps_sel";
        case PpcInsnId::PS_RES: return "ps_res";
        case PpcInsnId::PS_RSQRTE: return "ps_rsqrte";
        case PpcInsnId::PS_NEG: return "ps_neg";
        case PpcInsnId::PS_MR: return "ps_mr";
        case PpcInsnId::PS_NABS: return "ps_nabs";
        case PpcInsnId::PS_ABS: return "ps_abs";
        case PpcInsnId::PS_CMPU0: return "ps_cmpu0";
        case PpcInsnId::PS_CMPO0: return "ps_cmpo0";
        case PpcInsnId::PS_CMPU1: return "ps_cmpu1";
        case PpcInsnId::PS_CMPO1: return "ps_cmpo1";
        case PpcInsnId::PS_MERGE00: return "ps_merge00";
        case PpcInsnId::PS_MERGE01: return "ps_merge01";
        case PpcInsnId::PS_MERGE10: return "ps_merge10";
        case PpcInsnId::PS_MERGE11: return "ps_merge11";
    }
    return "unknown";
}

std::string PpcDecoder::format(const DecodedInsn& insn) {
    std::ostringstream oss;
    oss << mnemonic(insn);
    switch (insn.id) {
        case PpcInsnId::Invalid:
            oss << " 0x" << std::hex << insn.raw;
            break;
        case PpcInsnId::B:
            oss << " 0x" << std::hex << insn.branch_target();
            break;
        case PpcInsnId::BC:
            oss << " " << int(insn.bo) << ", " << int(insn.bi) << ", 0x" << std::hex << insn.branch_target();
            break;
        case PpcInsnId::BCLR:
        case PpcInsnId::BCCTR:
            if ((insn.bo & 0x14u) != 0x14u) {
                oss << " " << int(insn.bo) << ", " << int(insn.bi);
            }
            break;
        case PpcInsnId::ADDI:
        case PpcInsnId::ADDIS:
            if (insn.ra == 0) {
                oss << " r" << int(insn.rd) << ", " << insn.simm;
            } else {
                oss << " r" << int(insn.rd) << ", r" << int(insn.ra) << ", " << insn.simm;
            }
            break;
        case PpcInsnId::ORI:
        case PpcInsnId::ORIS:
        case PpcInsnId::XORI:
        case PpcInsnId::XORIS:
        case PpcInsnId::ANDI_DOT:
        case PpcInsnId::ANDIS_DOT:
            if (insn.raw != 0x60000000u) {
                oss << " r" << int(insn.ra) << ", r" << int(insn.rd) << ", 0x" << std::hex << insn.uimm;
            }
            break;
        case PpcInsnId::OR:
            if (insn.rd == insn.rb && !insn.rc) {
                oss << " r" << int(insn.ra) << ", r" << int(insn.rd);
            } else {
                oss << " r" << int(insn.ra) << ", r" << int(insn.rd) << ", r" << int(insn.rb);
            }
            break;
        case PpcInsnId::AND:
        case PpcInsnId::ANDC:
        case PpcInsnId::ORC:
        case PpcInsnId::XOR:
        case PpcInsnId::NAND:
        case PpcInsnId::NOR:
        case PpcInsnId::EQV:
            oss << " r" << int(insn.ra) << ", r" << int(insn.rd) << ", r" << int(insn.rb);
            break;
        case PpcInsnId::LWZ:
        case PpcInsnId::LWZU:
        case PpcInsnId::LBZ:
        case PpcInsnId::LBZU:
        case PpcInsnId::LHZ:
        case PpcInsnId::LHZU:
        case PpcInsnId::LHA:
        case PpcInsnId::LHAU:
        case PpcInsnId::STW:
        case PpcInsnId::STWU:
        case PpcInsnId::STB:
        case PpcInsnId::STBU:
        case PpcInsnId::STH:
        case PpcInsnId::STHU:
        case PpcInsnId::LMW:
        case PpcInsnId::STMW:
            oss << " r" << int(insn.rd) << ", " << insn.simm << "(r" << int(insn.ra) << ")";
            break;
        case PpcInsnId::MFSPR:
            oss << " r" << int(insn.rd) << ", spr" << insn.spr;
            break;
        case PpcInsnId::MTSPR:
            oss << " spr" << insn.spr << ", r" << int(insn.rd);
            break;
        default:
            oss << " r" << int(insn.rd) << ", r" << int(insn.ra) << ", r" << int(insn.rb);
            break;
    }
    return oss.str();
}

bool PpcDecoder::looks_like_prologue(uint32_t w0, uint32_t w1) {
    // Classic PowerPC stack frame allocation: stwu r1, -N(r1) -> 0x94218xxx..0x9421FFFx
    if ((w0 & 0xFFFF0000u) == 0x94210000u) {
        int16_t disp = static_cast<int16_t>(w0 & 0xFFFFu);
        if (disp < 0 && (disp & 0x3) == 0) return true;
    }
    // Interrupt/context setup prologue: addi r1, r1, -N followed by stw rX, 0(r1)
    if ((w0 & 0xFFFF0000u) == 0x38210000u) {
        int16_t disp = static_cast<int16_t>(w0 & 0xFFFFu);
        if (disp < 0 && (disp & 0x3) == 0 && (w1 & 0xFC1F0000u) == 0x90010000u) {
            return true;
        }
    }
    // mflr r0 followed by stw r0, X(r1) or stwu r1, -N(r1)
    if (w0 == 0x7C0802A6u) {
        if ((w1 & 0xFFFF0000u) == 0x94210000u || (w1 & 0xFC1F0000u) == 0x90010000u) {
            return true;
        }
    }
    return false;
}

} // namespace recomp
