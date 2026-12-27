#ifndef WII_MEMORY_H
#define WII_MEMORY_H

#include "wii_runtime.h"

#ifdef __cplusplus
extern "C" {
#endif

#define WII_MEM1_SIZE      (24u * 1024u * 1024u)
#define WII_MEM2_SIZE      (64u * 1024u * 1024u)
#define WII_L2_CACHE_SIZE  (16u * 1024u)

typedef struct {
    const char* name;
    uint32_t virtual_addr;
    uint32_t file_offset;
    uint32_t size;
    int      is_bss;
} WiiImageSection;

typedef struct {
    const char* game_id;
    const char* game_title;
    const char* data_files_dir;
    const char* fst_path;
    const char* default_image_path;
    uint32_t entry_point;
    uint32_t bss_addr;
    uint32_t bss_size;
    uint32_t sda_base;
    uint32_t sda2_base;
    const WiiImageSection* sections;
    size_t section_count;
} WiiImageDescriptor;

// Generated in recomp_image.c
extern const WiiImageDescriptor g_wii_image_desc;

int  wii_memory_init(CPUState* cpu, const char* image_path, const char* data_files_dir);
void wii_memory_shutdown(CPUState* cpu);
uint8_t* wii_translate_ptr(CPUState* cpu, uint32_t addr, uint32_t access_size);

// DMA helpers used by MMIO/DI/AI
void wii_dma_copy_from_host(CPUState* cpu, uint32_t guest_dst, const void* host_src, uint32_t len);
void wii_dma_mem_to_mem(CPUState* cpu, uint32_t guest_dst, uint32_t guest_src, uint32_t len);

#ifdef __cplusplus
}
#endif

#endif // WII_MEMORY_H
