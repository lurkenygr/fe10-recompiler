#include "wii_memory.h"
#include "wii_hw.h"

extern void wii_hw_invalidate_copy_cache_range(uint32_t dst_phys, uint32_t len);

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static inline uint16_t bswap16_u(uint16_t v) {
    return (uint16_t)((v >> 8) | (v << 8));
}

static inline uint32_t bswap32_u(uint32_t v) {
#if defined(__GNUC__) || defined(__clang__)
    return __builtin_bswap32(v);
#else
    return ((v & 0xFFu) << 24) | ((v & 0xFF00u) << 8) |
           ((v >> 8) & 0xFF00u) | ((v >> 24) & 0xFFu);
#endif
}

static inline uint64_t bswap64_u(uint64_t v) {
#if defined(__GNUC__) || defined(__clang__)
    return __builtin_bswap64(v);
#else
    return ((uint64_t)bswap32_u((uint32_t)(v & 0xFFFFFFFFULL)) << 32) |
           (uint64_t)bswap32_u((uint32_t)(v >> 32));
#endif
}

static void write_mem1_be32(CPUState* cpu, uint32_t addr, uint32_t val) {
    uint32_t off = addr & 0x01FFFFFFu;
    if (off + 4 <= WII_MEM1_SIZE && cpu->mem1) {
        uint32_t be = bswap32_u(val);
        memcpy(cpu->mem1 + off, &be, 4);
    }
}

void wii_ppc_dma_transfer(CPUState* cpu, uint32_t dma_l) {
    if (!cpu || !cpu->l2_cache) return;
    if ((dma_l & 2u) == 0u) return; // DMA_LD=0 (e.g. DMA_FLUSH): do not initiate a DMA transfer
    uint32_t blks = ((cpu->dma_u & 0x1Fu) << 2) | ((dma_l >> 2) & 3u);
    if (blks == 0u) blks = 128u;
    uint32_t bytes = blks * 32u;
    uint32_t mem_phys = cpu->dma_u & 0xFFFFFFE0u;
    uint32_t lc_off = dma_l & 0x3FE0u;
    uint8_t* ram = wii_translate_ptr(cpu, mem_phys, bytes);
    if (!ram) return;
    int to_ram = (dma_l & 0x10u) == 0u; // DMA_T=0: Locked Cache -> RAM (LCStoreBlocks); DMA_T=1: RAM -> LC (LCLoadBlocks)
    uint32_t rem = bytes;
    uint32_t off = 0u;
    while (rem > 0u) {
        uint32_t chunk = WII_L2_CACHE_SIZE - lc_off;
        if (chunk > rem) chunk = rem;
        if (to_ram) {
            memcpy(ram + off, cpu->l2_cache + lc_off, chunk);
        } else {
            memcpy(cpu->l2_cache + lc_off, ram + off, chunk);
        }
        lc_off = (lc_off + chunk) & (WII_L2_CACHE_SIZE - 1u);
        off += chunk;
        rem -= chunk;
    }
    if (to_ram) {
        wii_hw_invalidate_copy_cache_range(mem_phys & 0x1FFFFFFFu, bytes);
        wii_hw_invalidate_tex_cache();
    }
}

