#ifndef WII_RUNTIME_H
#define WII_RUNTIME_H

#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <math.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    double ps0;
    double ps1;
} WiiFPR;

typedef struct CPUState {
    uint32_t gpr[32];
    WiiFPR   fpr[32];
    uint32_t cr;
    uint32_t lr;
    uint32_t ctr;
    uint32_t xer;
    uint32_t fpscr;
    uint32_t msr;
    uint32_t gqr[8];
    uint32_t sr[16];
    uint32_t srr0;
    uint32_t srr1;
    uint32_t sprg[4];
    uint32_t dar;
    uint32_t dsisr;
    uint32_t dec;
    uint32_t sdr1;
    uint32_t hid0;
    uint32_t hid1;
    uint32_t hid2;
    uint32_t hid4;
    uint32_t wpar;
    uint32_t dma_u;
    uint32_t dma_l;
    uint32_t l2cr;
    uint32_t ibat[8];
    uint32_t dbat[8];
    uint64_t tb;
    uint32_t pc;

    uint32_t reserve_addr;
    uint8_t  reserve_valid;
    uint8_t  dec_pending;

    uint8_t* mem1;
    uint8_t* mem2;
    uint8_t* l2_cache;

    uint64_t insn_count;
    uint64_t call_count;
    uint64_t interp_fallback_count;
    uint64_t max_steps;
    int      trace_calls;
    int      trace_limit;
    int      halted;
    int      exit_code;
} CPUState;

typedef void (*RecompFuncPtr)(CPUState* cpu);

typedef struct {
    uint32_t addr;
    const char* name;
    RecompFuncPtr fn;
} RecompFuncEntry;

// Defined in generated recomp_dispatch.c
extern const RecompFuncEntry g_recomp_func_table[];
extern const size_t g_recomp_func_count;

// Memory operations (implemented in wii_memory.c)
uint8_t  wii_read8(CPUState* cpu, uint32_t addr);
uint16_t wii_read16(CPUState* cpu, uint32_t addr);
uint32_t wii_read32(CPUState* cpu, uint32_t addr);
uint64_t wii_read64(CPUState* cpu, uint32_t addr);
void     wii_write8(CPUState* cpu, uint32_t addr, uint8_t val);
void     wii_write16(CPUState* cpu, uint32_t addr, uint16_t val);
void     wii_write32(CPUState* cpu, uint32_t addr, uint32_t val);
void     wii_write64(CPUState* cpu, uint32_t addr, uint64_t val);
void     wii_dcbz(CPUState* cpu, uint32_t addr);

static inline uint32_t wii_normalize_code_addr(uint32_t addr) {
    // Translate physical real-mode addresses in MEM1 / MEM2 to cached virtual aliases
    if (addr >= 0x00003000u && addr < 0x01800000u) {
        return addr | 0x80000000u;
    }
    if (addr >= 0x10000000u && addr < 0x14000000u) {
        return addr | 0x80000000u;
    }
    if ((addr >= 0xC0003000u && addr < 0xC1800000u) ||
        (addr >= 0xD0000000u && addr < 0xD4000000u)) {
        return (addr & 0x3FFFFFFFu) | 0x80000000u;
    }
    return addr;
}

// Runtime / HLE / Interpreter fallback (implemented in wii_hle.c)
RecompFuncPtr recomp_lookup_func(uint32_t addr);
void recomp_dispatch_call(CPUState* cpu, uint32_t target_pc);
void recomp_dispatch_jump(CPUState* cpu, uint32_t target_pc);
void wii_handle_syscall(CPUState* cpu, uint32_t pc);
void wii_handle_trap(CPUState* cpu, uint32_t pc, uint8_t to);
void wii_handle_rfi(CPUState* cpu, uint32_t pc);
void wii_trace_enter(CPUState* cpu, uint32_t fn_addr, const char* fn_name);
void wii_tick(CPUState* cpu);
void wii_interpret_from(CPUState* cpu, uint32_t start_pc);

