#pragma once

#include <cstdint>
#include <string>

namespace recomp {

enum class PpcInsnId {
    Invalid = 0,

    // Branches & System
    B,
    BC,
    BCLR,
    BCCTR,
    SC,
    RFI,
    TW,
    TWI,
    ISYNC,
    SYNC,
    EIEIO,

    // Condition Register
    CRAND,
    CRANDC,
    CREQV,
    CRNAND,
    CRNOR,
    CROR,
    CRORC,
    CRXOR,
    MCRF,
    MCRXR,
    MFCR,
    MTCRF,

    // Special Purpose / Segment / MSR / Timebase
    MFSPR,
    MTSPR,
    MFTB,
    MFMSR,
    MTMSR,
    MFSR,
    MTSR,
    MFSRIN,
    MTSRIN,

    // Integer Arithmetic
    ADDI,
    ADDIS,
    ADDIC,
    ADDIC_DOT,
    SUBFIC,
    MULLI,
    ADD,
    ADDC,
    ADDE,
    ADDME,
    ADDZE,
    SUBF,
    SUBFC,
    SUBFE,
    SUBFME,
    SUBFZE,
    NEG,
    MULLW,
    MULHW,
    MULHWU,
    DIVW,
    DIVWU,

    // Integer Compare
    CMPI,
    CMPLI,
    CMP,
    CMPL,

    // Integer Logical / Shift / Rotate
    ORI,
    ORIS,
    XORI,
    XORIS,
    ANDI_DOT,
    ANDIS_DOT,
    AND,
    ANDC,
    OR,
    ORC,
    XOR,
    NAND,
    NOR,
    EQV,
    EXTSB,
    EXTSH,
    CNTLZW,
    SLW,
    SRW,
    SRAW,
    SRAWI,
    RLWIMI,
    RLWINM,
    RLWNM,

    // Integer Load & Store
    LBZ,
    LBZU,
    LBZX,
    LBZUX,
    LHZ,
    LHZU,
    LHZX,
    LHZUX,
    LHA,
    LHAU,
    LHAX,
    LHAUX,
    LWZ,
    LWZU,
    LWZX,
    LWZUX,
    LHBRX,
    LWBRX,
    LWARX,
    LSWI,
    LSWX,
    LMW,
    STB,
    STBU,
    STBX,
    STBUX,
    STH,
    STHU,
    STHX,
    STHUX,
    STW,
    STWU,
    STWX,
    STWUX,
    STHBRX,
    STWBRX,
    STWCX_DOT,
    STSWI,
    STSWX,
    STMW,

    // Cache / Hint
    DCBF,
    DCBI,
    DCBST,
    DCBT,
    DCBTST,
    DCBZ,
    DCBZ_L,
    ICBI,
    TLBIE,
    TLBSYNC,
    ECIWX,
    ECOWX,

    // Floating-Point Load & Store
    LFS,
    LFSU,
    LFSX,
    LFSUX,
    LFD,
    LFDU,
    LFDX,
    LFDUX,
    STFS,
    STFSU,
    STFSX,
    STFSUX,
    STFD,
    STFDU,
    STFDX,
    STFDUX,
    STFIWX,

    // Floating-Point Arithmetic / Compare / FPSCR
    FMR,
    FNEG,
    FABS,
    FNABS,
    FADD,
    FADDS,
    FSUB,
    FSUBS,
    FMUL,
    FMULS,
    FDIV,
    FDIVS,
    FMADD,
    FMADDS,
    FMSUB,
    FMSUBS,
    FNMADD,
    FNMADDS,
    FNMSUB,
    FNMSUBS,
    FSEL,
    FRES,
    FRSQRTE,
    FSQRT,
    FSQRTS,
    FRSP,
    FCTIW,
    FCTIWZ,
    FCMPU,
    FCMPO,
    MFFS,
    MTFSF,
    MTFSFI,
    MTFSB0,
    MTFSB1,
    MCRFS,