static inline uint8_t* wii_translate_fast(CPUState* cpu, uint32_t addr, uint32_t access_size) {
    if (__builtin_expect(!cpu, 0)) return NULL;
    // Fast path 1: Cached MEM1 (0x80000000..0x817FFFFF)
    uint32_t off1 = addr - 0x80000000u;
    if (__builtin_expect(off1 < WII_MEM1_SIZE && off1 <= WII_MEM1_SIZE - access_size && cpu->mem1 != NULL, 1)) {
        return cpu->mem1 + off1;
    }
    // Fast path 2: Cached MEM2 (0x90000000..0x93FFFFFF)
    uint32_t off2 = addr - 0x90000000u;
    if (__builtin_expect(off2 < WII_MEM2_SIZE && off2 <= WII_MEM2_SIZE - access_size && cpu->mem2 != NULL, 1)) {
        return cpu->mem2 + off2;
    }
    uint32_t hi = addr >> 24;
    // MEM1 uncached (0xC0..0xC1) or physical (0x00..0x01)
    if (hi == 0xC0u || hi == 0xC1u || hi == 0x00u || hi == 0x01u) {
        if (!cpu->mem1 || access_size > WII_MEM1_SIZE) return NULL;
        uint32_t off = addr & 0x01FFFFFFu;
        if (off <= WII_MEM1_SIZE - access_size) return cpu->mem1 + off;
        return NULL;
    }
    // MEM2 uncached (0xD0..0xD3) or physical (0x10..0x13)
    if ((hi >= 0xD0u && hi <= 0xD3u) || (hi >= 0x10u && hi <= 0x13u)) {
        if (!cpu->mem2 || access_size > WII_MEM2_SIZE) return NULL;
        uint32_t off = addr & 0x03FFFFFFu;
        if (off <= WII_MEM2_SIZE - access_size) return cpu->mem2 + off;
        return NULL;
    }
    // Locked L2 cache (0xE0000000..0xE0003FFF)
    if ((addr & 0xFFFF0000u) == 0xE0000000u) {
        if (!cpu->l2_cache || access_size > WII_L2_CACHE_SIZE) return NULL;
        uint32_t off = addr & 0x3FFFu;
        if (off <= WII_L2_CACHE_SIZE - access_size) return cpu->l2_cache + off;
        return NULL;
    }
    return NULL;
}

uint8_t* wii_translate_ptr(CPUState* cpu, uint32_t addr, uint32_t access_size) {
    return wii_translate_fast(cpu, addr, access_size);
}

static inline int is_mmio_addr(uint32_t addr) {
    uint32_t hi = addr >> 24;
    return hi == 0xCCu || hi == 0xCDu;
}

uint8_t wii_read8(CPUState* cpu, uint32_t addr) {
    if (__builtin_expect(is_mmio_addr(addr), 0)) return wii_mmio_read8(cpu, addr);
    uint8_t* p = wii_translate_fast(cpu, addr, 1);
    return p ? *p : 0u;
}

uint16_t wii_read16(CPUState* cpu, uint32_t addr) {
    if (__builtin_expect(is_mmio_addr(addr), 0)) return wii_mmio_read16(cpu, addr);
    uint8_t* p = wii_translate_fast(cpu, addr, 2);
    if (!p) return 0u;
    uint16_t v;
    memcpy(&v, p, 2);
    return bswap16_u(v);
}

uint32_t wii_read32(CPUState* cpu, uint32_t addr) {
    if (__builtin_expect(is_mmio_addr(addr), 0)) return wii_mmio_read32(cpu, addr);
    uint8_t* p = wii_translate_fast(cpu, addr, 4);
    if (!p) return 0u;
    uint32_t v;
    memcpy(&v, p, 4);
    return bswap32_u(v);
}

uint64_t wii_read64(CPUState* cpu, uint32_t addr) {
    if (__builtin_expect(is_mmio_addr(addr), 0)) {
        uint64_t hi = wii_mmio_read32(cpu, addr);
        uint64_t lo = wii_mmio_read32(cpu, addr + 4);
        return (hi << 32) | lo;
    }
    uint8_t* p = wii_translate_fast(cpu, addr, 8);
    if (!p) return 0ULL;
    uint64_t v;
    memcpy(&v, p, 8);
    return bswap64_u(v);
}