static inline void wii_on_func_enter(CPUState* cpu, uint32_t fn_addr, const char* fn_name) {
    cpu->pc = fn_addr;
    cpu->call_count += 1ULL;
    if (cpu->trace_calls) {
        wii_trace_enter(cpu, fn_addr, fn_name);
    }
}

// Inline PowerPC semantics helpers

static inline uint32_t ppc_rotl32(uint32_t v, uint32_t sh) {
    sh &= 31u;
    return sh == 0 ? v : ((v << sh) | (v >> (32u - sh)));
}

static inline uint32_t ppc_mask32(uint32_t mb, uint32_t me) {
    uint32_t m1 = 0xFFFFFFFFu >> mb;
    uint32_t m2 = 0xFFFFFFFFu << (31u - me);
    return (mb <= me) ? (m1 & m2) : (m1 | m2);
}

static inline uint32_t ppc_cntlzw(uint32_t v) {
    if (v == 0) return 32u;
#if defined(__GNUC__) || defined(__clang__)
    return (uint32_t)__builtin_clz(v);
#else
    uint32_t n = 0;
    while ((v & 0x80000000u) == 0) {
        ++n;
        v <<= 1;
    }
    return n;
#endif
}

static inline uint32_t ppc_bswap16(uint16_t v) {
    return (uint32_t)((uint16_t)((v >> 8) | (v << 8)));
}

static inline uint32_t ppc_bswap32(uint32_t v) {
#if defined(__GNUC__) || defined(__clang__)
    return __builtin_bswap32(v);
#else
    return ((v & 0xFFu) << 24) | ((v & 0xFF00u) << 8) |
           ((v >> 8) & 0xFF00u) | ((v >> 24) & 0xFFu);
#endif
}

static inline void ppc_set_cr_field(CPUState* cpu, int crf, uint32_t nibble) {
    uint32_t shift = (uint32_t)(28 - 4 * crf);
    cpu->cr = (cpu->cr & ~(0xFu << shift)) | ((nibble & 0xFu) << shift);
}

static inline uint32_t ppc_get_cr_field(const CPUState* cpu, int crf) {
    return (cpu->cr >> (28 - 4 * crf)) & 0xFu;
}

static inline void ppc_set_cr0(CPUState* cpu, uint32_t val) {
    int32_t s = (int32_t)val;
    uint32_t c = (s < 0) ? 8u : ((s > 0) ? 4u : 2u);
    if (cpu->xer & 0x80000000u) c |= 1u;
    ppc_set_cr_field(cpu, 0, c);
}

static inline void ppc_cmp_s32(CPUState* cpu, int crf, int32_t a, int32_t b) {
    uint32_t c = (a < b) ? 8u : ((a > b) ? 4u : 2u);
    if (cpu->xer & 0x80000000u) c |= 1u;
    ppc_set_cr_field(cpu, crf, c);
}

static inline void ppc_cmp_u32(CPUState* cpu, int crf, uint32_t a, uint32_t b) {
    uint32_t c = (a < b) ? 8u : ((a > b) ? 4u : 2u);
    if (cpu->xer & 0x80000000u) c |= 1u;
    ppc_set_cr_field(cpu, crf, c);
}

static inline void ppc_cmp_f64(CPUState* cpu, int crf, double a, double b) {
    uint32_t c = 0;
    if (isnan(a) || isnan(b)) {
        c = 1u; // SO / unordered
    } else if (a < b) {
        c = 8u;
    } else if (a > b) {
        c = 4u;
    } else {
        c = 2u;
    }
    ppc_set_cr_field(cpu, crf, c);
}

static inline void ppc_xer_set_ca(CPUState* cpu, int ca) {
    if (ca) cpu->xer |= 0x20000000u;
    else cpu->xer &= ~0x20000000u;
}

static inline uint32_t ppc_xer_ca(const CPUState* cpu) {
    return (cpu->xer >> 29) & 1u;
}