    // Wii Broadway / Gekko Paired Singles
    PSQ_L,
    PSQ_LU,
    PSQ_LX,
    PSQ_LUX,
    PSQ_ST,
    PSQ_STU,
    PSQ_STX,
    PSQ_STUX,
    PS_ADD,
    PS_SUB,
    PS_MUL,
    PS_DIV,
    PS_MADD,
    PS_MSUB,
    PS_NMADD,
    PS_NMSUB,
    PS_MADDS0,
    PS_MADDS1,
    PS_MULS0,
    PS_MULS1,
    PS_SUM0,
    PS_SUM1,
    PS_SEL,
    PS_RES,
    PS_RSQRTE,
    PS_NEG,
    PS_MR,
    PS_NABS,
    PS_ABS,
    PS_CMPU0,
    PS_CMPO0,
    PS_CMPU1,
    PS_CMPO1,
    PS_MERGE00,
    PS_MERGE01,
    PS_MERGE10,
    PS_MERGE11
};

struct DecodedInsn {
    uint32_t pc = 0;
    uint32_t raw = 0;
    uint8_t opcode = 0;
    PpcInsnId id = PpcInsnId::Invalid;

    // Decoded register / field operands
    uint8_t rd = 0;   // rD / rS / frD / frS / crbD
    uint8_t ra = 0;   // rA / frA / crbA
    uint8_t rb = 0;   // rB / frB / crbB / SH / NB
    uint8_t rc_reg = 0; // frC (A-form)
    uint8_t bo = 0;
    uint8_t bi = 0;
    uint8_t crfd = 0;
    uint8_t crfs = 0;
    uint8_t sh = 0;
    uint8_t mb = 0;
    uint8_t me = 0;
    uint8_t crm = 0;
    uint8_t fm = 0;
    uint8_t to = 0;
    uint8_t sr = 0;
    uint8_t ps_w = 0; // Paired-single W bit
    uint8_t ps_i = 0; // Paired-single GQR index
    uint16_t spr = 0; // 10-bit SPR or TBR
    uint16_t uimm = 0;
    int32_t simm = 0;
    int32_t branch_disp = 0;

    bool aa = false;
    bool lk = false;
    bool rc = false;
    bool oe = false;
    bool l_bit = false; // cmp L bit

    bool is_valid() const { return id != PpcInsnId::Invalid; }

    bool is_branch() const {
        return id == PpcInsnId::B || id == PpcInsnId::BC ||
               id == PpcInsnId::BCLR || id == PpcInsnId::BCCTR;
    }

    bool is_call() const {
        return is_branch() && lk;
    }

    bool is_unconditional_branch() const {
        if (id == PpcInsnId::B) return true;
        if (id == PpcInsnId::BC || id == PpcInsnId::BCLR || id == PpcInsnId::BCCTR) {
            return (bo & 0x14u) == 0x14u;
        }
        return false;
    }

    bool is_return() const {
        return id == PpcInsnId::BCLR && !lk && ((bo & 0x14u) == 0x14u);
    }

    bool is_conditional_return() const {
        return id == PpcInsnId::BCLR && !lk && ((bo & 0x14u) != 0x14u);
    }

    bool is_indirect_jump() const {
        return (id == PpcInsnId::BCCTR || id == PpcInsnId::BCLR) && !lk;
    }

    bool is_terminator() const {
        if (id == PpcInsnId::RFI) return true;
        if (id == PpcInsnId::B && !lk) return true;
        if (id == PpcInsnId::BCLR && !lk && ((bo & 0x14u) == 0x14u)) return true;
        if (id == PpcInsnId::BCCTR && !lk && ((bo & 0x14u) == 0x14u)) return true;
        if (id == PpcInsnId::BC && !lk && ((bo & 0x14u) == 0x14u)) return true;
        if ((id == PpcInsnId::TW || id == PpcInsnId::TWI) && to == 31) return true;
        return false;
    }

    bool has_direct_branch_target() const {
        return id == PpcInsnId::B || id == PpcInsnId::BC;
    }

    uint32_t branch_target() const {
        if (aa) return static_cast<uint32_t>(branch_disp);
        return static_cast<uint32_t>(static_cast<int32_t>(pc) + branch_disp);
    }
};

class PpcDecoder {
public:
    static DecodedInsn decode(uint32_t pc, uint32_t raw);
    static const char* mnemonic(const DecodedInsn& insn);
    static std::string format(const DecodedInsn& insn);
    static bool looks_like_prologue(uint32_t w0, uint32_t w1);
};

} // namespace recomp