void wii_write8(CPUState* cpu, uint32_t addr, uint8_t val) {
    if (__builtin_expect(is_mmio_addr(addr), 0)) {
        if ((addr & 0xFFFFF000u) == 0xCC008000u) {
            wii_gx_fifo_write8(cpu, val);
            return;
        }
        wii_mmio_write8(cpu, addr, val);
        return;
    }
    uint8_t* p = wii_translate_fast(cpu, addr, 1);
    if (p) {
        *p = val;
        if (__builtin_expect((addr & 0xE0000000u) == 0xC0000000u, 0)) {
            wii_hw_invalidate_copy_cache_range(addr & 0x1FFFFFFFu, 1u);
            wii_hw_invalidate_tex_cache();
        }
    }
}

void wii_write16(CPUState* cpu, uint32_t addr, uint16_t val) {
    if (__builtin_expect(is_mmio_addr(addr), 0)) {
        if ((addr & 0xFFFFF000u) == 0xCC008000u) {
            wii_gx_fifo_write16(cpu, val);
            return;
        }
        wii_mmio_write16(cpu, addr, val);
        return;
    }
    uint8_t* p = wii_translate_fast(cpu, addr, 2);
    if (p) {
        uint16_t be = bswap16_u(val);
        memcpy(p, &be, 2);
        if (__builtin_expect((addr & 0xE0000000u) == 0xC0000000u, 0)) {
            wii_hw_invalidate_copy_cache_range(addr & 0x1FFFFFFFu, 2u);
            wii_hw_invalidate_tex_cache();
        }
    }
}

void wii_write32(CPUState* cpu, uint32_t addr, uint32_t val) {
    if (__builtin_expect(is_mmio_addr(addr), 0)) {
        if ((addr & 0xFFFFF000u) == 0xCC008000u) {
            wii_gx_fifo_write32(cpu, val);
            return;
        }
        wii_mmio_write32(cpu, addr, val);
        return;
    }
    uint8_t* p = wii_translate_fast(cpu, addr, 4);
    if (p) {
        uint32_t be = bswap32_u(val);
        memcpy(p, &be, 4);
        if (__builtin_expect((addr & 0xE0000000u) == 0xC0000000u, 0)) {
            wii_hw_invalidate_copy_cache_range(addr & 0x1FFFFFFFu, 4u);
            wii_hw_invalidate_tex_cache();
        }
    }
}

void wii_write64(CPUState* cpu, uint32_t addr, uint64_t val) {
    if (__builtin_expect(is_mmio_addr(addr), 0)) {
        if ((addr & 0xFFFFF000u) == 0xCC008000u) {
            wii_gx_fifo_write64(cpu, val);
            return;
        }
        wii_mmio_write32(cpu, addr, (uint32_t)(val >> 32));
        wii_mmio_write32(cpu, addr + 4, (uint32_t)(val & 0xFFFFFFFFu));
        return;
    }
    uint8_t* p = wii_translate_fast(cpu, addr, 8);
    if (p) {
        uint64_t be = bswap64_u(val);
        memcpy(p, &be, 8);
        if (__builtin_expect((addr & 0xE0000000u) == 0xC0000000u, 0)) {
            wii_hw_invalidate_copy_cache_range(addr & 0x1FFFFFFFu, 8u);
            wii_hw_invalidate_tex_cache();
        }
    }
}

void wii_dcbz(CPUState* cpu, uint32_t addr) {
    uint32_t aligned = addr & ~31u;
    uint8_t* p = wii_translate_ptr(cpu, aligned, 32);
    if (p) {
        memset(p, 0, 32);
        wii_hw_invalidate_copy_cache_range(aligned & 0x1FFFFFFFu, 32u);
        wii_hw_invalidate_tex_cache();
    }
}

void wii_dma_copy_from_host(CPUState* cpu, uint32_t guest_dst, const void* host_src, uint32_t len) {
    if (!host_src || len == 0) return;
    uint8_t* p = wii_translate_ptr(cpu, guest_dst, len);
    if (p) {
        memcpy(p, host_src, len);
        wii_hw_invalidate_copy_cache_range(guest_dst & 0x1FFFFFFFu, len);
        wii_hw_invalidate_tex_cache();
    }
}