static inline void ppc_xer_set_ov(CPUState* cpu, int ov) {
    if (ov) {
        cpu->xer |= 0xC0000000u; // OV + sticky SO
    } else {
        cpu->xer &= ~0x40000000u;
    }
}

static inline int ppc_cond_ok(CPUState* cpu, uint8_t bo, uint8_t bi) {
    int ctr_ok = 1;
    if ((bo & 0x04u) == 0) {
        cpu->ctr -= 1u;
        int want_zero = (bo >> 1) & 1;
        ctr_ok = want_zero ? (cpu->ctr == 0) : (cpu->ctr != 0);
    }
    int cr_ok = 1;
    if ((bo & 0x10u) == 0) {
        uint32_t bit = (cpu->cr >> (31u - bi)) & 1u;
        uint32_t want = (bo >> 3) & 1u;
        cr_ok = (bit == want);
    }
    return ctr_ok && cr_ok;
}

static inline float ppc_u32_to_f32(uint32_t u) {
    float f;
    memcpy(&f, &u, sizeof(f));
    return f;
}

static inline uint32_t ppc_f32_to_u32(float f) {
    uint32_t u;
    memcpy(&u, &f, sizeof(u));
    return u;
}

static inline double ppc_u64_to_f64(uint64_t u) {
    double d;
    memcpy(&d, &u, sizeof(d));
    return d;
}

static inline uint64_t ppc_f64_to_u64(double d) {
    uint64_t u;
    memcpy(&u, &d, sizeof(u));
    return u;
}

static inline double ppc_load_f32(CPUState* cpu, uint32_t ea) {
    return (double)ppc_u32_to_f32(wii_read32(cpu, ea));
}

static inline void ppc_store_f32(CPUState* cpu, uint32_t ea, double val) {
    wii_write32(cpu, ea, ppc_f32_to_u32((float)val));
}

static inline double ppc_load_f64(CPUState* cpu, uint32_t ea) {
    return ppc_u64_to_f64(wii_read64(cpu, ea));
}

static inline void ppc_store_f64(CPUState* cpu, uint32_t ea, double val) {
    wii_write64(cpu, ea, ppc_f64_to_u64(val));
}

static inline int32_t ppc_mulhw(int32_t a, int32_t b) {
    return (int32_t)(((int64_t)a * (int64_t)b) >> 32);
}

static inline uint32_t ppc_mulhwu(uint32_t a, uint32_t b) {
    return (uint32_t)(((uint64_t)a * (uint64_t)b) >> 32);
}

static inline uint32_t ppc_divw(CPUState* cpu, int32_t a, int32_t b, int oe, int rc) {
    uint32_t res = 0;
    int ov = 0;
    if (b == 0 || (a == INT32_MIN && b == -1)) {
        res = (a < 0) ? 0xFFFFFFFFu : 0u;
        ov = 1;
    } else {
        res = (uint32_t)(a / b);
    }
    if (oe) ppc_xer_set_ov(cpu, ov);
    if (rc) ppc_set_cr0(cpu, res);
    return res;
}

static inline uint32_t ppc_divwu(CPUState* cpu, uint32_t a, uint32_t b, int oe, int rc) {
    uint32_t res = 0;
    int ov = 0;
    if (b == 0) {
        res = 0;
        ov = 1;
    } else {
        res = a / b;
    }
    if (oe) ppc_xer_set_ov(cpu, ov);
    if (rc) ppc_set_cr0(cpu, res);
    return res;
}

static inline uint32_t ppc_sraw(CPUState* cpu, int32_t val, uint32_t sh) {
    if (sh == 0) {
        ppc_xer_set_ca(cpu, 0);
        return (uint32_t)val;
    }
    if (sh >= 32u) {
        int neg = (val < 0);
        ppc_xer_set_ca(cpu, neg);
        return neg ? 0xFFFFFFFFu : 0u;
    }
    uint32_t u = (uint32_t)val;
    uint32_t res = (uint32_t)(val >> sh);
    int ca = (val < 0) && ((u & ((1u << sh) - 1u)) != 0);
    ppc_xer_set_ca(cpu, ca);
    return res;
}

