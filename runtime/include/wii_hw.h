#ifndef WII_HW_H
#define WII_HW_H

#include "wii_runtime.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int headless;
    int trace;
    int width;
    int height;
    const char* window_title;
    const char* data_files_dir;
    const char* controls_ini_path;
} WiiHwConfig;

// GameCube Controller (PAD) button bits
#define WII_PAD_LEFT    0x0001u
#define WII_PAD_RIGHT   0x0002u
#define WII_PAD_DOWN    0x0004u
#define WII_PAD_UP      0x0008u
#define WII_PAD_Z       0x0010u
#define WII_PAD_R       0x0020u
#define WII_PAD_L       0x0040u
#define WII_PAD_A       0x0100u
#define WII_PAD_B       0x0200u
#define WII_PAD_X       0x0400u
#define WII_PAD_Y       0x0800u
#define WII_PAD_START   0x1000u

// Wii Remote (WPAD) button bits (official Wii SDK layout)
#define WII_WPAD_LEFT   0x0001u
#define WII_WPAD_RIGHT  0x0002u
#define WII_WPAD_DOWN   0x0004u
#define WII_WPAD_UP     0x0008u
#define WII_WPAD_PLUS   0x0010u
#define WII_WPAD_2      0x0100u
#define WII_WPAD_1      0x0200u
#define WII_WPAD_B      0x0400u
#define WII_WPAD_A      0x0800u
#define WII_WPAD_MINUS  0x1000u
#define WII_WPAD_HOME   0x8000u

// Wii Classic Controller button bits
#define WII_CLASSIC_UP     0x0001u
#define WII_CLASSIC_LEFT   0x0002u
#define WII_CLASSIC_ZR     0x0004u
#define WII_CLASSIC_X      0x0008u
#define WII_CLASSIC_A      0x0010u
#define WII_CLASSIC_Y      0x0020u
#define WII_CLASSIC_B      0x0040u
#define WII_CLASSIC_ZL     0x0080u
#define WII_CLASSIC_R      0x0200u
#define WII_CLASSIC_PLUS   0x0400u
#define WII_CLASSIC_HOME   0x0800u
#define WII_CLASSIC_MINUS  0x1000u
#define WII_CLASSIC_L      0x2000u
#define WII_CLASSIC_DOWN   0x4000u
#define WII_CLASSIC_RIGHT  0x8000u

int  wii_hw_init(const WiiHwConfig* cfg);
void wii_hw_shutdown(void);
int  wii_hw_irq_pending(void);
int  wii_hw_load_controls_ini(const char* path);

// MMIO Read/Write handlers (0xCC000000 - 0xCDFFFFFF)
uint32_t wii_mmio_read32(CPUState* cpu, uint32_t addr);
uint16_t wii_mmio_read16(CPUState* cpu, uint32_t addr);
uint8_t  wii_mmio_read8(CPUState* cpu, uint32_t addr);
void     wii_mmio_write32(CPUState* cpu, uint32_t addr, uint32_t val);
void     wii_mmio_write16(CPUState* cpu, uint32_t addr, uint16_t val);
void     wii_mmio_write8(CPUState* cpu, uint32_t addr, uint8_t val);

// GX Write-Gather FIFO (0xCC008000)
void wii_gx_fifo_write8(CPUState* cpu, uint8_t v);
void wii_gx_fifo_write16(CPUState* cpu, uint16_t v);
void wii_gx_fifo_write32(CPUState* cpu, uint32_t v);
void wii_gx_fifo_write64(CPUState* cpu, uint64_t v);

// Periodic pump: polls SDL2 events, renders XFB/GX via OpenGL, feeds SDL2 audio
void wii_hw_frame_tick(CPUState* cpu);
void wii_ai_push_samples(const int16_t* stereo_pcm, size_t frame_count);
uint64_t wii_hw_advance_timebase(uint64_t* io_tb);
void wii_hw_invalidate_tex_cache(void);

// Telemetry & multi-controller state getters
uint64_t wii_hw_get_frame_count(void);
uint64_t wii_hw_get_gx_draw_count(void);
uint32_t wii_hw_get_pad_buttons(int port);
uint32_t wii_hw_get_wpad_buttons(int port);
uint32_t wii_hw_get_classic_buttons(int port);
void     wii_hw_get_wpad_ir(int port, float* out_x, float* out_y, int* out_valid);
void     wii_hw_get_analog_axes(int port, int8_t* lx, int8_t* ly, int8_t* rx, int8_t* ry, uint8_t* lt, uint8_t* rt);
int      wii_hw_get_controller_count(void);

#ifdef __cplusplus
}
#endif

#endif // WII_HW_H