void wii_dma_mem_to_mem(CPUState* cpu, uint32_t guest_dst, uint32_t guest_src, uint32_t len) {
    if (len == 0) return;
    uint8_t* dst = wii_translate_ptr(cpu, guest_dst, len);
    uint8_t* src = wii_translate_ptr(cpu, guest_src, len);
    if (dst && src) {
        memmove(dst, src, len);
        wii_hw_invalidate_copy_cache_range(guest_dst & 0x1FFFFFFFu, len);
        wii_hw_invalidate_tex_cache();
    }
}

static FILE* open_sys_file(const char* image_path, const char* data_files_dir,
                           const char* sys_name, const char* fallback_path) {
    char cand[2048];
    if (image_path && *image_path) {
        const char* slash = strrchr(image_path, '/');
        if (slash) {
            size_t dlen = (size_t)(slash - image_path);
            if (dlen + 64u < sizeof(cand)) {
                memcpy(cand, image_path, dlen);
                snprintf(cand + dlen, sizeof(cand) - dlen, "/sys/%s", sys_name);
                FILE* f = fopen(cand, "rb");
                if (f) return f;
            }
        }
    }
    if (data_files_dir && *data_files_dir) {
        snprintf(cand, sizeof(cand), "%s/../sys/%s", data_files_dir, sys_name);
        FILE* f = fopen(cand, "rb");
        if (f) return f;
    }
    if (fallback_path && *fallback_path) {
        FILE* f = fopen(fallback_path, "rb");
        if (f) return f;
    }
    snprintf(cand, sizeof(cand), "sys/%s", sys_name);
    return fopen(cand, "rb");
}

static uint8_t* read_sys_blob(const char* image_path, const char* data_files_dir,
                              const char* sys_name, const char* fallback_path,
                              size_t max_bytes, size_t* out_size) {
    *out_size = 0;
    FILE* f = open_sys_file(image_path, data_files_dir, sys_name, fallback_path);
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return NULL;
    }
    long fsz = ftell(f);
    if (fsz <= 0 || (max_bytes > 0 && (size_t)fsz > max_bytes)) {
        if (fsz <= 0 || max_bytes == 0) {
            fclose(f);
            return NULL;
        }
        fsz = (long)max_bytes;
    }
    fseek(f, 0, SEEK_SET);
    uint8_t* buf = (uint8_t*)malloc((size_t)fsz);
    if (!buf || fread(buf, 1, (size_t)fsz, f) != (size_t)fsz) {
        free(buf);
        fclose(f);
        return NULL;
    }
    fclose(f);
    *out_size = (size_t)fsz;
    return buf;
}