static inline uint64_t ppc_fctiwz(double d) {
    int32_t i;
    if (isnan(d) || d <= (double)INT32_MIN) i = INT32_MIN;
    else if (d >= (double)INT32_MAX) i = INT32_MAX;
    else i = (int32_t)d;
    return (uint64_t)(uint32_t)i;
}

static inline uint64_t ppc_fctiw(double d) {
    return ppc_fctiwz(rint(d));
}

static inline double ppc_dequantize(CPUState* cpu, uint32_t addr, uint32_t type, uint32_t scale, uint32_t* out_step) {
    float mult = ldexpf(1.0f, -(int32_t)(int8_t)((scale & 0x3Fu) << 2) >> 2);
    switch (type) {
        case 0: *out_step = 4; return (double)ppc_u32_to_f32(wii_read32(cpu, addr));
        case 4: *out_step = 1; return (double)((float)wii_read8(cpu, addr) * mult);
        case 5: *out_step = 2; return (double)((float)wii_read16(cpu, addr) * mult);
        case 6: *out_step = 1; return (double)((float)(int8_t)wii_read8(cpu, addr) * mult);
        case 7: *out_step = 2; return (double)((float)(int16_t)wii_read16(cpu, addr) * mult);
        default: *out_step = 4; return 0.0;
    }
}

static inline void ppc_quantize(CPUState* cpu, uint32_t addr, double val, uint32_t type, uint32_t scale, uint32_t* out_step) {
    float mult = ldexpf(1.0f, (int32_t)(int8_t)((scale & 0x3Fu) << 2) >> 2);
    float scaled = (float)val * mult;
    switch (type) {
        case 0:
            *out_step = 4;
            wii_write32(cpu, addr, ppc_f32_to_u32((float)val));
            break;
        case 4: {
            *out_step = 1;
            int32_t v = (int32_t)scaled;
            if (v < 0) v = 0; else if (v > 255) v = 255;
            wii_write8(cpu, addr, (uint8_t)v);
            break;
        }
        case 5: {
            *out_step = 2;
            int32_t v = (int32_t)scaled;
            if (v < 0) v = 0; else if (v > 65535) v = 65535;
            wii_write16(cpu, addr, (uint16_t)v);
            break;
        }
        case 6: {
            *out_step = 1;
            int32_t v = (int32_t)scaled;
            if (v < -128) v = -128; else if (v > 127) v = 127;
            wii_write8(cpu, addr, (uint8_t)(int8_t)v);
            break;
        }
        case 7: {
            *out_step = 2;
            int32_t v = (int32_t)scaled;
            if (v < -32768) v = -32768; else if (v > 32767) v = 32767;
            wii_write16(cpu, addr, (uint16_t)(int16_t)v);
            break;
        }
        default:
            *out_step = 4;
            break;
    }
}

static inline void ppc_psq_load(CPUState* cpu, uint32_t ea, int frd, int w, int gqr_idx) {
    uint32_t gqr = cpu->gqr[gqr_idx & 7];
    uint32_t ld_type = (gqr >> 16) & 7u;
    uint32_t ld_scale = (gqr >> 24) & 0x3Fu;
    uint32_t step = 4;
    cpu->fpr[frd].ps0 = ppc_dequantize(cpu, ea, ld_type, ld_scale, &step);
    if (w) {
        cpu->fpr[frd].ps1 = 1.0;
    } else {
        cpu->fpr[frd].ps1 = ppc_dequantize(cpu, ea + step, ld_type, ld_scale, &step);
    }
}