int wii_memory_init(CPUState* cpu, const char* image_path, const char* data_files_dir) {
    memset(cpu, 0, sizeof(*cpu));
    cpu->mem1 = (uint8_t*)calloc(1, WII_MEM1_SIZE);
    cpu->mem2 = (uint8_t*)calloc(1, WII_MEM2_SIZE);
    cpu->l2_cache = (uint8_t*)calloc(1, WII_L2_CACHE_SIZE);
    if (!cpu->mem1 || !cpu->mem2 || !cpu->l2_cache) {
        wii_memory_shutdown(cpu);
        return 0;
    }

    // Initialize Wii OS low-memory boot globals (0x80000000..0x800031FF)
    size_t boot_sz = 0;
    uint8_t* boot_buf = read_sys_blob(image_path, data_files_dir, "boot.bin", NULL, 0x440u, &boot_sz);
    if (boot_buf && boot_sz >= 0x20u) {
        memcpy(cpu->mem1, boot_buf, 0x20u);
    } else {
        if (g_wii_image_desc.game_id && strlen(g_wii_image_desc.game_id) >= 4) {
            memcpy(cpu->mem1, g_wii_image_desc.game_id,
                   strlen(g_wii_image_desc.game_id) > 6 ? 6 : strlen(g_wii_image_desc.game_id));
        }
        write_mem1_be32(cpu, 0x8000001Cu, 0xC2339F3Du);
    }
    free(boot_buf);

    // Reserve top 512 KiB of MEM1 (0x81780000..0x81800000) for initial stack; place BI2 and FST below it
    uint32_t top_cursor = 0x81780000u;
    uint32_t bi2_addr = 0u;
    uint32_t fst_addr = 0u;
    uint32_t fst_max_len = 0u;

    size_t bi2_sz = 0;
    uint8_t* bi2_buf = read_sys_blob(image_path, data_files_dir, "bi2.bin", NULL, 0x2000u, &bi2_sz);
    if (bi2_buf && bi2_sz > 0) {
        uint32_t bi2_block = (((uint32_t)bi2_sz + 31u) & ~31u);
        if (bi2_block < 0x2000u) bi2_block = 0x2000u;
        top_cursor -= bi2_block;
        uint8_t* dst = wii_translate_ptr(cpu, top_cursor, (uint32_t)bi2_sz);
        if (dst) {
            memcpy(dst, bi2_buf, bi2_sz);
            bi2_addr = top_cursor;
        }
    }
    free(bi2_buf);

    size_t fst_sz = 0;
    uint8_t* fst_buf = read_sys_blob(image_path, data_files_dir, "fst.bin",
                                     g_wii_image_desc.fst_path, 4u * 1024u * 1024u, &fst_sz);
    if (fst_buf && fst_sz >= 12u) {
        uint32_t fst_aligned = ((uint32_t)fst_sz + 31u) & ~31u;
        if (top_cursor > 0x80800000u + fst_aligned) {
            top_cursor -= fst_aligned;
            uint8_t* dst = wii_translate_ptr(cpu, top_cursor, (uint32_t)fst_sz);
            if (dst) {
                memcpy(dst, fst_buf, fst_sz);
                fst_addr = top_cursor;
                fst_max_len = (uint32_t)fst_sz;
            }
        }
    }
    free(fst_buf);

    uint32_t arena_hi = (fst_addr != 0u) ? fst_addr : 0x81700000u;
    write_mem1_be32(cpu, 0x80000020u, 0x0D15EA5Eu); // Boot magic
    write_mem1_be32(cpu, 0x80000024u, 0x00000001u); // Version
    write_mem1_be32(cpu, 0x80000028u, WII_MEM1_SIZE);
    write_mem1_be32(cpu, 0x8000002Cu, 0x00000020u); // Wii Retail console type
    write_mem1_be32(cpu, 0x80000030u, 0x80500000u); // ArenaLo default
    write_mem1_be32(cpu, 0x80000034u, arena_hi);    // ArenaHi
    write_mem1_be32(cpu, 0x80000038u, fst_addr);    // FSTLocation
    write_mem1_be32(cpu, 0x8000003Cu, fst_max_len); // FSTMaxLength
    write_mem1_be32(cpu, 0x800000F0u, WII_MEM1_SIZE);
    write_mem1_be32(cpu, 0x800000F4u, bi2_addr);    // BI2 pointer
    write_mem1_be32(cpu, 0x800000F8u, 243000000u);  // Bus clock 243 MHz
    write_mem1_be32(cpu, 0x800000FCu, 729000000u);  // Broadway CPU clock 729 MHz
    write_mem1_be32(cpu, 0x800030E8u, 0x00000000u); // Console / DevKit flags
    write_mem1_be32(cpu, 0x80003100u, WII_MEM1_SIZE); // Physical MEM1 size (24 MiB)
    write_mem1_be32(cpu, 0x80003104u, WII_MEM1_SIZE); // Simulated MEM1 size (24 MiB)
    write_mem1_be32(cpu, 0x80003108u, 0x81800000u); // MEM1 end
    write_mem1_be32(cpu, 0x8000310Cu, 0x00000000u); // MEM1 ArenaLo (let OSInit use ArenaLo / 0x80000030)
    write_mem1_be32(cpu, 0x80003110u, arena_hi);    // MEM1 ArenaHi
    write_mem1_be32(cpu, 0x80003118u, WII_MEM2_SIZE); // Physical MEM2 size (64 MiB)
    write_mem1_be32(cpu, 0x8000311Cu, WII_MEM2_SIZE); // Simulated MEM2 size (64 MiB)
    write_mem1_be32(cpu, 0x80003120u, 0x94000000u); // MEM2 end
    write_mem1_be32(cpu, 0x80003124u, 0x90000800u); // MEM2 ArenaLo
    write_mem1_be32(cpu, 0x80003128u, 0x93400000u); // MEM2 ArenaHi
    write_mem1_be32(cpu, 0x80003130u, 0x93400000u); // IOS heap start
    write_mem1_be32(cpu, 0x80003134u, 0x935E0000u); // IOS heap end
    write_mem1_be32(cpu, 0x80003140u, 0x00000003u); // Hollywood revision
    write_mem1_be32(cpu, 0x80003180u, 0x00000000u);

    // Pass 1: Clear all BSS sections first.
    // Note: Nintendo DOLs frequently set bss_addr..bss_addr+bss_size spanning
    // across initialized .sdata/.sdata2 sections; clearing BSS first ensures
    // initialized .data/.sdata/.sdata2 sections are never wiped to zero.
    for (size_t i = 0; i < g_wii_image_desc.section_count; ++i) {
        const WiiImageSection* s = &g_wii_image_desc.sections[i];
        if (!s->is_bss) continue;
        uint8_t* dst = wii_translate_ptr(cpu, s->virtual_addr, s->size);
        if (dst) {
            memset(dst, 0, s->size);
        }
    }

    // Pass 2: Load all .text and initialized .data/.sdata/.rodata sections
    const char* img_file = image_path ? image_path : g_wii_image_desc.default_image_path;
    if (img_file && g_wii_image_desc.section_count > 0) {
        FILE* f = fopen(img_file, "rb");
        if (!f) {
            fprintf(stderr, "[Runtime] Warning: Could not open section image '%s'\n", img_file);
        } else {
            fseek(f, 0, SEEK_END);
            long fsz = ftell(f);
            fseek(f, 0, SEEK_SET);
            if (fsz > 0) {
                uint8_t* raw = (uint8_t*)malloc((size_t)fsz);
                if (raw && fread(raw, 1, (size_t)fsz, f) == (size_t)fsz) {
                    for (size_t i = 0; i < g_wii_image_desc.section_count; ++i) {
                        const WiiImageSection* s = &g_wii_image_desc.sections[i];
                        if (s->is_bss) continue;
                        uint8_t* dst = wii_translate_ptr(cpu, s->virtual_addr, s->size);
                        if (!dst) continue;
                        if ((uint64_t)s->file_offset + s->size <= (uint64_t)fsz) {
                            memcpy(dst, raw + s->file_offset, s->size);
                        }
                    }
                }
                free(raw);
            }
            fclose(f);
        }
    }

    // Set initial PowerPC registers
    cpu->gpr[1] = 0x817FFF00u; // Stack pointer near top of MEM1
    cpu->gpr[2] = g_wii_image_desc.sda2_base;
    cpu->gpr[13] = g_wii_image_desc.sda_base;
    cpu->msr = 0x00002032u;
    cpu->pc = g_wii_image_desc.entry_point;
    cpu->lr = 0x00000000u;
    cpu->dec = 0x7FFFFFFFu;
    cpu->dec_pending = 0u;
    for (int i = 0; i < 8; ++i) {
        cpu->gqr[i] = 0;
    }

    return 1;
}

void wii_memory_shutdown(CPUState* cpu) {
    if (!cpu) return;
    free(cpu->mem1);
    free(cpu->mem2);
    free(cpu->l2_cache);
    cpu->mem1 = NULL;
    cpu->mem2 = NULL;
    cpu->l2_cache = NULL;
}