static inline void ppc_psq_store(CPUState* cpu, uint32_t ea, int frs, int w, int gqr_idx) {
    uint32_t gqr = cpu->gqr[gqr_idx & 7];
    uint32_t st_type = gqr & 7u;
    uint32_t st_scale = (gqr >> 8) & 0x3Fu;
    uint32_t step = 4;
    ppc_quantize(cpu, ea, cpu->fpr[frs].ps0, st_type, st_scale, &step);
    if (!w) {
        ppc_quantize(cpu, ea + step, cpu->fpr[frs].ps1, st_type, st_scale, &step);
    }
}

static inline uint32_t ppc_read_spr(CPUState* cpu, uint16_t spr) {
    switch (spr) {
        case 1: return cpu->xer;
        case 8: return cpu->lr;
        case 9: return cpu->ctr;
        case 18: return cpu->dsisr;
        case 19: return cpu->dar;
        case 22: return cpu->dec;
        case 25: return cpu->sdr1;
        case 26: return cpu->srr0;
        case 27: return cpu->srr1;
        case 268: return (uint32_t)(cpu->tb & 0xFFFFFFFFu);
        case 269: return (uint32_t)(cpu->tb >> 32);
        case 272: case 273: case 274: case 275: return cpu->sprg[spr - 272];
        case 287: return 0x00087200u; // PowerPC 750CL (Wii Broadway) PVR
        case 528: case 529: case 530: case 531:
        case 532: case 533: case 534: case 535: return cpu->ibat[spr - 528];
        case 536: case 537: case 538: case 539:
        case 540: case 541: case 542: case 543: return cpu->dbat[spr - 536];
        case 912: case 913: case 914: case 915:
        case 916: case 917: case 918: case 919: return cpu->gqr[spr - 912];
        case 920: return cpu->hid2;
        case 921: return cpu->wpar;
        case 922: return cpu->dma_u;
        case 923: return cpu->dma_l;
        case 1008: return cpu->hid0;
        case 1009: return cpu->hid1;
        case 1011: return cpu->hid4;
        case 1017: return cpu->l2cr;
        default: return 0;
    }
}

void wii_ppc_dma_transfer(CPUState* cpu, uint32_t dma_l);

static inline void ppc_write_spr(CPUState* cpu, uint16_t spr, uint32_t val) {
    switch (spr) {
        case 1: cpu->xer = val; break;
        case 8: cpu->lr = val; break;
        case 9: cpu->ctr = val; break;
        case 18: cpu->dsisr = val; break;
        case 19: cpu->dar = val; break;
        case 22:
            cpu->dec = val;
            cpu->dec_pending = (val == 0u) ? 1u : 0u;
            break;
        case 25: cpu->sdr1 = val; break;
        case 26: cpu->srr0 = val; break;
        case 27: cpu->srr1 = val; break;
        case 272: case 273: case 274: case 275: cpu->sprg[spr - 272] = val; break;
        case 284: cpu->tb = (cpu->tb & 0xFFFFFFFF00000000ULL) | val; break;
        case 285: cpu->tb = (cpu->tb & 0x00000000FFFFFFFFULL) | ((uint64_t)val << 32); break;
        case 528: case 529: case 530: case 531:
        case 532: case 533: case 534: case 535: cpu->ibat[spr - 528] = val; break;
        case 536: case 537: case 538: case 539:
        case 540: case 541: case 542: case 543: cpu->dbat[spr - 536] = val; break;
        case 912: case 913: case 914: case 915:
        case 916: case 917: case 918: case 919: cpu->gqr[spr - 912] = val; break;
        case 920: cpu->hid2 = val; break;
        case 921: cpu->wpar = val; break;
        case 922: cpu->dma_u = val; break;
        case 923:
            if (val & 0x02u) {
                wii_ppc_dma_transfer(cpu, val);
            }
            cpu->dma_l = val & ~0x02u;
            break;
        case 1008: cpu->hid0 = val; break;
        case 1009: cpu->hid1 = val; break;
        case 1011: cpu->hid4 = val; break;
        case 1017: cpu->l2cr = val; break;
        default: break;
    }
}

#ifdef __cplusplus
}
#endif

#endif // WII_RUNTIME_H
