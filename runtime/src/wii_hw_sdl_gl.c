#include "wii_hw.h"
#include "wii_memory.h"

#ifndef SDL_MAIN_HANDLED
#define SDL_MAIN_HANDLED
#endif
#include <SDL.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <direct.h>
#include <io.h>
#include <SDL_opengl.h>
#include <SDL_opengl_glext.h>
#else
#include <GL/gl.h>
#include <GL/glext.h>
#include <dirent.h>
#include <unistd.h>
#endif
#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#ifdef _WIN32
#ifndef S_ISREG
#define S_ISREG(m) (((m) & _S_IFMT) == _S_IFREG)
#endif
#ifndef S_ISDIR
#define S_ISDIR(m) (((m) & _S_IFMT) == _S_IFDIR)
#endif
#endif

static inline int wii_mkdir_one(const char* p) {
#ifdef _WIN32
    return _mkdir(p);
#else
    return mkdir(p, 0755);
#endif
}

static inline int wii_unlink_file(const char* p) {
#ifdef _WIN32
    return _unlink(p);
#else
    return unlink(p);
#endif
}

static inline int wii_rmdir_one(const char* p) {
#ifdef _WIN32
    return _rmdir(p);
#else
    return rmdir(p);
#endif
}

static inline int wii_fseek64(FILE* f, uint64_t off, int origin) {
#ifdef _WIN32
    return _fseeki64(f, (__int64)off, origin);
#else
    return fseeko(f, (off_t)off, origin);
#endif
}

typedef struct {
#ifdef _WIN32
    HANDLE handle;
    WIN32_FIND_DATAA data;
    int first;
    int valid;
#else
    DIR* dir;
#endif
} WiiDirIter;

static int wii_dir_open(WiiDirIter* it, const char* path) {
    memset(it, 0, sizeof(*it));
#ifdef _WIN32
    char pat[1600];
    snprintf(pat, sizeof(pat), "%.1590s\\*", path);
    it->handle = FindFirstFileA(pat, &it->data);
    if (it->handle == INVALID_HANDLE_VALUE) return 0;
    it->first = 1;
    it->valid = 1;
    return 1;
#else
    it->dir = opendir(path);
    return it->dir != NULL;
#endif
}

static const char* wii_dir_next(WiiDirIter* it) {
#ifdef _WIN32
    if (!it->valid) return NULL;
    if (it->first) {
        it->first = 0;
        return it->data.cFileName;
    }
    if (!FindNextFileA(it->handle, &it->data)) {
        it->valid = 0;
        return NULL;
    }
    return it->data.cFileName;
#else
    if (!it->dir) return NULL;
    struct dirent* ent = readdir(it->dir);
    return ent ? ent->d_name : NULL;
#endif
}

static void wii_dir_close(WiiDirIter* it) {
#ifdef _WIN32
    if (it->valid || (it->handle && it->handle != INVALID_HANDLE_VALUE)) {
        FindClose(it->handle);
    }
    it->handle = INVALID_HANDLE_VALUE;
    it->valid = 0;
#else
    if (it->dir) closedir(it->dir);
    it->dir = NULL;
#endif
}

#define WII_MAX_SAVE_SLOTS 8
#define WII_MAX_CHEATS 64
#define WII_MAX_CHEAT_LINES 64
#define WII_MAX_MODS 32

typedef struct {
    uint32_t thread_addr;
    uint32_t saved_dma_u;
    uint8_t  fpu_saved;
    uint8_t  pad[3];
    uint32_t saved_gqr[8];
    double   saved_fpr_ps0[32];
    double   saved_fpr_ps1[32];
} WiiFiberFpuSnap;

typedef struct {
    int      exists;
    uint64_t timestamp;
    uint64_t frame_count;
    uint32_t saved_pc;
    uint32_t size_kb;
    char     date_str[32];
} WiiSaveSlotInfo;

typedef struct {
    char     name[64];
    char     desc[96];
    uint32_t code[WII_MAX_CHEAT_LINES][2];
    uint32_t line_count;
    uint8_t  enabled;
    uint8_t  is_turbo;
    uint8_t  is_mod_patch;
    int      mod_idx;
} WiiCheatEntry;

typedef struct {
    char    folder[96];
    char    name[64];
    char    author[48];
    char    version[24];
    char    desc[96];
    char    root_path[1200];
    uint8_t has_files;
    uint8_t has_sys;
    uint8_t has_patches;
    uint8_t enabled;
} WiiModEntry;

#define AUDIO_RING_SAMPLES (48000u * 2u)
#define MAX_CONTROLLERS 4
#define IPC_REPLY_QUEUE_CAP 256u
#define BT_URB_CAP 16u
#define BT_EVT_CAP 64u
#define GX_TEX_CACHE_CAP 4096u
#define GX_TEX_HASH_BUCKETS 16384u
#define GX_COPY_CACHE_CAP 128u
#define GX_PRELOAD_CACHE_CAP 512u
#define GX_MAX_TEV_STAGES 16u
#define GX_FRAME_TEX_BUCKETS 4096u
#define GX_FRAME_TLUT_BUCKETS 256u

typedef struct {
    float x, y, z;
    float r, g, b, a;
    float r1, g1, b1, a1;
    float uv[8][3];
} WiiGxVertex;

typedef struct {
    uint8_t      is_copy_tex;
    uint8_t      copy_is_z;
    uint8_t      use_idx;
    uint8_t      bp_pe_fmt;
    uint8_t      tex_no_mips;
    uint16_t     copy_stride;
    uint32_t     copy_phys;
    uint64_t     copy_src_hash;
    uint32_t     copy_src_hlen;
    uint64_t     copy_stamp;
    uint32_t     copy_stamp_len;
    uint16_t     copy_x, copy_y, copy_w, copy_h;
    uint8_t      copy_clear;
    uint8_t      copy_half;
    uint8_t      copy_fmt;
    uint8_t      copy_intensity;
    float        copy_clear_r, copy_clear_g, copy_clear_b, copy_clear_a;
    double       copy_clear_z;
    uint8_t      prim;
    uint8_t      ntev;
    uint8_t      nind;
    uint32_t     vtx_offset;
    uint32_t     vtx_count;
    uint32_t     idx_offset;
    uint32_t     idx_count;
    float        proj[16];
    uint32_t     bp_gen;
    uint32_t     bp_blend;
    uint32_t     bp_const_alpha;
    uint32_t     bp_zmode;
    uint32_t     bp_alphafunc;
    uint32_t     bp_iref;
    uint32_t     bp_scissor_tl;
    uint32_t     bp_scissor_br;
    uint32_t     bp_scissor_off;
    uint16_t     bp_linept;
    uint32_t     bp_ind_scale[2];
    float        vp_x, vp_y, vp_w, vp_h;
    float        vp_znear, vp_zfar;
    uint8_t      has_vp;
    uint8_t      vp_flip;
    uint32_t     su_size[8][2];
    uint16_t     su_written;
    uint32_t     used_tmaps;
    uint32_t     tex_img0[8];
    uint32_t     tex_img3[8];
    uint32_t     tex_tlut[8];
    uint32_t     tex_mode0[8];
    uint32_t     tex_tlut_off[8];
    uint32_t     tex_tlut_len[8];
    uint32_t     tex_tlut_hash[8];
    uint32_t     tex_snap_off[8];
    uint32_t     tex_snap_len[8];
    uint64_t     tex_snap_hash[8];
    uint32_t     tev_c[16];
    uint32_t     tev_a[16];
    uint32_t     tev_ord[8];
    uint32_t     tev_ksel[8];
    uint32_t     ind_cmd[16];
    float        ind_mtx[3][8]; // [row0(a,c,e,scale), row1(b,d,f,0)] per matrix 0..2
    float        creg[4][4];
    float        kreg[4][4];
    uint32_t     has_col0;
} WiiGxDrawCmd;

typedef struct {
    uint32_t phys;
    uint32_t w;
    uint32_t h;
    uint32_t tex_w;
    uint32_t tex_h;
    uint32_t verified_gen;
    uint64_t verified_frame;
    uint64_t src_hash;
    uint32_t src_hlen;
    uint64_t copy_stamp;
    uint32_t copy_stamp_len;
    uint64_t frame_id;
    GLuint   gl_tex;
    uint32_t last_mode0;
    uint32_t byte_sz;
    uint16_t copy_stride;
    uint8_t  copy_fmt;
    uint8_t  copy_intensity;
    uint8_t  copy_half;
    uint8_t  efb_has_alpha;
    uint8_t  is_z;
    uint8_t  valid;
} WiiGxCopyTexEntry;

typedef struct {
    uint32_t phys;
    uint32_t len;
    uint32_t gen;
    uint64_t hash;
    uint32_t snap_off;
    uint32_t snap_len;
    uint8_t  valid;
} WiiGxFrameTexMemo;

typedef struct {
    uint32_t frame_id;
    uint32_t slot_gen;
    uint32_t len;
    uint32_t off;
    uint32_t hash;
} WiiGxTlutSlotCache;

typedef struct {
    uint32_t off;
    uint32_t len;
    uint32_t hash;
} WiiGxTlutRef;

typedef struct {
    uint32_t phys;
    uint32_t len;
    uint32_t gen;
    uint32_t off;
    uint64_t hash;
} WiiGxTexSnapRef;

typedef struct {
    WiiGxDrawCmd* draws;
    uint32_t      count;
    uint32_t      cap;
    WiiGxVertex*  vtx_arena;
    uint32_t      vtx_used;
    uint32_t      vtx_cap;
    uint32_t*     idx_arena;
    uint32_t      idx_used;
    uint32_t      idx_cap;
    uint8_t*      tlut_arena;
    uint32_t      tlut_used;
    uint32_t      tlut_cap;
    WiiGxTlutRef* tlut_refs;
    uint32_t      tlut_ref_cnt;
    uint32_t      tlut_ref_cap;
    int32_t       tlut_hash_tbl[GX_FRAME_TLUT_BUCKETS];
    uint8_t*      tex_snap_arena;
    uint32_t      tex_snap_used;
    uint32_t      tex_snap_cap;
    WiiGxTexSnapRef* tex_snap_refs;
    uint32_t      tex_snap_ref_cnt;
    uint32_t      tex_snap_ref_cap;
    WiiGxFrameTexMemo tex_memo[GX_FRAME_TEX_BUCKETS];
    uint32_t      copy_phys_list[GX_COPY_CACHE_CAP];
    uint16_t      copy_w_list[GX_COPY_CACHE_CAP];
    uint16_t      copy_h_list[GX_COPY_CACHE_CAP];
    uint32_t      copy_bsz_list[GX_COPY_CACHE_CAP];
    uint16_t      copy_stride_list[GX_COPY_CACHE_CAP];
    uint8_t       copy_fmt_list[GX_COPY_CACHE_CAP];
    uint8_t       copy_half_list[GX_COPY_CACHE_CAP];
    uint8_t       copy_z_list[GX_COPY_CACHE_CAP];
    uint32_t      copy_gen_list[GX_COPY_CACHE_CAP];
    uint64_t      copy_hash_list[GX_COPY_CACHE_CAP];
    uint32_t      copy_hlen_list[GX_COPY_CACHE_CAP];
    uint64_t      copy_stamp_list[GX_COPY_CACHE_CAP];
    uint32_t      copy_slen_list[GX_COPY_CACHE_CAP];
    uint32_t      copy_phys_cnt;
    float         clear_r, clear_g, clear_b, clear_a;
    double        clear_z;
    uint16_t      efb_w, efb_h;
    uint16_t      disp_x, disp_y, disp_w, disp_h;
    uint16_t      clear_x, clear_y, clear_w, clear_h;
    uint8_t       clear_cmask, clear_amask, clear_zmask;
    uint8_t       do_clear;
} WiiGxDrawList;

typedef struct {
    uint32_t img3;
    uint32_t img0;
    uint32_t tlut_fmt;
    uint32_t tlut_hash;
    uint64_t data_hash;
    uint64_t verified_frame;
    uint32_t verified_gen;
    uint32_t last_mode0;
    uint32_t w;
    uint32_t h;
    uint32_t last_used;
    GLuint   gl_tex;
    uint8_t  has_mips;
} WiiGxTexCacheEntry;

typedef struct {
    uint32_t req_phys;
    uint32_t cmd;
    int32_t  result;
} WiiIpcReply;

typedef struct {
    uint32_t req_phys;
    uint32_t cmd;
    uint32_t buf_phys;
    uint32_t buf_len;
} WiiBtUrb;

typedef struct {
    uint8_t  data[280];
    uint16_t len;
} WiiBtPacket;

typedef struct {
    uint64_t disc_offset;
    uint32_t length;
    uint32_t path_off;
    uint8_t  logged;
} WiiFstEntry;

typedef enum {
    WII_INPUT_MODE_KEYBOARD    = 0,
    WII_INPUT_MODE_PLAYSTATION = 1,
    WII_INPUT_MODE_XBOX        = 2,
    WII_INPUT_MODE_NINTENDO    = 3
} WiiInputPromptMode;

typedef struct {
    SDL_Keycode key_a;
    SDL_Keycode key_b;
    SDL_Keycode key_x;
    SDL_Keycode key_y;
    SDL_Keycode key_l;
    SDL_Keycode key_r;
    SDL_Keycode key_z;
    SDL_Keycode key_zl;
    SDL_Keycode key_zr;
    SDL_Keycode key_start;
    SDL_Keycode key_plus;
    SDL_Keycode key_minus;
    SDL_Keycode key_home;
    SDL_Keycode key_dpad_up;
    SDL_Keycode key_dpad_down;
    SDL_Keycode key_dpad_left;
    SDL_Keycode key_dpad_right;
    SDL_Keycode key_stick_up;
    SDL_Keycode key_stick_down;
    SDL_Keycode key_stick_left;
    SDL_Keycode key_stick_right;
    SDL_Keycode key_cstick_up;
    SDL_Keycode key_cstick_down;
    SDL_Keycode key_cstick_left;
    SDL_Keycode key_cstick_right;
    float       deadzone;
    float       stick_curve;
    int         rumble;
    int         mouse_ir;
    int         right_stick_ir;
    int         mouse_buttons;
    int         nintendo_face_layout; // 0 = Xbox positional South=A/East=B, 1 = Nintendo physical A=East/B=South
    int         sideways_dpad;        // 1 = rotate Wii Remote D-Pad 90 deg CCW (sideways hold, e.g. FE:RD)
    int         ir_scale_override;    // 0 = Auto (3x-4x HD), 1..4 = forced internal resolution multiplier
    int         shader_mode;          // 0 = Modern PC Remaster, 1 = Crisp HD (FXAA+CAS), 2 = Original Wii
    int         aspect_mode;          // 0 = 16:9 Widescreen, 1 = 4:3 Classic, 2 = Stretch to Window
    int         anisotropy;           // 1..16 (clamped to driver max)
    int         input_transport;      // 0 = Auto (SI GC if active, else WPAD), 1 = Force GC SI, 2 = Force WPAD
    int         hud_prompts;          // 0 = Hidden, 1 = Compact Bottom Bar, 2 = Expanded Control Card
} WiiInputConfig;

typedef struct {
    int initialized;
    int headless;
    int trace;
    int width;
    int height;
    SDL_Window* window;
    SDL_GLContext gl_ctx;
    SDL_AudioDeviceID audio_dev;
    GLuint xfb_tex;
    uint32_t* xfb_rgba;
    uint32_t xfb_w;
    uint32_t xfb_h;

    int16_t audio_ring[AUDIO_RING_SAMPLES];
    uint32_t audio_wr;
    uint32_t audio_rd;

    // Hardware MMIO register banks
    uint16_t vi_regs[64];
    uint16_t pe_sr;
    uint16_t pe_token;
    uint32_t pi_intsr;
    uint32_t pi_intmr;
    uint32_t pi_fifo_base;
    uint32_t pi_fifo_end;
    uint32_t pi_fifo_wp;
    uint16_t cp_cr;
    uint32_t cp_fifo_base;
    uint32_t cp_fifo_end;
    uint32_t cp_fifo_wp;
    uint32_t cp_fifo_rp;
    uint16_t cp_fifo_wp_lo_staged;
    uint8_t  cp_fifo_wp_lo_valid;
    uint32_t cp_regs[256];
    uint32_t dsp_csr;
    uint32_t dsp_mail_to_dsp;
    uint32_t dsp_mail_from_dsp;
    uint8_t  dsp_saw_init_tag;
    uint8_t  dsp_task_active;
    uint32_t ar_dma_mmaddr;
    uint32_t ar_dma_araddr;
    uint32_t ar_dma_cnt;
    uint8_t* aram_mem;
    uint32_t di_sr;
    uint32_t di_cvr;
    uint32_t di_cmd[3];
    uint32_t di_mar;
    uint32_t di_len;
    uint32_t di_cr;
    uint32_t si_regs[64];
    uint32_t exi_regs[3][5];
    uint32_t ai_ctrl;
    uint32_t ai_vol;
    uint32_t ai_scnt;
    uint32_t ai_dma_addr;
    uint32_t ai_dma_len;
    uint16_t ai_dma_ctrl_len;
    uint16_t ai_dma_addr_hi_staged;
    uint8_t  ai_dma_addr_hi_valid;
    uint8_t  ai_dma_fresh;
    uint8_t  audio_unpaused;
    int      audio_freq;
    uint64_t ai_dma_next_tick;
    uint64_t ai_dma_next_tb;
    uint32_t dsp_expect_ax_cl;
    uint8_t  dsp_pending_yield;

    // Hollywood IPC registers (0xCD000000)
    uint32_t ipc_ppcmsg;
    uint32_t ipc_ppcctrl;
    uint32_t ipc_armmsg;
    uint32_t ipc_armctrl;
    uint32_t ppc_irq_flag;
    uint32_t ppc_irq_mask;
    uint32_t ipc_next_fd;
    int32_t  stm_event_fd;
    int32_t  di_fd;
    int32_t  es_fd;
    int32_t  fs_fd;
    int32_t  oh1_fd;
    uint32_t ipc_log_count;
    uint32_t bt_log_count;
    uint32_t di_log_count;
    uint32_t holly_gpio;

    WiiIpcReply ipc_reply_q[IPC_REPLY_QUEUE_CAP];
    uint32_t ipc_reply_rd;
    uint32_t ipc_reply_wr;

    WiiBtUrb bt_intr_urbs[BT_URB_CAP];
    uint32_t bt_intr_rd;
    uint32_t bt_intr_wr;
    WiiBtUrb bt_bulk_urbs[BT_URB_CAP];
    uint32_t bt_bulk_rd;
    uint32_t bt_bulk_wr;
    WiiBtPacket bt_hci_events[BT_EVT_CAP];
    uint32_t bt_ev_rd;
    uint32_t bt_ev_wr;
    WiiBtPacket bt_acl_in[BT_EVT_CAP];
    uint32_t bt_acl_rd;
    uint32_t bt_acl_wr;
    uint8_t  bt_event_filter_mask[8];
    uint8_t  bt_wiimote_conn_sent;
    uint8_t  bt_wiimote_connected;
    uint16_t bt_wiimote_handle;
    uint16_t bt_hid_ctrl_dcid;
    uint16_t bt_hid_ctrl_scid;
    uint16_t bt_hid_intr_dcid;
    uint16_t bt_hid_intr_scid;
    uint8_t  bt_l2cap_next_id;
    uint8_t  bt_l2cap_phase; // remote-initiated HID: 0 idle,1 ctrl-conn,2 ctrl-cfg,3 intr-conn,4 intr-cfg,5 open
    uint16_t bt_l2cap_defer;
    uint8_t  bt_report_mode;

    // Host-backed virtual NAND (/dev/fs + /dev/es)
    char     nand_root[1024];
    uint8_t  sysconf_blob[16384];
    uint8_t  setting_txt_blob[256];
    uint32_t setting_txt_len;
    uint8_t  fd_in_use[64];
    uint8_t  fd_kind[64];
    uint32_t fd_pos[64];
    FILE*    fd_files[64];
    uint32_t fd_mode[64];
    char     fd_paths[64][128];

    // DVD / FST backing store for /dev/di + DVDOpen logging
    char data_files_dir[1024];
    WiiFstEntry* fst_entries;
    uint32_t fst_count;
    char* fst_path_pool;
    size_t fst_pool_len;
    uint8_t* fst_blob;
    uint32_t fst_blob_len;
    uint64_t fst_disc_off;
    FILE*    dvd_cache_fp;
    int32_t  dvd_cache_idx;

    // Multi-controller state (GameCube PAD, Wii Remote WPAD, Classic Controller)
    WiiInputConfig input_cfg;
    SDL_GameController* controllers[MAX_CONTROLLERS];
    SDL_JoystickID      controller_ids[MAX_CONTROLLERS];
    SDL_Joystick*       joysticks[MAX_CONTROLLERS];
    SDL_JoystickID      joystick_ids[MAX_CONTROLLERS];
    uint32_t joy_pad_buttons;
    uint32_t joy_wpad_buttons;
    uint32_t joy_classic_buttons;
    uint8_t  joy_hat_state;
    uint32_t kb_pad_buttons;
    uint32_t kb_wpad_buttons;
    uint32_t kb_classic_buttons;
    int8_t   kb_stick_x;
    int8_t   kb_stick_y;
    int      kb_stick_mask; // bit0=L, bit1=R, bit2=D, bit3=U
    int8_t   kb_cstick_x;
    int8_t   kb_cstick_y;
    int      kb_cstick_mask; // bit0=L, bit1=R, bit2=D, bit3=U
    uint32_t latch_pad0;
    uint32_t latch_wpad0;
    uint32_t latch_classic0;
    uint32_t latch_until_ms;
    uint8_t  stick_dpad_dir[MAX_CONTROLLERS]; // bit0=L, bit1=R, bit2=D, bit3=U (hysteresis state)
    uint8_t  rumble_active;
    uint32_t rumble_last_ms;
    uint8_t  si_pad_active;
    uint8_t  si_pad_logged;
    int      controller_prompt_mode[MAX_CONTROLLERS];
    char     controller_short_tag[MAX_CONTROLLERS][16];
    int      active_input_mode;
    char     active_input_tag[16];
    uint32_t input_mode_changed_ms;
    int      hud_prompts_mode;
    uint32_t mouse_pad_buttons;
    uint32_t mouse_wpad_buttons;
    float    mouse_ir_x;
    float    mouse_ir_y;
    int      mouse_ir_active;

    uint32_t pad_buttons[MAX_CONTROLLERS];
    uint32_t wpad_buttons[MAX_CONTROLLERS];
    uint32_t classic_buttons[MAX_CONTROLLERS];
    int8_t   pad_stick_x[MAX_CONTROLLERS];
    int8_t   pad_stick_y[MAX_CONTROLLERS];
    int8_t   pad_cstick_x[MAX_CONTROLLERS];
    int8_t   pad_cstick_y[MAX_CONTROLLERS];
    uint8_t  pad_trig_l[MAX_CONTROLLERS];
    uint8_t  pad_trig_r[MAX_CONTROLLERS];
    float    wpad_ir_x[MAX_CONTROLLERS];
    float    wpad_ir_y[MAX_CONTROLLERS];
    int      wpad_ir_valid[MAX_CONTROLLERS];

    // GX FIFO state
    uint64_t gx_draw_calls;
    uint64_t gx_begin_calls;
    uint64_t gx_fifo_bytes;
    uint8_t  gx_fifo_buf[4096];
    uint32_t gx_fifo_pos;
    uint8_t* gx_vtx_buf;
    uint32_t gx_vtx_cap;
    uint32_t gx_vtx_need;
    uint32_t gx_vtx_got;
    uint8_t  gx_prim_cmd;
    uint16_t gx_prim_cnt;
    uint32_t gx_prim_stride;
    uint8_t  gx_xf_active;
    uint16_t gx_xf_addr;
    uint32_t gx_xf_words_left;
    uint32_t gx_xf_word_pos;
    uint8_t  gx_xf_word_buf[4];
    uint32_t bp_regs[256];
    uint32_t bp_mask;
    uint16_t bp_su_written;
    uint8_t  bp_tex_mode1_written;
    uint8_t  bp_tex_img1_written;
    struct {
        uint16_t tmem_even;
        uint16_t tmem_odd;
        uint16_t blk_cnt;
        uint32_t img3;
        uint8_t  preload_type;
        uint8_t  backed;
        uint8_t  valid;
    } gx_tmem_preloads[GX_PRELOAD_CACHE_CAP];
    uint32_t gx_tmem_preload_wr;
    uint8_t  gx_preload_tmem[1048576];
    uint64_t gx_copy_stamp_seq;
    uint32_t dl_rec_count;
    uint32_t dl_call_count;
    uint32_t xf_mem[4352]; // 0x0000..0x0FFF matrix/light mem, 0x1000..0x10FF XF regs
    uint8_t  gx_tmem[1048576];
    uint32_t gx_tmem_gen;
    uint32_t gx_tmem_slot_gen[1024];
    WiiGxTlutSlotCache gx_tlut_slot_cache[1024];
    uint32_t gx_tex_gen;
    uint32_t gx_staging_frame_id;
    uint8_t  gx_tex_dirty_pending;
    uint8_t  gx_state_dirty;
    int32_t  gx_tev_creg[4][4];
    uint8_t  gx_tev_kreg[4][4];
    WiiGxDrawList gx_staging;
    WiiGxDrawList gx_present;
    uint8_t  gx_has_present;
    WiiGxTexCacheEntry gx_tex_cache[GX_TEX_CACHE_CAP];
    int32_t            gx_tex_hash[GX_TEX_HASH_BUCKETS];
    WiiGxCopyTexEntry  gx_copy_cache[GX_COPY_CACHE_CAP];
    uint32_t           gx_tex_lru_tick;
    uint32_t*          gx_decode_buf;
    uint32_t           gx_decode_cap;
    GLuint             gx_vbo;
    GLuint             gx_ebo;
    uint32_t           gx_vbo_cap;
    GLuint   gx_shader_prog;
    GLuint   gx_post_prog;
    GLuint   gx_white_tex;
    GLuint   gx_efb_fbo;
    GLuint   gx_efb_color_tex;
    GLuint   gx_efb_depth_tex;
    int      gx_efb_fbo_w;
    int      gx_efb_fbo_h;
    uint8_t  gx_efb_has_content;
    uint8_t  gx_present_dirty;
    int      gx_shader_ready;
    int      gx_post_ready;
    int      gfx_ir_scale_override; // 0 = Auto (3x-4x), 1..4 = forced
    int      gfx_shader_mode;       // 0 = Modern PC, 1 = Crisp HD, 2 = Original Wii
    int      gfx_aspect_mode;       // 0 = 16:9, 1 = 4:3, 2 = Stretch
    int      gfx_anisotropy;        // 1..16
    int      gfx_fullscreen;
    float    gx_max_aniso;
    uint32_t gx_max_tex_size;
    int      present_vp_x;
    int      present_vp_y;
    int      present_vp_w;
    int      present_vp_h;
    int      no_pace;
    GLint    u_num_tev, u_num_ind;
    GLint    u_tex_flip, u_tex_w, u_tex_h, u_tex_rect, u_su_size;
    GLint    u_tc_abcd, u_tc_op, u_ta_abcd, u_ta_op;
    GLint    u_t_scale, u_t_info, u_t_ext, u_t_ind, u_t_ind2;
    GLint    u_ind_tex, u_ind_mtx, u_swap_tab, u_creg, u_kreg;
    GLint    u_alpha_test, u_alpha_ref, u_const_alpha;
    GLint    u_post_tex, u_post_texel, u_post_bounds, u_post_params;
    uint32_t clear_rgba;
    uint8_t  screenshot_done;

    uint64_t frame_count;
    uint64_t present_count;
    uint64_t perf_freq;
    uint64_t tb_last_perf;
    uint64_t tb_rem;
    uint64_t next_frame_tick;
    uint64_t next_vi_tick;
    uint64_t next_vi_tb;
    uint64_t last_copy_disp_tick;
    uint64_t fps_window_start_tick;
    uint64_t fps_window_frames;
    double   measured_fps;
    uint32_t last_tick_ms;
    uint32_t last_poll_ms;
    uint32_t bt_last_wpad_btn0;
    char base_title[128];

    // Targeted runtime diagnostics (rate-limited, low overhead)
    uint64_t diag_tex_hits;
    uint64_t diag_tex_misses;
    uint64_t diag_tex_copy_hits;
    uint64_t diag_tex_fails;
    uint64_t diag_tex_invals;
    uint64_t diag_tlut_loads;
    uint64_t diag_tlut_overwrites;
    uint64_t diag_dvd_reads;
    uint64_t diag_dvd_fails;
    uint64_t diag_render_ticks;
    uint64_t diag_decode_ticks;
    uint64_t diag_queue_ticks;
    uint64_t diag_window_frames;
    uint64_t diag_window_start_tick;
    uint32_t diag_frame_tlut_mask[32]; // 1024-bit bitmap of TLUT 512B slots referenced in current staging frame
    uint32_t diag_tex_fmt_counts[16];
    uint64_t diag_gl_draws;
    uint64_t diag_ax_calls;
    uint64_t diag_ax_voices_max;
    int32_t  diag_ax_peak;
    int32_t  diag_ai_peak;
    uint64_t diag_ai_pushes;
    uint64_t diag_ai_nz;
    uint64_t diag_ai_drops;
    uint64_t diag_ai_underruns;
    uint32_t diag_ai_q_min;
    uint64_t diag_ai_rms_sum;
    uint64_t diag_ai_rms_cnt;
    uint32_t diag_ax_out_addr;
    uint32_t diag_ai_dma_addr;
    uint32_t diag_ax_unk_op;
    uint64_t diag_midframe_invals;
    uint64_t diag_bp_tex_invals;
    uint64_t diag_tex_gen_bumps;
    uint64_t diag_tex_snaps;
    uint64_t diag_copy_execs;
    uint64_t diag_copy_z_execs;
    uint64_t diag_q_coalesced;
    uint64_t diag_ai_dups;
    uint64_t diag_ai_prev_hash;
    uint64_t diag_ax_src_voices;
    uint64_t diag_ax_flt_voices;
    uint64_t diag_ax_sfx_voices;
    int32_t  diag_ax_sfx_peak;
    uint8_t  diag_ax_sfx_snap_valid;
    uint16_t diag_ax_sfx_fmt;
    uint16_t diag_ax_sfx_src;
    uint16_t diag_ax_sfx_loop;
    uint32_t diag_ax_sfx_cur;
    uint32_t diag_ax_sfx_end;
    uint32_t diag_ax_sfx_ratio;
    uint32_t diag_ax_sfx_mctrl;
    uint16_t diag_ax_sfx_vl;
    uint16_t diag_ax_sfx_vr;
    uint16_t diag_ax_sfx_ve;
    int16_t  diag_ax_sfx_ved;
    uint16_t diag_ax_sfx_lpf;
    uint16_t diag_ax_sfx_bq;

    // QoL: Save states, Gecko cheats, Mod loader & Tabbed Overlay Menu
    char            savestates_dir[1280];
    char            cheats_dir[1280];
    char            mods_dir[1280];
    char            qol_base_dir[1200];
    WiiSaveSlotInfo save_slots[WII_MAX_SAVE_SLOTS];
    int             active_save_slot; // 1..8
    int             pending_save_slot;
    int             pending_load_slot;
    uint64_t        autosave_gx_target;
    uint64_t        autoload_gx_target;
    uint8_t         autosave_done;
    uint8_t         autoload_done;

    WiiCheatEntry   cheats[WII_MAX_CHEATS];
    int             cheat_count;
    uint8_t         turbo_active;

    WiiModEntry     mods[WII_MAX_MODS];
    int             mod_count;

    int             menu_open;
    int             menu_tab;       // 0=SAVES, 1=CHEATS, 2=MODS, 3=SYSTEM
    int             menu_sel;
    int             menu_scroll;
    int             menu_sub_act;   // SAVES tab: 0=LOAD, 1=SAVE, 2=DEL
    uint8_t         menu_combo_latch;

    char            toast_msg[96];
    uint32_t        toast_until_ms;
} WiiHwState;

static WiiHwState g_hw;
static uint32_t compute_pi_intsr(void);
void wii_hw_invalidate_copy_cache_range(uint32_t dst_phys, uint32_t len);
static uint64_t gx_sample_hash64(const uint8_t* p, uint32_t len);
static void gx_init_gl(void);
static void gx_shutdown_gl(void);
static void gx_reset_draw_list(WiiGxDrawList* list);
static void gx_render_frame(CPUState* cpu);
static void gx_maybe_save_screenshot(int win_w, int win_h);

static void wii_ai_close_device(void) {
    if (g_hw.audio_dev != 0) {
        SDL_ClearQueuedAudio(g_hw.audio_dev);
        SDL_CloseAudioDevice(g_hw.audio_dev);
        g_hw.audio_dev = 0;
    }
    g_hw.audio_freq = 0;
    g_hw.audio_unpaused = 0u;
    g_hw.audio_rd = 0;
    g_hw.audio_wr = 0;
}

static void wii_ai_ensure_rate(void) {
    if (g_hw.headless || !g_hw.window) return;
    if ((g_hw.ai_dma_ctrl_len & 0x8000u) == 0u) return;
    int target_hz = ((g_hw.ai_ctrl & 0x40u) != 0u) ? 32000 : 48000;
    if (g_hw.audio_dev != 0 && g_hw.audio_freq == target_hz) return;
    if (g_hw.audio_dev != 0) {
        wii_ai_close_device();
    }
    SDL_AudioSpec want, have;
    SDL_zero(want);
    want.freq = target_hz;
    want.format = AUDIO_S16SYS; // Native host-endian 16-bit signed PCM (manually byte-swapped from Wii BE)
    want.channels = 2;
    want.samples = 256;         // ~8ms at 32kHz (1024B) so PipeWire/PulseAudio pulls stay smooth and low-latency
    want.callback = NULL;       // Push converted Little-Endian PCM via SDL_QueueAudio
    g_hw.audio_dev = SDL_OpenAudioDevice(NULL, 0, &want, &have, 0);
    if (g_hw.audio_dev) {
        g_hw.audio_freq = target_hz;
        g_hw.audio_unpaused = 0u;
        SDL_PauseAudioDevice(g_hw.audio_dev, 1); // Keep paused until first valid non-zero DMA buffer is queued
        static int s_aud_open_log = 0;
        if (s_aud_open_log < 4) {
            ++s_aud_open_log;
            fprintf(stderr, "[AI] Opened SDL audio driver='%s' want=%dHz have=%dHz ch=%u fmt=0x%04X samples=%u\n",
                    SDL_GetCurrentAudioDriver() ? SDL_GetCurrentAudioDriver() : "none",
                    target_hz, have.freq, (unsigned)have.channels, (unsigned)have.format, (unsigned)have.samples);
        }
    } else {
        fprintf(stderr, "[AI] SDL_OpenAudioDevice failed: %s\n", SDL_GetError());
    }
}

static void wii_ai_queue_dma_buffer(CPUState* cpu) {
    if (!cpu || g_hw.headless || !g_hw.window || !g_hw.ai_dma_fresh) return;
    if ((g_hw.ai_dma_ctrl_len & 0x8000u) == 0u || g_hw.ai_dma_addr == 0u) {
        g_hw.ai_dma_fresh = 0u;
        return;
    }
    uint32_t bytes = (uint32_t)(g_hw.ai_dma_ctrl_len & 0x7FFFu) * 32u;
    g_hw.ai_dma_len = bytes;
    if (bytes == 0u) return;
    g_hw.ai_dma_fresh = 0u;
    uint32_t hz = ((g_hw.ai_ctrl & 0x40u) != 0u) ? 32000u : 48000u;
    if (bytes > 65536u) bytes = 65536u;
    const uint16_t* pcm_be = (const uint16_t*)wii_translate_ptr(
        cpu, 0x80000000u | (g_hw.ai_dma_addr & 0x3FFFFFE0u), bytes);
    if (!pcm_be) return;
    int16_t pcm_le[2048];
    uint32_t total_samples = bytes / 2u;
    int has_nonzero = 0;
    int32_t buf_peak = 0;
    uint64_t sq_sum = 0ULL;
    for (uint32_t i = 0; i < total_samples; ++i) {
        uint16_t raw = pcm_be[i];
        if (raw != 0u) {
            has_nonzero = 1;
            int16_t sv = (int16_t)__builtin_bswap16(raw);
            int32_t av = sv < 0 ? -(int32_t)sv : (int32_t)sv;
            if (av > buf_peak) buf_peak = av;
            sq_sum += (uint64_t)((int64_t)sv * (int64_t)sv);
        }
    }
    g_hw.diag_ai_dma_addr = g_hw.ai_dma_addr;
    if (buf_peak > g_hw.diag_ai_peak) g_hw.diag_ai_peak = buf_peak;
    if (has_nonzero) {
        ++g_hw.diag_ai_nz;
        g_hw.diag_ai_rms_sum += (uint64_t)sqrt((double)sq_sum / (double)(total_samples > 0u ? total_samples : 1u));
        ++g_hw.diag_ai_rms_cnt;
    } else if (g_hw.audio_unpaused) {
        static uint32_t s_ai_zero_logs = 0u;
        if (s_ai_zero_logs < 8u) {
            ++s_ai_zero_logs;
            fprintf(stderr, "[AI-ZERO #%u] addr=0x%08X ax_out=0x%08X bytes=%u q=%u\n",
                    s_ai_zero_logs, g_hw.ai_dma_addr, g_hw.diag_ax_out_addr, bytes,
                    g_hw.audio_dev ? (unsigned)SDL_GetQueuedAudioSize(g_hw.audio_dev) : 0u);
        }
    }
    static uint32_t s_ai_log = 0u;
    if (s_ai_log < 4u) {
        ++s_ai_log;
        int16_t s0 = total_samples > 0u ? (int16_t)__builtin_bswap16(pcm_be[0]) : 0;
        int16_t s1 = total_samples > 1u ? (int16_t)__builtin_bswap16(pcm_be[1]) : 0;
        int16_t s2 = total_samples > 2u ? (int16_t)__builtin_bswap16(pcm_be[2]) : 0;
        int16_t s3 = total_samples > 3u ? (int16_t)__builtin_bswap16(pcm_be[3]) : 0;
        fprintf(stderr, "[AI] DMA #%u addr=0x%08X ctrl=0x%04X bytes=%u hz=%u nz=%d samples=[%d,%d,%d,%d]\n",
                s_ai_log, g_hw.ai_dma_addr, g_hw.ai_dma_ctrl_len, bytes, hz, has_nonzero, s0, s1, s2, s3);
    }
    if (!g_hw.audio_unpaused && !has_nonzero) return;
    wii_ai_ensure_rate();
    if (!g_hw.audio_dev) return;
    uint32_t max_q = (uint32_t)((hz * 4u) / 6u); // ~166ms cap
    uint32_t cur_q = SDL_GetQueuedAudioSize(g_hw.audio_dev);
    if (g_hw.audio_unpaused) {
        if (g_hw.diag_ai_q_min == 0xFFFFFFFFu || cur_q < g_hw.diag_ai_q_min) g_hw.diag_ai_q_min = cur_q;
        if (cur_q < 1024u) ++g_hw.diag_ai_underruns;
    }
    if (cur_q >= max_q) {
        ++g_hw.diag_ai_drops;
        return;
    }
    ++g_hw.diag_ai_pushes;
    if (!g_hw.audio_unpaused && has_nonzero) {
        // Pre-roll ~48ms of silence (6144B @ 32kHz, 9216B @ 48kHz) so PipeWire/SDL callbacks never starve
        static const int16_t kZeroPad[4608] = { 0 };
        uint32_t pad_bytes = (uint32_t)(((hz * 48u) / 1000u) * 4u);
        if (pad_bytes > sizeof(kZeroPad)) pad_bytes = (uint32_t)sizeof(kZeroPad);
        SDL_QueueAudio(g_hw.audio_dev, kZeroPad, pad_bytes);
    }
    uint64_t cur_ai_hash = gx_sample_hash64((const uint8_t*)pcm_be, bytes);
    if (has_nonzero && cur_ai_hash == g_hw.diag_ai_prev_hash) {
        ++g_hw.diag_ai_dups;
    }
    g_hw.diag_ai_prev_hash = cur_ai_hash;
    uint32_t offset = 0u;
    while (offset < total_samples) {
        uint32_t chunk = total_samples - offset;
        if (chunk > 2048u) chunk = 2048u;
        for (uint32_t i = 0; i < chunk; ++i) {
            uint16_t raw = pcm_be[offset + i];
            pcm_le[i] = (int16_t)__builtin_bswap16(raw);
        }
        SDL_QueueAudio(g_hw.audio_dev, pcm_le, chunk * 2u);
        offset += chunk;
    }
    if (!g_hw.audio_unpaused && has_nonzero) {
        g_hw.audio_unpaused = 1u;
        SDL_PauseAudioDevice(g_hw.audio_dev, 0);
        fprintf(stderr, "[AI] Audio unpaused via DMA (hz=%u, bytes=%u, first_sample=%d)\n",
                hz, bytes, (int)pcm_le[0]);
    }
}

void wii_ai_push_samples(const int16_t* stereo_pcm, size_t frame_count) {
    if (!stereo_pcm || frame_count == 0 || g_hw.headless || !g_hw.window) return;
    if ((g_hw.ai_dma_ctrl_len & 0x8000u) == 0u) return;
    if (!g_hw.audio_unpaused) {
        int has_nonzero = 0;
        for (size_t i = 0; i < frame_count * 2u; ++i) {
            if (stereo_pcm[i] != 0) { has_nonzero = 1; break; }
        }
        if (!has_nonzero) return;
        wii_ai_ensure_rate();
        if (!g_hw.audio_dev) return;
        uint32_t max_q = (uint32_t)((g_hw.audio_freq > 0 ? g_hw.audio_freq : 32000) * 4 / 8); // ~125ms cap
        if (SDL_GetQueuedAudioSize(g_hw.audio_dev) >= max_q) return;
        SDL_QueueAudio(g_hw.audio_dev, stereo_pcm, (Uint32)(frame_count * 4u));
        g_hw.audio_unpaused = 1u;
        SDL_PauseAudioDevice(g_hw.audio_dev, 0);
        fprintf(stderr, "[AI] Audio unpaused via push (hz=%d, frames=%zu, first_sample=%d)\n",
                g_hw.audio_freq, frame_count, (int)stereo_pcm[0]);
        return;
    }
    if (!g_hw.audio_dev) return;
    uint32_t max_q = (uint32_t)((g_hw.audio_freq > 0 ? g_hw.audio_freq : 32000) * 4 / 8); // ~125ms cap
    if (SDL_GetQueuedAudioSize(g_hw.audio_dev) >= max_q) return;
    SDL_QueueAudio(g_hw.audio_dev, stereo_pcm, (Uint32)(frame_count * 4u));
}

static void init_default_input_config(WiiInputConfig* cfg) {
    cfg->key_a = SDLK_z;
    cfg->key_b = SDLK_x;
    cfg->key_x = SDLK_c;
    cfg->key_y = SDLK_v;
    cfg->key_l = SDLK_q;
    cfg->key_r = SDLK_e;
    cfg->key_z = SDLK_r;
    cfg->key_zl = SDLK_TAB;
    cfg->key_zr = SDLK_f;
    cfg->key_start = SDLK_RETURN;
    cfg->key_plus = SDLK_EQUALS;
    cfg->key_minus = SDLK_MINUS;
    cfg->key_home = SDLK_h;
    cfg->key_dpad_up = SDLK_UP;
    cfg->key_dpad_down = SDLK_DOWN;
    cfg->key_dpad_left = SDLK_LEFT;
    cfg->key_dpad_right = SDLK_RIGHT;
    cfg->key_stick_up = SDLK_w;
    cfg->key_stick_down = SDLK_s;
    cfg->key_stick_left = SDLK_a;
    cfg->key_stick_right = SDLK_d;
    cfg->key_cstick_up = SDLK_i;
    cfg->key_cstick_down = SDLK_k;
    cfg->key_cstick_left = SDLK_j;
    cfg->key_cstick_right = SDLK_l;
    cfg->deadzone = 0.14f;
    cfg->stick_curve = 1.20f;
    cfg->rumble = 1;
    cfg->mouse_ir = 1;
    cfg->right_stick_ir = 1;
    cfg->mouse_buttons = 1;
    cfg->nintendo_face_layout = 0;
    cfg->sideways_dpad = 1;
    cfg->ir_scale_override = 0;
    cfg->shader_mode = 0;
    cfg->aspect_mode = 0;
    cfg->anisotropy = 16;
    cfg->input_transport = 0;
    cfg->hud_prompts = 1;
}

static char* trim_inplace(char* s) {
    while (*s && isspace((unsigned char)*s)) ++s;
    size_t n = strlen(s);
    while (n > 0 && isspace((unsigned char)s[n - 1])) s[--n] = '\0';
    return s;
}

static void lowercase_inplace(char* s) {
    for (; *s; ++s) *s = (char)tolower((unsigned char)*s);
}

static SDL_Keycode parse_sdl_key(const char* name, SDL_Keycode fallback) {
    if (!name || !*name) return fallback;
    if (SDL_strcasecmp(name, "enter") == 0) return SDLK_RETURN;
    if (SDL_strcasecmp(name, "esc") == 0) return SDLK_ESCAPE;
    SDL_Keycode kc = SDL_GetKeyFromName(name);
    return (kc != SDLK_UNKNOWN) ? kc : fallback;
}

static int parse_ini_bool(const char* val, int fallback) {
    if (!val || !*val) return fallback;
    if (SDL_strcasecmp(val, "1") == 0 || SDL_strcasecmp(val, "true") == 0 ||
        SDL_strcasecmp(val, "yes") == 0 || SDL_strcasecmp(val, "on") == 0) return 1;
    if (SDL_strcasecmp(val, "0") == 0 || SDL_strcasecmp(val, "false") == 0 ||
        SDL_strcasecmp(val, "no") == 0 || SDL_strcasecmp(val, "off") == 0) return 0;
    return fallback;
}

int wii_hw_load_controls_ini(const char* path) {
    if (!path || !*path) return 0;
    FILE* f = fopen(path, "r");
    if (!f) return 0;
    char line[256];
    WiiInputConfig* cfg = &g_hw.input_cfg;
    while (fgets(line, sizeof(line), f) != NULL) {
        char* hash = strpbrk(line, "#;");
        if (hash) *hash = '\0';
        char* s = trim_inplace(line);
        if (*s == '\0' || *s == '[') continue;
        char* eq = strchr(s, '=');
        if (!eq) continue;
        *eq = '\0';
        char* k = trim_inplace(s);
        char* v = trim_inplace(eq + 1);
        lowercase_inplace(k);

        struct { const char* name; SDL_Keycode* target; } key_map[] = {
            {"key_a", &cfg->key_a}, {"key_b", &cfg->key_b},
            {"key_x", &cfg->key_x}, {"key_y", &cfg->key_y},
            {"key_l", &cfg->key_l}, {"key_r", &cfg->key_r},
            {"key_z", &cfg->key_z}, {"key_zl", &cfg->key_zl}, {"key_zr", &cfg->key_zr},
            {"key_start", &cfg->key_start}, {"key_plus", &cfg->key_plus},
            {"key_minus", &cfg->key_minus}, {"key_home", &cfg->key_home},
            {"key_dpad_up", &cfg->key_dpad_up}, {"key_dpad_down", &cfg->key_dpad_down},
            {"key_dpad_left", &cfg->key_dpad_left}, {"key_dpad_right", &cfg->key_dpad_right},
            {"key_stick_up", &cfg->key_stick_up}, {"key_stick_down", &cfg->key_stick_down},
            {"key_stick_left", &cfg->key_stick_left}, {"key_stick_right", &cfg->key_stick_right},
            {"key_cstick_up", &cfg->key_cstick_up}, {"key_cstick_down", &cfg->key_cstick_down},
            {"key_cstick_left", &cfg->key_cstick_left}, {"key_cstick_right", &cfg->key_cstick_right},
        };
        int matched = 0;
        for (size_t i = 0; i < sizeof(key_map) / sizeof(key_map[0]); ++i) {
            if (strcmp(k, key_map[i].name) == 0) {
                *key_map[i].target = parse_sdl_key(v, *key_map[i].target);
                matched = 1;
                break;
            }
        }
        if (matched) continue;
        if (strcmp(k, "deadzone") == 0) {
            float dz = (float)atof(v);
            if (dz >= 0.0f && dz <= 0.85f) cfg->deadzone = dz;
        } else if (strcmp(k, "stick_curve") == 0) {
            float sc = (float)atof(v);
            if (sc >= 0.5f && sc <= 3.0f) cfg->stick_curve = sc;
        } else if (strcmp(k, "rumble") == 0) {
            cfg->rumble = parse_ini_bool(v, cfg->rumble);
        } else if (strcmp(k, "mouse_ir") == 0) {
            cfg->mouse_ir = parse_ini_bool(v, cfg->mouse_ir);
        } else if (strcmp(k, "right_stick_ir") == 0) {
            cfg->right_stick_ir = parse_ini_bool(v, cfg->right_stick_ir);
        } else if (strcmp(k, "mouse_buttons") == 0) {
            cfg->mouse_buttons = parse_ini_bool(v, cfg->mouse_buttons);
        } else if (strcmp(k, "button_layout") == 0) {
            cfg->nintendo_face_layout = (SDL_strcasecmp(v, "nintendo") == 0) ? 1 : 0;
        } else if (strcmp(k, "sideways_dpad") == 0) {
            cfg->sideways_dpad = parse_ini_bool(v, cfg->sideways_dpad);
        } else if (strcmp(k, "ir_scale") == 0) {
            int irs = atoi(v);
            if (irs >= 0 && irs <= 4) cfg->ir_scale_override = irs;
        } else if (strcmp(k, "shader_mode") == 0) {
            if (SDL_strcasecmp(v, "modern") == 0 || strcmp(v, "0") == 0) cfg->shader_mode = 0;
            else if (SDL_strcasecmp(v, "crisp") == 0 || SDL_strcasecmp(v, "hd") == 0 || strcmp(v, "1") == 0) cfg->shader_mode = 1;
            else if (SDL_strcasecmp(v, "original") == 0 || SDL_strcasecmp(v, "wii") == 0 || strcmp(v, "2") == 0) cfg->shader_mode = 2;
        } else if (strcmp(k, "aspect_mode") == 0) {
            if (SDL_strcasecmp(v, "16:9") == 0 || SDL_strcasecmp(v, "wide") == 0 || strcmp(v, "0") == 0) cfg->aspect_mode = 0;
            else if (SDL_strcasecmp(v, "4:3") == 0 || SDL_strcasecmp(v, "classic") == 0 || strcmp(v, "1") == 0) cfg->aspect_mode = 1;
            else if (SDL_strcasecmp(v, "stretch") == 0 || strcmp(v, "2") == 0) cfg->aspect_mode = 2;
        } else if (strcmp(k, "anisotropy") == 0) {
            int an = atoi(v);
            if (an >= 1 && an <= 16) cfg->anisotropy = an;
        } else if (strcmp(k, "input_transport") == 0) {
            if (SDL_strcasecmp(v, "auto") == 0 || strcmp(v, "0") == 0) cfg->input_transport = 0;
            else if (SDL_strcasecmp(v, "gc") == 0 || SDL_strcasecmp(v, "si") == 0 || strcmp(v, "1") == 0) cfg->input_transport = 1;
            else if (SDL_strcasecmp(v, "wpad") == 0 || SDL_strcasecmp(v, "wiimote") == 0 || strcmp(v, "2") == 0) cfg->input_transport = 2;
        } else if (strcmp(k, "hud_prompts") == 0) {
            int hp = atoi(v);
            if (hp >= 0 && hp <= 2) cfg->hud_prompts = hp;
        }
    }
    fclose(f);
    fprintf(stderr, "[Input] Loaded controls config: %s\n", path);
    return 1;
}

static int str_contains_ci(const char* hay, const char* needle) {
    if (!hay || !needle || !*needle) return 0;
    size_t nlen = strlen(needle);
    for (const char* p = hay; *p; ++p) {
        size_t i = 0;
        while (i < nlen && p[i] && tolower((unsigned char)p[i]) == tolower((unsigned char)needle[i])) {
            ++i;
        }
        if (i == nlen) return 1;
    }
    return 0;
}

static int is_managed_game_controller_id(SDL_JoystickID jid) {
    for (int i = 0; i < MAX_CONTROLLERS; ++i) {
        if (g_hw.controllers[i] && g_hw.controller_ids[i] == jid) return 1;
    }
    return 0;
}

static void hw_set_controller_rumble(int on) {
    if (!g_hw.input_cfg.rumble || g_hw.headless) return;
    uint32_t now_ms = SDL_GetTicks();
    if (on) {
        if (g_hw.rumble_active && (uint32_t)(now_ms - g_hw.rumble_last_ms) < 100u) return;
        g_hw.rumble_active = 1u;
        g_hw.rumble_last_ms = now_ms;
        for (int i = 0; i < MAX_CONTROLLERS; ++i) {
            if (g_hw.controllers[i] && SDL_GameControllerGetAttached(g_hw.controllers[i])) {
                SDL_GameControllerRumble(g_hw.controllers[i], 0x6000u, 0x9000u, 160u);
            }
        }
    } else if (g_hw.rumble_active) {
        g_hw.rumble_active = 0u;
        g_hw.rumble_last_ms = now_ms;
        for (int i = 0; i < MAX_CONTROLLERS; ++i) {
            if (g_hw.controllers[i] && SDL_GameControllerGetAttached(g_hw.controllers[i])) {
                SDL_GameControllerRumble(g_hw.controllers[i], 0u, 0u, 0u);
            }
        }
    }
}

static int detect_controller_prompt_mode(SDL_GameController* gc, const char* name,
                                         char* out_tag, size_t tag_sz) {
    int mode = WII_INPUT_MODE_XBOX;
    const char* tag = "XBOX";
#if SDL_VERSION_ATLEAST(2, 0, 12)
    if (gc) {
        SDL_GameControllerType ct = SDL_GameControllerGetType(gc);
        switch (ct) {
#if SDL_VERSION_ATLEAST(2, 0, 14)
            case SDL_CONTROLLER_TYPE_PS5:
                mode = WII_INPUT_MODE_PLAYSTATION; tag = "PS5"; break;
#endif
            case SDL_CONTROLLER_TYPE_PS4:
                mode = WII_INPUT_MODE_PLAYSTATION; tag = "PS4"; break;
            case SDL_CONTROLLER_TYPE_PS3:
                mode = WII_INPUT_MODE_PLAYSTATION; tag = "PS3"; break;
            case SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_PRO:
#if SDL_VERSION_ATLEAST(2, 0, 20)
            case SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_JOYCON_LEFT:
            case SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT:
            case SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_JOYCON_PAIR:
#endif
                mode = WII_INPUT_MODE_NINTENDO; tag = "NSW"; break;
            case SDL_CONTROLLER_TYPE_XBOX360:
            case SDL_CONTROLLER_TYPE_XBOXONE:
                mode = WII_INPUT_MODE_XBOX; tag = "XBOX"; break;
            default:
                break;
        }
    }
#endif
    if (mode == WII_INPUT_MODE_XBOX && name && *name) {
        if (str_contains_ci(name, "dualsense") || str_contains_ci(name, "ps5")) {
            mode = WII_INPUT_MODE_PLAYSTATION; tag = "PS5";
        } else if (str_contains_ci(name, "dualshock") || str_contains_ci(name, "ps4") ||
                   str_contains_ci(name, "playstation") || str_contains_ci(name, "sony")) {
            mode = WII_INPUT_MODE_PLAYSTATION; tag = "PS4";
        } else if (str_contains_ci(name, "ps3")) {
            mode = WII_INPUT_MODE_PLAYSTATION; tag = "PS3";
        } else if (str_contains_ci(name, "nintendo") || str_contains_ci(name, "switch") ||
                   str_contains_ci(name, "joy-con") || str_contains_ci(name, "gamecube")) {
            mode = WII_INPUT_MODE_NINTENDO; tag = "NSW";
        }
    }
    if (out_tag && tag_sz > 0u) {
        snprintf(out_tag, tag_sz, "%s", tag);
    }
    return mode;
}

static void hw_set_active_input_mode(int mode, const char* tag) {
    const char* use_tag = (tag && *tag) ? tag : (mode == WII_INPUT_MODE_PLAYSTATION ? "PS4" :
                          mode == WII_INPUT_MODE_NINTENDO ? "NSW" :
                          mode == WII_INPUT_MODE_XBOX ? "XBOX" : "KB");
    if (g_hw.active_input_mode == mode && strcmp(g_hw.active_input_tag, use_tag) == 0) return;
    g_hw.active_input_mode = mode;
    snprintf(g_hw.active_input_tag, sizeof(g_hw.active_input_tag), "%s", use_tag);
    g_hw.input_mode_changed_ms = g_hw.headless ? 0u : SDL_GetTicks();
    fprintf(stderr, "[Input] Active prompt layout: %s\n", g_hw.active_input_tag);
}

static void open_game_controller(int device_index) {
    const char* raw_name = SDL_JoystickNameForIndex(device_index);
    if (raw_name && (str_contains_ci(raw_name, "touchpad") || str_contains_ci(raw_name, "motion sensors"))) {
        return; // Skip Linux DS4/DualSense auxiliary evdev nodes so they never steal slot 0
    }
    SDL_JoystickID jid = SDL_JoystickGetDeviceInstanceID(device_index);
    // Open via SDL_GameController API when supported (DualSense, DS4, Xbox, Switch Pro, 8BitDo, etc.)
    if (SDL_IsGameController(device_index)) {
        if (is_managed_game_controller_id(jid)) return;
        for (int i = 0; i < MAX_CONTROLLERS; ++i) {
            if (!g_hw.controllers[i]) {
                SDL_GameController* gc = SDL_GameControllerOpen(device_index);
                if (gc) {
                    const char* gname = SDL_GameControllerName(gc) ? SDL_GameControllerName(gc) : "Controller";
                    g_hw.controllers[i] = gc;
                    g_hw.controller_ids[i] = SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(gc));
                    g_hw.controller_prompt_mode[i] = detect_controller_prompt_mode(
                        gc, gname, g_hw.controller_short_tag[i], sizeof(g_hw.controller_short_tag[i]));
                    fprintf(stderr, "[Input] GameController[%d] connected: %s (layout=%s)\n",
                            i, gname, g_hw.controller_short_tag[i]);
                    if (i == 0 || g_hw.active_input_mode == WII_INPUT_MODE_KEYBOARD) {
                        hw_set_active_input_mode(g_hw.controller_prompt_mode[i], g_hw.controller_short_tag[i]);
                    }
                }
                break;
            }
        }
        return; // Never double-open as raw SDL_Joystick (prevents double/wrong button firing)
    }
    // Raw SDL_Joystick fallback only for unmapped generic USB/HID gamepads
    int joy_already = 0;
    for (int i = 0; i < MAX_CONTROLLERS; ++i) {
        if (g_hw.joysticks[i] && g_hw.joystick_ids[i] == jid) { joy_already = 1; break; }
    }
    if (!joy_already) {
        for (int i = 0; i < MAX_CONTROLLERS; ++i) {
            if (!g_hw.joysticks[i]) {
                SDL_Joystick* joy = SDL_JoystickOpen(device_index);
                if (joy) {
                    g_hw.joysticks[i] = joy;
                    g_hw.joystick_ids[i] = SDL_JoystickInstanceID(joy);
                    g_hw.controller_prompt_mode[i] = detect_controller_prompt_mode(
                        NULL, raw_name, g_hw.controller_short_tag[i], sizeof(g_hw.controller_short_tag[i]));
                    fprintf(stderr, "[Input] Generic Joystick[%d] connected: %s (%d axes, %d btns, %d hats, layout=%s)\n",
                            i, raw_name ? raw_name : "Joystick",
                            SDL_JoystickNumAxes(joy), SDL_JoystickNumButtons(joy), SDL_JoystickNumHats(joy),
                            g_hw.controller_short_tag[i]);
                    if (i == 0 || g_hw.active_input_mode == WII_INPUT_MODE_KEYBOARD) {
                        hw_set_active_input_mode(g_hw.controller_prompt_mode[i], g_hw.controller_short_tag[i]);
                    }
                }
                break;
            }
        }
    }
}

static void close_game_controller_by_id(SDL_JoystickID jid) {
    for (int i = 0; i < MAX_CONTROLLERS; ++i) {
        if (g_hw.joysticks[i] && g_hw.joystick_ids[i] == jid) {
            fprintf(stderr, "[Input] Generic Joystick[%d] disconnected.\n", i);
            SDL_JoystickClose(g_hw.joysticks[i]);
            g_hw.joysticks[i] = NULL;
            g_hw.joystick_ids[i] = -1;
            g_hw.joy_pad_buttons = 0u;
            g_hw.joy_wpad_buttons = 0u;
            g_hw.joy_classic_buttons = 0u;
            g_hw.joy_hat_state = 0u;
            g_hw.pad_buttons[i] = 0u;
            g_hw.wpad_buttons[i] = 0u;
            g_hw.classic_buttons[i] = 0u;
            g_hw.pad_stick_x[i] = g_hw.pad_stick_y[i] = 0;
            g_hw.pad_cstick_x[i] = g_hw.pad_cstick_y[i] = 0;
            g_hw.pad_trig_l[i] = g_hw.pad_trig_r[i] = 0u;
            g_hw.stick_dpad_dir[i] = 0u;
        }
    }
    for (int i = 0; i < MAX_CONTROLLERS; ++i) {
        if (g_hw.controllers[i] && g_hw.controller_ids[i] == jid) {
            fprintf(stderr, "[Input] GameController[%d] disconnected.\n", i);
            SDL_GameControllerClose(g_hw.controllers[i]);
            g_hw.controllers[i] = NULL;
            g_hw.controller_ids[i] = -1;
            g_hw.pad_buttons[i] = 0u;
            g_hw.wpad_buttons[i] = 0u;
            g_hw.classic_buttons[i] = 0u;
            g_hw.pad_stick_x[i] = g_hw.pad_stick_y[i] = 0;
            g_hw.pad_cstick_x[i] = g_hw.pad_cstick_y[i] = 0;
            g_hw.pad_trig_l[i] = g_hw.pad_trig_r[i] = 0u;
            g_hw.stick_dpad_dir[i] = 0u;
            return;
        }
    }
}

static void norm_stick_2d(Sint16 raw_x, Sint16 raw_y, float deadzone, float curve,
                          int8_t* out_x, int8_t* out_y) {
    float fx = (float)raw_x / 32767.0f;
    float fy = -(float)raw_y / 32767.0f; // +Y is Up on Wii/GC
    if (fx < -1.0f) fx = -1.0f;
    if (fx >  1.0f) fx =  1.0f;
    if (fy < -1.0f) fy = -1.0f;
    if (fy >  1.0f) fy =  1.0f;
    float r = hypotf(fx, fy);
    if (r <= deadzone || r < 1e-5f) {
        *out_x = 0;
        *out_y = 0;
        return;
    }
    const float outer = 0.96f;
    float denom = (outer > deadzone + 0.05f) ? (outer - deadzone) : 0.05f;
    float t = (r - deadzone) / denom;
    if (t > 1.0f) t = 1.0f;
    if (curve < 0.5f) curve = 0.5f;
    if (curve > 3.0f) curve = 3.0f;
    float s = powf(t, curve);
    float inv_r = 1.0f / r;
    int vx = (int)lrintf((fx * inv_r) * s * 100.0f);
    int vy = (int)lrintf((fy * inv_r) * s * 100.0f);
    if (vx < -127) vx = -127;
    if (vx >  127) vx =  127;
    if (vy < -127) vy = -127;
    if (vy >  127) vy =  127;
    *out_x = (int8_t)vx;
    *out_y = (int8_t)vy;
}

static uint8_t norm_trigger_u8(Sint16 raw) {
    const float trig_dz = 1638.0f; // ~5% deadzone
    float v = (float)raw;
    if (v <= trig_dz) return 0u;
    float t = (v - trig_dz) / (32767.0f - trig_dz);
    if (t > 1.0f) t = 1.0f;
    return (uint8_t)lrintf(t * 255.0f);
}

static uint32_t wpad_dpad_bit(int dir, int sideways) {
    // dir: 0=Up, 1=Down, 2=Left, 3=Right
    if (sideways) {
        switch (dir) {
            case 0: return WII_WPAD_RIGHT; // Physical Right = Up when held sideways
            case 1: return WII_WPAD_LEFT;  // Physical Left  = Down when held sideways
            case 2: return WII_WPAD_UP;    // Physical Up    = Left when held sideways
            case 3: return WII_WPAD_DOWN;  // Physical Down  = Right when held sideways
            default: return 0u;
        }
    }
    switch (dir) {
        case 0: return WII_WPAD_UP;
        case 1: return WII_WPAD_DOWN;
        case 2: return WII_WPAD_LEFT;
        case 3: return WII_WPAD_RIGHT;
        default: return 0u;
    }
}

static void update_combined_inputs(void) {
    SDL_GameControllerUpdate();
    SDL_JoystickUpdate();
    const WiiInputConfig* cfg = &g_hw.input_cfg;
    uint8_t combined_hat = g_hw.joy_hat_state;
    for (int i = 0; i < MAX_CONTROLLERS; ++i) {
        if (g_hw.joysticks[i] && SDL_JoystickGetAttached(g_hw.joysticks[i]) && SDL_JoystickNumHats(g_hw.joysticks[i]) > 0) {
            combined_hat |= SDL_JoystickGetHat(g_hw.joysticks[i], 0);
        }
    }
    for (int port = 0; port < MAX_CONTROLLERS; ++port) {
        uint32_t pad = (port == 0) ? (g_hw.kb_pad_buttons | g_hw.mouse_pad_buttons | g_hw.joy_pad_buttons) : 0u;
        uint32_t wpad = (port == 0) ? (g_hw.kb_wpad_buttons | g_hw.mouse_wpad_buttons | g_hw.joy_wpad_buttons) : 0u;
        uint32_t classic = (port == 0) ? (g_hw.kb_classic_buttons | g_hw.joy_classic_buttons) : 0u;
        if (port == 0 && combined_hat != 0u) {
            if (combined_hat & SDL_HAT_UP)    { pad |= WII_PAD_UP;    classic |= WII_CLASSIC_UP;    wpad |= wpad_dpad_bit(0, cfg->sideways_dpad); }
            if (combined_hat & SDL_HAT_DOWN)  { pad |= WII_PAD_DOWN;  classic |= WII_CLASSIC_DOWN;  wpad |= wpad_dpad_bit(1, cfg->sideways_dpad); }
            if (combined_hat & SDL_HAT_LEFT)  { pad |= WII_PAD_LEFT;  classic |= WII_CLASSIC_LEFT;  wpad |= wpad_dpad_bit(2, cfg->sideways_dpad); }
            if (combined_hat & SDL_HAT_RIGHT) { pad |= WII_PAD_RIGHT; classic |= WII_CLASSIC_RIGHT; wpad |= wpad_dpad_bit(3, cfg->sideways_dpad); }
        }
        int8_t lx = (port == 0) ? g_hw.kb_stick_x : 0;
        int8_t ly = (port == 0) ? g_hw.kb_stick_y : 0;
        int8_t rx = (port == 0) ? g_hw.kb_cstick_x : 0;
        int8_t ry = (port == 0) ? g_hw.kb_cstick_y : 0;
        uint8_t lt = (pad & WII_PAD_L) ? 255u : 0u;
        uint8_t rt = (pad & WII_PAD_R) ? 255u : 0u;

        SDL_GameController* gc = g_hw.controllers[port];
        if (gc && SDL_GameControllerGetAttached(gc)) {
            int swap_ab = cfg->nintendo_face_layout;
            int btn_a = SDL_GameControllerGetButton(gc, swap_ab ? SDL_CONTROLLER_BUTTON_B : SDL_CONTROLLER_BUTTON_A);
            int btn_b = SDL_GameControllerGetButton(gc, swap_ab ? SDL_CONTROLLER_BUTTON_A : SDL_CONTROLLER_BUTTON_B);
            int btn_x = SDL_GameControllerGetButton(gc, swap_ab ? SDL_CONTROLLER_BUTTON_Y : SDL_CONTROLLER_BUTTON_X);
            int btn_y = SDL_GameControllerGetButton(gc, swap_ab ? SDL_CONTROLLER_BUTTON_X : SDL_CONTROLLER_BUTTON_Y);
            int d_up    = SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_DPAD_UP);
            int d_down  = SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_DPAD_DOWN);
            int d_left  = SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_DPAD_LEFT);
            int d_right = SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_DPAD_RIGHT);
            int lb      = SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_LEFTSHOULDER);
            int rb      = SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_RIGHTSHOULDER);
            int l3      = SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_LEFTSTICK);
            int r3      = SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_RIGHTSTICK);
            int start   = SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_START);
            int back    = SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_BACK);
            int guide   = SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_GUIDE);
            int touchpad = 0;
#ifdef SDL_CONTROLLER_BUTTON_TOUCHPAD
            touchpad = SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_TOUCHPAD);
#endif

            Sint16 raw_lx = SDL_GameControllerGetAxis(gc, SDL_CONTROLLER_AXIS_LEFTX);
            Sint16 raw_ly = SDL_GameControllerGetAxis(gc, SDL_CONTROLLER_AXIS_LEFTY);
            Sint16 raw_rx = SDL_GameControllerGetAxis(gc, SDL_CONTROLLER_AXIS_RIGHTX);
            Sint16 raw_ry = SDL_GameControllerGetAxis(gc, SDL_CONTROLLER_AXIS_RIGHTY);
            Sint16 raw_lt = SDL_GameControllerGetAxis(gc, SDL_CONTROLLER_AXIS_TRIGGERLEFT);
            Sint16 raw_rt = SDL_GameControllerGetAxis(gc, SDL_CONTROLLER_AXIS_TRIGGERRIGHT);

            int8_t glx = 0, gly = 0, grx = 0, gry = 0;
            norm_stick_2d(raw_lx, raw_ly, cfg->deadzone, cfg->stick_curve, &glx, &gly);
            norm_stick_2d(raw_rx, raw_ry, cfg->deadzone, cfg->stick_curve, &grx, &gry);
            uint8_t glt = norm_trigger_u8(raw_lt);
            uint8_t grt = norm_trigger_u8(raw_rt);
            if (glx != 0 || gly != 0) { lx = glx; ly = gly; }
            if (grx != 0 || gry != 0) { rx = grx; ry = gry; }
            if (glt > lt) lt = glt;
            if (grt > rt) rt = grt;

            int z_l_trig = (raw_lt > 8192);
            int z_r_trig = (raw_rt > 8192);

            if (btn_a || btn_b || btn_x || btn_y || lb || rb || l3 || r3 ||
                z_l_trig || z_r_trig || start || back || touchpad || guide ||
                d_up || d_down || d_left || d_right ||
                glx != 0 || gly != 0 || grx != 0 || gry != 0) {
                hw_set_active_input_mode(g_hw.controller_prompt_mode[port], g_hw.controller_short_tag[port]);
            }

            // Clean non-colliding Fire Emblem: Radiant Dawn layout (GameCube PAD + Sideways Wii Remote)
            if (btn_a)    { pad |= WII_PAD_A;     classic |= WII_CLASSIC_A;     wpad |= WII_WPAD_2; }               // Confirm / Select
            if (btn_b)    { pad |= WII_PAD_B;     classic |= WII_CLASSIC_B;     wpad |= WII_WPAD_1; }               // Dedicated Back / Cancel
            if (btn_x)    { pad |= WII_PAD_X;     classic |= WII_CLASSIC_X;     wpad |= WII_WPAD_B | WII_WPAD_2; }  // Next Unmoved Unit
            if (btn_y)    { pad |= WII_PAD_Y;     classic |= WII_CLASSIC_Y;     wpad |= WII_WPAD_B | WII_WPAD_1; }  // Unit Status / Help
            if (lb)       { pad |= WII_PAD_L;     classic |= WII_CLASSIC_L;     wpad |= WII_WPAD_B | WII_WPAD_A; }  // Map Zoom In/Out
            if (z_l_trig) { pad |= WII_PAD_L;     classic |= WII_CLASSIC_ZL;    wpad |= WII_WPAD_B | WII_WPAD_A; }  // Map Zoom In/Out
            if (rb)       { pad |= WII_PAD_R;     classic |= WII_CLASSIC_R;     wpad |= WII_WPAD_MINUS; }           // Toggle / Hide HUD
            if (r3)       { pad |= WII_PAD_R;     classic |= WII_CLASSIC_ZR;    wpad |= WII_WPAD_MINUS; }           // Toggle / Hide HUD
            if (z_r_trig) { pad |= WII_PAD_Z;     classic |= WII_CLASSIC_ZR;    wpad |= WII_WPAD_A; }               // Map Menu
            if (l3)       { pad |= WII_PAD_Z;     classic |= WII_CLASSIC_ZL;    wpad |= WII_WPAD_A; }               // Map Menu
            if (back || touchpad) { pad |= WII_PAD_Z; classic |= WII_CLASSIC_MINUS; wpad |= WII_WPAD_A; }           // Map Menu
            if (start)    { pad |= WII_PAD_START; classic |= WII_CLASSIC_PLUS;  wpad |= WII_WPAD_PLUS; }            // Start / Battle Cond / Skip
            if (guide)    {                       classic |= WII_CLASSIC_HOME;  wpad |= WII_WPAD_HOME; }            // Wii Home Menu

            if (d_up)    { pad |= WII_PAD_UP;    classic |= WII_CLASSIC_UP;    wpad |= wpad_dpad_bit(0, cfg->sideways_dpad); }
            if (d_down)  { pad |= WII_PAD_DOWN;  classic |= WII_CLASSIC_DOWN;  wpad |= wpad_dpad_bit(1, cfg->sideways_dpad); }
            if (d_left)  { pad |= WII_PAD_LEFT;  classic |= WII_CLASSIC_LEFT;  wpad |= wpad_dpad_bit(2, cfg->sideways_dpad); }
            if (d_right) { pad |= WII_PAD_RIGHT; classic |= WII_CLASSIC_RIGHT; wpad |= wpad_dpad_bit(3, cfg->sideways_dpad); }

            // Sideways Wii Remote camera rotation fallback (B + D-Pad) when SI GameCube is not active
            if ((!g_hw.si_pad_active || cfg->input_transport == 2) &&
                !d_up && !d_down && !d_left && !d_right && glx == 0 && gly == 0 &&
                (grx <= -48 || grx >= 48 || gry <= -48 || gry >= 48)) {
                wpad |= WII_WPAD_B;
                if (grx <= -48) wpad |= wpad_dpad_bit(2, cfg->sideways_dpad);
                if (grx >=  48) wpad |= wpad_dpad_bit(3, cfg->sideways_dpad);
                if (gry >=  48) wpad |= wpad_dpad_bit(0, cfg->sideways_dpad);
                if (gry <= -48) wpad |= wpad_dpad_bit(1, cfg->sideways_dpad);
            }

            if (cfg->right_stick_ir && (grx != 0 || gry != 0)) {
                g_hw.wpad_ir_x[port] = 0.5f + ((float)grx / 200.0f);
                g_hw.wpad_ir_y[port] = 0.5f - ((float)gry / 200.0f);
                g_hw.wpad_ir_valid[port] = 1;
            }
        } else if (g_hw.joysticks[port] && SDL_JoystickGetAttached(g_hw.joysticks[port])) {
            // Raw generic USB/HID joystick axes fallback
            SDL_Joystick* joy = g_hw.joysticks[port];
            int naxes = SDL_JoystickNumAxes(joy);
            if (naxes >= 2) {
                int8_t jlx = 0, jly = 0;
                norm_stick_2d(SDL_JoystickGetAxis(joy, 0), SDL_JoystickGetAxis(joy, 1),
                              cfg->deadzone, cfg->stick_curve, &jlx, &jly);
                if (jlx != 0 || jly != 0) {
                    lx = jlx; ly = jly;
                    hw_set_active_input_mode(g_hw.controller_prompt_mode[port], g_hw.controller_short_tag[port]);
                }
            }
            if (naxes >= 4) {
                int ax_rx = (naxes >= 5) ? 3 : 2;
                int ax_ry = (naxes >= 5) ? 4 : 3;
                int8_t jrx = 0, jry = 0;
                norm_stick_2d(SDL_JoystickGetAxis(joy, ax_rx), SDL_JoystickGetAxis(joy, ax_ry),
                              cfg->deadzone, cfg->stick_curve, &jrx, &jry);
                if (jrx != 0 || jry != 0) {
                    rx = jrx; ry = jry;
                    hw_set_active_input_mode(g_hw.controller_prompt_mode[port], g_hw.controller_short_tag[port]);
                }
            }
        }

        // Map stick / WASD onto D-Pad with hysteresis (press >= 52, release <= 32) to prevent boundary chatter
        uint8_t sdir = g_hw.stick_dpad_dir[port];
        if (lx <= -52) sdir |= 1u; else if (lx >= -32) sdir &= (uint8_t)~1u;
        if (lx >=  52) sdir |= 2u; else if (lx <=  32) sdir &= (uint8_t)~2u;
        if (ly <= -52) sdir |= 4u; else if (ly >= -32) sdir &= (uint8_t)~4u;
        if (ly >=  52) sdir |= 8u; else if (ly <=  32) sdir &= (uint8_t)~8u;
        g_hw.stick_dpad_dir[port] = sdir;
        if (sdir & 1u) { pad |= WII_PAD_LEFT;  classic |= WII_CLASSIC_LEFT;  wpad |= wpad_dpad_bit(2, cfg->sideways_dpad); }
        if (sdir & 2u) { pad |= WII_PAD_RIGHT; classic |= WII_CLASSIC_RIGHT; wpad |= wpad_dpad_bit(3, cfg->sideways_dpad); }
        if (sdir & 8u) { pad |= WII_PAD_UP;    classic |= WII_CLASSIC_UP;    wpad |= wpad_dpad_bit(0, cfg->sideways_dpad); }
        if (sdir & 4u) { pad |= WII_PAD_DOWN;  classic |= WII_CLASSIC_DOWN;  wpad |= wpad_dpad_bit(1, cfg->sideways_dpad); }

        if (port == 0 && cfg->mouse_ir && g_hw.mouse_ir_active) {
            g_hw.wpad_ir_x[0] = g_hw.mouse_ir_x;
            g_hw.wpad_ir_y[0] = g_hw.mouse_ir_y;
            g_hw.wpad_ir_valid[0] = 1;
        }

        g_hw.pad_buttons[port] = pad;
        g_hw.wpad_buttons[port] = wpad;
        g_hw.classic_buttons[port] = classic;
        g_hw.pad_stick_x[port] = lx;
        g_hw.pad_stick_y[port] = ly;
        g_hw.pad_cstick_x[port] = rx;
        g_hw.pad_cstick_y[port] = ry;
        g_hw.pad_trig_l[port] = lt;
        g_hw.pad_trig_r[port] = rt;
    }
    // Mirror any extra connected controller onto Player 1 (buttons, sticks, C-stick, triggers)
    for (int port = 1; port < MAX_CONTROLLERS; ++port) {
        g_hw.pad_buttons[0]     |= g_hw.pad_buttons[port];
        g_hw.wpad_buttons[0]    |= g_hw.wpad_buttons[port];
        g_hw.classic_buttons[0] |= g_hw.classic_buttons[port];
        if (g_hw.pad_stick_x[0] == 0 && g_hw.pad_stick_y[0] == 0 &&
            (g_hw.pad_stick_x[port] != 0 || g_hw.pad_stick_y[port] != 0)) {
            g_hw.pad_stick_x[0] = g_hw.pad_stick_x[port];
            g_hw.pad_stick_y[0] = g_hw.pad_stick_y[port];
        }
        if (g_hw.pad_cstick_x[0] == 0 && g_hw.pad_cstick_y[0] == 0 &&
            (g_hw.pad_cstick_x[port] != 0 || g_hw.pad_cstick_y[port] != 0)) {
            g_hw.pad_cstick_x[0] = g_hw.pad_cstick_x[port];
            g_hw.pad_cstick_y[0] = g_hw.pad_cstick_y[port];
        }
        if (g_hw.pad_trig_l[port] > g_hw.pad_trig_l[0]) g_hw.pad_trig_l[0] = g_hw.pad_trig_l[port];
        if (g_hw.pad_trig_r[port] > g_hw.pad_trig_r[0]) g_hw.pad_trig_r[0] = g_hw.pad_trig_r[port];
    }
    // Apply short (~22ms) press latch so ultra-fast taps are never dropped between game frames
    uint32_t now_ms = SDL_GetTicks();
    if (g_hw.latch_until_ms != 0u && (int32_t)(now_ms - g_hw.latch_until_ms) < 0) {
        g_hw.pad_buttons[0]     |= g_hw.latch_pad0;
        g_hw.wpad_buttons[0]    |= g_hw.latch_wpad0;
        g_hw.classic_buttons[0] |= g_hw.latch_classic0;
    } else {
        g_hw.latch_pad0 = 0u;
        g_hw.latch_wpad0 = 0u;
        g_hw.latch_classic0 = 0u;
        g_hw.latch_until_ms = 0u;
    }
}

static int cmp_fst_entry(const void* a, const void* b) {
    const WiiFstEntry* ea = (const WiiFstEntry*)a;
    const WiiFstEntry* eb = (const WiiFstEntry*)b;
    if (ea->disc_offset < eb->disc_offset) return -1;
    if (ea->disc_offset > eb->disc_offset) return 1;
    if (ea->length < eb->length) return -1;
    if (ea->length > eb->length) return 1;
    return 0;
}

static uint32_t read_be32_buf(const uint8_t* p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8)  | (uint32_t)p[3];
}

static int nand_mkdir_p(const char* path);
static void qol_set_toast(const char* msg);
static void qol_refresh_save_slots(void);
static void qol_init_all(const char* data_files_dir);
static void qol_apply_cheats(CPUState* cpu);
static void qol_scan_mods(void);
static void qol_save_mods_config(void);
static void qol_save_cheats_config(void);

static FILE* open_hw_sys_file(const char* name) {
    char cand[1400];
    // Enabled mod overrides take priority over base sys/
    for (int i = 0; i < g_hw.mod_count; ++i) {
        if (g_hw.mods[i].enabled && g_hw.mods[i].has_sys) {
            snprintf(cand, sizeof(cand), "%s/sys/%s", g_hw.mods[i].root_path, name);
            FILE* mf = fopen(cand, "rb");
            if (mf) return mf;
        }
    }
    if (g_hw.data_files_dir[0]) {
        snprintf(cand, sizeof(cand), "%s/../sys/%s", g_hw.data_files_dir, name);
        FILE* f = fopen(cand, "rb");
        if (f) return f;
    }
    snprintf(cand, sizeof(cand), "sys/%s", name);
    return fopen(cand, "rb");
}

static void init_fst_index(void) {
    FILE* bf = open_hw_sys_file("boot.bin");
    if (bf) {
        uint8_t boot_hdr[0x440];
        size_t nr = fread(boot_hdr, 1, sizeof(boot_hdr), bf);
        fclose(bf);
        if (nr >= 0x42Cu) {
            g_hw.fst_disc_off = ((uint64_t)read_be32_buf(boot_hdr + 0x424u)) << 2;
        }
    }

    FILE* ff = open_hw_sys_file("fst.bin");
    if (!ff) return;
    if (fseek(ff, 0, SEEK_END) != 0) {
        fclose(ff);
        return;
    }
    long fsz = ftell(ff);
    if (fsz < 12 || fsz > 16 * 1024 * 1024) {
        fclose(ff);
        return;
    }
    fseek(ff, 0, SEEK_SET);
    uint8_t* raw = (uint8_t*)malloc((size_t)fsz);
    if (!raw || fread(raw, 1, (size_t)fsz, ff) != (size_t)fsz) {
        free(raw);
        fclose(ff);
        return;
    }
    fclose(ff);
    g_hw.fst_blob = raw;
    g_hw.fst_blob_len = (uint32_t)fsz;

    uint32_t num_entries = read_be32_buf(raw + 8u);
    if (num_entries == 0 || (uint64_t)num_entries * 12u > (uint64_t)fsz) {
        return;
    }
    uint32_t str_base = num_entries * 12u;
    g_hw.fst_entries = (WiiFstEntry*)calloc(num_entries, sizeof(WiiFstEntry));
    size_t pool_cap = (size_t)num_entries * 48u + 4096u;
    g_hw.fst_path_pool = (char*)malloc(pool_cap);
    if (!g_hw.fst_entries || !g_hw.fst_path_pool) {
        if (g_hw.dvd_cache_fp) {
        fclose(g_hw.dvd_cache_fp);
        g_hw.dvd_cache_fp = NULL;
        g_hw.dvd_cache_idx = -1;
    }
    free(g_hw.fst_entries);
        free(g_hw.fst_path_pool);
        g_hw.fst_entries = NULL;
        g_hw.fst_path_pool = NULL;
        return;
    }

    typedef struct {
        uint32_t end_idx;
        size_t   dir_len;
    } DirFrame;
    DirFrame stack[32];
    int sp = 0;
    char cur_dir[1024];
    cur_dir[0] = '\0';
    size_t cur_dir_len = 0;

    for (uint32_t i = 1; i < num_entries; ++i) {
        while (sp > 0 && i >= stack[sp - 1].end_idx) {
            --sp;
            cur_dir_len = (sp > 0) ? stack[sp - 1].dir_len : 0u;
            cur_dir[cur_dir_len] = '\0';
        }
        uint32_t t_str = read_be32_buf(raw + i * 12u);
        uint32_t off_or_parent = read_be32_buf(raw + i * 12u + 4u);
        uint32_t len_or_next = read_be32_buf(raw + i * 12u + 8u);
        uint8_t is_dir = (uint8_t)((t_str >> 24) & 1u);
        uint32_t soff = t_str & 0x00FFFFFFu;
        const char* name = (str_base + soff < (uint32_t)fsz) ? (const char*)(raw + str_base + soff) : "";

        if (is_dir) {
            if (sp < 32) {
                size_t name_len = strnlen(name, 255u);
                if (cur_dir_len + name_len + 2u < sizeof(cur_dir)) {
                    if (cur_dir_len > 0) {
                        cur_dir[cur_dir_len++] = '/';
                    }
                    memcpy(cur_dir + cur_dir_len, name, name_len);
                    cur_dir_len += name_len;
                    cur_dir[cur_dir_len] = '\0';
                }
                stack[sp].end_idx = len_or_next;
                stack[sp].dir_len = cur_dir_len;
                ++sp;
            }
        } else {
            char rel[1024];
            if (cur_dir_len > 0) {
                snprintf(rel, sizeof(rel), "%s/%s", cur_dir, name);
            } else {
                snprintf(rel, sizeof(rel), "%s", name);
            }
            size_t rlen = strlen(rel) + 1u;
            if (g_hw.fst_pool_len + rlen > pool_cap) {
                size_t new_cap = (pool_cap * 2u) + rlen;
                char* nb = (char*)realloc(g_hw.fst_path_pool, new_cap);
                if (!nb) break;
                g_hw.fst_path_pool = nb;
                pool_cap = new_cap;
            }
            uint32_t poff = (uint32_t)g_hw.fst_pool_len;
            memcpy(g_hw.fst_path_pool + poff, rel, rlen);
            g_hw.fst_pool_len += rlen;

            WiiFstEntry* fe = &g_hw.fst_entries[g_hw.fst_count++];
            fe->disc_offset = ((uint64_t)off_or_parent) << 2;
            fe->length = len_or_next;
            fe->path_off = poff;
            fe->logged = 0;
        }
    }

    if (g_hw.fst_count > 1u) {
        qsort(g_hw.fst_entries, g_hw.fst_count, sizeof(WiiFstEntry), cmp_fst_entry);
    }
    if (g_hw.trace) {
        fprintf(stderr, "[DVD] Indexed %u files from sys/fst.bin (fst_off=0x%llX)\n",
                g_hw.fst_count, (unsigned long long)g_hw.fst_disc_off);
    }
}

static void nand_seed_files(void);

int wii_hw_init(const WiiHwConfig* cfg) {
    memset(&g_hw, 0, sizeof(g_hw));
    init_default_input_config(&g_hw.input_cfg);
    for (int i = 0; i < MAX_CONTROLLERS; ++i) {
        g_hw.controller_ids[i] = -1;
        g_hw.wpad_ir_x[i] = 0.5f;
        g_hw.wpad_ir_y[i] = 0.5f;
    }
    g_hw.headless = cfg ? cfg->headless : 0;
    g_hw.trace = cfg ? cfg->trace : 0;
    g_hw.width = (cfg && cfg->width > 0) ? cfg->width : 640;
    g_hw.height = (cfg && cfg->height > 0) ? cfg->height : 480;
    g_hw.xfb_w = 640;
    g_hw.xfb_h = 480;
    g_hw.clear_rgba = 0x101828FFu;
    g_hw.xf_mem[0x1009u] = 1u;
    g_hw.xf_mem[0x100Cu] = 0xFFFFFFFFu;
    g_hw.xf_mem[0x100Du] = 0xFFFFFFFFu;
    g_hw.cp_regs[0x30u] = g_hw.xf_mem[0x1018u] = (60u << 6) | (60u << 12) | (60u << 18) | (60u << 24);
    g_hw.cp_regs[0x40u] = g_hw.xf_mem[0x1019u] = 60u | (60u << 6) | (60u << 12) | (60u << 18);
    for (uint32_t t = 0; t < 8u; ++t) {
        g_hw.xf_mem[0x1050u + t] = 61u; // Default GX_PTIDENTITY
    }
    g_hw.bp_regs[0x00u] = 0x000010u;   // Default 1 color channel, 1 TEV stage
    g_hw.bp_regs[0x22u] = 0x000606u;   // Default 1.0px line width & point size (6/6)
    g_hw.bp_regs[0x40u] = 0x000017u;   // Default Z test + LEQUAL + Z update enabled
    g_hw.bp_regs[0x41u] = 0x00000018u; // Default color + alpha write enabled
    g_hw.bp_regs[0x51u] = 0x00FFFFFFu; // Default copy clear Z = 1.0
    g_hw.bp_regs[0x59u] = (171u << 10) | 171u; // Default ScissorBoxOffset (342, 342)
    g_hw.bp_regs[0xF3u] = 0x00FF0000u; // Alpha compare ALWAYS && ALWAYS
    for (int sw = 0; sw < 4; ++sw) {
        g_hw.bp_regs[0xF6u + sw * 2] = 0x04u; // Swap table identity R=0, G=1
        g_hw.bp_regs[0xF7u + sw * 2] = 0x0Eu; // Swap table identity B=2, A=3
    }
    g_hw.gx_staging.clear_z = 1.0;
    g_hw.gx_present.clear_z = 1.0;
    g_hw.gx_staging.clear_cmask = 1u;
    g_hw.gx_staging.clear_amask = 1u;
    g_hw.gx_staging.clear_zmask = 1u;
    g_hw.gx_present.clear_cmask = 1u;
    g_hw.gx_present.clear_amask = 1u;
    g_hw.gx_present.clear_zmask = 1u;
    g_hw.gx_staging.do_clear = 1u;
    g_hw.gx_present.do_clear = 1u;
    snprintf(g_hw.base_title, sizeof(g_hw.base_title), "%s",
             (cfg && cfg->window_title) ? cfg->window_title : "Wii Static Recompiler Runtime");
    if (cfg && cfg->data_files_dir && *cfg->data_files_dir) {
        snprintf(g_hw.data_files_dir, sizeof(g_hw.data_files_dir), "%s", cfg->data_files_dir);
    } else {
        snprintf(g_hw.data_files_dir, sizeof(g_hw.data_files_dir), "files");
    }
    init_fst_index();

    int ini_loaded = 0;
    if (cfg && cfg->controls_ini_path && *cfg->controls_ini_path) {
        ini_loaded = wii_hw_load_controls_ini(cfg->controls_ini_path);
    } else if (wii_hw_load_controls_ini("controls.ini")) {
        ini_loaded = 1;
    } else if (cfg && cfg->data_files_dir) {
        char ini_buf[1024];
        snprintf(ini_buf, sizeof(ini_buf), "%s/../controls.ini", cfg->data_files_dir);
        ini_loaded = wii_hw_load_controls_ini(ini_buf);
    }
    if (!ini_loaded) {
        fprintf(stderr, "[Input] controls.ini not found, using built-in keyboard + SDL GameController defaults.\n");
    }

    // Apply PC graphics & HUD config from controls.ini with optional environment variable overrides
    g_hw.gfx_ir_scale_override = g_hw.input_cfg.ir_scale_override;
    g_hw.gfx_shader_mode       = g_hw.input_cfg.shader_mode;
    g_hw.gfx_aspect_mode       = g_hw.input_cfg.aspect_mode;
    g_hw.gfx_anisotropy        = g_hw.input_cfg.anisotropy;
    g_hw.hud_prompts_mode      = g_hw.input_cfg.hud_prompts;
    g_hw.active_input_mode     = WII_INPUT_MODE_KEYBOARD;
    snprintf(g_hw.active_input_tag, sizeof(g_hw.active_input_tag), "KB");
    for (int i = 0; i < MAX_CONTROLLERS; ++i) {
        g_hw.controller_prompt_mode[i] = WII_INPUT_MODE_XBOX;
        snprintf(g_hw.controller_short_tag[i], sizeof(g_hw.controller_short_tag[i]), "PAD");
    }
    g_hw.gx_max_tex_size       = 4096u;
    g_hw.gx_max_aniso          = 1.0f;
    {
        const char* env_tr = getenv("WII_INPUT_TRANSPORT");
        if (env_tr && *env_tr) {
            if (SDL_strcasecmp(env_tr, "auto") == 0 || strcmp(env_tr, "0") == 0) g_hw.input_cfg.input_transport = 0;
            else if (SDL_strcasecmp(env_tr, "gc") == 0 || SDL_strcasecmp(env_tr, "si") == 0 || strcmp(env_tr, "1") == 0) g_hw.input_cfg.input_transport = 1;
            else if (SDL_strcasecmp(env_tr, "wpad") == 0 || SDL_strcasecmp(env_tr, "wiimote") == 0 || strcmp(env_tr, "2") == 0) g_hw.input_cfg.input_transport = 2;
        }
        const char* env_hp = getenv("WII_HUD_PROMPTS");
        if (env_hp && *env_hp) {
            int v = atoi(env_hp);
            if (v >= 0 && v <= 2) g_hw.hud_prompts_mode = v;
        }
        const char* env_ir = getenv("WII_IR_SCALE");
        if (env_ir && *env_ir) {
            int v = atoi(env_ir);
            if (v >= 0 && v <= 4) g_hw.gfx_ir_scale_override = v;
        }
        const char* env_sm = getenv("WII_SHADER_MODE");
        if (env_sm && *env_sm) {
            if (SDL_strcasecmp(env_sm, "modern") == 0 || strcmp(env_sm, "0") == 0) g_hw.gfx_shader_mode = 0;
            else if (SDL_strcasecmp(env_sm, "crisp") == 0 || SDL_strcasecmp(env_sm, "hd") == 0 || strcmp(env_sm, "1") == 0) g_hw.gfx_shader_mode = 1;
            else if (SDL_strcasecmp(env_sm, "original") == 0 || SDL_strcasecmp(env_sm, "wii") == 0 || strcmp(env_sm, "2") == 0) g_hw.gfx_shader_mode = 2;
        }
        const char* env_ar = getenv("WII_ASPECT");
        if (env_ar && *env_ar) {
            if (SDL_strcasecmp(env_ar, "16:9") == 0 || SDL_strcasecmp(env_ar, "wide") == 0 || strcmp(env_ar, "0") == 0) g_hw.gfx_aspect_mode = 0;
            else if (SDL_strcasecmp(env_ar, "4:3") == 0 || SDL_strcasecmp(env_ar, "classic") == 0 || strcmp(env_ar, "1") == 0) g_hw.gfx_aspect_mode = 1;
            else if (SDL_strcasecmp(env_ar, "stretch") == 0 || strcmp(env_ar, "2") == 0) g_hw.gfx_aspect_mode = 2;
        }
        const char* env_af = getenv("WII_ANISOTROPY");
        if (env_af && *env_af) {
            int v = atoi(env_af);
            if (v >= 1 && v <= 16) g_hw.gfx_anisotropy = v;
        }
    }

    // Leave VI DCR disabled at reset so VIInit initializes timing & DI0..DI3 registers itself
    g_hw.vi_regs[0x01] = 0x0000;
    g_hw.vi_regs[0x16] = 240;    // DPV
    g_hw.vi_regs[0x17] = 320;    // DPH
    g_hw.di_cvr = 0;             // Disc present, cover closed
    g_hw.ipc_armctrl = 0x06u;    // ACK/Y1 ready
    g_hw.ipc_next_fd = 1u;
    g_hw.stm_event_fd = -1;
    g_hw.di_fd = -1;
    g_hw.es_fd = -1;
    g_hw.fs_fd = -1;
    g_hw.oh1_fd = -1;
    g_hw.bt_l2cap_next_id = 1u;
    g_hw.bt_report_mode = 0x30u;
    g_hw.dsp_mail_from_dsp = 0x8071FEEDu; // DSP boot ready signature
    g_hw.aram_mem = (uint8_t*)calloc(1, 16u * 1024u * 1024u);

    // Build virtual /shared2/sys/SYSCONF and /title/00000001/00000002/data/setting.txt
    {
        uint8_t* sc = g_hw.sysconf_blob;
        memset(sc, 0, sizeof(g_hw.sysconf_blob));
        memcpy(sc + 0x0000, "SCv0", 4);
        memcpy(sc + 0x3FFC, "SCed", 4);

        // Encode SYSCONF items matching Wii SC format
        static const uint16_t kMaxItems = 11;
        uint16_t item_count = 0;
        uint32_t off_tbl = 6u;
        uint32_t cur = off_tbl + (uint32_t)(kMaxItems + 1u) * 2u;

        // Helper macro kept file-local inside init block
        #define SC_WRITE_OFF(idx, val) do { \
            sc[off_tbl + (idx) * 2u] = (uint8_t)(((val) >> 8) & 0xFFu); \
            sc[off_tbl + (idx) * 2u + 1u] = (uint8_t)((val) & 0xFFu); \
        } while (0)
        #define SC_BEGIN_ITEM(type_bits, name_str) do { \
            uint32_t nlen = (uint32_t)strlen(name_str); \
            SC_WRITE_OFF(item_count, cur); \
            sc[cur++] = (uint8_t)((type_bits) | ((nlen - 1u) & 0x1Fu)); \
            memcpy(sc + cur, (name_str), nlen); \
            cur += nlen; \
            item_count += 1u; \
        } while (0)

        // 1. BT.DINF (BIG_ARRAY 0x20, 1 + 16*70 = 1121 bytes: 1 paired Wii Remote 00:17:AB:11:22:33)
        SC_BEGIN_ITEM(0x20u, "BT.DINF");
        sc[cur++] = (uint8_t)(((1121u - 1u) >> 8) & 0xFFu);
        sc[cur++] = (uint8_t)((1121u - 1u) & 0xFFu);
        sc[cur] = 1u; // count = 1 paired Wii Remote
        sc[cur + 1u] = 0x00u; sc[cur + 2u] = 0x17u; sc[cur + 3u] = 0xABu;
        sc[cur + 4u] = 0x11u; sc[cur + 5u] = 0x22u; sc[cur + 6u] = 0x33u;
        memcpy(sc + cur + 7u, "Nintendo RVL-CNT-01", 19);
        cur += 1121u;

        // 2-11. Standard Wii SYSCONF settings (PAL/EUR + English + Wiimote defaults)
        SC_BEGIN_ITEM(0xA0u, "BT.SENS");
        sc[cur++] = 0; sc[cur++] = 0; sc[cur++] = 0; sc[cur++] = 3u;
        SC_BEGIN_ITEM(0x60u, "BT.BAR");  sc[cur++] = 1u;
        SC_BEGIN_ITEM(0x60u, "BT.MOT");  sc[cur++] = 1u;
        SC_BEGIN_ITEM(0x60u, "BT.SPKV"); sc[cur++] = 80u;
        SC_BEGIN_ITEM(0x60u, "IPL.LNG"); sc[cur++] = 1u; // English
        SC_BEGIN_ITEM(0x60u, "IPL.AR");  sc[cur++] = (g_hw.gfx_aspect_mode == 1) ? 0u : 1u; // 1=16:9 Widescreen, 0=4:3
        SC_BEGIN_ITEM(0x60u, "IPL.SSV"); sc[cur++] = 1u;
        SC_BEGIN_ITEM(0x60u, "IPL.PGS"); sc[cur++] = 1u;
        SC_BEGIN_ITEM(0x60u, "IPL.E60"); sc[cur++] = 1u;
        SC_BEGIN_ITEM(0x60u, "IPL.SND"); sc[cur++] = 1u;

        SC_WRITE_OFF(item_count, cur);
        sc[4] = (uint8_t)((item_count >> 8) & 0xFFu);
        sc[5] = (uint8_t)(item_count & 0xFFu);
        #undef SC_BEGIN_ITEM
        #undef SC_WRITE_OFF

        const char* setting_plain =
            "AREA=EUR\r\nMODEL=RVL-001(EUR)\r\nDVD=0\r\nMPCH=0x7FFE\r\n"
            "CODE=LEH\r\nSERNO=123456789\r\nVIDEO=PAL\r\nGAME=EU\r\n";
        uint32_t slen = (uint32_t)strlen(setting_plain);
        if (slen > sizeof(g_hw.setting_txt_blob)) slen = sizeof(g_hw.setting_txt_blob);
        uint32_t key = 0x73B5DBFAu;
        for (uint32_t i = 0; i < slen; ++i) {
            g_hw.setting_txt_blob[i] = (uint8_t)setting_plain[i] ^ (uint8_t)(key & 0xFFu);
            key = (key << 1) | (key >> 31);
        }
        g_hw.setting_txt_len = sizeof(g_hw.setting_txt_blob);
    }

    nand_seed_files();

    if (!g_hw.headless) {
        SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
#ifdef SDL_HINT_JOYSTICK_HIDAPI
        SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI, "1");
#endif
#ifdef SDL_HINT_JOYSTICK_HIDAPI_PS4
        SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI_PS4, "1");
#endif
#ifdef SDL_HINT_JOYSTICK_HIDAPI_PS5
        SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI_PS5, "1");
#endif
#ifdef SDL_HINT_JOYSTICK_HIDAPI_PS4_RUMBLE
        SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI_PS4_RUMBLE, "1");
#endif
#ifdef SDL_HINT_JOYSTICK_HIDAPI_PS5_RUMBLE
        SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI_PS5_RUMBLE, "1");
#endif
#ifdef SDL_HINT_JOYSTICK_HIDAPI_SWITCH
        SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI_SWITCH, "1");
#endif
#ifdef SDL_HINT_JOYSTICK_HIDAPI_XBOX
        SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI_XBOX, "1");
#endif
#ifdef SDL_HINT_GAMECONTROLLER_USE_BUTTON_LABELS
        SDL_SetHint(SDL_HINT_GAMECONTROLLER_USE_BUTTON_LABELS, "0");
#endif
#ifdef _WIN32
        SDL_SetMainReady();
#endif
        if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMECONTROLLER | SDL_INIT_JOYSTICK) != 0) {
            fprintf(stderr, "[HW] SDL_Init failed (%s), falling back to headless mode.\n", SDL_GetError());
            g_hw.headless = 1;
        } else {
            // Optionally load community gamecontrollerdb.txt for extra generic controllers
            SDL_GameControllerAddMappingsFromFile("gamecontrollerdb.txt");
            if (cfg && cfg->data_files_dir && *cfg->data_files_dir) {
                char db_buf[1024];
                snprintf(db_buf, sizeof(db_buf), "%s/../gamecontrollerdb.txt", cfg->data_files_dir);
                SDL_GameControllerAddMappingsFromFile(db_buf);
            }
            // Upgrade legacy 640x480 default window to a modern PC HD window size
            const char* env_ww = getenv("WII_WINDOW_W");
            const char* env_wh = getenv("WII_WINDOW_H");
            if (env_ww && env_wh && atoi(env_ww) >= 320 && atoi(env_wh) >= 240) {
                g_hw.width = atoi(env_ww);
                g_hw.height = atoi(env_wh);
            } else if (g_hw.width == 640 && g_hw.height == 480) {
                SDL_Rect usable;
                memset(&usable, 0, sizeof(usable));
                int got_bounds = (SDL_GetDisplayUsableBounds(0, &usable) == 0 && usable.w > 0 && usable.h > 0);
                if (g_hw.gfx_aspect_mode == 1) {
                    if (got_bounds && usable.w >= 1340 && usable.h >= 1020) { g_hw.width = 1280; g_hw.height = 960; }
                    else { g_hw.width = 960; g_hw.height = 720; }
                } else {
                    if (got_bounds && usable.w >= 1700 && usable.h >= 980) { g_hw.width = 1600; g_hw.height = 900; }
                    else if (!got_bounds || (usable.w >= 1340 && usable.h >= 780)) { g_hw.width = 1280; g_hw.height = 720; }
                    else { g_hw.width = 960; g_hw.height = 540; }
                }
            }
            g_hw.present_vp_x = 0;
            g_hw.present_vp_y = 0;
            g_hw.present_vp_w = g_hw.width;
            g_hw.present_vp_h = g_hw.height;

            SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
            SDL_GL_SetAttribute(SDL_GL_RED_SIZE, 8);
            SDL_GL_SetAttribute(SDL_GL_GREEN_SIZE, 8);
            SDL_GL_SetAttribute(SDL_GL_BLUE_SIZE, 8);
            SDL_GL_SetAttribute(SDL_GL_ALPHA_SIZE, 8);
            SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
            g_hw.window = SDL_CreateWindow(
                g_hw.base_title,
                SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                g_hw.width, g_hw.height,
                SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE | SDL_WINDOW_SHOWN
            );
            if (!g_hw.window) {
                fprintf(stderr, "[HW] SDL_CreateWindow failed (%s), falling back to headless mode.\n", SDL_GetError());
                g_hw.headless = 1;
            } else {
                g_hw.gl_ctx = SDL_GL_CreateContext(g_hw.window);
                if (!g_hw.gl_ctx) {
                    fprintf(stderr, "[HW] SDL_GL_CreateContext failed (%s), falling back to headless mode.\n", SDL_GetError());
                    SDL_DestroyWindow(g_hw.window);
                    g_hw.window = NULL;
                    g_hw.headless = 1;
                } else {
                    SDL_GL_SetSwapInterval(0);
                    g_hw.xfb_rgba = (uint32_t*)calloc(g_hw.xfb_w * g_hw.xfb_h, sizeof(uint32_t));
                    glGenTextures(1, &g_hw.xfb_tex);
                    glBindTexture(GL_TEXTURE_2D, g_hw.xfb_tex);
                    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
                    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
                    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, (GLsizei)g_hw.xfb_w, (GLsizei)g_hw.xfb_h,
                                 0, GL_RGBA, GL_UNSIGNED_BYTE, g_hw.xfb_rgba);
                    gx_init_gl();
                    static const char* kShNames[3] = { "Modern", "CrispHD", "OrigWii" };
                    static const char* kArNames[3] = { "16:9", "4:3", "Stretch" };
                    fprintf(stderr, "[GFX] Window=%dx%d IR=%s Shader=%s Aspect=%s AF=%dx Post=%s (Hotkeys: F1 Prompts, F2 Shader, F3 Res, F4 Aspect, F11/Alt+Enter Fullscreen)\n",
                            g_hw.width, g_hw.height,
                            (g_hw.gfx_ir_scale_override > 0) ? (g_hw.gfx_ir_scale_override == 1 ? "1x" : g_hw.gfx_ir_scale_override == 2 ? "2x" : g_hw.gfx_ir_scale_override == 3 ? "3x" : "4x") : "Auto(3x-4x)",
                            kShNames[g_hw.gfx_shader_mode % 3],
                            kArNames[g_hw.gfx_aspect_mode % 3],
                            g_hw.gfx_anisotropy,
                            g_hw.gx_post_ready ? "ON" : "OFF");
                    // Defer SDL_OpenAudioDevice() until the first non-zero audio DMA buffer arrives (with ai_ctrl != 0)
                }
            }
            SDL_GameControllerEventState(SDL_ENABLE);
            SDL_JoystickEventState(SDL_ENABLE);
            int num_joy = SDL_NumJoysticks();
            for (int j = 0; j < num_joy; ++j) {
                open_game_controller(j);
            }
        }
    }

    g_hw.initialized = 1;
    g_hw.no_pace = (getenv("WII_NO_PACE") != NULL);
    g_hw.active_save_slot = 1;
    qol_init_all(g_hw.data_files_dir);
    {
        const char* env_as = getenv("WII_AUTOSAVE_GX");
        if (env_as && *env_as) g_hw.autosave_gx_target = (uint64_t)strtoull(env_as, NULL, 10);
        const char* env_al = getenv("WII_AUTOLOAD_GX");
        if (env_al && *env_al) g_hw.autoload_gx_target = (uint64_t)strtoull(env_al, NULL, 10);
        const char* env_mt = getenv("WII_OPEN_MENU_TAB");
        if (env_mt && *env_mt) {
            int mt = atoi(env_mt);
            if (mt >= 0 && mt <= 3) {
                g_hw.menu_open = 1;
                g_hw.menu_tab = mt;
                g_hw.menu_sel = 0;
                g_hw.menu_scroll = 0;
            }
        }
    }
    for (uint32_t i = 0; i < GX_TEX_HASH_BUCKETS; ++i) g_hw.gx_tex_hash[i] = -1;
    g_hw.gx_tex_gen = 1u;
    g_hw.gx_tmem_gen = 1u;
    g_hw.gx_staging_frame_id = 1u;
    g_hw.gx_copy_stamp_seq = 1u;
    g_hw.present_count = 1u;
    g_hw.gx_state_dirty = 1u;
    g_hw.bp_mask = 0xFFFFFFu;
    g_hw.bp_regs[0xF3u] = 0x3F0000u; // Default AlphaCompare ALWAYS && ALWAYS
    for (int sw = 0; sw < 4; ++sw) {
        g_hw.bp_regs[0xF6u + sw * 2] = 0x04u; // Identity swap table: R=0, G=1
        g_hw.bp_regs[0xF7u + sw * 2] = 0x0Eu; // Identity swap table: B=2, A=3
    }
    gx_reset_draw_list(&g_hw.gx_staging);
    gx_reset_draw_list(&g_hw.gx_present);
    g_hw.gx_staging.efb_w = 640u;
    g_hw.gx_staging.efb_h = 480u;
    g_hw.gx_staging.disp_w = 640u;
    g_hw.gx_staging.disp_h = 480u;
    g_hw.gx_staging.clear_w = 640u;
    g_hw.gx_staging.clear_h = 528u;
    g_hw.gx_present.efb_w = 640u;
    g_hw.gx_present.efb_h = 480u;
    g_hw.gx_present.disp_w = 640u;
    g_hw.gx_present.disp_h = 480u;
    g_hw.gx_present.clear_w = 640u;
    g_hw.gx_present.clear_h = 528u;
    g_hw.dvd_cache_fp = NULL;
    g_hw.dvd_cache_idx = -1;
    g_hw.perf_freq = SDL_GetPerformanceFrequency();
    if (g_hw.perf_freq == 0u) g_hw.perf_freq = 1000000000ULL;
    uint64_t now_perf = SDL_GetPerformanceCounter();
    g_hw.tb_last_perf = now_perf;
    g_hw.tb_rem = 0u;
    g_hw.next_frame_tick = now_perf;
    g_hw.next_vi_tick = now_perf;
    g_hw.last_copy_disp_tick = now_perf;
    g_hw.fps_window_start_tick = now_perf;
    g_hw.diag_window_start_tick = now_perf;
    g_hw.diag_ai_q_min = 0xFFFFFFFFu;
    g_hw.last_tick_ms = g_hw.headless ? 0 : SDL_GetTicks();
    return 1;
}

void wii_hw_shutdown(void) {
    if (!g_hw.initialized) return;
    for (int i = 0; i < MAX_CONTROLLERS; ++i) {
        if (g_hw.controllers[i]) {
            SDL_GameControllerClose(g_hw.controllers[i]);
            g_hw.controllers[i] = NULL;
            g_hw.controller_ids[i] = -1;
        }
        if (g_hw.joysticks[i]) {
            SDL_JoystickClose(g_hw.joysticks[i]);
            g_hw.joysticks[i] = NULL;
            g_hw.joystick_ids[i] = -1;
        }
    }
    if (g_hw.audio_dev) {
        SDL_CloseAudioDevice(g_hw.audio_dev);
        g_hw.audio_dev = 0;
    }
    if (g_hw.xfb_tex) {
        glDeleteTextures(1, &g_hw.xfb_tex);
        g_hw.xfb_tex = 0;
    }
    gx_shutdown_gl();
    free(g_hw.xfb_rgba);
    g_hw.xfb_rgba = NULL;
    free(g_hw.aram_mem);
    g_hw.aram_mem = NULL;
    if (g_hw.dvd_cache_fp) {
        fclose(g_hw.dvd_cache_fp);
        g_hw.dvd_cache_fp = NULL;
        g_hw.dvd_cache_idx = -1;
    }
    free(g_hw.fst_entries);
    g_hw.fst_entries = NULL;
    free(g_hw.fst_path_pool);
    g_hw.fst_path_pool = NULL;
    free(g_hw.fst_blob);
    g_hw.fst_blob = NULL;
    g_hw.fst_count = 0;
    if (g_hw.gl_ctx) {
        SDL_GL_DeleteContext(g_hw.gl_ctx);
        g_hw.gl_ctx = NULL;
    }
    if (g_hw.window) {
        SDL_DestroyWindow(g_hw.window);
        g_hw.window = NULL;
    }
    if (!g_hw.headless) {
        SDL_Quit();
    }
    g_hw.initialized = 0;
}

static uint32_t clamp_u8(int v) {
    if (v < 0) return 0;
    if (v > 255) return 255;
    return (uint32_t)v;
}

static int decode_xfb_to_rgba(CPUState* cpu, uint32_t xfb_addr) {
    if (!g_hw.xfb_rgba || xfb_addr == 0) return 0;
    // Wii VI_HSW (0xCC00203A -> vi_regs[0x1D]):
    //   bits 0..7  = STD (stride in 16-byte units = 8 pixels; 2x row stride in interlaced mode)
    //   bits 8..14 = WPL (words per line in 32-byte units = 16 pixels)
    uint32_t hsw = g_hw.vi_regs[0x1D];
    uint32_t std_bytes = (hsw & 0xFFu) * 16u;
    uint32_t wpl_bytes = ((hsw >> 8) & 0x7Fu) * 32u;
    uint32_t row_bytes = wpl_bytes ? wpl_bytes : (g_hw.xfb_w * 2u);
    uint32_t stride_bytes = std_bytes ? std_bytes : row_bytes;
    // In interlaced mode STD is 2x WPL (skipping alternating field rows); reading the full 480-row
    // progressive buffer from TFBL requires the single-row stride (row_bytes) to avoid reading past XFB.
    if (wpl_bytes != 0u && std_bytes == wpl_bytes * 2u) {
        stride_bytes = wpl_bytes;
    }
    if (stride_bytes < g_hw.xfb_w * 2u) stride_bytes = g_hw.xfb_w * 2u;
    uint32_t byte_len = stride_bytes * g_hw.xfb_h;
    const uint8_t* xfb = wii_translate_ptr(cpu, xfb_addr, byte_len);
    if (!xfb) return 0;

    // Quick check if XFB contains non-zero image data
    int has_pixels = 0;
    for (uint32_t i = 0; i < byte_len; i += 64) {
        if (xfb[i] != 0 || xfb[i + 1] != 0) {
            has_pixels = 1;
            break;
        }
    }
    if (!has_pixels) return 0;

    // Decode Wii big-endian YUYV (Y0 U Y1 V) to RGBA8888 using exact VI row stride
    for (uint32_t row = 0; row < g_hw.xfb_h; ++row) {
        const uint8_t* line = xfb + row * stride_bytes;
        uint32_t* dst_row = g_hw.xfb_rgba + row * g_hw.xfb_w;
        for (uint32_t x = 0; x < g_hw.xfb_w; x += 2) {
            uint32_t off = x * 2u;
            uint8_t y0_raw = line[off + 0];
            uint8_t u_raw  = line[off + 1];
            uint8_t y1_raw = line[off + 2];
            uint8_t v_raw  = line[off + 3];

            // Uninitialized/zeroed XFB RAM (u=0, v=0) would otherwise decode to bright green (0,154,0)
            if (u_raw == 0u && v_raw == 0u) {
                if (y0_raw < 16u && y1_raw < 16u) {
                    dst_row[x + 0] = 0xFF000000u;
                    dst_row[x + 1] = 0xFF000000u;
                    continue;
                }
                u_raw = 128u;
                v_raw = 128u;
            }

            int c0 = (y0_raw > 16u) ? ((int)y0_raw - 16) : 0;
            int c1 = (y1_raw > 16u) ? ((int)y1_raw - 16) : 0;
            int u  = (int)u_raw - 128;
            int v  = (int)v_raw - 128;

            int r0 = (298 * c0 + 409 * v + 128) >> 8;
            int g0 = (298 * c0 - 100 * u - 208 * v + 128) >> 8;
            int b0 = (298 * c0 + 516 * u + 128) >> 8;

            int r1 = (298 * c1 + 409 * v + 128) >> 8;
            int g1 = (298 * c1 - 100 * u - 208 * v + 128) >> 8;
            int b1 = (298 * c1 + 516 * u + 128) >> 8;

            dst_row[x + 0] = (0xFFu << 24) | (clamp_u8(b0) << 16) | (clamp_u8(g0) << 8) | clamp_u8(r0);
            dst_row[x + 1] = (0xFFu << 24) | (clamp_u8(b1) << 16) | (clamp_u8(g1) << 8) | clamp_u8(r1);
        }
    }
    return 1;
}

static void ipc_pump_replies(CPUState* cpu);
static void bt_flush_intr_urbs(CPUState* cpu);
static void bt_flush_bulk_urbs(CPUState* cpu);
static void bt_send_wiimote_input_report(CPUState* cpu);

static void bt_send_acl_l2cap(uint16_t handle, uint16_t cid, const uint8_t* payload, uint16_t plen);

static void hw_poll_sdl_events(CPUState* cpu) {
    if (g_hw.headless || !g_hw.window) return;
    uint32_t ev_pad0 = 0u, ev_wpad0 = 0u, ev_classic0 = 0u;
    SDL_Event ev;
    while (SDL_PollEvent(&ev)) {
        if (ev.type == SDL_QUIT) {
            cpu->halted = 1;
        } else if (ev.type == SDL_WINDOWEVENT) {
            if (ev.window.event == SDL_WINDOWEVENT_FOCUS_LOST) {
                g_hw.kb_pad_buttons = 0u;
                g_hw.kb_wpad_buttons = 0u;
                g_hw.kb_classic_buttons = 0u;
                g_hw.kb_stick_mask = 0;
                g_hw.kb_cstick_mask = 0;
                g_hw.kb_stick_x = g_hw.kb_stick_y = 0;
                g_hw.kb_cstick_x = g_hw.kb_cstick_y = 0;
                g_hw.mouse_pad_buttons = 0u;
                g_hw.mouse_wpad_buttons = 0u;
                hw_set_controller_rumble(0);
            } else if ((ev.window.event == SDL_WINDOWEVENT_RESIZED ||
                        ev.window.event == SDL_WINDOWEVENT_SIZE_CHANGED) &&
                       ev.window.data1 > 0 && ev.window.data2 > 0) {
                g_hw.width = ev.window.data1;
                g_hw.height = ev.window.data2;
            }
        } else if (ev.type == SDL_CONTROLLERDEVICEADDED) {
            open_game_controller(ev.cdevice.which);
        } else if (ev.type == SDL_JOYDEVICEADDED) {
            open_game_controller(ev.jdevice.which);
        } else if (ev.type == SDL_CONTROLLERDEVICEREMOVED) {
            close_game_controller_by_id(ev.cdevice.which);
        } else if (ev.type == SDL_JOYDEVICEREMOVED) {
            close_game_controller_by_id(ev.jdevice.which);
        } else if (ev.type == SDL_MOUSEMOTION && g_hw.input_cfg.mouse_ir) {
            int vx = g_hw.present_vp_x;
            int vy = g_hw.present_vp_y;
            int vw = g_hw.present_vp_w;
            int vh = g_hw.present_vp_h;
            int mw = g_hw.width > 0 ? g_hw.width : 640;
            int mh = g_hw.height > 0 ? g_hw.height : 480;
            SDL_GetWindowSize(g_hw.window, &mw, &mh);
            if (vw <= 0 || vh <= 0) { vx = 0; vy = 0; vw = mw; vh = mh; }
            if (vw > 0 && vh > 0) {
                int top_y = mh - (vy + vh); // Convert GL bottom-up viewport Y to SDL top-down Y
                float nx = (float)(ev.motion.x - vx) / (float)vw;
                float ny = (float)(ev.motion.y - top_y) / (float)vh;
                if (nx < 0.0f) nx = 0.0f; else if (nx > 1.0f) nx = 1.0f;
                if (ny < 0.0f) ny = 0.0f; else if (ny > 1.0f) ny = 1.0f;
                g_hw.mouse_ir_x = nx;
                g_hw.mouse_ir_y = ny;
                g_hw.mouse_ir_active = 1;
            }
        } else if ((ev.type == SDL_MOUSEBUTTONDOWN || ev.type == SDL_MOUSEBUTTONUP) && g_hw.input_cfg.mouse_buttons) {
            int pressed = (ev.type == SDL_MOUSEBUTTONDOWN);
            uint32_t pm = 0, wm = 0;
            if (ev.button.button == SDL_BUTTON_LEFT)  { pm = WII_PAD_A; wm = WII_WPAD_2 | WII_WPAD_A; }
            if (ev.button.button == SDL_BUTTON_RIGHT) { pm = WII_PAD_B; wm = WII_WPAD_1 | WII_WPAD_B; }
            if (pressed) {
                hw_set_active_input_mode(WII_INPUT_MODE_KEYBOARD, "KB");
                g_hw.mouse_pad_buttons |= pm;
                g_hw.mouse_wpad_buttons |= wm;
                ev_pad0 |= pm; ev_wpad0 |= wm;
            } else {
                g_hw.mouse_pad_buttons &= ~pm;
                g_hw.mouse_wpad_buttons &= ~wm;
            }
        } else if (ev.type == SDL_JOYHATMOTION) {
            if (is_managed_game_controller_id(ev.jhat.which)) continue;
            g_hw.joy_hat_state = ev.jhat.value;
            const WiiInputConfig* ic = &g_hw.input_cfg;
            if (ev.jhat.value != 0u) hw_set_active_input_mode(WII_INPUT_MODE_XBOX, "PAD");
            if (ev.jhat.value & SDL_HAT_UP)    { ev_pad0 |= WII_PAD_UP;    ev_classic0 |= WII_CLASSIC_UP;    ev_wpad0 |= wpad_dpad_bit(0, ic->sideways_dpad); }
            if (ev.jhat.value & SDL_HAT_DOWN)  { ev_pad0 |= WII_PAD_DOWN;  ev_classic0 |= WII_CLASSIC_DOWN;  ev_wpad0 |= wpad_dpad_bit(1, ic->sideways_dpad); }
            if (ev.jhat.value & SDL_HAT_LEFT)  { ev_pad0 |= WII_PAD_LEFT;  ev_classic0 |= WII_CLASSIC_LEFT;  ev_wpad0 |= wpad_dpad_bit(2, ic->sideways_dpad); }
            if (ev.jhat.value & SDL_HAT_RIGHT) { ev_pad0 |= WII_PAD_RIGHT; ev_classic0 |= WII_CLASSIC_RIGHT; ev_wpad0 |= wpad_dpad_bit(3, ic->sideways_dpad); }
        } else if (ev.type == SDL_JOYBUTTONDOWN || ev.type == SDL_JOYBUTTONUP) {
            if (is_managed_game_controller_id(ev.jbutton.which)) continue;
            int pressed = (ev.type == SDL_JOYBUTTONDOWN);
            uint32_t pm = 0, wm = 0, cm = 0;
            // Generic HID gamepad button mapping fallback (only when not handled by SDL_GameController)
            switch (ev.jbutton.button) {
                case 0: pm |= WII_PAD_A;     cm |= WII_CLASSIC_A;     wm |= WII_WPAD_2; break;               // Cross / A (Confirm)
                case 1: pm |= WII_PAD_B;     cm |= WII_CLASSIC_B;     wm |= WII_WPAD_1; break;               // Circle / B (Back)
                case 2: pm |= WII_PAD_Y;     cm |= WII_CLASSIC_Y;     wm |= WII_WPAD_B | WII_WPAD_1; break;  // Triangle / Y (Status)
                case 3: pm |= WII_PAD_X;     cm |= WII_CLASSIC_X;     wm |= WII_WPAD_B | WII_WPAD_2; break;  // Square / X (Unit)
                case 4: pm |= WII_PAD_L;     cm |= WII_CLASSIC_L;     wm |= WII_WPAD_B | WII_WPAD_A; break;  // L1 (Zoom)
                case 5: pm |= WII_PAD_R;     cm |= WII_CLASSIC_R;     wm |= WII_WPAD_MINUS; break;           // R1 (HUD)
                case 6: pm |= WII_PAD_L;     cm |= WII_CLASSIC_ZL;    wm |= WII_WPAD_B | WII_WPAD_A; break;  // L2 (Zoom)
                case 7: pm |= WII_PAD_Z;     cm |= WII_CLASSIC_ZR;    wm |= WII_WPAD_A; break;               // R2 (Map Menu)
                case 8: pm |= WII_PAD_Z;     cm |= WII_CLASSIC_MINUS; wm |= WII_WPAD_A; break;               // Share (Map Menu)
                case 9: pm |= WII_PAD_START; cm |= WII_CLASSIC_PLUS;  wm |= WII_WPAD_PLUS; break;            // Options / Start
                case 10:                     cm |= WII_CLASSIC_HOME;  wm |= WII_WPAD_HOME; break;            // Home / PS
                default: break;
            }
            if (pressed) {
                hw_set_active_input_mode(WII_INPUT_MODE_XBOX, "PAD");
                g_hw.joy_pad_buttons     |= pm;
                g_hw.joy_wpad_buttons    |= wm;
                g_hw.joy_classic_buttons |= cm;
                ev_pad0 |= pm; ev_wpad0 |= wm; ev_classic0 |= cm;
            } else {
                g_hw.joy_pad_buttons     &= ~pm;
                g_hw.joy_wpad_buttons    &= ~wm;
                g_hw.joy_classic_buttons &= ~cm;
            }
        } else if (ev.type == SDL_CONTROLLERBUTTONDOWN || ev.type == SDL_CONTROLLERBUTTONUP) {
            int pressed = (ev.type == SDL_CONTROLLERBUTTONDOWN);
            const WiiInputConfig* ic = &g_hw.input_cfg;
            int swap_ab = ic->nintendo_face_layout;
            uint32_t pm = 0, wm = 0, cm = 0;
            int btn = ev.cbutton.button;
            if (swap_ab) {
                if (btn == SDL_CONTROLLER_BUTTON_A) btn = SDL_CONTROLLER_BUTTON_B;
                else if (btn == SDL_CONTROLLER_BUTTON_B) btn = SDL_CONTROLLER_BUTTON_A;
                else if (btn == SDL_CONTROLLER_BUTTON_X) btn = SDL_CONTROLLER_BUTTON_Y;
                else if (btn == SDL_CONTROLLER_BUTTON_Y) btn = SDL_CONTROLLER_BUTTON_X;
            }
            switch (btn) {
                case SDL_CONTROLLER_BUTTON_A:
                    pm |= WII_PAD_A;     cm |= WII_CLASSIC_A;     wm |= WII_WPAD_2; break;
                case SDL_CONTROLLER_BUTTON_B:
                    pm |= WII_PAD_B;     cm |= WII_CLASSIC_B;     wm |= WII_WPAD_1; break;
                case SDL_CONTROLLER_BUTTON_X:
                    pm |= WII_PAD_X;     cm |= WII_CLASSIC_X;     wm |= WII_WPAD_B | WII_WPAD_2; break;
                case SDL_CONTROLLER_BUTTON_Y:
                    pm |= WII_PAD_Y;     cm |= WII_CLASSIC_Y;     wm |= WII_WPAD_B | WII_WPAD_1; break;
                case SDL_CONTROLLER_BUTTON_LEFTSHOULDER:
                    pm |= WII_PAD_L;     cm |= WII_CLASSIC_L;     wm |= WII_WPAD_B | WII_WPAD_A; break;
                case SDL_CONTROLLER_BUTTON_RIGHTSHOULDER:
                    pm |= WII_PAD_R;     cm |= WII_CLASSIC_R;     wm |= WII_WPAD_MINUS; break;
                case SDL_CONTROLLER_BUTTON_LEFTSTICK:
                    pm |= WII_PAD_Z;     cm |= WII_CLASSIC_ZL;    wm |= WII_WPAD_A; break;
                case SDL_CONTROLLER_BUTTON_RIGHTSTICK:
                    pm |= WII_PAD_R;     cm |= WII_CLASSIC_ZR;    wm |= WII_WPAD_MINUS; break;
                case SDL_CONTROLLER_BUTTON_START:
                    pm |= WII_PAD_START; cm |= WII_CLASSIC_PLUS;  wm |= WII_WPAD_PLUS; break;
                case SDL_CONTROLLER_BUTTON_BACK:
                    pm |= WII_PAD_Z;     cm |= WII_CLASSIC_MINUS; wm |= WII_WPAD_A; break;
                case SDL_CONTROLLER_BUTTON_GUIDE:
                    cm |= WII_CLASSIC_HOME; wm |= WII_WPAD_HOME; break;
                case SDL_CONTROLLER_BUTTON_DPAD_UP:
                    pm |= WII_PAD_UP; cm |= WII_CLASSIC_UP; wm |= wpad_dpad_bit(0, ic->sideways_dpad); break;
                case SDL_CONTROLLER_BUTTON_DPAD_DOWN:
                    pm |= WII_PAD_DOWN; cm |= WII_CLASSIC_DOWN; wm |= wpad_dpad_bit(1, ic->sideways_dpad); break;
                case SDL_CONTROLLER_BUTTON_DPAD_LEFT:
                    pm |= WII_PAD_LEFT; cm |= WII_CLASSIC_LEFT; wm |= wpad_dpad_bit(2, ic->sideways_dpad); break;
                case SDL_CONTROLLER_BUTTON_DPAD_RIGHT:
                    pm |= WII_PAD_RIGHT; cm |= WII_CLASSIC_RIGHT; wm |= wpad_dpad_bit(3, ic->sideways_dpad); break;
                default:
#ifdef SDL_CONTROLLER_BUTTON_TOUCHPAD
                    if (btn == SDL_CONTROLLER_BUTTON_TOUCHPAD) {
                        pm |= WII_PAD_Z; cm |= WII_CLASSIC_MINUS; wm |= WII_WPAD_A;
                    }
#endif
                    break;
            }
            if (pressed) {
                for (int ci = 0; ci < MAX_CONTROLLERS; ++ci) {
                    if (g_hw.controllers[ci] && g_hw.controller_ids[ci] == ev.cbutton.which) {
                        hw_set_active_input_mode(g_hw.controller_prompt_mode[ci], g_hw.controller_short_tag[ci]);
                        break;
                    }
                }
                // Controller chord L1 + R1 + Options opens/closes the QoL Tabbed Menu
                SDL_GameController* ev_gc = NULL;
                for (int ci = 0; ci < MAX_CONTROLLERS; ++ci) {
                    if (g_hw.controllers[ci] && g_hw.controller_ids[ci] == ev.cbutton.which) {
                        ev_gc = g_hw.controllers[ci]; break;
                    }
                }
                if (ev_gc &&
                    SDL_GameControllerGetButton(ev_gc, SDL_CONTROLLER_BUTTON_LEFTSHOULDER) &&
                    SDL_GameControllerGetButton(ev_gc, SDL_CONTROLLER_BUTTON_RIGHTSHOULDER) &&
                    SDL_GameControllerGetButton(ev_gc, SDL_CONTROLLER_BUTTON_START)) {
                    if (!g_hw.menu_combo_latch) {
                        g_hw.menu_combo_latch = 1u;
                        g_hw.menu_open = !g_hw.menu_open;
                        if (g_hw.menu_open) {
                            qol_refresh_save_slots();
                            g_hw.menu_sel = 0;
                            g_hw.menu_scroll = 0;
                            g_hw.kb_pad_buttons = g_hw.kb_wpad_buttons = g_hw.kb_classic_buttons = 0u;
                        }
                    }
                    continue;
                }
                if (g_hw.menu_open) {
                    int mbtn = ev.cbutton.button;
                    if (mbtn == SDL_CONTROLLER_BUTTON_LEFTSHOULDER) {
                        g_hw.menu_tab = (g_hw.menu_tab + 3) % 4;
                        g_hw.menu_sel = 0; g_hw.menu_scroll = 0;
                    } else if (mbtn == SDL_CONTROLLER_BUTTON_RIGHTSHOULDER) {
                        g_hw.menu_tab = (g_hw.menu_tab + 1) % 4;
                        g_hw.menu_sel = 0; g_hw.menu_scroll = 0;
                    } else if (mbtn == SDL_CONTROLLER_BUTTON_B) {
                        g_hw.menu_open = 0;
                    } else if (mbtn == SDL_CONTROLLER_BUTTON_DPAD_UP) {
                        if (g_hw.menu_sel > 0) --g_hw.menu_sel;
                    } else if (mbtn == SDL_CONTROLLER_BUTTON_DPAD_DOWN) {
                        int max_i = (g_hw.menu_tab == 0) ? (WII_MAX_SAVE_SLOTS - 1) :
                                    (g_hw.menu_tab == 1) ? ((g_hw.cheat_count > 0) ? g_hw.cheat_count - 1 : 0) :
                                    (g_hw.menu_tab == 2) ? g_hw.mod_count : 6;
                        if (g_hw.menu_sel < max_i) ++g_hw.menu_sel;
                    } else if (mbtn == SDL_CONTROLLER_BUTTON_DPAD_LEFT && g_hw.menu_tab == 0) {
                        g_hw.menu_sub_act = (g_hw.menu_sub_act + 2) % 3;
                    } else if (mbtn == SDL_CONTROLLER_BUTTON_DPAD_RIGHT && g_hw.menu_tab == 0) {
                        g_hw.menu_sub_act = (g_hw.menu_sub_act + 1) % 3;
                    } else if (mbtn == SDL_CONTROLLER_BUTTON_A) {
                        extern void qol_menu_activate(void);
                        qol_menu_activate();
                    }
                    continue;
                }
                static uint32_t s_cbtn_logs = 0u;
                if (s_cbtn_logs < 16u) {
                    ++s_cbtn_logs;
                    fprintf(stderr, "[Input] Controller btn=%d -> wpad=0x%04X pad=0x%04X (%s)\n",
                            (int)ev.cbutton.button, wm, pm, g_hw.active_input_tag);
                }
                ev_pad0 |= pm;
                ev_wpad0 |= wm;
                ev_classic0 |= cm;
            } else {
                g_hw.menu_combo_latch = 0u;
            }
        } else if (ev.type == SDL_KEYDOWN || ev.type == SDL_KEYUP) {
            int pressed = (ev.type == SDL_KEYDOWN);
            SDL_Keycode sym = ev.key.keysym.sym;
            Uint16 mod = ev.key.keysym.mod;
            const WiiInputConfig* ic = &g_hw.input_cfg;
            if (pressed && !ev.key.repeat) {
                if (sym == SDLK_F9) {
                    g_hw.menu_open = !g_hw.menu_open;
                    if (g_hw.menu_open) {
                        qol_refresh_save_slots();
                        g_hw.menu_sel = 0;
                        g_hw.menu_scroll = 0;
                        g_hw.kb_pad_buttons = g_hw.kb_wpad_buttons = g_hw.kb_classic_buttons = 0u;
                        g_hw.kb_stick_mask = g_hw.kb_cstick_mask = 0;
                        g_hw.kb_stick_x = g_hw.kb_stick_y = g_hw.kb_cstick_x = g_hw.kb_cstick_y = 0;
                    }
                    continue;
                }
                if (sym == SDLK_F5) {
                    g_hw.pending_save_slot = g_hw.active_save_slot;
                    continue;
                }
                if (sym == SDLK_F6) {
                    g_hw.active_save_slot = (g_hw.active_save_slot % WII_MAX_SAVE_SLOTS) + 1;
                    char tb[64];
                    snprintf(tb, sizeof(tb), "ACTIVE SAVE SLOT: %d", g_hw.active_save_slot);
                    qol_set_toast(tb);
                    continue;
                }
                if (sym == SDLK_F7) {
                    if (g_hw.save_slots[g_hw.active_save_slot - 1].exists) {
                        g_hw.pending_load_slot = g_hw.active_save_slot;
                    } else {
                        char tb[64];
                        snprintf(tb, sizeof(tb), "SLOT %d IS EMPTY", g_hw.active_save_slot);
                        qol_set_toast(tb);
                    }
                    continue;
                }
                if (g_hw.menu_open) {
                    hw_set_active_input_mode(WII_INPUT_MODE_KEYBOARD, "KB");
                    if (sym == SDLK_ESCAPE || sym == SDLK_x || sym == SDLK_BACKSPACE) {
                        g_hw.menu_open = 0;
                    } else if (sym == SDLK_1) { g_hw.menu_tab = 0; g_hw.menu_sel = 0; g_hw.menu_scroll = 0; }
                    else if (sym == SDLK_2) { g_hw.menu_tab = 1; g_hw.menu_sel = 0; g_hw.menu_scroll = 0; }
                    else if (sym == SDLK_3) { g_hw.menu_tab = 2; g_hw.menu_sel = 0; g_hw.menu_scroll = 0; }
                    else if (sym == SDLK_4) { g_hw.menu_tab = 3; g_hw.menu_sel = 0; g_hw.menu_scroll = 0; }
                    else if (sym == SDLK_q) { g_hw.menu_tab = (g_hw.menu_tab + 3) % 4; g_hw.menu_sel = 0; g_hw.menu_scroll = 0; }
                    else if (sym == SDLK_e || sym == SDLK_TAB) { g_hw.menu_tab = (g_hw.menu_tab + 1) % 4; g_hw.menu_sel = 0; g_hw.menu_scroll = 0; }
                    else if (sym == SDLK_UP || sym == SDLK_w) { if (g_hw.menu_sel > 0) --g_hw.menu_sel; }
                    else if (sym == SDLK_DOWN || sym == SDLK_s) {
                        int max_i = (g_hw.menu_tab == 0) ? (WII_MAX_SAVE_SLOTS - 1) :
                                    (g_hw.menu_tab == 1) ? ((g_hw.cheat_count > 0) ? g_hw.cheat_count - 1 : 0) :
                                    (g_hw.menu_tab == 2) ? g_hw.mod_count : 6;
                        if (g_hw.menu_sel < max_i) ++g_hw.menu_sel;
                    } else if ((sym == SDLK_LEFT || sym == SDLK_a) && g_hw.menu_tab == 0) {
                        g_hw.menu_sub_act = (g_hw.menu_sub_act + 2) % 3;
                    } else if ((sym == SDLK_RIGHT || sym == SDLK_d) && g_hw.menu_tab == 0) {
                        g_hw.menu_sub_act = (g_hw.menu_sub_act + 1) % 3;
                    } else if (sym == SDLK_RETURN || sym == SDLK_KP_ENTER || sym == SDLK_SPACE || sym == SDLK_z) {
                        extern void qol_menu_activate(void);
                        qol_menu_activate();
                    }
                    continue;
                }
                if (sym == SDLK_ESCAPE) {
                    cpu->halted = 1;
                    continue;
                }
                if (sym == SDLK_F1) {
                    static const char* kHudNames[3] = { "Hidden", "Compact Bar", "Expanded Guide" };
                    g_hw.hud_prompts_mode = (g_hw.hud_prompts_mode + 1) % 3;
                    fprintf(stderr, "[HUD] Prompts mode: %s\n", kHudNames[g_hw.hud_prompts_mode]);
                    continue;
                }
                if (sym == SDLK_F11 || ((sym == SDLK_RETURN || sym == SDLK_KP_ENTER) && (mod & KMOD_ALT))) {
                    g_hw.gfx_fullscreen = !g_hw.gfx_fullscreen;
                    SDL_SetWindowFullscreen(g_hw.window, g_hw.gfx_fullscreen ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0u);
                    fprintf(stderr, "[GFX] Fullscreen: %s\n", g_hw.gfx_fullscreen ? "ON" : "OFF");
                    continue;
                }
                if (sym == SDLK_F2) {
                    static const char* kShNames[3] = { "Modern PC", "Crisp HD", "Original Wii" };
                    g_hw.gfx_shader_mode = (g_hw.gfx_shader_mode + 1) % 3;
                    fprintf(stderr, "[GFX] Shader mode: %s\n", kShNames[g_hw.gfx_shader_mode]);
                    continue;
                }
                if (sym == SDLK_F3) {
                    g_hw.gfx_ir_scale_override = (g_hw.gfx_ir_scale_override + 1) % 5;
                    fprintf(stderr, "[GFX] Internal resolution: %s\n",
                            g_hw.gfx_ir_scale_override == 0 ? "Auto (3x-4x)" :
                            g_hw.gfx_ir_scale_override == 1 ? "1x (640x528)" :
                            g_hw.gfx_ir_scale_override == 2 ? "2x (1280x1056)" :
                            g_hw.gfx_ir_scale_override == 3 ? "3x (1920x1584)" : "4x (2560x2112)");
                    continue;
                }
                if (sym == SDLK_F4) {
                    static const char* kArNames[3] = { "16:9 Widescreen", "4:3 Classic", "Stretch" };
                    g_hw.gfx_aspect_mode = (g_hw.gfx_aspect_mode + 1) % 3;
                    fprintf(stderr, "[GFX] Aspect mode: %s\n", kArNames[g_hw.gfx_aspect_mode]);
                    continue;
                }
            }
            uint32_t pm = 0, wm = 0, cm = 0;
            if (sym == ic->key_a || sym == SDLK_z || sym == SDLK_SPACE) { pm |= WII_PAD_A;     cm |= WII_CLASSIC_A;     wm |= WII_WPAD_2; }
            if (sym == ic->key_b || sym == SDLK_x || sym == SDLK_BACKSPACE) { pm |= WII_PAD_B; cm |= WII_CLASSIC_B;    wm |= WII_WPAD_1; }
            if (sym == ic->key_x)          { pm |= WII_PAD_X;     cm |= WII_CLASSIC_X;     wm |= WII_WPAD_B | WII_WPAD_2; }
            if (sym == ic->key_y)          { pm |= WII_PAD_Y;     cm |= WII_CLASSIC_Y;     wm |= WII_WPAD_B | WII_WPAD_1; }
            if (sym == ic->key_l)          { pm |= WII_PAD_L;     cm |= WII_CLASSIC_L;     wm |= WII_WPAD_B | WII_WPAD_A; }
            if (sym == ic->key_r)          { pm |= WII_PAD_R;     cm |= WII_CLASSIC_R;     wm |= WII_WPAD_MINUS; }
            if (sym == ic->key_z)          { pm |= WII_PAD_Z;     cm |= WII_CLASSIC_ZR;    wm |= WII_WPAD_A; }
            if (sym == ic->key_zl)         { pm |= WII_PAD_L;     cm |= WII_CLASSIC_ZL;    wm |= WII_WPAD_B | WII_WPAD_A; }
            if (sym == ic->key_zr)         { pm |= WII_PAD_Z;     cm |= WII_CLASSIC_ZR;    wm |= WII_WPAD_A; }
            if ((sym == ic->key_start || sym == SDLK_RETURN || sym == SDLK_KP_ENTER) && !(mod & KMOD_ALT)) {
                pm |= WII_PAD_START; cm |= WII_CLASSIC_PLUS; wm |= WII_WPAD_PLUS;
            }
            if (sym == ic->key_plus)       { pm |= WII_PAD_START; cm |= WII_CLASSIC_PLUS;  wm |= WII_WPAD_PLUS; }
            if (sym == ic->key_minus)      { pm |= WII_PAD_Z;     cm |= WII_CLASSIC_MINUS; wm |= WII_WPAD_A; }
            if (sym == ic->key_home)       {                      cm |= WII_CLASSIC_HOME;  wm |= WII_WPAD_HOME; }
            if (sym == ic->key_dpad_left  || sym == SDLK_LEFT)  { pm |= WII_PAD_LEFT;  cm |= WII_CLASSIC_LEFT;  wm |= wpad_dpad_bit(2, ic->sideways_dpad); }
            if (sym == ic->key_dpad_right || sym == SDLK_RIGHT) { pm |= WII_PAD_RIGHT; cm |= WII_CLASSIC_RIGHT; wm |= wpad_dpad_bit(3, ic->sideways_dpad); }
            if (sym == ic->key_dpad_down  || sym == SDLK_DOWN)  { pm |= WII_PAD_DOWN;  cm |= WII_CLASSIC_DOWN;  wm |= wpad_dpad_bit(1, ic->sideways_dpad); }
            if (sym == ic->key_dpad_up    || sym == SDLK_UP)    { pm |= WII_PAD_UP;    cm |= WII_CLASSIC_UP;    wm |= wpad_dpad_bit(0, ic->sideways_dpad); }
            if (sym == ic->key_stick_left)  { if (pressed) g_hw.kb_stick_mask |= 1; else g_hw.kb_stick_mask &= ~1; }
            if (sym == ic->key_stick_right) { if (pressed) g_hw.kb_stick_mask |= 2; else g_hw.kb_stick_mask &= ~2; }
            if (sym == ic->key_stick_down)  { if (pressed) g_hw.kb_stick_mask |= 4; else g_hw.kb_stick_mask &= ~4; }
            if (sym == ic->key_stick_up)    { if (pressed) g_hw.kb_stick_mask |= 8; else g_hw.kb_stick_mask &= ~8; }
            if (sym == ic->key_cstick_left)  { if (pressed) g_hw.kb_cstick_mask |= 1; else g_hw.kb_cstick_mask &= ~1; }
            if (sym == ic->key_cstick_right) { if (pressed) g_hw.kb_cstick_mask |= 2; else g_hw.kb_cstick_mask &= ~2; }
            if (sym == ic->key_cstick_down)  { if (pressed) g_hw.kb_cstick_mask |= 4; else g_hw.kb_cstick_mask &= ~4; }
            if (sym == ic->key_cstick_up)    { if (pressed) g_hw.kb_cstick_mask |= 8; else g_hw.kb_cstick_mask &= ~8; }
            int dx = ((g_hw.kb_stick_mask & 2) ? 1 : 0) - ((g_hw.kb_stick_mask & 1) ? 1 : 0);
            int dy = ((g_hw.kb_stick_mask & 8) ? 1 : 0) - ((g_hw.kb_stick_mask & 4) ? 1 : 0);
            int smag = (dx != 0 && dy != 0) ? 70 : 96; // Normalize keyboard diagonal speed
            g_hw.kb_stick_x = (int8_t)(dx * smag);
            g_hw.kb_stick_y = (int8_t)(dy * smag);
            int cdx = ((g_hw.kb_cstick_mask & 2) ? 1 : 0) - ((g_hw.kb_cstick_mask & 1) ? 1 : 0);
            int cdy = ((g_hw.kb_cstick_mask & 8) ? 1 : 0) - ((g_hw.kb_cstick_mask & 4) ? 1 : 0);
            int cmag = (cdx != 0 && cdy != 0) ? 70 : 96;
            g_hw.kb_cstick_x = (int8_t)(cdx * cmag);
            g_hw.kb_cstick_y = (int8_t)(cdy * cmag);
            if (pressed) {
                if (pm != 0u || wm != 0u || cm != 0u || g_hw.kb_stick_mask != 0 || g_hw.kb_cstick_mask != 0) {
                    hw_set_active_input_mode(WII_INPUT_MODE_KEYBOARD, "KB");
                }
                g_hw.kb_pad_buttons |= pm;
                g_hw.kb_wpad_buttons |= wm;
                g_hw.kb_classic_buttons |= cm;
                if (!ev.key.repeat) { ev_pad0 |= pm; ev_wpad0 |= wm; ev_classic0 |= cm; }
            } else {
                g_hw.kb_pad_buttons &= ~pm;
                g_hw.kb_wpad_buttons &= ~wm;
                g_hw.kb_classic_buttons &= ~cm;
            }
        }
    }
    if (g_hw.menu_open) {
        // Keep game controls completely idle while the QoL menu is open
        memset(g_hw.pad_buttons, 0, sizeof(g_hw.pad_buttons));
        memset(g_hw.wpad_buttons, 0, sizeof(g_hw.wpad_buttons));
        memset(g_hw.classic_buttons, 0, sizeof(g_hw.classic_buttons));
        memset(g_hw.pad_stick_x, 0, sizeof(g_hw.pad_stick_x));
        memset(g_hw.pad_stick_y, 0, sizeof(g_hw.pad_stick_y));
        memset(g_hw.pad_cstick_x, 0, sizeof(g_hw.pad_cstick_x));
        memset(g_hw.pad_cstick_y, 0, sizeof(g_hw.pad_cstick_y));
        g_hw.latch_pad0 = g_hw.latch_wpad0 = g_hw.latch_classic0 = 0u;
        g_hw.latch_until_ms = 0u;
        return;
    }
    if (ev_pad0 != 0u || ev_wpad0 != 0u || ev_classic0 != 0u) {
        g_hw.latch_pad0 |= ev_pad0;
        g_hw.latch_wpad0 |= ev_wpad0;
        g_hw.latch_classic0 |= ev_classic0;
        g_hw.latch_until_ms = SDL_GetTicks() + 22u;
    }
    update_combined_inputs();
}

static uint64_t hw_frame_period_ticks(void) {
    uint32_t vi_fmt = ((uint32_t)g_hw.vi_regs[0x01] >> 8) & 3u;
    uint64_t target_hz = (vi_fmt == 1u) ? 50ULL : 60ULL; // PAL=50Hz (RFEP01), NTSC/EURGB60=60Hz
    uint64_t p = g_hw.perf_freq / target_hz;
    return p ? p : 1ULL;
}

static void hw_trigger_vi_retrace(CPUState* cpu) {
    g_hw.vi_regs[0x16] = (uint16_t)((g_hw.vi_regs[0x16] == 1u) ? 240u : 1u);
    for (int di = 0; di < 4; ++di) {
        size_t idx = (size_t)(0x18 + di * 2);
        if (g_hw.vi_regs[idx] & 0x1000u) {
            g_hw.vi_regs[idx] |= 0x8000u;
        }
    }
    if ((g_hw.si_regs[0x30 >> 2] & 0x80u) != 0u) {
        g_hw.si_regs[0x38 >> 2] |= 0x20000000u; // RDST0
        g_hw.si_regs[0x34 >> 2] |= 0x08000000u; // RDSTINT
    }
    if (cpu && !g_hw.menu_open) {
        qol_apply_cheats(cpu);
    }
}

static int gx_calc_efb_scale(int win_w, int win_h);
static void gx_hud_unbind_gl(void);

static const uint8_t* hud_glyph_5x7(char c) {
    static const uint8_t kSpace[7]  = {0x00,0x00,0x00,0x00,0x00,0x00,0x00};
    static const uint8_t kPlus[7]   = {0x00,0x04,0x04,0x1F,0x04,0x04,0x00};
    static const uint8_t kMinus[7]  = {0x00,0x00,0x00,0x1F,0x00,0x00,0x00};
    static const uint8_t kSlash[7]  = {0x01,0x02,0x02,0x04,0x08,0x08,0x10};
    static const uint8_t kColon[7]  = {0x00,0x04,0x04,0x00,0x04,0x04,0x00};
    static const uint8_t kDot[7]    = {0x00,0x00,0x00,0x00,0x00,0x0C,0x0C};
    static const uint8_t kLParen[7] = {0x02,0x04,0x08,0x08,0x08,0x04,0x02};
    static const uint8_t kRParen[7] = {0x08,0x04,0x02,0x02,0x02,0x04,0x08};
    static const uint8_t kDigits[10][7] = {
        {0x0E,0x11,0x13,0x15,0x19,0x11,0x0E}, // 0
        {0x04,0x0C,0x04,0x04,0x04,0x04,0x0E}, // 1
        {0x0E,0x11,0x01,0x02,0x04,0x08,0x1F}, // 2
        {0x1F,0x02,0x04,0x02,0x01,0x11,0x0E}, // 3
        {0x02,0x06,0x0A,0x12,0x1F,0x02,0x02}, // 4
        {0x1F,0x10,0x1E,0x01,0x01,0x11,0x0E}, // 5
        {0x06,0x08,0x10,0x1E,0x11,0x11,0x0E}, // 6
        {0x1F,0x01,0x02,0x04,0x08,0x08,0x08}, // 7
        {0x0E,0x11,0x11,0x0E,0x11,0x11,0x0E}, // 8
        {0x0E,0x11,0x11,0x0F,0x01,0x02,0x0C}, // 9
    };
    static const uint8_t kAlpha[26][7] = {
        {0x0E,0x11,0x11,0x1F,0x11,0x11,0x11}, // A
        {0x1E,0x11,0x11,0x1E,0x11,0x11,0x1E}, // B
        {0x0E,0x11,0x10,0x10,0x10,0x11,0x0E}, // C
        {0x1E,0x11,0x11,0x11,0x11,0x11,0x1E}, // D
        {0x1F,0x10,0x10,0x1E,0x10,0x10,0x1F}, // E
        {0x1F,0x10,0x10,0x1E,0x10,0x10,0x10}, // F
        {0x0E,0x11,0x10,0x17,0x11,0x11,0x0F}, // G
        {0x11,0x11,0x11,0x1F,0x11,0x11,0x11}, // H
        {0x0E,0x04,0x04,0x04,0x04,0x04,0x0E}, // I
        {0x07,0x02,0x02,0x02,0x02,0x12,0x0C}, // J
        {0x11,0x12,0x14,0x18,0x14,0x12,0x11}, // K
        {0x10,0x10,0x10,0x10,0x10,0x10,0x1F}, // L
        {0x11,0x1B,0x15,0x15,0x11,0x11,0x11}, // M
        {0x11,0x19,0x15,0x13,0x11,0x11,0x11}, // N
        {0x0E,0x11,0x11,0x11,0x11,0x11,0x0E}, // O
        {0x1E,0x11,0x11,0x1E,0x10,0x10,0x10}, // P
        {0x0E,0x11,0x11,0x11,0x15,0x12,0x0D}, // Q
        {0x1E,0x11,0x11,0x1E,0x14,0x12,0x11}, // R
        {0x0F,0x10,0x10,0x0E,0x01,0x01,0x1E}, // S
        {0x1F,0x04,0x04,0x04,0x04,0x04,0x04}, // T
        {0x11,0x11,0x11,0x11,0x11,0x11,0x0E}, // U
        {0x11,0x11,0x11,0x11,0x11,0x0A,0x04}, // V
        {0x11,0x11,0x11,0x15,0x15,0x1B,0x11}, // W
        {0x11,0x11,0x0A,0x04,0x0A,0x11,0x11}, // X
        {0x11,0x11,0x0A,0x04,0x04,0x04,0x04}, // Y
        {0x1F,0x01,0x02,0x04,0x08,0x10,0x1F}, // Z
    };
    if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
    if (c >= 'A' && c <= 'Z') return kAlpha[c - 'A'];
    if (c >= '0' && c <= '9') return kDigits[c - '0'];
    switch (c) {
        case '+': return kPlus;
        case '-': return kMinus;
        case '/': return kSlash;
        case ':': return kColon;
        case '.': return kDot;
        case '(': return kLParen;
        case ')': return kRParen;
        default:  return kSpace;
    }
}

static void hud_fill_rect(float x, float y, float w, float h, float r, float g, float b, float a) {
    glColor4f(r, g, b, a);
    glBegin(GL_QUADS);
    glVertex2f(x, y);
    glVertex2f(x + w, y);
    glVertex2f(x + w, y + h);
    glVertex2f(x, y + h);
    glEnd();
}

static void hud_stroke_rect(float x, float y, float w, float h, float t, float r, float g, float b, float a) {
    hud_fill_rect(x, y, w, t, r, g, b, a);
    hud_fill_rect(x, y + h - t, w, t, r, g, b, a);
    hud_fill_rect(x, y + t, t, h - 2.0f * t, r, g, b, a);
    hud_fill_rect(x + w - t, y + t, t, h - 2.0f * t, r, g, b, a);
}

static void hud_fill_circle(float cx, float cy, float rad, float r, float g, float b, float a) {
    glColor4f(r, g, b, a);
    glBegin(GL_TRIANGLE_FAN);
    glVertex2f(cx, cy);
    for (int i = 0; i <= 20; ++i) {
        float ang = (float)i * (6.2831853f / 20.0f);
        glVertex2f(cx + cosf(ang) * rad, cy + sinf(ang) * rad);
    }
    glEnd();
}

static void hud_stroke_circle(float cx, float cy, float rad, float lw, float r, float g, float b, float a) {
    glLineWidth(lw);
    glColor4f(r, g, b, a);
    glBegin(GL_LINE_LOOP);
    for (int i = 0; i < 20; ++i) {
        float ang = (float)i * (6.2831853f / 20.0f);
        glVertex2f(cx + cosf(ang) * rad, cy + sinf(ang) * rad);
    }
    glEnd();
}

static float hud_text_width(const char* s, int ps) {
    if (!s || !*s) return 0.0f;
    size_t n = strlen(s);
    return (float)(n * 6u - 1u) * (float)ps;
}

static void hud_draw_text(float x, float y, const char* s, int ps, float r, float g, float b, float a) {
    if (!s || !*s) return;
    glColor4f(r, g, b, a);
    glBegin(GL_QUADS);
    float cx = x;
    for (const char* p = s; *p; ++p) {
        const uint8_t* rows = hud_glyph_5x7(*p);
        for (int ry = 0; ry < 7; ++ry) {
            uint8_t bits = rows[ry];
            if (!bits) continue;
            for (int rx = 0; rx < 5; ++rx) {
                if ((bits >> (4 - rx)) & 1u) {
                    float px = cx + (float)(rx * ps);
                    float py = y + (float)(ry * ps);
                    glVertex2f(px, py);
                    glVertex2f(px + (float)ps, py);
                    glVertex2f(px + (float)ps, py + (float)ps);
                    glVertex2f(px, py + (float)ps);
                }
            }
        }
        cx += (float)(6 * ps);
    }
    glEnd();
}

static void hud_draw_ps_symbol(float cx, float cy, float rad, int sym, int pressed) {
    // Dark circular button cap
    if (pressed) {
        hud_fill_circle(cx, cy, rad, 0.36f, 0.28f, 0.10f, 0.96f);
        hud_stroke_circle(cx, cy, rad, 1.8f, 1.00f, 0.85f, 0.42f, 1.0f);
    } else {
        hud_fill_circle(cx, cy, rad, 0.12f, 0.14f, 0.20f, 0.94f);
        hud_stroke_circle(cx, cy, rad, 1.4f, 0.42f, 0.46f, 0.56f, 0.92f);
    }
    float sr = rad * 0.54f;
    glLineWidth(2.0f);
    if (sym == 0) { // Cross (blue)
        glColor4f(0.36f, 0.72f, 1.00f, 1.0f);
        glBegin(GL_LINES);
        glVertex2f(cx - sr, cy - sr); glVertex2f(cx + sr, cy + sr);
        glVertex2f(cx + sr, cy - sr); glVertex2f(cx - sr, cy + sr);
        glEnd();
    } else if (sym == 1) { // Circle (red)
        hud_stroke_circle(cx, cy, sr * 0.96f, 2.0f, 1.00f, 0.38f, 0.38f, 1.0f);
    } else if (sym == 2) { // Square (pink)
        glColor4f(0.95f, 0.50f, 0.85f, 1.0f);
        glBegin(GL_LINE_LOOP);
        glVertex2f(cx - sr, cy - sr);
        glVertex2f(cx + sr, cy - sr);
        glVertex2f(cx + sr, cy + sr);
        glVertex2f(cx - sr, cy + sr);
        glEnd();
    } else if (sym == 3) { // Triangle (green)
        glColor4f(0.30f, 0.88f, 0.62f, 1.0f);
        glBegin(GL_LINE_LOOP);
        glVertex2f(cx, cy - sr * 1.05f);
        glVertex2f(cx + sr * 1.08f, cy + sr * 0.85f);
        glVertex2f(cx - sr * 1.08f, cy + sr * 0.85f);
        glEnd();
    }
}

static float hud_draw_pill(float x, float cy, float h, const char* txt, int ps,
                           float br, float bg, float bb, int pressed) {
    float tw = hud_text_width(txt, ps);
    float pw = tw + (float)(ps * 6);
    if (pw < h) pw = h;
    float py = cy - h * 0.5f;
    if (pressed) {
        hud_fill_rect(x, py, pw, h, 0.40f, 0.30f, 0.08f, 0.96f);
        hud_stroke_rect(x, py, pw, h, 1.5f, 1.00f, 0.85f, 0.42f, 1.0f);
    } else {
        hud_fill_rect(x, py, pw, h, br, bg, bb, 0.92f);
        hud_stroke_rect(x, py, pw, h, 1.2f, br + 0.25f, bg + 0.25f, bb + 0.28f, 0.88f);
    }
    hud_draw_text(x + (pw - tw) * 0.5f, cy - (float)(7 * ps) * 0.5f, txt, ps,
                  pressed ? 1.00f : 0.95f, pressed ? 0.95f : 0.96f, pressed ? 0.72f : 0.99f, 1.0f);
    return pw;
}

typedef struct {
    const char* key_txt;
    const char* label;
    uint32_t    pad_mask;
    int         ps_sym; // 0=X,1=O,2=Sq,3=Tri, -1=pill
    float       r, g, b;
} HudPromptItem;

static void hud_build_items(HudPromptItem out[8], int mode, int nintendo_swap) {
    if (mode == WII_INPUT_MODE_PLAYSTATION) {
        out[0] = (HudPromptItem){ "X",   "CONFIRM", WII_PAD_A,     0, 0.14f, 0.22f, 0.36f };
        out[1] = (HudPromptItem){ "O",   "BACK",    WII_PAD_B,     1, 0.34f, 0.14f, 0.16f };
        out[2] = (HudPromptItem){ "SQ",  "UNIT",    WII_PAD_X,     2, 0.30f, 0.16f, 0.30f };
        out[3] = (HudPromptItem){ "TRI", "STATUS",  WII_PAD_Y,     3, 0.12f, 0.28f, 0.22f };
        out[4] = (HudPromptItem){ "L1",  "ZOOM",    WII_PAD_L,    -1, 0.16f, 0.18f, 0.25f };
        out[5] = (HudPromptItem){ "R1",  "HUD",     WII_PAD_R,    -1, 0.16f, 0.18f, 0.25f };
        out[6] = (HudPromptItem){ "R2",  "MENU",    WII_PAD_Z,    -1, 0.20f, 0.18f, 0.28f };
        out[7] = (HudPromptItem){ "OPT", "START",   WII_PAD_START,-1, 0.18f, 0.20f, 0.26f };
    } else if (mode == WII_INPUT_MODE_NINTENDO) {
        out[0] = (HudPromptItem){ nintendo_swap ? "A" : "B", "CONFIRM", WII_PAD_A, -1, 0.56f, 0.15f, 0.17f };
        out[1] = (HudPromptItem){ nintendo_swap ? "B" : "A", "BACK",    WII_PAD_B, -1, 0.50f, 0.38f, 0.08f };
        out[2] = (HudPromptItem){ nintendo_swap ? "X" : "Y", "UNIT",    WII_PAD_X, -1, 0.20f, 0.24f, 0.32f };
        out[3] = (HudPromptItem){ nintendo_swap ? "Y" : "X", "STATUS",  WII_PAD_Y, -1, 0.20f, 0.24f, 0.32f };
        out[4] = (HudPromptItem){ "L",  "ZOOM",  WII_PAD_L,    -1, 0.16f, 0.18f, 0.25f };
        out[5] = (HudPromptItem){ "R",  "HUD",   WII_PAD_R,    -1, 0.16f, 0.18f, 0.25f };
        out[6] = (HudPromptItem){ "ZR", "MENU",  WII_PAD_Z,    -1, 0.20f, 0.18f, 0.28f };
        out[7] = (HudPromptItem){ "+",  "START", WII_PAD_START,-1, 0.18f, 0.20f, 0.26f };
    } else if (mode == WII_INPUT_MODE_XBOX) {
        out[0] = (HudPromptItem){ "A",    "CONFIRM", WII_PAD_A,     -1, 0.13f, 0.42f, 0.20f };
        out[1] = (HudPromptItem){ "B",    "BACK",    WII_PAD_B,     -1, 0.56f, 0.15f, 0.15f };
        out[2] = (HudPromptItem){ "X",    "UNIT",    WII_PAD_X,     -1, 0.14f, 0.30f, 0.56f };
        out[3] = (HudPromptItem){ "Y",    "STATUS",  WII_PAD_Y,     -1, 0.56f, 0.42f, 0.08f };
        out[4] = (HudPromptItem){ "LB",   "ZOOM",    WII_PAD_L,     -1, 0.16f, 0.18f, 0.25f };
        out[5] = (HudPromptItem){ "RB",   "HUD",     WII_PAD_R,     -1, 0.16f, 0.18f, 0.25f };
        out[6] = (HudPromptItem){ "RT",   "MENU",    WII_PAD_Z,     -1, 0.20f, 0.18f, 0.28f };
        out[7] = (HudPromptItem){ "MENU", "START",   WII_PAD_START, -1, 0.18f, 0.20f, 0.26f };
    } else {
        out[0] = (HudPromptItem){ "Z",   "CONFIRM", WII_PAD_A,     -1, 0.16f, 0.22f, 0.32f };
        out[1] = (HudPromptItem){ "X",   "BACK",    WII_PAD_B,     -1, 0.32f, 0.16f, 0.18f };
        out[2] = (HudPromptItem){ "C",   "UNIT",    WII_PAD_X,     -1, 0.18f, 0.22f, 0.30f };
        out[3] = (HudPromptItem){ "V",   "STATUS",  WII_PAD_Y,     -1, 0.18f, 0.22f, 0.30f };
        out[4] = (HudPromptItem){ "Q",   "ZOOM",    WII_PAD_L,     -1, 0.16f, 0.18f, 0.25f };
        out[5] = (HudPromptItem){ "E",   "HUD",     WII_PAD_R,     -1, 0.16f, 0.18f, 0.25f };
        out[6] = (HudPromptItem){ "R",   "MENU",    WII_PAD_Z,     -1, 0.20f, 0.18f, 0.28f };
        out[7] = (HudPromptItem){ "RET", "START",   WII_PAD_START, -1, 0.18f, 0.20f, 0.26f };
    }
}

static void gx_draw_qol_menu(int win_w, int win_h) {
    int ps = (win_h >= 680 && win_w >= 1100) ? 2 : 1;
    float cw = (float)(ps == 2 ? 960 : 540);
    float ch = (float)(ps == 2 ? 560 : 340);
    if (cw > (float)win_w - 32.0f) cw = (float)win_w - 32.0f;
    if (ch > (float)win_h - 32.0f) ch = (float)win_h - 32.0f;
    float cx = ((float)win_w - cw) * 0.5f;
    float cy = ((float)win_h - ch) * 0.5f;
    float pad = (float)(ps == 2 ? 22 : 12);

    // Subtle backdrop dim + Fire Emblem dark-navy/gold menu panel
    hud_fill_rect(0.0f, 0.0f, (float)win_w, (float)win_h, 0.01f, 0.02f, 0.05f, 0.58f);
    hud_fill_rect(cx, cy, cw, ch, 0.04f, 0.06f, 0.12f, 0.96f);
    hud_stroke_rect(cx, cy, cw, ch, 2.0f, 0.88f, 0.72f, 0.34f, 0.98f);

    // Tab header bar
    static const char* kTabs[4] = { "SAVES", "CHEATS", "MODS", "SYSTEM" };
    float tab_y = cy + (float)(ps == 2 ? 16 : 9);
    float tab_h = (float)(ps == 2 ? 32 : 20);
    float tab_w = (float)(ps == 2 ? 140 : 80);
    float tx = cx + pad;
    for (int t = 0; t < 4; ++t) {
        int active = (g_hw.menu_tab == t);
        if (active) {
            hud_fill_rect(tx, tab_y, tab_w, tab_h, 0.36f, 0.27f, 0.09f, 0.98f);
            hud_stroke_rect(tx, tab_y, tab_w, tab_h, 1.8f, 1.00f, 0.85f, 0.42f, 1.0f);
        } else {
            hud_fill_rect(tx, tab_y, tab_w, tab_h, 0.10f, 0.13f, 0.22f, 0.90f);
            hud_stroke_rect(tx, tab_y, tab_w, tab_h, 1.0f, 0.36f, 0.42f, 0.56f, 0.75f);
        }
        float lw = hud_text_width(kTabs[t], ps);
        hud_draw_text(tx + (tab_w - lw) * 0.5f, tab_y + (tab_h - (float)(7 * ps)) * 0.5f,
                      kTabs[t], ps, active ? 1.00f : 0.78f, active ? 0.90f : 0.82f, active ? 0.52f : 0.90f, 1.0f);
        tx += tab_w + (float)(ps == 2 ? 12 : 6);
    }
    const char* gid = g_wii_image_desc.game_id ? g_wii_image_desc.game_id : "WII";
    float gw = hud_text_width(gid, ps);
    hud_draw_text(cx + cw - pad - gw, tab_y + (tab_h - (float)(7 * ps)) * 0.5f, gid, ps, 0.65f, 0.78f, 0.95f, 0.90f);

    float line_y = tab_y + tab_h + (float)(ps == 2 ? 10 : 6);
    hud_fill_rect(cx + pad, line_y, cw - pad * 2.0f, 1.5f, 0.86f, 0.70f, 0.34f, 0.78f);

    float body_y = line_y + (float)(ps == 2 ? 14 : 8);
    float footer_h = (float)(ps == 2 ? 48 : 30);
    float row_h = (float)(ps == 2 ? 44 : 26);

    if (g_hw.menu_tab == 0) {
        // SAVES TAB: 8 slots with LOAD / SAVE / DEL action selector
        static const char* kActs[3] = { "LOAD", "SAVE", "DEL" };
        for (int s = 0; s < WII_MAX_SAVE_SLOTS; ++s) {
            float ry = body_y + (float)s * row_h;
            int sel = (g_hw.menu_sel == s);
            const WiiSaveSlotInfo* si = &g_hw.save_slots[s];
            if (sel) {
                hud_fill_rect(cx + pad, ry, cw - pad * 2.0f, row_h - 4.0f, 0.16f, 0.22f, 0.36f, 0.94f);
                hud_stroke_rect(cx + pad, ry, cw - pad * 2.0f, row_h - 4.0f, 1.5f, 0.96f, 0.80f, 0.38f, 0.98f);
            } else {
                hud_fill_rect(cx + pad, ry, cw - pad * 2.0f, row_h - 4.0f, 0.07f, 0.10f, 0.18f, 0.78f);
            }
            char sbuf[128];
            if (si->exists) {
                snprintf(sbuf, sizeof(sbuf), "SLOT %d  %s  PC=0x%08X  %uKB",
                         s + 1, si->date_str[0] ? si->date_str : "SAVED", si->saved_pc, si->size_kb);
            } else {
                snprintf(sbuf, sizeof(sbuf), "SLOT %d  EMPTY", s + 1);
            }
            if (s + 1 == g_hw.active_save_slot) {
                hud_draw_text(cx + pad + 8.0f, ry + (row_h - 4.0f - (float)(7 * ps)) * 0.5f, "*", ps, 1.0f, 0.86f, 0.40f, 1.0f);
            }
            hud_draw_text(cx + pad + (float)(ps == 2 ? 26 : 16), ry + (row_h - 4.0f - (float)(7 * ps)) * 0.5f,
                          sbuf, ps,
                          si->exists ? (sel ? 1.0f : 0.90f) : 0.55f,
                          si->exists ? (sel ? 0.94f : 0.92f) : 0.60f,
                          si->exists ? (sel ? 0.72f : 0.96f) : 0.68f, 1.0f);
            if (sel) {
                float ax = cx + cw - pad - (float)(ps == 2 ? 228 : 136);
                float ah = (float)(ps == 2 ? 26 : 16);
                float aw = (float)(ps == 2 ? 68 : 40);
                for (int a = 0; a < 3; ++a) {
                    int asel = (g_hw.menu_sub_act == a);
                    hud_draw_pill(ax, ry + (row_h - 4.0f) * 0.5f, ah, kActs[a], ps,
                                  a == 2 ? 0.34f : 0.14f, a == 1 ? 0.32f : 0.18f, 0.24f, asel);
                    ax += aw + (float)(ps == 2 ? 8 : 5);
                }
            }
        }
        hud_draw_text(cx + pad, cy + ch - footer_h + 4.0f,
                      "F5: QUICK SAVE   F6: NEXT SLOT   F7: QUICK LOAD   LEFT/RIGHT: ACTION",
                      ps, 0.76f, 0.84f, 0.96f, 0.95f);
    } else if (g_hw.menu_tab == 1) {
        // CHEATS TAB: Built-in + cheats/*.txt Gecko codes
        int vis = (int)((ch - (body_y - cy) - footer_h - 24.0f) / row_h);
        if (vis < 1) vis = 1;
        if (g_hw.menu_sel < g_hw.menu_scroll) g_hw.menu_scroll = g_hw.menu_sel;
        if (g_hw.menu_sel >= g_hw.menu_scroll + vis) g_hw.menu_scroll = g_hw.menu_sel - vis + 1;
        for (int i = 0; i < vis && g_hw.menu_scroll + i < g_hw.cheat_count; ++i) {
            int idx = g_hw.menu_scroll + i;
            const WiiCheatEntry* ch_e = &g_hw.cheats[idx];
            float ry = body_y + (float)i * row_h;
            int sel = (g_hw.menu_sel == idx);
            if (sel) {
                hud_fill_rect(cx + pad, ry, cw - pad * 2.0f, row_h - 4.0f, 0.16f, 0.22f, 0.36f, 0.94f);
                hud_stroke_rect(cx + pad, ry, cw - pad * 2.0f, row_h - 4.0f, 1.5f, 0.96f, 0.80f, 0.38f, 0.98f);
            } else {
                hud_fill_rect(cx + pad, ry, cw - pad * 2.0f, row_h - 4.0f, 0.07f, 0.10f, 0.18f, 0.78f);
            }
            float py = ry + (row_h - 4.0f) * 0.5f;
            float bw = hud_draw_pill(cx + pad + 8.0f, py, (float)(ps == 2 ? 26 : 16),
                                     ch_e->enabled ? "ON" : "OFF", ps,
                                     ch_e->enabled ? 0.14f : 0.18f, ch_e->enabled ? 0.42f : 0.18f, ch_e->enabled ? 0.20f : 0.24f,
                                     ch_e->enabled);
            hud_draw_text(cx + pad + 18.0f + bw, py - (float)(7 * ps) * 0.5f,
                          ch_e->name, ps,
                          ch_e->enabled ? 0.95f : (sel ? 1.0f : 0.86f),
                          ch_e->enabled ? 1.0f  : (sel ? 0.94f : 0.88f),
                          ch_e->enabled ? 0.78f : (sel ? 0.72f : 0.94f), 1.0f);
        }
        const char* desc = (g_hw.menu_sel >= 0 && g_hw.menu_sel < g_hw.cheat_count)
            ? g_hw.cheats[g_hw.menu_sel].desc : "DROP GECKO .TXT FILES INTO CHEATS/";
        hud_draw_text(cx + pad, cy + ch - footer_h + 4.0f, desc, ps, 0.78f, 0.88f, 0.96f, 0.95f);
    } else if (g_hw.menu_tab == 2) {
        // MODS TAB: mods/<folder> asset/patch packs + [RELOAD MODS]
        int total_rows = g_hw.mod_count + 1;
        int vis = (int)((ch - (body_y - cy) - footer_h - 24.0f) / row_h);
        if (vis < 1) vis = 1;
        if (g_hw.menu_sel >= total_rows) g_hw.menu_sel = total_rows - 1;
        if (g_hw.menu_sel < g_hw.menu_scroll) g_hw.menu_scroll = g_hw.menu_sel;
        if (g_hw.menu_sel >= g_hw.menu_scroll + vis) g_hw.menu_scroll = g_hw.menu_sel - vis + 1;
        for (int i = 0; i < vis && g_hw.menu_scroll + i < total_rows; ++i) {
            int idx = g_hw.menu_scroll + i;
            float ry = body_y + (float)i * row_h;
            int sel = (g_hw.menu_sel == idx);
            if (sel) {
                hud_fill_rect(cx + pad, ry, cw - pad * 2.0f, row_h - 4.0f, 0.16f, 0.22f, 0.36f, 0.94f);
                hud_stroke_rect(cx + pad, ry, cw - pad * 2.0f, row_h - 4.0f, 1.5f, 0.96f, 0.80f, 0.38f, 0.98f);
            } else {
                hud_fill_rect(cx + pad, ry, cw - pad * 2.0f, row_h - 4.0f, 0.07f, 0.10f, 0.18f, 0.78f);
            }
            float py = ry + (row_h - 4.0f) * 0.5f;
            if (idx < g_hw.mod_count) {
                const WiiModEntry* m = &g_hw.mods[idx];
                float bw = hud_draw_pill(cx + pad + 8.0f, py, (float)(ps == 2 ? 26 : 16),
                                         m->enabled ? "ON" : "OFF", ps,
                                         m->enabled ? 0.14f : 0.18f, m->enabled ? 0.42f : 0.18f, m->enabled ? 0.20f : 0.24f,
                                         m->enabled);
                char mline[160];
                snprintf(mline, sizeof(mline), "%s%s%s", m->name,
                         (m->has_files || m->has_sys) ? "  (ASSETS)" : "",
                         m->has_patches ? "  (PATCH)" : "");
                hud_draw_text(cx + pad + 18.0f + bw, py - (float)(7 * ps) * 0.5f,
                              mline, ps, 0.94f, 0.95f, 0.99f, 1.0f);
            } else {
                hud_draw_text(cx + pad + 12.0f, py - (float)(7 * ps) * 0.5f,
                              "[ RELOAD MODS FOLDER ]", ps, 1.00f, 0.88f, 0.48f, 1.0f);
            }
        }
        const char* mdesc = (g_hw.mod_count == 0)
            ? "PLACE MOD FOLDERS WITH FILES/ OR CHEATS.TXT IN MODS/"
            : (g_hw.menu_sel < g_hw.mod_count && g_hw.mods[g_hw.menu_sel].desc[0])
              ? g_hw.mods[g_hw.menu_sel].desc
              : "SELECT A MOD TO ENABLE/DISABLE LIVE ASSET OR PATCH OVERRIDES";
        hud_draw_text(cx + pad, cy + ch - footer_h + 4.0f, mdesc, ps, 0.78f, 0.88f, 0.96f, 0.95f);
    } else {
        // SYSTEM TAB: Graphics, Input Transport, HUD & Turbo settings
        static const char* kShNames[3] = { "MODERN PC", "CRISP HD", "ORIGINAL WII" };
        static const char* kArNames[3] = { "16:9 WIDESCREEN", "4:3 CLASSIC", "STRETCH" };
        static const char* kHpNames[3] = { "HIDDEN", "COMPACT BAR", "EXPANDED GUIDE" };
        static const char* kTrNames[3] = { "AUTO (GC SI)", "FORCE GC SI", "FORCE WIIMOTE" };
        const char* ir_s = (g_hw.gfx_ir_scale_override == 0) ? "AUTO (3X-4X)" :
                           (g_hw.gfx_ir_scale_override == 1) ? "1X (640X528)" :
                           (g_hw.gfx_ir_scale_override == 2) ? "2X (1280X1056)" :
                           (g_hw.gfx_ir_scale_override == 3) ? "3X (1920X1584)" : "4X (2560X2112)";
        const char* rows[7][2] = {
            { "SHADER MODE",         kShNames[g_hw.gfx_shader_mode % 3] },
            { "INTERNAL RESOLUTION", ir_s },
            { "ASPECT RATIO",        kArNames[g_hw.gfx_aspect_mode % 3] },
            { "PROMPT BAR (F1)",     kHpNames[g_hw.hud_prompts_mode % 3] },
            { "CONTROLLER PATH",     kTrNames[g_hw.input_cfg.input_transport % 3] },
            { "FULLSCREEN (F11)",    g_hw.gfx_fullscreen ? "ON" : "OFF" },
            { "TURBO SPEED (2X)",    g_hw.turbo_active ? "ON" : "OFF" },
        };
        for (int i = 0; i < 7; ++i) {
            float ry = body_y + (float)i * row_h;
            int sel = (g_hw.menu_sel == i);
            if (sel) {
                hud_fill_rect(cx + pad, ry, cw - pad * 2.0f, row_h - 4.0f, 0.16f, 0.22f, 0.36f, 0.94f);
                hud_stroke_rect(cx + pad, ry, cw - pad * 2.0f, row_h - 4.0f, 1.5f, 0.96f, 0.80f, 0.38f, 0.98f);
            } else {
                hud_fill_rect(cx + pad, ry, cw - pad * 2.0f, row_h - 4.0f, 0.07f, 0.10f, 0.18f, 0.78f);
            }
            float ty = ry + (row_h - 4.0f - (float)(7 * ps)) * 0.5f;
            hud_draw_text(cx + pad + 12.0f, ty, rows[i][0], ps, 0.92f, 0.94f, 0.99f, 1.0f);
            float vw = hud_text_width(rows[i][1], ps);
            hud_draw_text(cx + cw - pad - 14.0f - vw, ty, rows[i][1], ps,
                          sel ? 1.0f : 0.72f, sel ? 0.88f : 0.92f, sel ? 0.48f : 0.82f, 1.0f);
        }
        hud_draw_text(cx + pad, cy + ch - footer_h + 4.0f,
                      "ENTER / X: CHANGE SETTING   F9 / ESC / O: RESUME GAME",
                      ps, 0.78f, 0.88f, 0.96f, 0.95f);
    }

    // Bottom navigation hint line
    hud_fill_rect(cx + pad, cy + ch - footer_h - 2.0f, cw - pad * 2.0f, 1.0f, 0.45f, 0.50f, 0.65f, 0.55f);
    const char* nav_hint = (g_hw.active_input_mode == WII_INPUT_MODE_PLAYSTATION)
        ? "L1/R1: TABS   D-PAD: MOVE   X: SELECT   O: CLOSE"
        : (g_hw.active_input_mode == WII_INPUT_MODE_KEYBOARD)
        ? "Q/E/1-4: TABS   ARROWS: MOVE   ENT: SELECT   ESC/F9: CLOSE"
        : "LB/RB: TABS   D-PAD: MOVE   A: SELECT   B: CLOSE";
    hud_draw_text(cx + pad, cy + ch - (float)(ps == 2 ? 22 : 13), nav_hint, ps, 0.94f, 0.84f, 0.50f, 0.96f);
}

static void gx_draw_input_hud_overlay(int win_w, int win_h) {
    if (win_w < 320 || win_h < 200) return;
    uint32_t now_ms = SDL_GetTicks();
    int recent_switch = (g_hw.input_mode_changed_ms != 0u &&
                         (uint32_t)(now_ms - g_hw.input_mode_changed_ms) < 2500u);
    int has_toast = (g_hw.toast_msg[0] != '\0' && (int32_t)(now_ms - g_hw.toast_until_ms) < 0);
    if (!g_hw.menu_open && g_hw.hud_prompts_mode == 0 && !recent_switch && !has_toast) return;

    int mode = g_hw.active_input_mode;
    const char* tag = g_hw.active_input_tag[0] ? g_hw.active_input_tag : "KB";
    uint32_t cur_pad = g_hw.pad_buttons[0];

    HudPromptItem items[8];
    hud_build_items(items, mode, g_hw.input_cfg.nintendo_face_layout);

    gx_hud_unbind_gl();
    glDisable(GL_TEXTURE_2D);
    glDisable(GL_ALPHA_TEST);
    glDisable(GL_LIGHTING);
    glDisable(GL_FOG);
    glDisable(GL_STENCIL_TEST);
    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    glDisable(GL_CULL_FACE);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_COLOR_LOGIC_OP);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_FALSE); // Preserve opaque window alpha=1.0
    glViewport(0, 0, win_w, win_h);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0.0, (double)win_w, (double)win_h, 0.0, -1.0, 1.0);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();

    if (g_hw.menu_open) {
        gx_draw_qol_menu(win_w, win_h);
    } else if (g_hw.hud_prompts_mode == 0) {
        // Hidden mode: brief corner switch toast only
        int ps = (win_h >= 680) ? 2 : 1;
        char toast[48];
        snprintf(toast, sizeof(toast), "INPUT: %s", tag);
        float tw = hud_text_width(toast, ps);
        float bx = 14.0f, by = (float)win_h - (float)(14 * ps + 18);
        float bw = tw + 20.0f, bh = (float)(7 * ps + 14);
        hud_fill_rect(bx, by, bw, bh, 0.05f, 0.07f, 0.12f, 0.84f);
        hud_stroke_rect(bx, by, bw, bh, 1.5f, 0.88f, 0.72f, 0.34f, 0.95f);
        hud_draw_text(bx + 10.0f, by + 7.0f, toast, ps, 1.0f, 0.90f, 0.56f, 1.0f);
    } else if (g_hw.hud_prompts_mode == 1) {
        // Compact bottom prompt bar (default)
        int ps = (win_h >= 640 && win_w >= 1120) ? 2 : 1;
        float bar_h = (float)(ps == 2 ? 36 : 24);
        float bar_y = (float)win_h - bar_h;
        float cy = bar_y + bar_h * 0.5f;
        float pill_h = (float)(ps == 2 ? 22 : 15);
        float cap_r = (float)(ps == 2 ? 11.0f : 7.5f);
        float gap = (float)(ps == 2 ? 18 : 10);

        hud_fill_rect(0.0f, bar_y, (float)win_w, bar_h, 0.04f, 0.06f, 0.12f, 0.88f);
        hud_fill_rect(0.0f, bar_y, (float)win_w, 2.0f, 0.88f, 0.72f, 0.34f, 0.88f);

        float badge_w = hud_text_width(tag, ps) + (float)(ps * 8);
        float help_w = hud_text_width("F1", ps) + (float)(ps * 6);
        float items_w = 0.0f;
        for (int i = 0; i < 8; ++i) {
            float iw = (items[i].ps_sym >= 0) ? (cap_r * 2.0f) : fmaxf(pill_h, hud_text_width(items[i].key_txt, ps) + (float)(ps * 6));
            items_w += iw + (float)(ps * 3) + hud_text_width(items[i].label, ps);
            if (i < 7) items_w += gap;
        }
        float total_w = badge_w + gap + items_w + gap + help_w;
        float x = ((float)win_w - total_w) * 0.5f;
        if (x < 10.0f) x = 10.0f;

        // Active device badge
        if (recent_switch) {
            hud_fill_rect(x, cy - pill_h * 0.5f, badge_w, pill_h, 0.42f, 0.32f, 0.08f, 0.96f);
            hud_stroke_rect(x, cy - pill_h * 0.5f, badge_w, pill_h, 1.5f, 1.00f, 0.86f, 0.42f, 1.0f);
            hud_draw_text(x + (badge_w - hud_text_width(tag, ps)) * 0.5f, cy - (float)(7 * ps) * 0.5f,
                          tag, ps, 1.00f, 0.92f, 0.58f, 1.0f);
        } else {
            hud_fill_rect(x, cy - pill_h * 0.5f, badge_w, pill_h, 0.14f, 0.18f, 0.28f, 0.92f);
            hud_stroke_rect(x, cy - pill_h * 0.5f, badge_w, pill_h, 1.2f, 0.80f, 0.66f, 0.32f, 0.85f);
            hud_draw_text(x + (badge_w - hud_text_width(tag, ps)) * 0.5f, cy - (float)(7 * ps) * 0.5f,
                          tag, ps, 0.95f, 0.84f, 0.52f, 1.0f);
        }
        x += badge_w + gap;

        for (int i = 0; i < 8; ++i) {
            int pressed = ((cur_pad & items[i].pad_mask) != 0u);
            if (items[i].ps_sym >= 0) {
                hud_draw_ps_symbol(x + cap_r, cy, cap_r, items[i].ps_sym, pressed);
                x += cap_r * 2.0f;
            } else {
                x += hud_draw_pill(x, cy, pill_h, items[i].key_txt, ps,
                                   items[i].r, items[i].g, items[i].b, pressed);
            }
            x += (float)(ps * 3);
            hud_draw_text(x, cy - (float)(7 * ps) * 0.5f, items[i].label, ps,
                          pressed ? 1.00f : 0.88f, pressed ? 0.88f : 0.90f, pressed ? 0.48f : 0.95f, 1.0f);
            x += hud_text_width(items[i].label, ps) + gap;
        }
        float f1w = hud_draw_pill(x, cy, pill_h, "F1", ps, 0.12f, 0.15f, 0.22f, 0);
        if (x + f1w + 6.0f + hud_text_width("F9", ps) + (float)(ps * 6) < (float)win_w - 4.0f) {
            hud_draw_pill(x + f1w + 6.0f, cy, pill_h, "F9", ps, 0.26f, 0.20f, 0.10f, 0);
        }
    } else if (g_hw.hud_prompts_mode == 2) {
        // Expanded Control Guide Card (toggled via F1)
        int ps = (win_h >= 680) ? 2 : 1;
        float cw = (float)(ps == 2 ? 780 : 420);
        float ch = (float)(ps == 2 ? 390 : 215);
        if (cw > (float)win_w - 40.0f) cw = (float)win_w - 40.0f;
        if (ch > (float)win_h - 40.0f) ch = (float)win_h - 40.0f;
        float cx = ((float)win_w - cw) * 0.5f;
        float cy_top = ((float)win_h - ch) * 0.5f;
        float pad = (float)(ps == 2 ? 22 : 12);
        float row_h = (float)(ps == 2 ? 30 : 17);
        float pill_h = (float)(ps == 2 ? 22 : 13);
        float cap_r = (float)(ps == 2 ? 10.5f : 6.0f);

        hud_fill_rect(cx, cy_top, cw, ch, 0.04f, 0.06f, 0.12f, 0.92f);
        hud_stroke_rect(cx, cy_top, cw, ch, 2.0f, 0.86f, 0.70f, 0.34f, 0.95f);

        char hdr[64];
        snprintf(hdr, sizeof(hdr), "CONTROLS - %s LAYOUT  (F1 TO CYCLE)", tag);
        hud_draw_text(cx + pad, cy_top + pad * 0.7f, hdr, ps, 1.00f, 0.88f, 0.52f, 1.0f);
        hud_fill_rect(cx + pad, cy_top + pad * 0.7f + (float)(7 * ps + 8), cw - pad * 2.0f, 1.5f, 0.82f, 0.67f, 0.32f, 0.65f);

        float col1_x = cx + pad;
        float col2_x = cx + cw * 0.52f;
        float y0 = cy_top + pad * 0.7f + (float)(7 * ps + 22);
        for (int i = 0; i < 8; ++i) {
            int col = i / 4;
            int row = i % 4;
            float rx = (col == 0) ? col1_x : col2_x;
            float ry = y0 + (float)row * row_h + row_h * 0.5f;
            int pressed = ((cur_pad & items[i].pad_mask) != 0u);
            float ix = rx;
            if (items[i].ps_sym >= 0) {
                hud_draw_ps_symbol(ix + cap_r, ry, cap_r, items[i].ps_sym, pressed);
                ix += cap_r * 2.0f;
            } else {
                ix += hud_draw_pill(ix, ry, pill_h, items[i].key_txt, ps,
                                    items[i].r, items[i].g, items[i].b, pressed);
            }
            hud_draw_text(ix + 10.0f, ry - (float)(7 * ps) * 0.5f, items[i].label, ps,
                          pressed ? 1.00f : 0.92f, pressed ? 0.88f : 0.94f, pressed ? 0.48f : 0.98f, 1.0f);
        }

        float extra_y = y0 + 4.0f * row_h + (float)(ps == 2 ? 12 : 6);
        hud_fill_rect(cx + pad, extra_y, cw - pad * 2.0f, 1.0f, 0.45f, 0.48f, 0.60f, 0.55f);
        extra_y += (float)(ps == 2 ? 14 : 8);

        const char* mv_line = (mode == WII_INPUT_MODE_KEYBOARD)
            ? "MOVE: WASD / ARROWS    CAMERA: IJKL"
            : "MOVE: LS / D-PAD       CAMERA: RS";
        const char* ex_line = (mode == WII_INPUT_MODE_PLAYSTATION)
            ? "MENU: R2/SHARE/TOUCH   HOME: PS BTN"
            : (mode == WII_INPUT_MODE_NINTENDO)
            ? "MENU: ZR / -           HOME: HOME"
            : (mode == WII_INPUT_MODE_XBOX)
            ? "MENU: RT / VIEW        HOME: XBOX"
            : "MENU: R / F / -        HOME: H";
        hud_draw_text(cx + pad, extra_y, mv_line, ps, 0.84f, 0.88f, 0.96f, 1.0f);
        extra_y += (float)(7 * ps + (ps == 2 ? 12 : 6));
        hud_draw_text(cx + pad, extra_y, ex_line, ps, 0.84f, 0.88f, 0.96f, 1.0f);
        extra_y += (float)(7 * ps + (ps == 2 ? 16 : 8));
        hud_fill_rect(cx + pad, extra_y, cw - pad * 2.0f, 1.0f, 0.45f, 0.48f, 0.60f, 0.55f);
        extra_y += (float)(ps == 2 ? 14 : 8);
        hud_draw_text(cx + pad, extra_y, "F1: PROMPTS   F2: SHADER   F3: RES", ps, 0.78f, 0.84f, 0.94f, 0.95f);
        extra_y += (float)(7 * ps + (ps == 2 ? 10 : 5));
        hud_draw_text(cx + pad, extra_y, "F4: ASPECT    F11/ALT+ENT: FULLSCREEN", ps, 0.78f, 0.84f, 0.94f, 0.95f);
        extra_y += (float)(7 * ps + (ps == 2 ? 10 : 5));
        const char* tr_line = (g_hw.si_pad_active && g_hw.input_cfg.input_transport != 2)
            ? "TRANSPORT: GAMECUBE SI (DIRECT)"
            : "TRANSPORT: WII REMOTE BT (SIDEWAYS)";
        hud_draw_text(cx + pad, extra_y, tr_line, ps, 0.66f, 0.90f, 0.72f, 0.95f);
    }

    if (has_toast) {
        int tps = (win_h >= 680) ? 2 : 1;
        float tw = hud_text_width(g_hw.toast_msg, tps);
        float bx = (float)win_w - tw - 34.0f;
        float by = 16.0f;
        if (bx < 12.0f) bx = 12.0f;
        hud_fill_rect(bx, by, tw + 22.0f, (float)(7 * tps + 14), 0.04f, 0.07f, 0.14f, 0.92f);
        hud_stroke_rect(bx, by, tw + 22.0f, (float)(7 * tps + 14), 1.6f, 1.00f, 0.85f, 0.42f, 0.98f);
        hud_draw_text(bx + 11.0f, by + 7.0f, g_hw.toast_msg, tps, 1.00f, 0.92f, 0.56f, 1.0f);
    }

    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);
    glLineWidth(1.0f);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
}

static void hw_present_window_gl(CPUState* cpu, int pace_to_target) {
    if (g_hw.headless || !g_hw.window) return;

    int win_w = g_hw.width, win_h = g_hw.height;
    SDL_GetWindowSize(g_hw.window, &win_w, &win_h);
    if (!g_hw.gx_has_present) {
        glDisable(GL_SCISSOR_TEST);
        glDisable(GL_CULL_FACE);
        glViewport(0, 0, win_w, win_h);
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        glDepthMask(GL_TRUE);
        glClearDepth(1.0);

        float r = ((g_hw.clear_rgba >> 24) & 0xFFu) / 255.0f;
        float g = ((g_hw.clear_rgba >> 16) & 0xFFu) / 255.0f;
        float b = ((g_hw.clear_rgba >> 8) & 0xFFu) / 255.0f;
        glClearColor(r, g, b, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    }

    const char* present_path = "IDLE";
    int rendered_new_gx = (g_hw.gx_has_present && g_hw.gx_present_dirty);
    uint32_t tfbl32 = ((uint32_t)g_hw.vi_regs[0x0E] << 16) | (uint32_t)g_hw.vi_regs[0x0F];
    uint32_t tfbl = (tfbl32 & 0x10000000u) ? ((tfbl32 & 0x00FFFFFFu) << 5) : (tfbl32 & 0x00FFFFFFu);
    uint32_t xfb_addr = 0x80000000u | tfbl;
    if (g_hw.gx_has_present) {
        present_path = "GX";
        uint64_t r0 = SDL_GetPerformanceCounter();
        gx_render_frame(cpu);
        g_hw.diag_render_ticks += (SDL_GetPerformanceCounter() - r0);
    } else if (g_hw.gx_draw_calls == 0u && tfbl != 0 && decode_xfb_to_rgba(cpu, xfb_addr)) {
        present_path = "XFB";
        glDisable(GL_DEPTH_TEST);
        glDisable(GL_BLEND);
        glDisable(GL_CULL_FACE);
        glMatrixMode(GL_PROJECTION); glLoadIdentity();
        glMatrixMode(GL_MODELVIEW);  glLoadIdentity();
        glEnable(GL_TEXTURE_2D);
        glBindTexture(GL_TEXTURE_2D, g_hw.xfb_tex);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, (GLsizei)g_hw.xfb_w, (GLsizei)g_hw.xfb_h,
                        GL_RGBA, GL_UNSIGNED_BYTE, g_hw.xfb_rgba);
        glColor4f(1.0f, 1.0f, 1.0f, 1.0f);
        glBegin(GL_QUADS);
        glTexCoord2f(0.0f, 1.0f); glVertex2f(-1.0f, -1.0f);
        glTexCoord2f(1.0f, 1.0f); glVertex2f( 1.0f, -1.0f);
        glTexCoord2f(1.0f, 0.0f); glVertex2f( 1.0f,  1.0f);
        glTexCoord2f(0.0f, 0.0f); glVertex2f(-1.0f,  1.0f);
        glEnd();
        glDisable(GL_TEXTURE_2D);
    } else {
        float phase = (float)(g_hw.frame_count % 120u) / 120.0f;
        float x = -0.6f + phase * 1.2f;
        glBegin(GL_QUADS);
        glColor3f(0.22f, 0.56f, 0.92f);
        glVertex2f(x - 0.05f, -0.02f);
        glVertex2f(x + 0.05f, -0.02f);
        glColor3f(0.38f, 0.78f, 1.00f);
        glVertex2f(x + 0.05f,  0.02f);
        glVertex2f(x - 0.05f,  0.02f);
        glEnd();
    }

    // Force final presented framebuffer alpha to 1.0 so transparent alpha never blacks out the window
    glDisable(GL_SCISSOR_TEST);
    glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_TRUE);
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);

    ++g_hw.diag_window_frames;
    uint64_t diag_now = SDL_GetPerformanceCounter();
    double diag_sec = (g_hw.perf_freq > 0u)
        ? (double)(diag_now - g_hw.diag_window_start_tick) / (double)g_hw.perf_freq : 0.0;
    if ((g_hw.present_count % 300u) == 0u || (diag_sec >= 2.0 && g_hw.gx_present.count >= 50u)) {
        uint64_t total_verts = 0u;
        float ndc_x = 0.0f, ndc_y = 0.0f, ndc_z = 0.0f, clip_w = 0.0f;
        uint32_t first_zmode = 0u, first_blend = 0u, first_afunc = 0u;
        const WiiGxDrawCmd* first_dc = NULL;
        const WiiGxVertex* first_vt = NULL;
        int got_vtx = 0;
        for (uint32_t di = 0; di < g_hw.gx_present.count; ++di) {
            const WiiGxDrawCmd* dc = &g_hw.gx_present.draws[di];
            if (dc->is_copy_tex || !g_hw.gx_present.vtx_arena || dc->vtx_count == 0u) continue;
            total_verts += dc->vtx_count;
            if (!got_vtx && dc->vtx_offset < g_hw.gx_present.vtx_used) {
                got_vtx = 1;
                first_dc = dc;
                first_zmode = dc->bp_zmode;
                first_blend = dc->bp_blend;
                first_afunc = dc->bp_alphafunc;
                const WiiGxVertex* vt = &g_hw.gx_present.vtx_arena[dc->vtx_offset];
                first_vt = vt;
                float cx = dc->proj[0]*vt->x + dc->proj[4]*vt->y + dc->proj[8]*vt->z + dc->proj[12];
                float cy = dc->proj[1]*vt->x + dc->proj[5]*vt->y + dc->proj[9]*vt->z + dc->proj[13];
                float cz = dc->proj[2]*vt->x + dc->proj[6]*vt->y + dc->proj[10]*vt->z + dc->proj[14];
                float cw = dc->proj[3]*vt->x + dc->proj[7]*vt->y + dc->proj[11]*vt->z + dc->proj[15];
                clip_w = cw;
                if (isfinite(cw) && fabsf(cw) > 1e-6f) { ndc_x = cx / cw; ndc_y = cy / cw; ndc_z = cz / cw; }
            }
        }
        double df = (g_hw.diag_window_frames > 0u) ? (double)g_hw.diag_window_frames : 1.0;
        double win_fps = (diag_sec > 1e-6) ? (df / diag_sec) : g_hw.measured_fps;
        double ms_per_tick = (g_hw.perf_freq > 0u) ? (1000.0 / (double)g_hw.perf_freq) : 0.0;
        double avg_frame_ms = (diag_sec > 1e-6) ? (diag_sec * 1000.0 / df) : 0.0;
        double avg_render_ms = (double)g_hw.diag_render_ticks * ms_per_tick / df;
        double avg_decode_ms = (double)g_hw.diag_decode_ticks * ms_per_tick / df;
        double avg_queue_ms  = (double)g_hw.diag_queue_ticks  * ms_per_tick / df;
        double avg_gl_draws  = (double)g_hw.diag_gl_draws / df;
        uint32_t sdl_q = g_hw.audio_dev ? SDL_GetQueuedAudioSize(g_hw.audio_dev) : 0u;
        uint32_t avg_rms = g_hw.diag_ai_rms_cnt ? (uint32_t)(g_hw.diag_ai_rms_sum / g_hw.diag_ai_rms_cnt) : 0u;
        uint32_t qmin_out = (g_hw.diag_ai_q_min == 0xFFFFFFFFu) ? 0u : g_hw.diag_ai_q_min;
        fprintf(stderr,
                "[DIAG frame=%llu] path=%s fps=%.1f ms(tot=%.2f ren=%.2f dec=%.2f q=%.2f) draws=%u(gl=%.1f,coal=%llu) verts=%llu "
                "tex(hit=%llu miss=%llu copy=%llu(ex=%llu,z=%llu) fail=%llu inv=%llu(mid=%llu,bp=%llu,gen=%llu) snap=%llu tlut=%llu ovw=%llu) dvd(ok=%llu fail=%llu) "
                "aud(ax=%llu v=%llu sfx=%llu(pk=%d) src=%llu flt=%llu axpk=%d aipk=%d rms=%u nz=%llu push=%llu dup=%llu drop=%llu lowq=%llu q=%u(min=%u)) "
                "ndc0=(%.2f,%.2f,%.2f,w=%.2f) z=0x%X b=0x%X af=0x%X\n",
                (unsigned long long)g_hw.present_count, present_path, win_fps,
                avg_frame_ms, avg_render_ms, avg_decode_ms, avg_queue_ms,
                g_hw.gx_present.count, avg_gl_draws, (unsigned long long)g_hw.diag_q_coalesced, (unsigned long long)total_verts,
                (unsigned long long)g_hw.diag_tex_hits,
                (unsigned long long)g_hw.diag_tex_misses,
                (unsigned long long)g_hw.diag_tex_copy_hits,
                (unsigned long long)g_hw.diag_copy_execs,
                (unsigned long long)g_hw.diag_copy_z_execs,
                (unsigned long long)g_hw.diag_tex_fails,
                (unsigned long long)g_hw.diag_tex_invals,
                (unsigned long long)g_hw.diag_midframe_invals,
                (unsigned long long)g_hw.diag_bp_tex_invals,
                (unsigned long long)g_hw.diag_tex_gen_bumps,
                (unsigned long long)g_hw.diag_tex_snaps,
                (unsigned long long)g_hw.diag_tlut_loads,
                (unsigned long long)g_hw.diag_tlut_overwrites,
                (unsigned long long)g_hw.diag_dvd_reads,
                (unsigned long long)g_hw.diag_dvd_fails,
                (unsigned long long)g_hw.diag_ax_calls,
                (unsigned long long)g_hw.diag_ax_voices_max,
                (unsigned long long)g_hw.diag_ax_sfx_voices,
                (int)g_hw.diag_ax_sfx_peak,
                (unsigned long long)g_hw.diag_ax_src_voices,
                (unsigned long long)g_hw.diag_ax_flt_voices,
                (int)g_hw.diag_ax_peak,
                (int)g_hw.diag_ai_peak,
                (unsigned)avg_rms,
                (unsigned long long)g_hw.diag_ai_nz,
                (unsigned long long)g_hw.diag_ai_pushes,
                (unsigned long long)g_hw.diag_ai_dups,
                (unsigned long long)g_hw.diag_ai_drops,
                (unsigned long long)g_hw.diag_ai_underruns,
                (unsigned)sdl_q,
                (unsigned)qmin_out,
                ndc_x, ndc_y, ndc_z, clip_w,
                first_zmode, first_blend, first_afunc);
        static uint32_t s_ndc_diag = 0u;
        if (first_dc && first_vt && s_ndc_diag < 4u &&
            (first_zmode == 0x19u || !isfinite(clip_w) || !isfinite(ndc_x) || !isfinite(ndc_y) ||
             fabsf(ndc_x) > 1e4f || fabsf(ndc_y) > 1e4f)) {
            ++s_ndc_diag;
            fprintf(stderr,
                    "[DIAG-NDC #%u] efb=%ux%u clr=%u cz=%.3f z=0x%X b=0x%X vp=(%.1f,%.1f %.1fx%.1f z=%.3f..%.3f) "
                    "scis=(0x%X,0x%X,0x%X) p=(%.4g,%.4g,%.4g,%.4g) v=(%.3g,%.3g,%.3g) cw=%.3g\n",
                    s_ndc_diag, (unsigned)g_hw.gx_present.efb_w, (unsigned)g_hw.gx_present.efb_h,
                    (unsigned)g_hw.gx_present.do_clear, g_hw.gx_present.clear_z,
                    first_zmode, first_blend,
                    first_dc->vp_x, first_dc->vp_y, first_dc->vp_w, first_dc->vp_h,
                    first_dc->vp_znear, first_dc->vp_zfar,
                    first_dc->bp_scissor_tl, first_dc->bp_scissor_br, first_dc->bp_scissor_off,
                    first_dc->proj[0], first_dc->proj[5], first_dc->proj[10], first_dc->proj[14],
                    first_vt->x, first_vt->y, first_vt->z, clip_w);
        }
        static uint32_t s_ax_sfx_zero_logs = 0u;
        if (g_hw.diag_ax_sfx_voices > 0u && g_hw.diag_ax_sfx_peak <= 64 &&
            g_hw.diag_ax_sfx_snap_valid && s_ax_sfx_zero_logs < 8u) {
            ++s_ax_sfx_zero_logs;
            fprintf(stderr,
                    "[AX-SFX-ZERO #%u] sfx=%llu fmt=%u src=%u loop=%u cur=0x%08X end=0x%08X ratio=0x%08X mctrl=0x%08X vL=%u vR=%u ve=%u(d=%d) lpf=%u bq=%u\n",
                    s_ax_sfx_zero_logs,
                    (unsigned long long)g_hw.diag_ax_sfx_voices,
                    (unsigned)g_hw.diag_ax_sfx_fmt,
                    (unsigned)g_hw.diag_ax_sfx_src,
                    (unsigned)g_hw.diag_ax_sfx_loop,
                    g_hw.diag_ax_sfx_cur,
                    g_hw.diag_ax_sfx_end,
                    g_hw.diag_ax_sfx_ratio,
                    g_hw.diag_ax_sfx_mctrl,
                    (unsigned)g_hw.diag_ax_sfx_vl,
                    (unsigned)g_hw.diag_ax_sfx_vr,
                    (unsigned)g_hw.diag_ax_sfx_ve,
                    (int)g_hw.diag_ax_sfx_ved,
                    (unsigned)g_hw.diag_ax_sfx_lpf,
                    (unsigned)g_hw.diag_ax_sfx_bq);
        }
        g_hw.diag_tex_hits = 0u;
        g_hw.diag_tex_misses = 0u;
        g_hw.diag_tex_copy_hits = 0u;
        g_hw.diag_copy_execs = 0u;
        g_hw.diag_copy_z_execs = 0u;
        g_hw.diag_tex_fails = 0u;
        g_hw.diag_tex_invals = 0u;
        g_hw.diag_midframe_invals = 0u;
        g_hw.diag_bp_tex_invals = 0u;
        g_hw.diag_tex_gen_bumps = 0u;
        g_hw.diag_tex_snaps = 0u;
        g_hw.diag_q_coalesced = 0u;
        g_hw.diag_tlut_loads = 0u;
        g_hw.diag_tlut_overwrites = 0u;
        g_hw.diag_ax_calls = 0u;
        g_hw.diag_ax_voices_max = 0u;
        g_hw.diag_ax_peak = 0;
        g_hw.diag_ai_peak = 0;
        g_hw.diag_ai_nz = 0u;
        g_hw.diag_ai_pushes = 0u;
        g_hw.diag_ai_dups = 0u;
        g_hw.diag_ai_drops = 0u;
        g_hw.diag_ai_underruns = 0u;
        g_hw.diag_ax_src_voices = 0u;
        g_hw.diag_ax_flt_voices = 0u;
        g_hw.diag_ax_sfx_voices = 0u;
        g_hw.diag_ax_sfx_peak = 0;
        g_hw.diag_ax_sfx_snap_valid = 0u;
        g_hw.diag_ai_q_min = 0xFFFFFFFFu;
        g_hw.diag_ai_rms_sum = 0u;
        g_hw.diag_ai_rms_cnt = 0u;
        g_hw.diag_render_ticks = 0u;
        g_hw.diag_decode_ticks = 0u;
        g_hw.diag_queue_ticks = 0u;
        g_hw.diag_gl_draws = 0u;
        g_hw.diag_window_frames = 0u;
        g_hw.diag_window_start_tick = diag_now;
    }

    gx_draw_input_hud_overlay(win_w, win_h);
    gx_maybe_save_screenshot(win_w, win_h);
    SDL_GL_SwapWindow(g_hw.window);
    if (!g_hw.gx_has_present || rendered_new_gx) {
        ++g_hw.present_count;
    }

    if (pace_to_target && g_hw.perf_freq > 0u && !g_hw.no_pace && !g_hw.turbo_active) {
        uint64_t period = hw_frame_period_ticks();
        uint64_t now = SDL_GetPerformanceCounter();
        // Do not sleep past the next AI DMA deadline (~3ms) so audio interrupts stay continuous
        uint64_t wake_target = g_hw.next_frame_tick;
        if ((g_hw.ai_dma_ctrl_len & 0x8000u) != 0u && g_hw.ai_dma_next_tick > 0u && g_hw.ai_dma_next_tick < wake_target) {
            wake_target = g_hw.ai_dma_next_tick;
        }
        if (now < wake_target) {
            double rem_ms = (double)(wake_target - now) * 1000.0 / (double)g_hw.perf_freq;
            if (rem_ms > 1.5) {
                SDL_Delay((uint32_t)(rem_ms - 1.0));
            }
            while ((now = SDL_GetPerformanceCounter()) < wake_target) {
                /* precision finish */
            }
        }
        if (now >= g_hw.next_frame_tick) {
            g_hw.next_frame_tick += period;
            if (g_hw.next_frame_tick + period * 2u < now) {
                g_hw.next_frame_tick = now + period;
            }
        }
    }

    uint64_t now_t = SDL_GetPerformanceCounter();
    ++g_hw.fps_window_frames;
    double elapsed_s = (g_hw.perf_freq > 0u)
        ? (double)(now_t - g_hw.fps_window_start_tick) / (double)g_hw.perf_freq
        : 0.0;
    if (elapsed_s >= 0.5) {
        g_hw.measured_fps = (double)g_hw.fps_window_frames / elapsed_s;
        g_hw.fps_window_frames = 0u;
        g_hw.fps_window_start_tick = now_t;
        char title[256];
        static const char* kShNames[3] = { "Modern", "CrispHD", "OrigWii" };
        int cur_ir = gx_calc_efb_scale(win_w, win_h);
        snprintf(title, sizeof(title), "%s | %.1f FPS | %dx %s | PC=0x%08X | GX=%llu",
                 g_hw.base_title, g_hw.measured_fps, cur_ir,
                 kShNames[g_hw.gfx_shader_mode % 3],
                 cpu ? cpu->pc : 0u,
                 (unsigned long long)g_hw.gx_draw_calls);
        SDL_SetWindowTitle(g_hw.window, title);
    }
}

uint64_t wii_hw_advance_timebase(uint64_t* io_tb) {
    if (!io_tb) return 0ULL;
    if (!g_hw.initialized || g_hw.headless || g_hw.perf_freq == 0u || g_hw.no_pace) {
        *io_tb += 16384ULL; // 256 blocks * 64 ticks in headless/unthrottled mode
        return 16384ULL;
    }
    uint64_t now = SDL_GetPerformanceCounter();
    uint64_t elapsed = (now >= g_hw.tb_last_perf) ? (now - g_hw.tb_last_perf) : 0ULL;
    g_hw.tb_last_perf = now;
    if (elapsed == 0ULL) return 0ULL;
    // Scale wall-clock strictly to Wii Broadway TimeBase frequency: 60.75 MHz (243 MHz / 4)
    const uint64_t kWiiTbHz = 60750000ULL;
    uint64_t dtb = 0ULL;
#if defined(__SIZEOF_INT128__)
    __uint128_t num = ((__uint128_t)elapsed * (__uint128_t)kWiiTbHz) + (__uint128_t)g_hw.tb_rem;
    dtb = (uint64_t)(num / (__uint128_t)g_hw.perf_freq);
    g_hw.tb_rem  = (uint64_t)(num % (__uint128_t)g_hw.perf_freq);
#else
    uint64_t q = elapsed / g_hw.perf_freq;
    uint64_t r = elapsed % g_hw.perf_freq;
    uint64_t hi = q * kWiiTbHz;
    uint64_t lo = r * kWiiTbHz + g_hw.tb_rem;
    dtb = hi + (lo / g_hw.perf_freq);
    g_hw.tb_rem = lo % g_hw.perf_freq;
#endif
    if (dtb > kWiiTbHz / 10ULL) {
        dtb = kWiiTbHz / 10ULL; // Clamp huge debugger/sleep jumps to 100ms
    }
    *io_tb += dtb;
    return dtb;
}

void wii_hw_invalidate_tex_cache(void) {
    ++g_hw.diag_tex_invals;
    if (g_hw.gx_staging.count > 0u) ++g_hw.diag_midframe_invals;
    // Coalesce burst dcbf/dcbst/TX_INVALTAGS calls between texture-using draws
    if (!g_hw.gx_tex_dirty_pending) {
        g_hw.gx_tex_dirty_pending = 1u;
        g_hw.gx_state_dirty = 1u;
        ++g_hw.diag_tex_gen_bumps;
        ++g_hw.gx_tex_gen;
        if (g_hw.gx_tex_gen == 0u) g_hw.gx_tex_gen = 1u;
    }
}

void wii_hw_frame_tick(CPUState* cpu) {
    if (!g_hw.initialized) return;
    ++g_hw.frame_count;

    uint32_t now_ms = 0;
    if (!g_hw.headless && g_hw.window) {
        now_ms = SDL_GetTicks();
        if ((uint32_t)(now_ms - g_hw.last_poll_ms) >= 2u) {
            g_hw.last_poll_ms = now_ms;
            hw_poll_sdl_events(cpu);
        }
    }

    if (g_hw.bt_wiimote_connected && g_hw.bt_l2cap_defer != 0u) {
        if (--g_hw.bt_l2cap_defer == 0u && g_hw.bt_l2cap_phase == 0u) {
            g_hw.bt_l2cap_phase = 1u;
            uint8_t req[8] = { 0x02u, g_hw.bt_l2cap_next_id++, 4u, 0u, 0x11u, 0x00u, 0x40u, 0x00u };
            if (g_hw.bt_l2cap_next_id == 0u) g_hw.bt_l2cap_next_id = 1u;
            bt_send_acl_l2cap(g_hw.bt_wiimote_handle, 0x0001u, req, sizeof(req));
        }
    }
    uint32_t wpad_mask = (g_hw.si_pad_active && g_hw.input_cfg.input_transport != 2)
        ? WII_WPAD_HOME : 0x9F1Fu;
    uint32_t cur_wpad0 = g_hw.wpad_buttons[0] & wpad_mask;
    int btn_changed = (cur_wpad0 != g_hw.bt_last_wpad_btn0);
    if (g_hw.bt_wiimote_connected && g_hw.bt_l2cap_phase >= 5u && g_hw.bt_hid_intr_scid != 0u &&
        (btn_changed || (g_hw.frame_count & 7u) == 0u) &&
        (g_hw.bt_bulk_rd != g_hw.bt_bulk_wr || btn_changed) &&
        (g_hw.bt_acl_wr - g_hw.bt_acl_rd) < 8u) {
        g_hw.bt_last_wpad_btn0 = cur_wpad0;
        bt_send_wiimote_input_report(cpu);
    }
    bt_flush_intr_urbs(cpu);
    bt_flush_bulk_urbs(cpu);
    ipc_pump_replies(cpu);

    // Real-time 60/50 Hz VI retrace timing when windowed; TimeBase-locked 60/50 Hz in headless/no-pace mode
    if (!g_hw.headless && g_hw.window && g_hw.perf_freq > 0u && !g_hw.no_pace) {
        uint64_t period = hw_frame_period_ticks();
        uint64_t now_perf = SDL_GetPerformanceCounter();
        if (now_perf >= g_hw.next_vi_tick) {
            hw_trigger_vi_retrace(cpu);
            g_hw.next_vi_tick += period;
            if (g_hw.next_vi_tick <= now_perf) {
                g_hw.next_vi_tick = now_perf + period;
            }
        }
    } else if (cpu) {
        const uint64_t kWiiTbHz = 60750000ULL;
        uint32_t vi_fmt = ((uint32_t)g_hw.vi_regs[0x01] >> 8) & 3u;
        uint64_t vi_tb_period = (vi_fmt == 1u) ? (kWiiTbHz / 50ULL) : (kWiiTbHz / 60ULL);
        uint64_t tb = cpu->tb;
        if (g_hw.next_vi_tb == 0ULL) {
            g_hw.next_vi_tb = tb + vi_tb_period;
        }
        if (tb >= g_hw.next_vi_tb) {
            hw_trigger_vi_retrace(cpu);
            g_hw.next_vi_tb += vi_tb_period;
            if (g_hw.next_vi_tb <= tb) {
                g_hw.next_vi_tb = tb + vi_tb_period;
            }
        }
    } else {
        hw_trigger_vi_retrace(NULL);
    }

    if (g_hw.autosave_gx_target > 0u && !g_hw.autosave_done && g_hw.gx_draw_calls >= g_hw.autosave_gx_target) {
        g_hw.autosave_done = 1u;
        g_hw.pending_save_slot = 1;
        fprintf(stderr, "[SaveState] Auto-save triggered at gx_calls=%llu\n", (unsigned long long)g_hw.gx_draw_calls);
    }
    if (g_hw.autoload_gx_target > 0u && !g_hw.autoload_done && g_hw.autosave_done &&
        g_hw.gx_draw_calls >= g_hw.autoload_gx_target) {
        g_hw.autoload_done = 1u;
        g_hw.pending_load_slot = 1;
        fprintf(stderr, "[SaveState] Auto-load triggered at gx_calls=%llu\n", (unsigned long long)g_hw.gx_draw_calls);
    }

    // Deliver deferred initial DSP_YIELD once CPU has consumed DSP_INIT and cleared DSPINT
    if (g_hw.dsp_pending_yield && g_hw.dsp_task_active &&
        (g_hw.dsp_mail_from_dsp & 0x80000000u) == 0u && (g_hw.dsp_csr & 0x0080u) == 0u) {
        g_hw.dsp_pending_yield = 0u;
        g_hw.dsp_mail_from_dsp = 0xDCD10002u; // DSP_YIELD -> wakes __AXOutDspCallback
        g_hw.dsp_csr |= 0x0080u;              // DSPINT
    }

    // Signal Audio Interface DMA IRQ on real-time 32/48 kHz pacing (never re-queue stale DMA buffers)
    uint32_t ai_bytes = (uint32_t)(g_hw.ai_dma_ctrl_len & 0x7FFFu) * 32u;
    g_hw.ai_dma_len = ai_bytes;
    if ((g_hw.ai_dma_ctrl_len & 0x8000u) != 0u && ai_bytes > 0u) {
        uint32_t hz = ((g_hw.ai_ctrl & 0x40u) != 0u) ? 32000u : 48000u;
        uint32_t frames = ai_bytes / 4u;
        uint64_t dma_ticks = (frames > 0u && g_hw.perf_freq > 0u)
            ? (((uint64_t)frames * g_hw.perf_freq) / hz) : 0u;
        int aidint_busy = ((g_hw.dsp_csr & 0x0018u) == 0x0018u);
        int trigger_dma = 0;
        if (!g_hw.headless && g_hw.perf_freq > 0u && dma_ticks > 0u && !g_hw.no_pace) {
            uint64_t eff_ticks = dma_ticks;
            if (g_hw.audio_unpaused && g_hw.audio_dev != 0) {
                uint32_t cur_q = SDL_GetQueuedAudioSize(g_hw.audio_dev);
                uint32_t target_low = (hz * 4u) / 25u;  // ~40ms cushion
                uint32_t target_high = (hz * 4u) / 10u; // ~100ms ceiling
                if (cur_q < 2048u) {
                    eff_ticks = (dma_ticks * 70u) / 100u;
                } else if (cur_q < target_low) {
                    eff_ticks = (dma_ticks * 88u) / 100u;
                } else if (cur_q > target_high) {
                    eff_ticks = (dma_ticks * 108u) / 100u;
                }
            }
            uint64_t now_perf = SDL_GetPerformanceCounter();
            if (g_hw.ai_dma_next_tick == 0u) {
                g_hw.ai_dma_next_tick = now_perf + eff_ticks;
            } else if (!aidint_busy && now_perf >= g_hw.ai_dma_next_tick) {
                trigger_dma = 1;
                g_hw.ai_dma_next_tick += eff_ticks;
                if (g_hw.ai_dma_next_tick + dma_ticks * 12u < now_perf) {
                    g_hw.ai_dma_next_tick = now_perf + eff_ticks;
                }
            }
        } else if (cpu && frames > 0u) {
            const uint64_t kWiiTbHz = 60750000ULL;
            uint64_t dma_tb = ((uint64_t)frames * kWiiTbHz) / (uint64_t)hz;
            uint64_t tb = cpu->tb;
            if (g_hw.ai_dma_next_tb == 0ULL) {
                g_hw.ai_dma_next_tb = tb + dma_tb;
            } else if (!aidint_busy && tb >= g_hw.ai_dma_next_tb) {
                trigger_dma = 1;
                g_hw.ai_dma_next_tb += dma_tb;
                if (g_hw.ai_dma_next_tb + dma_tb * 4ULL < tb) {
                    g_hw.ai_dma_next_tb = tb + dma_tb;
                }
            }
        } else if (!aidint_busy) {
            trigger_dma = 1;
        }
        if (trigger_dma) {
            if (g_hw.ai_dma_fresh && !g_hw.no_pace) {
                wii_ai_queue_dma_buffer(cpu);
            }
            if ((g_hw.dsp_csr & 0x0010u) != 0u) {
                g_hw.dsp_csr |= 0x0008u; // AIDINT
            }
        }
    } else {
        g_hw.ai_dma_fresh = 0u;
    }

    if (g_hw.headless || !g_hw.window) return;

    // Fallback refresh for non-GX (boot/XFB) frames or when no GXCopyDisp has arrived recently
    uint64_t period = hw_frame_period_ticks();
    uint64_t now_perf = SDL_GetPerformanceCounter();
    uint32_t fallback_ms = g_hw.gx_has_present ? 250u : 16u;
    uint64_t stall_thresh = g_hw.gx_has_present ? (period * 15u) : (period * 3u);
    if ((!g_hw.gx_has_present || (now_perf - g_hw.last_copy_disp_tick) > stall_thresh) &&
        (uint32_t)(now_ms - g_hw.last_tick_ms) >= fallback_ms) {
        hw_present_window_gl(cpu, 0);
        g_hw.last_tick_ms = SDL_GetTicks();
    }
}

static void note_gx_draw_call(const char* kind, uint8_t op_or_reg) {
    g_hw.gx_draw_calls += 1;
    if (g_hw.gx_draw_calls > 4u) {
        if (g_hw.gx_draw_calls <= 16u || g_hw.gx_draw_calls == 50u ||
            g_hw.gx_draw_calls == 100u || (g_hw.gx_draw_calls % 500u) == 0u) {
            fprintf(stderr, "[GX] Draw call #%llu (%s 0x%02X, fifo_bytes=%llu)\n",
                    (unsigned long long)g_hw.gx_draw_calls, kind, op_or_reg,
                    (unsigned long long)g_hw.gx_fifo_bytes);
        }
    }
}

static inline float u32_bits_to_f32(uint32_t u) {
    float f = 0.0f;
    memcpy(&f, &u, sizeof(f));
    return f;
}

#ifndef GL_FRAMEBUFFER
#define GL_FRAMEBUFFER 0x8D40
#endif
#ifndef GL_READ_FRAMEBUFFER
#define GL_READ_FRAMEBUFFER 0x8CA8
#endif
#ifndef GL_DRAW_FRAMEBUFFER
#define GL_DRAW_FRAMEBUFFER 0x8CA9
#endif
#ifndef GL_COLOR_ATTACHMENT0
#define GL_COLOR_ATTACHMENT0 0x8CE0
#endif
#ifndef GL_DEPTH_ATTACHMENT
#define GL_DEPTH_ATTACHMENT 0x8D00
#endif
#ifndef GL_FRAMEBUFFER_COMPLETE
#define GL_FRAMEBUFFER_COMPLETE 0x8CD5
#endif
#ifndef GL_TEXTURE_MAX_ANISOTROPY_EXT
#define GL_TEXTURE_MAX_ANISOTROPY_EXT 0x84FE
#endif
#ifndef GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT
#define GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT 0x84FF
#endif

typedef void (APIENTRY *WiiMultiTexCoord2fProc)(GLenum target, GLfloat s, GLfloat t);
typedef void (APIENTRY *WiiClientActiveTextureProc)(GLenum texture);

typedef struct {
    PFNGLCREATESHADERPROC       CreateShader;
    PFNGLSHADERSOURCEPROC       ShaderSource;
    PFNGLCOMPILESHADERPROC      CompileShader;
    PFNGLGETSHADERIVPROC        GetShaderiv;
    PFNGLGETSHADERINFOLOGPROC   GetShaderInfoLog;
    PFNGLCREATEPROGRAMPROC      CreateProgram;
    PFNGLATTACHSHADERPROC       AttachShader;
    PFNGLLINKPROGRAMPROC        LinkProgram;
    PFNGLGETPROGRAMIVPROC       GetProgramiv;
    PFNGLGETPROGRAMINFOLOGPROC  GetProgramInfoLog;
    PFNGLUSEPROGRAMPROC         UseProgram;
    PFNGLGETUNIFORMLOCATIONPROC GetUniformLocation;
    PFNGLUNIFORM1IPROC          Uniform1i;
    PFNGLUNIFORM1IVPROC         Uniform1iv;
    PFNGLUNIFORM1FPROC          Uniform1f;
    PFNGLUNIFORM2FPROC          Uniform2f;
    PFNGLUNIFORM4FPROC          Uniform4f;
    PFNGLUNIFORM4FVPROC         Uniform4fv;
    PFNGLUNIFORM4IVPROC         Uniform4iv;
    PFNGLACTIVETEXTUREPROC      ActiveTexture;
    WiiMultiTexCoord2fProc      MultiTexCoord2f;
    PFNGLBLENDEQUATIONPROC      BlendEquation;
    PFNGLVERTEXATTRIB4FPROC     VertexAttrib4f;
    PFNGLBINDATTRIBLOCATIONPROC BindAttribLocation;
    PFNGLDELETEPROGRAMPROC      DeleteProgram;
    PFNGLDELETESHADERPROC       DeleteShader;
    PFNGLGENBUFFERSPROC         GenBuffers;
    PFNGLDELETEBUFFERSPROC      DeleteBuffers;
    PFNGLBINDBUFFERPROC         BindBuffer;
    PFNGLBUFFERDATAPROC         BufferData;
    WiiClientActiveTextureProc ClientActiveTexture;
    PFNGLVERTEXATTRIBPOINTERPROC VertexAttribPointer;
    PFNGLENABLEVERTEXATTRIBARRAYPROC EnableVertexAttribArray;
    PFNGLDISABLEVERTEXATTRIBARRAYPROC DisableVertexAttribArray;
    PFNGLGENERATEMIPMAPPROC GenerateMipmap;
    PFNGLGENFRAMEBUFFERSPROC        GenFramebuffers;
    PFNGLDELETEFRAMEBUFFERSPROC     DeleteFramebuffers;
    PFNGLBINDFRAMEBUFFERPROC        BindFramebuffer;
    PFNGLFRAMEBUFFERTEXTURE2DPROC   FramebufferTexture2D;
    PFNGLCHECKFRAMEBUFFERSTATUSPROC CheckFramebufferStatus;
    PFNGLBLITFRAMEBUFFERPROC        BlitFramebuffer;
} WiiGlProcs;

static WiiGlProcs g_gl;

static void gx_hud_unbind_gl(void) {
    if (g_gl.BindFramebuffer) g_gl.BindFramebuffer(GL_FRAMEBUFFER, 0);
    if (g_gl.UseProgram) g_gl.UseProgram(0);
    if (g_gl.BlendEquation) g_gl.BlendEquation(GL_FUNC_ADD);
    if (g_gl.ActiveTexture) {
        for (int t = 7; t >= 0; --t) {
            g_gl.ActiveTexture(GL_TEXTURE0 + t);
            glBindTexture(GL_TEXTURE_2D, 0);
            glDisable(GL_TEXTURE_2D);
        }
    } else {
        glBindTexture(GL_TEXTURE_2D, 0);
        glDisable(GL_TEXTURE_2D);
    }
}

static const char* kGxVertSrc =
    "#version 120\n"
    "attribute vec4 a_col1;\n"
    "varying vec4 v_col0;\n"
    "varying vec4 v_col1;\n"
    "varying vec4 v_tc0;\n"
    "varying vec4 v_tc1;\n"
    "varying vec4 v_tc2;\n"
    "varying vec4 v_tc3;\n"
    "varying vec4 v_tc4;\n"
    "varying vec4 v_tc5;\n"
    "varying vec4 v_tc6;\n"
    "varying vec4 v_tc7;\n"
    "void main() {\n"
    "    gl_Position = gl_ModelViewProjectionMatrix * gl_Vertex;\n"
    "    v_col0 = gl_Color;\n"
    "    v_col1 = a_col1;\n"
    "    v_tc0 = gl_MultiTexCoord0;\n"
    "    v_tc1 = gl_MultiTexCoord1;\n"
    "    v_tc2 = gl_MultiTexCoord2;\n"
    "    v_tc3 = gl_MultiTexCoord3;\n"
    "    v_tc4 = gl_MultiTexCoord4;\n"
    "    v_tc5 = gl_MultiTexCoord5;\n"
    "    v_tc6 = gl_MultiTexCoord6;\n"
    "    v_tc7 = gl_MultiTexCoord7;\n"
    "}\n";

static const char* kGxFragSrc =
    "#version 120\n"
    "varying vec4 v_col0;\n"
    "varying vec4 v_col1;\n"
    "varying vec4 v_tc0;\n"
    "varying vec4 v_tc1;\n"
    "varying vec4 v_tc2;\n"
    "varying vec4 v_tc3;\n"
    "varying vec4 v_tc4;\n"
    "varying vec4 v_tc5;\n"
    "varying vec4 v_tc6;\n"
    "varying vec4 v_tc7;\n"
    "uniform sampler2D u_tex0;\n"
    "uniform sampler2D u_tex1;\n"
    "uniform sampler2D u_tex2;\n"
    "uniform sampler2D u_tex3;\n"
    "uniform sampler2D u_tex4;\n"
    "uniform sampler2D u_tex5;\n"
    "uniform sampler2D u_tex6;\n"
    "uniform sampler2D u_tex7;\n"
    "uniform int u_tex_flip[8];\n"
    "uniform int u_tex_w[8];\n"
    "uniform int u_tex_h[8];\n"
    "uniform vec4 u_tex_rect[8];\n"
    "uniform vec4 u_su_size[4];\n"
    "uniform int u_num_tev;\n"
    "uniform int u_num_ind;\n"
    "uniform ivec4 u_tc_abcd[16];\n"
    "uniform ivec4 u_tc_op[16];\n"
    "uniform ivec4 u_ta_abcd[16];\n"
    "uniform ivec4 u_ta_op[16];\n"
    "uniform vec4  u_t_scale[16];\n"
    "uniform ivec4 u_t_info[16];\n"
    "uniform ivec4 u_t_ext[16];\n"
    "uniform ivec4 u_t_ind[16];\n"
    "uniform ivec4 u_t_ind2[16];\n"
    "uniform ivec4 u_ind_tex[4];\n"
    "uniform vec4  u_ind_mtx[6];\n"
    "uniform ivec4 u_swap_tab[4];\n"
    "uniform vec4  u_creg[4];\n"
    "uniform vec4  u_kreg[4];\n"
    "uniform ivec4 u_alpha_test;\n"
    "uniform vec2  u_alpha_ref;\n"
    "uniform vec2  u_const_alpha;\n"
    "vec2 get_tc(int coord_id) {\n"
    "    vec3 t = vec3(0.0, 0.0, 1.0);\n"
    "    if (coord_id == 0) t = v_tc0.xyz;\n"
    "    else if (coord_id == 1) t = v_tc1.xyz;\n"
    "    else if (coord_id == 2) t = v_tc2.xyz;\n"
    "    else if (coord_id == 3) t = v_tc3.xyz;\n"
    "    else if (coord_id == 4) t = v_tc4.xyz;\n"
    "    else if (coord_id == 5) t = v_tc5.xyz;\n"
    "    else if (coord_id == 6) t = v_tc6.xyz;\n"
    "    else if (coord_id == 7) t = v_tc7.xyz;\n"
    "    return (abs(t.z) > 1e-6) ? (t.xy / t.z) : t.xy;\n"
    "}\n"
    "vec4 sample_map(int map_id, vec2 uv) {\n"
    "    if (map_id < 0 || map_id > 7) return vec4(1.0);\n"
    "    int fm = u_tex_flip[map_id];\n"
    "    if (fm != 0) uv.y = 1.0 - uv.y;\n"
    "    vec4 s;\n"
    "    if (map_id == 0) s = texture2D(u_tex0, uv);\n"
    "    else if (map_id == 1) s = texture2D(u_tex1, uv);\n"
    "    else if (map_id == 2) s = texture2D(u_tex2, uv);\n"
    "    else if (map_id == 3) s = texture2D(u_tex3, uv);\n"
    "    else if (map_id == 4) s = texture2D(u_tex4, uv);\n"
    "    else if (map_id == 5) s = texture2D(u_tex5, uv);\n"
    "    else if (map_id == 6) s = texture2D(u_tex6, uv);\n"
    "    else s = texture2D(u_tex7, uv);\n"
    "    if (fm == 2) return vec4(s.r, s.r, s.r, s.r);\n"
    "    if (fm == 3) return vec4(s.r, s.r, s.r, s.a);\n"
    "    if (fm == 4) return vec4(s.rgb, 1.0);\n"
    "    if (fm == 5) return vec4(s.a, s.a, s.a, s.a);\n"
    "    if (fm == 6) return vec4(s.g, s.g, s.g, s.g);\n"
    "    if (fm == 7) return vec4(s.b, s.b, s.b, s.b);\n"
    "    if (fm == 8) return vec4(s.g, s.g, s.g, s.r);\n"
    "    if (fm == 9) return vec4(s.b, s.b, s.b, s.g);\n"
    "    if (fm == 10) { float y = clamp(dot(s.rgb, vec3(0.257, 0.504, 0.098)) + 0.062745, 0.0, 1.0); return vec4(y, y, y, y); }\n"
    "    if (fm == 11) { float y = clamp(dot(s.rgb, vec3(0.257, 0.504, 0.098)) + 0.062745, 0.0, 1.0); return vec4(y, y, y, s.a); }\n"
    "    if (fm == 12) { float y = clamp(dot(s.rgb, vec3(0.257, 0.504, 0.098)) + 0.062745, 0.0, 1.0); return vec4(y, y, y, 1.0); }\n"
    "    if (fm == 13) return vec4(s.r, s.r, s.r, 1.0);\n"
    "    if (fm == 14) return vec4(1.0);\n"
    "    if (fm >= 15 && fm <= 19) {\n"
    "        float d = floor(clamp(s.r, 0.0, 1.0) * 16777215.0 + 0.5);\n"
    "        float z2 = floor(d / 65536.0);\n"
    "        float rem = d - z2 * 65536.0;\n"
    "        float z1 = floor(rem / 256.0);\n"
    "        float z0 = rem - z1 * 256.0;\n"
    "        if (fm == 15) return vec4(z2, z1, z0, 255.0) / 255.0;\n"
    "        if (fm == 16) return vec4(z1, z1, z1, z2) / 255.0;\n"
    "        if (fm == 17) return vec4(z1, z1, z1, z1) / 255.0;\n"
    "        if (fm == 18) return vec4(z0, z0, z0, z0) / 255.0;\n"
    "        return vec4(z0, z0, z0, z1) / 255.0;\n"
    "    }\n"
    "    return s;\n"
    "}\n"
    "float pick_chan(vec4 v, int c) {\n"
    "    if (c == 0) return v.r; if (c == 1) return v.g;\n"
    "    if (c == 2) return v.b; return v.a;\n"
    "}\n"
    "vec4 apply_swap(vec4 v, int tab_id) {\n"
    "    ivec4 s = u_swap_tab[tab_id];\n"
    "    return vec4(pick_chan(v, s.x), pick_chan(v, s.y), pick_chan(v, s.z), pick_chan(v, s.w));\n"
    "}\n"
    "vec2 get_su_size(int coord_id) {\n"
    "    if (coord_id == 0) return u_su_size[0].xy;\n"
    "    if (coord_id == 1) return u_su_size[0].zw;\n"
    "    if (coord_id == 2) return u_su_size[1].xy;\n"
    "    if (coord_id == 3) return u_su_size[1].zw;\n"
    "    if (coord_id == 4) return u_su_size[2].xy;\n"
    "    if (coord_id == 5) return u_su_size[2].zw;\n"
    "    if (coord_id == 6) return u_su_size[3].xy;\n"
    "    if (coord_id == 7) return u_su_size[3].zw;\n"
    "    return vec2(0.0);\n"
    "}\n"
    "vec2 get_scaled_tc(int coord_id, int map_id) {\n"
    "    vec2 uv = get_tc(coord_id);\n"
    "    if (map_id >= 0 && map_id < 8) {\n"
    "        vec2 su = get_su_size(coord_id);\n"
    "        vec4 tr = u_tex_rect[map_id];\n"
    "        float sx = (su.x > 0.0) ? su.x : tr.x;\n"
    "        float sy = (su.y > 0.0) ? su.y : tr.y;\n"
    "        if (sx > 0.0) uv.x *= sx / max(float(u_tex_w[map_id]), 1.0);\n"
    "        if (sy > 0.0) uv.y *= sy / max(float(u_tex_h[map_id]), 1.0);\n"
    "        uv += tr.zw;\n"
    "    }\n"
    "    return uv;\n"
    "}\n"
    "vec4 get_ras(int rchan) {\n"
    "    if (rchan == 0) return v_col0;\n"
    "    if (rchan == 1) return v_col1;\n"
    "    return vec4(0.0);\n"
    "}\n"
    "vec3 sel_konst_c(int k) {\n"
    "    if (k < 8) return vec3(float(8 - k) / 8.0);\n"
    "    if (k == 12) return u_kreg[0].rgb; if (k == 13) return u_kreg[1].rgb;\n"
    "    if (k == 14) return u_kreg[2].rgb; if (k == 15) return u_kreg[3].rgb;\n"
    "    if (k == 16) return vec3(u_kreg[0].r); if (k == 17) return vec3(u_kreg[1].r);\n"
    "    if (k == 18) return vec3(u_kreg[2].r); if (k == 19) return vec3(u_kreg[3].r);\n"
    "    if (k == 20) return vec3(u_kreg[0].g); if (k == 21) return vec3(u_kreg[1].g);\n"
    "    if (k == 22) return vec3(u_kreg[2].g); if (k == 23) return vec3(u_kreg[3].g);\n"
    "    if (k == 24) return vec3(u_kreg[0].b); if (k == 25) return vec3(u_kreg[1].b);\n"
    "    if (k == 26) return vec3(u_kreg[2].b); if (k == 27) return vec3(u_kreg[3].b);\n"
    "    if (k == 28) return vec3(u_kreg[0].a); if (k == 29) return vec3(u_kreg[1].a);\n"
    "    if (k == 30) return vec3(u_kreg[2].a); if (k == 31) return vec3(u_kreg[3].a);\n"
    "    return vec3(1.0);\n"
    "}\n"
    "float sel_konst_a(int k) {\n"
    "    if (k < 8) return float(8 - k) / 8.0;\n"
    "    if (k == 16) return u_kreg[0].r; if (k == 17) return u_kreg[1].r;\n"
    "    if (k == 18) return u_kreg[2].r; if (k == 19) return u_kreg[3].r;\n"
    "    if (k == 20) return u_kreg[0].g; if (k == 21) return u_kreg[1].g;\n"
    "    if (k == 22) return u_kreg[2].g; if (k == 23) return u_kreg[3].g;\n"
    "    if (k == 24) return u_kreg[0].b; if (k == 25) return u_kreg[1].b;\n"
    "    if (k == 26) return u_kreg[2].b; if (k == 27) return u_kreg[3].b;\n"
    "    if (k == 28) return u_kreg[0].a; if (k == 29) return u_kreg[1].a;\n"
    "    if (k == 30) return u_kreg[2].a; if (k == 31) return u_kreg[3].a;\n"
    "    return 1.0;\n"
    "}\n"
    "vec3 get_cin(int s, vec4 reg0, vec4 reg1, vec4 reg2, vec4 reg3, vec4 texc, vec4 rasc, int kc) {\n"
    "    if (s == 0) return reg0.rgb; if (s == 1) return vec3(reg0.a);\n"
    "    if (s == 2) return reg1.rgb; if (s == 3) return vec3(reg1.a);\n"
    "    if (s == 4) return reg2.rgb; if (s == 5) return vec3(reg2.a);\n"
    "    if (s == 6) return reg3.rgb; if (s == 7) return vec3(reg3.a);\n"
    "    if (s == 8) return texc.rgb; if (s == 9) return vec3(texc.a);\n"
    "    if (s == 10) return rasc.rgb; if (s == 11) return vec3(rasc.a);\n"
    "    if (s == 12) return vec3(1.0); if (s == 13) return vec3(0.5);\n"
    "    if (s == 14) return sel_konst_c(kc);\n"
    "    return vec3(0.0);\n"
    "}\n"
    "float get_ain(int s, vec4 reg0, vec4 reg1, vec4 reg2, vec4 reg3, vec4 texc, vec4 rasc, int ka) {\n"
    "    if (s == 0) return reg0.a; if (s == 1) return reg1.a;\n"
    "    if (s == 2) return reg2.a; if (s == 3) return reg3.a;\n"
    "    if (s == 4) return texc.a; if (s == 5) return rasc.a;\n"
    "    if (s == 6) return sel_konst_a(ka);\n"
    "    return 0.0;\n"
    "}\n"
    "bool cmp_alpha(int f, float a, float r) {\n"
    "    if (f == 0) return false;\n"
    "    if (f == 1) return a < r;\n"
    "    if (f == 2) return abs(a - r) < 0.5;\n"
    "    if (f == 3) return a <= r;\n"
    "    if (f == 4) return a > r;\n"
    "    if (f == 5) return abs(a - r) >= 0.5;\n"
    "    if (f == 6) return a >= r;\n"
    "    return true;\n"
    "}\n"
    "vec3 tev_cmp_c(int mode, int is_eq, vec3 a, vec3 b, vec3 c, vec3 d) {\n"
    "    bool pass = false;\n"
    "    if (mode == 0) { pass = is_eq != 0 ? (abs(a.r - b.r) < 0.002) : (a.r > b.r); }\n"
    "    else if (mode == 1) {\n"
    "        float va = floor(a.g * 255.0 + 0.5) * 256.0 + floor(a.r * 255.0 + 0.5);\n"
    "        float vb = floor(b.g * 255.0 + 0.5) * 256.0 + floor(b.r * 255.0 + 0.5);\n"
    "        pass = is_eq != 0 ? (abs(va - vb) < 0.5) : (va > vb);\n"
    "    } else if (mode == 2) {\n"
    "        float va = (floor(a.b * 255.0 + 0.5) * 256.0 + floor(a.g * 255.0 + 0.5)) * 256.0 + floor(a.r * 255.0 + 0.5);\n"
    "        float vb = (floor(b.b * 255.0 + 0.5) * 256.0 + floor(b.g * 255.0 + 0.5)) * 256.0 + floor(b.r * 255.0 + 0.5);\n"
    "        pass = is_eq != 0 ? (abs(va - vb) < 0.5) : (va > vb);\n"
    "    } else {\n"
    "        bvec3 pv = is_eq != 0 ? lessThan(abs(a - b), vec3(0.002)) : greaterThan(a, b);\n"
    "        return d + vec3(pv.r ? c.r : 0.0, pv.g ? c.g : 0.0, pv.b ? c.b : 0.0);\n"
    "    }\n"
    "    return d + (pass ? c : vec3(0.0));\n"
    "}\n"
    "float tev_cmp_a(int mode, int is_eq, vec3 ca, vec3 cb, float aa, float ab, float ac, float ad) {\n"
    "    bool pass = false;\n"
    "    if (mode == 0) { pass = is_eq != 0 ? (abs(ca.r - cb.r) < 0.002) : (ca.r > cb.r); }\n"
    "    else if (mode == 1) {\n"
    "        float va = floor(ca.g * 255.0 + 0.5) * 256.0 + floor(ca.r * 255.0 + 0.5);\n"
    "        float vb = floor(cb.g * 255.0 + 0.5) * 256.0 + floor(cb.r * 255.0 + 0.5);\n"
    "        pass = is_eq != 0 ? (abs(va - vb) < 0.5) : (va > vb);\n"
    "    } else if (mode == 2) {\n"
    "        float va = (floor(ca.b * 255.0 + 0.5) * 256.0 + floor(ca.g * 255.0 + 0.5)) * 256.0 + floor(ca.r * 255.0 + 0.5);\n"
    "        float vb = (floor(cb.b * 255.0 + 0.5) * 256.0 + floor(cb.g * 255.0 + 0.5)) * 256.0 + floor(cb.r * 255.0 + 0.5);\n"
    "        pass = is_eq != 0 ? (abs(va - vb) < 0.5) : (va > vb);\n"
    "    } else {\n"
    "        pass = is_eq != 0 ? (abs(aa - ab) < 0.002) : (aa > ab);\n"
    "    }\n"
    "    return ad + (pass ? ac : 0.0);\n"
    "}\n"
    "float wrap_ind(float c, int w) {\n"
    "    if (w == 0) return c;\n"
    "    float m = (w == 1) ? 256.0 : (w == 2) ? 128.0 : (w == 3) ? 64.0 : (w == 4) ? 32.0 : (w == 5) ? 16.0 : 0.0;\n"
    "    return (m > 0.0) ? mod(c, m) : 0.0;\n"
    "}\n"
    "void main() {\n"
    "    vec4 reg0 = u_creg[0]; vec4 reg1 = u_creg[1];\n"
    "    vec4 reg2 = u_creg[2]; vec4 reg3 = u_creg[3];\n"
    "    vec2 ind_off = vec2(0.0);\n"
    "    for (int i = 0; i < 16; ++i) {\n"
    "        if (i >= u_num_tev) break;\n"
    "        int tmap = u_t_info[i].x; int tcoord = u_t_info[i].y;\n"
    "        vec2 base_uv = get_scaled_tc(tcoord, tmap);\n"
    "        if (u_num_ind > 0 && (u_t_ind2[i].x != 0 || u_t_ind2[i].w != 0 || u_t_ind2[i].y != 0 || u_t_ind2[i].z != 0)) {\n"
    "            int mid = u_t_ind2[i].x;\n"
    "            vec2 d_uv = vec2(0.0);\n"
    "            if (mid != 0) {\n"
    "                int iid = u_t_ind[i].x;\n"
    "                int imap = u_ind_tex[iid].x; int icoord = u_ind_tex[iid].y;\n"
    "                vec2 iscale = vec2(max(float(u_ind_tex[iid].z), 1.0), max(float(u_ind_tex[iid].w), 1.0));\n"
    "                vec4 ind_s = sample_map(imap, get_scaled_tc(icoord, imap) / iscale);\n"
    "                vec3 iv = floor(ind_s.abg * 255.0 + 0.5);\n"
    "                int ifmt = u_t_ind[i].y;\n"
    "                if (ifmt == 1) iv = floor(iv / 8.0);\n"
    "                else if (ifmt == 2) iv = floor(iv / 16.0);\n"
    "                else if (ifmt == 3) iv = floor(iv / 32.0);\n"
    "                int ibias = u_t_ind[i].z;\n"
    "                float bval = (ifmt == 0) ? -128.0 : 1.0;\n"
    "                int ib0 = int(mod(float(ibias), 2.0));\n"
    "                int ib1 = int(mod(float(ibias / 2), 2.0));\n"
    "                int ib2 = ibias / 4;\n"
    "                if (ib0 != 0) iv.x += bval;\n"
    "                if (ib1 != 0) iv.y += bval;\n"
    "                if (ib2 != 0) iv.z += bval;\n"
    "                if (mid >= 1 && mid <= 3) {\n"
    "                    vec4 r0 = u_ind_mtx[(mid - 1) * 2]; vec4 r1 = u_ind_mtx[(mid - 1) * 2 + 1];\n"
    "                    d_uv = vec2(dot(r0.xyz, iv), dot(r1.xyz, iv)) * r0.w;\n"
    "                } else if (mid >= 5 && mid <= 7) {\n"
    "                    vec4 r0 = u_ind_mtx[(mid - 5) * 2];\n"
    "                    vec2 tsz = (tmap >= 0 && tmap < 8) ? vec2(max(float(u_tex_w[tmap]), 1.0), max(float(u_tex_h[tmap]), 1.0)) : vec2(1.0);\n"
    "                    vec2 loc = (tmap >= 0 && tmap < 8) ? (base_uv - u_tex_rect[tmap].zw) : base_uv;\n"
    "                    d_uv = (loc * tsz) * iv.x * (r0.w * 4.0);\n"
    "                } else if (mid >= 9 && mid <= 11) {\n"
    "                    vec4 r0 = u_ind_mtx[(mid - 9) * 2];\n"
    "                    vec2 tsz = (tmap >= 0 && tmap < 8) ? vec2(max(float(u_tex_w[tmap]), 1.0), max(float(u_tex_h[tmap]), 1.0)) : vec2(1.0);\n"
    "                    vec2 loc = (tmap >= 0 && tmap < 8) ? (base_uv - u_tex_rect[tmap].zw) : base_uv;\n"
    "                    d_uv = (loc * tsz) * iv.y * (r0.w * 4.0);\n"
    "                }\n"
    "            }\n"
    "            if (u_t_ind2[i].w != 0) ind_off += d_uv; else ind_off = d_uv;\n"
    "            if (tmap >= 0 && tmap < 8) {\n"
    "                float w = max(float(u_tex_w[tmap]), 1.0); float h = max(float(u_tex_h[tmap]), 1.0);\n"
    "                vec2 tro = u_tex_rect[tmap].zw;\n"
    "                vec2 lpx = (base_uv - tro) * vec2(w, h);\n"
    "                base_uv = tro + vec2(wrap_ind(lpx.x, u_t_ind2[i].y) / w,\n"
    "                                     wrap_ind(lpx.y, u_t_ind2[i].z) / h) + ind_off / vec2(w, h);\n"
    "            }\n"
    "        }\n"
    "        vec4 texc = apply_swap(sample_map(tmap, base_uv), u_t_ext[i].z);\n"
    "        vec4 rasc = apply_swap(get_ras(u_t_ext[i].x), u_t_ext[i].y);\n"
    "        int kc = u_t_info[i].z; int ka = u_t_info[i].w;\n"
    "        vec3 ca = get_cin(u_tc_abcd[i].x, reg0, reg1, reg2, reg3, texc, rasc, kc);\n"
    "        vec3 cb = get_cin(u_tc_abcd[i].y, reg0, reg1, reg2, reg3, texc, rasc, kc);\n"
    "        vec3 cc = get_cin(u_tc_abcd[i].z, reg0, reg1, reg2, reg3, texc, rasc, kc);\n"
    "        vec3 cd = get_cin(u_tc_abcd[i].w, reg0, reg1, reg2, reg3, texc, rasc, kc);\n"
    "        vec3 cout;\n"
    "        int cm_all = u_t_ext[i].w;\n"
    "        int cc_mode = cm_all - (cm_all / 4) * 4;\n"
    "        int ca_mode = cm_all / 4;\n"
    "        if (u_tc_op[i].x == 3) {\n"
    "            cout = tev_cmp_c(cc_mode, u_tc_op[i].y, ca, cb, cc, cd);\n"
    "        } else {\n"
    "            vec3 cblend = mix(ca, cb, cc);\n"
    "            cout = (u_tc_op[i].y == 0) ? (cd + cblend + vec3(u_t_scale[i].z))\n"
    "                                       : (cd - cblend + vec3(u_t_scale[i].z));\n"
    "            cout *= u_t_scale[i].x;\n"
    "        }\n"
    "        if (u_tc_op[i].z != 0) cout = clamp(cout, 0.0, 1.0);\n"
    "        float aa = get_ain(u_ta_abcd[i].x, reg0, reg1, reg2, reg3, texc, rasc, ka);\n"
    "        float ab = get_ain(u_ta_abcd[i].y, reg0, reg1, reg2, reg3, texc, rasc, ka);\n"
    "        float ac = get_ain(u_ta_abcd[i].z, reg0, reg1, reg2, reg3, texc, rasc, ka);\n"
    "        float ad = get_ain(u_ta_abcd[i].w, reg0, reg1, reg2, reg3, texc, rasc, ka);\n"
    "        float aout;\n"
    "        if (u_ta_op[i].x == 3) {\n"
    "            aout = tev_cmp_a(ca_mode, u_ta_op[i].y, ca, cb, aa, ab, ac, ad);\n"
    "        } else {\n"
    "            float ablend = mix(aa, ab, ac);\n"
    "            aout = (u_ta_op[i].y == 0) ? (ad + ablend + u_t_scale[i].w)\n"
    "                                        : (ad - ablend + u_t_scale[i].w);\n"
    "            aout *= u_t_scale[i].y;\n"
    "        }\n"
    "        if (u_ta_op[i].z != 0) aout = clamp(aout, 0.0, 1.0);\n"
    "        int cdst = u_tc_op[i].w; int adst = u_ta_op[i].w;\n"
    "        if (cdst == 0) reg0.rgb = cout; else if (cdst == 1) reg1.rgb = cout;\n"
    "        else if (cdst == 2) reg2.rgb = cout; else reg3.rgb = cout;\n"
    "        if (adst == 0) reg0.a = aout; else if (adst == 1) reg1.a = aout;\n"
    "        else if (adst == 2) reg2.a = aout; else reg3.a = aout;\n"
    "    }\n"
    "    float qa = floor(clamp(reg0.a, 0.0, 1.0) * 255.0 + 0.5);\n"
    "    float qr0 = floor(u_alpha_ref.x * 255.0 + 0.5);\n"
    "    float qr1 = floor(u_alpha_ref.y * 255.0 + 0.5);\n"
    "    bool p0 = cmp_alpha(u_alpha_test.x, qa, qr0);\n"
    "    bool p1 = cmp_alpha(u_alpha_test.y, qa, qr1);\n"
    "    int lg = u_alpha_test.z;\n"
    "    bool keep = (lg == 0) ? (p0 && p1) : (lg == 1) ? (p0 || p1) :\n"
    "                (lg == 2) ? (p0 != p1) : (p0 == p1);\n"
    "    if (!keep) discard;\n"
    "    vec4 out_col = clamp(reg0, 0.0, 1.0);\n"
    "    if (u_const_alpha.x > 0.5) out_col.a = u_const_alpha.y;\n"
    "    gl_FragColor = out_col;\n"
    "}\n";

static const char* kPostVertSrc =
    "#version 120\n"
    "varying vec2 v_uv;\n"
    "void main() {\n"
    "    gl_Position = gl_Vertex;\n"
    "    v_uv = gl_MultiTexCoord0.xy;\n"
    "}\n";

static const char* kPostFragSrc =
    "#version 120\n"
    "varying vec2 v_uv;\n"
    "uniform sampler2D u_post_tex;\n"
    "uniform vec2 u_post_texel;\n"
    "uniform vec4 u_post_bounds;\n"
    "uniform vec4 u_post_params;\n" // x=mode(0 modern,1 crisp), y=sharpness, z=bloom, w=grade
    "vec3 post_tap(vec2 uv) {\n"
    "    return texture2D(u_post_tex, clamp(uv, u_post_bounds.xy, u_post_bounds.zw)).rgb;\n"
    "}\n"
    "float post_luma(vec3 c) {\n"
    "    return dot(c, vec3(0.299, 0.587, 0.114));\n"
    "}\n"
    "vec3 bright_pass(vec3 c) {\n"
    "    float l = post_luma(c);\n"
    "    float mx = max(c.r, max(c.g, c.b));\n"
    "    float mn = min(c.r, min(c.g, c.b));\n"
    "    float sat = (mx > 0.001) ? ((mx - mn) / mx) : 0.0;\n"
    "    // Warm highlight glow favoring spells/flames/sun without blowing out white UI boxes\n"
    "    float w = smoothstep(0.78, 1.05, l) * (0.45 + 0.55 * sat);\n"
    "    return c * w;\n"
    "}\n"
    "void main() {\n"
    "    vec2 px = u_post_texel;\n"
    "    vec3 cC = post_tap(v_uv);\n"
    "    // Stage 1: Subtle edge-aware anti-aliasing (FXAA-lite)\n"
    "    vec3 cNW = post_tap(v_uv + vec2(-px.x,  px.y));\n"
    "    vec3 cNE = post_tap(v_uv + vec2( px.x,  px.y));\n"
    "    vec3 cSW = post_tap(v_uv + vec2(-px.x, -px.y));\n"
    "    vec3 cSE = post_tap(v_uv + vec2( px.x, -px.y));\n"
    "    float lC  = post_luma(cC);\n"
    "    float lNW = post_luma(cNW);\n"
    "    float lNE = post_luma(cNE);\n"
    "    float lSW = post_luma(cSW);\n"
    "    float lSE = post_luma(cSE);\n"
    "    float lMin = min(lC, min(min(lNW, lNE), min(lSW, lSE)));\n"
    "    float lMax = max(lC, max(max(lNW, lNE), max(lSW, lSE)));\n"
    "    float lRange = lMax - lMin;\n"
    "    vec3 aa = cC;\n"
    "    if (lRange > max(0.06, lMax * 0.14)) {\n"
    "        vec2 dir;\n"
    "        dir.x = -((lNW + lNE) - (lSW + lSE));\n"
    "        dir.y =  ((lNW + lSW) - (lNE + lSE));\n"
    "        float dirReduce = max((lNW + lNE + lSW + lSE) * 0.03125, 0.0078125);\n"
    "        float rcpDirMin = 1.0 / (min(abs(dir.x), abs(dir.y)) + dirReduce);\n"
    "        dir = clamp(dir * rcpDirMin, vec2(-4.0), vec2(4.0)) * px;\n"
    "        vec3 rgbA = 0.5 * (post_tap(v_uv + dir * (1.0/3.0 - 0.5)) +\n"
    "                           post_tap(v_uv + dir * (2.0/3.0 - 0.5)));\n"
    "        vec3 rgbB = rgbA * 0.5 + 0.25 * (post_tap(v_uv + dir * -0.5) +\n"
    "                                         post_tap(v_uv + dir *  0.5));\n"
    "        float lB = post_luma(rgbB);\n"
    "        aa = ((lB < lMin) || (lB > lMax)) ? rgbA : rgbB;\n"
    "    }\n"
    "    // Stage 2: AMD FidelityFX CAS (Contrast-Adaptive Sharpening)\n"
    "    vec3 cN = post_tap(v_uv + vec2( 0.0,  px.y));\n"
    "    vec3 cS = post_tap(v_uv + vec2( 0.0, -px.y));\n"
    "    vec3 cW = post_tap(v_uv + vec2(-px.x,  0.0));\n"
    "    vec3 cE = post_tap(v_uv + vec2( px.x,  0.0));\n"
    "    vec3 minRGB = min(aa, min(min(cN, cS), min(cW, cE)));\n"
    "    vec3 maxRGB = max(aa, max(max(cN, cS), max(cW, cE)));\n"
    "    vec3 amp = clamp(min(minRGB, 1.0 - maxRGB) / max(maxRGB, vec3(0.0001)), 0.0, 1.0);\n"
    "    vec3 wCas = -sqrt(amp) * (0.14 * u_post_params.y);\n"
    "    vec3 col = (aa + (cN + cS + cW + cE) * wCas) / (1.0 + 4.0 * wCas);\n"
    "    col = clamp(col, 0.0, 1.0);\n"
    "    // Stage 3: Soft atmospheric magic/specular bloom (Modern mode)\n"
    "    if (u_post_params.z > 0.001) {\n"
    "        vec2 bs = (u_post_bounds.zw - u_post_bounds.xy) * vec2(1.0 / 320.0, 1.0 / 180.0);\n"
    "        vec3 bloom = bright_pass(col) * 0.20;\n"
    "        bloom += bright_pass(post_tap(v_uv + vec2( bs.x,  0.0))) * 0.10;\n"
    "        bloom += bright_pass(post_tap(v_uv + vec2(-bs.x,  0.0))) * 0.10;\n"
    "        bloom += bright_pass(post_tap(v_uv + vec2( 0.0,  bs.y))) * 0.10;\n"
    "        bloom += bright_pass(post_tap(v_uv + vec2( 0.0, -bs.y))) * 0.10;\n"
    "        bloom += bright_pass(post_tap(v_uv + vec2( 1.4*bs.x,  1.4*bs.y))) * 0.10;\n"
    "        bloom += bright_pass(post_tap(v_uv + vec2(-1.4*bs.x,  1.4*bs.y))) * 0.10;\n"
    "        bloom += bright_pass(post_tap(v_uv + vec2( 1.4*bs.x, -1.4*bs.y))) * 0.10;\n"
    "        bloom += bright_pass(post_tap(v_uv + vec2(-1.4*bs.x, -1.4*bs.y))) * 0.10;\n"
    "        col += bloom * u_post_params.z;\n"
    "    }\n"
    "    // Stage 4: Painterly filmic color depth preserving Tellius palette (Modern mode)\n"
    "    if (u_post_params.w > 0.001) {\n"
    "        vec3 sCurve = col * col * (3.0 - 2.0 * col);\n"
    "        col = mix(col, sCurve, 0.22 * u_post_params.w);\n"
    "        float lm = post_luma(col);\n"
    "        float midWeight = 1.0 - abs(lm * 2.0 - 1.0);\n"
    "        float satBoost = 1.0 + (0.07 * u_post_params.w * midWeight);\n"
    "        col = mix(vec3(lm), col, satBoost);\n"
    "    }\n"
    "    // Stage 5: Triangular anti-banding dither\n"
    "    float dither = (fract(sin(dot(gl_FragCoord.xy, vec2(12.9898, 78.233))) * 43758.5453) - 0.5) * (1.0 / 255.0);\n"
    "    gl_FragColor = vec4(clamp(col + vec3(dither), 0.0, 1.0), 1.0);\n"
    "}\n";

static GLuint gx_compile_shader(GLenum type, const char* src) {
    GLuint s = g_gl.CreateShader(type);
    if (!s) return 0;
    g_gl.ShaderSource(s, 1, &src, NULL);
    g_gl.CompileShader(s);
    GLint ok = 0;
    g_gl.GetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[512];
        g_gl.GetShaderInfoLog(s, sizeof(log), NULL, log);
        fprintf(stderr, "[GX] Shader compile error: %s\n", log);
        g_gl.DeleteShader(s);
        return 0;
    }
    return s;
}

static void gx_init_gl(void) {
    g_gl.CreateShader       = (PFNGLCREATESHADERPROC)SDL_GL_GetProcAddress("glCreateShader");
    g_gl.ShaderSource       = (PFNGLSHADERSOURCEPROC)SDL_GL_GetProcAddress("glShaderSource");
    g_gl.CompileShader      = (PFNGLCOMPILESHADERPROC)SDL_GL_GetProcAddress("glCompileShader");
    g_gl.GetShaderiv        = (PFNGLGETSHADERIVPROC)SDL_GL_GetProcAddress("glGetShaderiv");
    g_gl.GetShaderInfoLog   = (PFNGLGETSHADERINFOLOGPROC)SDL_GL_GetProcAddress("glGetShaderInfoLog");
    g_gl.CreateProgram      = (PFNGLCREATEPROGRAMPROC)SDL_GL_GetProcAddress("glCreateProgram");
    g_gl.AttachShader       = (PFNGLATTACHSHADERPROC)SDL_GL_GetProcAddress("glAttachShader");
    g_gl.LinkProgram        = (PFNGLLINKPROGRAMPROC)SDL_GL_GetProcAddress("glLinkProgram");
    g_gl.GetProgramiv       = (PFNGLGETPROGRAMIVPROC)SDL_GL_GetProcAddress("glGetProgramiv");
    g_gl.GetProgramInfoLog  = (PFNGLGETPROGRAMINFOLOGPROC)SDL_GL_GetProcAddress("glGetProgramInfoLog");
    g_gl.UseProgram         = (PFNGLUSEPROGRAMPROC)SDL_GL_GetProcAddress("glUseProgram");
    g_gl.GetUniformLocation = (PFNGLGETUNIFORMLOCATIONPROC)SDL_GL_GetProcAddress("glGetUniformLocation");
    g_gl.Uniform1i          = (PFNGLUNIFORM1IPROC)SDL_GL_GetProcAddress("glUniform1i");
    g_gl.Uniform1iv         = (PFNGLUNIFORM1IVPROC)SDL_GL_GetProcAddress("glUniform1iv");
    g_gl.Uniform1f          = (PFNGLUNIFORM1FPROC)SDL_GL_GetProcAddress("glUniform1f");
    g_gl.Uniform2f          = (PFNGLUNIFORM2FPROC)SDL_GL_GetProcAddress("glUniform2f");
    g_gl.Uniform4f          = (PFNGLUNIFORM4FPROC)SDL_GL_GetProcAddress("glUniform4f");
    g_gl.Uniform4fv         = (PFNGLUNIFORM4FVPROC)SDL_GL_GetProcAddress("glUniform4fv");
    g_gl.Uniform4iv         = (PFNGLUNIFORM4IVPROC)SDL_GL_GetProcAddress("glUniform4iv");
    g_gl.ActiveTexture      = (PFNGLACTIVETEXTUREPROC)SDL_GL_GetProcAddress("glActiveTexture");
    g_gl.MultiTexCoord2f    = (WiiMultiTexCoord2fProc)SDL_GL_GetProcAddress("glMultiTexCoord2f");
    g_gl.BlendEquation      = (PFNGLBLENDEQUATIONPROC)SDL_GL_GetProcAddress("glBlendEquation");
    g_gl.VertexAttrib4f     = (PFNGLVERTEXATTRIB4FPROC)SDL_GL_GetProcAddress("glVertexAttrib4f");
    g_gl.BindAttribLocation = (PFNGLBINDATTRIBLOCATIONPROC)SDL_GL_GetProcAddress("glBindAttribLocation");
    g_gl.DeleteProgram      = (PFNGLDELETEPROGRAMPROC)SDL_GL_GetProcAddress("glDeleteProgram");
    g_gl.DeleteShader       = (PFNGLDELETESHADERPROC)SDL_GL_GetProcAddress("glDeleteShader");
    g_gl.GenBuffers         = (PFNGLGENBUFFERSPROC)SDL_GL_GetProcAddress("glGenBuffers");
    g_gl.DeleteBuffers      = (PFNGLDELETEBUFFERSPROC)SDL_GL_GetProcAddress("glDeleteBuffers");
    g_gl.BindBuffer         = (PFNGLBINDBUFFERPROC)SDL_GL_GetProcAddress("glBindBuffer");
    g_gl.BufferData         = (PFNGLBUFFERDATAPROC)SDL_GL_GetProcAddress("glBufferData");
    g_gl.ClientActiveTexture      = (WiiClientActiveTextureProc)SDL_GL_GetProcAddress("glClientActiveTexture");
    g_gl.VertexAttribPointer      = (PFNGLVERTEXATTRIBPOINTERPROC)SDL_GL_GetProcAddress("glVertexAttribPointer");
    g_gl.EnableVertexAttribArray  = (PFNGLENABLEVERTEXATTRIBARRAYPROC)SDL_GL_GetProcAddress("glEnableVertexAttribArray");
    g_gl.DisableVertexAttribArray = (PFNGLDISABLEVERTEXATTRIBARRAYPROC)SDL_GL_GetProcAddress("glDisableVertexAttribArray");
    g_gl.GenerateMipmap           = (PFNGLGENERATEMIPMAPPROC)SDL_GL_GetProcAddress("glGenerateMipmap");
    if (!g_gl.GenerateMipmap) {
        g_gl.GenerateMipmap = (PFNGLGENERATEMIPMAPPROC)SDL_GL_GetProcAddress("glGenerateMipmapEXT");
    }
    g_gl.GenFramebuffers        = (PFNGLGENFRAMEBUFFERSPROC)SDL_GL_GetProcAddress("glGenFramebuffers");
    if (!g_gl.GenFramebuffers) g_gl.GenFramebuffers = (PFNGLGENFRAMEBUFFERSPROC)SDL_GL_GetProcAddress("glGenFramebuffersEXT");
    g_gl.DeleteFramebuffers     = (PFNGLDELETEFRAMEBUFFERSPROC)SDL_GL_GetProcAddress("glDeleteFramebuffers");
    if (!g_gl.DeleteFramebuffers) g_gl.DeleteFramebuffers = (PFNGLDELETEFRAMEBUFFERSPROC)SDL_GL_GetProcAddress("glDeleteFramebuffersEXT");
    g_gl.BindFramebuffer        = (PFNGLBINDFRAMEBUFFERPROC)SDL_GL_GetProcAddress("glBindFramebuffer");
    if (!g_gl.BindFramebuffer) g_gl.BindFramebuffer = (PFNGLBINDFRAMEBUFFERPROC)SDL_GL_GetProcAddress("glBindFramebufferEXT");
    g_gl.FramebufferTexture2D   = (PFNGLFRAMEBUFFERTEXTURE2DPROC)SDL_GL_GetProcAddress("glFramebufferTexture2D");
    if (!g_gl.FramebufferTexture2D) g_gl.FramebufferTexture2D = (PFNGLFRAMEBUFFERTEXTURE2DPROC)SDL_GL_GetProcAddress("glFramebufferTexture2DEXT");
    g_gl.CheckFramebufferStatus = (PFNGLCHECKFRAMEBUFFERSTATUSPROC)SDL_GL_GetProcAddress("glCheckFramebufferStatus");
    if (!g_gl.CheckFramebufferStatus) g_gl.CheckFramebufferStatus = (PFNGLCHECKFRAMEBUFFERSTATUSPROC)SDL_GL_GetProcAddress("glCheckFramebufferStatusEXT");
    g_gl.BlitFramebuffer        = (PFNGLBLITFRAMEBUFFERPROC)SDL_GL_GetProcAddress("glBlitFramebuffer");
    if (!g_gl.BlitFramebuffer) g_gl.BlitFramebuffer = (PFNGLBLITFRAMEBUFFERPROC)SDL_GL_GetProcAddress("glBlitFramebufferEXT");
    if (g_gl.GenBuffers) {
        if (!g_hw.gx_vbo) g_gl.GenBuffers(1, &g_hw.gx_vbo);
        if (!g_hw.gx_ebo) g_gl.GenBuffers(1, &g_hw.gx_ebo);
    }

    if (!g_hw.gx_white_tex) {
        uint32_t white_px = 0xFFFFFFFFu;
        glGenTextures(1, &g_hw.gx_white_tex);
        glBindTexture(GL_TEXTURE_2D, g_hw.gx_white_tex);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, &white_px);
    }

    if (!g_gl.CreateShader || !g_gl.CreateProgram || !g_gl.UseProgram) return;
    GLuint vs = gx_compile_shader(GL_VERTEX_SHADER, kGxVertSrc);
    GLuint fs = gx_compile_shader(GL_FRAGMENT_SHADER, kGxFragSrc);
    if (!vs || !fs) {
        if (vs) g_gl.DeleteShader(vs);
        if (fs) g_gl.DeleteShader(fs);
        return;
    }
    GLuint prog = g_gl.CreateProgram();
    if (g_gl.BindAttribLocation) {
        g_gl.BindAttribLocation(prog, 6, "a_col1");
    }
    g_gl.AttachShader(prog, vs);
    g_gl.AttachShader(prog, fs);
    g_gl.LinkProgram(prog);
    g_gl.DeleteShader(vs);
    g_gl.DeleteShader(fs);
    GLint ok = 0;
    g_gl.GetProgramiv(prog, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[512];
        g_gl.GetProgramInfoLog(prog, sizeof(log), NULL, log);
        fprintf(stderr, "[GX] Program link error: %s\n", log);
        g_gl.DeleteProgram(prog);
        return;
    }
    g_hw.gx_shader_prog = prog;
    g_hw.gx_shader_ready = 1;
    g_hw.u_num_tev    = g_gl.GetUniformLocation(prog, "u_num_tev");
    g_hw.u_num_ind    = g_gl.GetUniformLocation(prog, "u_num_ind");
    g_hw.u_tex_flip   = g_gl.GetUniformLocation(prog, "u_tex_flip");
    g_hw.u_tex_w      = g_gl.GetUniformLocation(prog, "u_tex_w");
    g_hw.u_tex_h      = g_gl.GetUniformLocation(prog, "u_tex_h");
    g_hw.u_tex_rect   = g_gl.GetUniformLocation(prog, "u_tex_rect");
    g_hw.u_su_size    = g_gl.GetUniformLocation(prog, "u_su_size");
    g_hw.u_tc_abcd    = g_gl.GetUniformLocation(prog, "u_tc_abcd");
    g_hw.u_tc_op      = g_gl.GetUniformLocation(prog, "u_tc_op");
    g_hw.u_ta_abcd    = g_gl.GetUniformLocation(prog, "u_ta_abcd");
    g_hw.u_ta_op      = g_gl.GetUniformLocation(prog, "u_ta_op");
    g_hw.u_t_scale    = g_gl.GetUniformLocation(prog, "u_t_scale");
    g_hw.u_t_info     = g_gl.GetUniformLocation(prog, "u_t_info");
    g_hw.u_t_ext      = g_gl.GetUniformLocation(prog, "u_t_ext");
    g_hw.u_t_ind      = g_gl.GetUniformLocation(prog, "u_t_ind");
    g_hw.u_t_ind2     = g_gl.GetUniformLocation(prog, "u_t_ind2");
    g_hw.u_ind_tex    = g_gl.GetUniformLocation(prog, "u_ind_tex");
    g_hw.u_ind_mtx    = g_gl.GetUniformLocation(prog, "u_ind_mtx");
    g_hw.u_swap_tab   = g_gl.GetUniformLocation(prog, "u_swap_tab");
    g_hw.u_creg       = g_gl.GetUniformLocation(prog, "u_creg");
    g_hw.u_kreg       = g_gl.GetUniformLocation(prog, "u_kreg");
    g_hw.u_alpha_test  = g_gl.GetUniformLocation(prog, "u_alpha_test");
    g_hw.u_alpha_ref   = g_gl.GetUniformLocation(prog, "u_alpha_ref");
    g_hw.u_const_alpha = g_gl.GetUniformLocation(prog, "u_const_alpha");
    g_gl.UseProgram(prog);
    static const char* kTexNames[8] = {
        "u_tex0", "u_tex1", "u_tex2", "u_tex3",
        "u_tex4", "u_tex5", "u_tex6", "u_tex7"
    };
    for (int t = 0; t < 8; ++t) {
        g_gl.Uniform1i(g_gl.GetUniformLocation(prog, kTexNames[t]), t);
    }
    g_gl.UseProgram(0);

    // Query GPU texture limits & anisotropic filtering capability
    GLint max_ts = 4096;
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &max_ts);
    if (max_ts < 4096) max_ts = 4096;
    if (max_ts > 8192) max_ts = 8192;
    g_hw.gx_max_tex_size = (uint32_t)max_ts;
    g_hw.gx_max_aniso = 1.0f;
    const char* gl_exts = (const char*)glGetString(GL_EXTENSIONS);
    if (gl_exts && strstr(gl_exts, "GL_EXT_texture_filter_anisotropic") != NULL) {
        GLfloat max_af = 1.0f;
        glGetFloatv(GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT, &max_af);
        if (max_af >= 1.0f) g_hw.gx_max_aniso = (float)max_af;
    }

    // Compile PC post-processing shader pass (FXAA-lite + AMD CAS + soft bloom + painterly color depth)
    GLuint pvs = gx_compile_shader(GL_VERTEX_SHADER, kPostVertSrc);
    GLuint pfs = gx_compile_shader(GL_FRAGMENT_SHADER, kPostFragSrc);
    if (pvs && pfs) {
        GLuint pprog = g_gl.CreateProgram();
        g_gl.AttachShader(pprog, pvs);
        g_gl.AttachShader(pprog, pfs);
        g_gl.LinkProgram(pprog);
        g_gl.DeleteShader(pvs);
        g_gl.DeleteShader(pfs);
        GLint pok = 0;
        g_gl.GetProgramiv(pprog, GL_LINK_STATUS, &pok);
        if (pok) {
            g_hw.gx_post_prog  = pprog;
            g_hw.gx_post_ready = 1;
            g_hw.u_post_tex    = g_gl.GetUniformLocation(pprog, "u_post_tex");
            g_hw.u_post_texel  = g_gl.GetUniformLocation(pprog, "u_post_texel");
            g_hw.u_post_bounds = g_gl.GetUniformLocation(pprog, "u_post_bounds");
            g_hw.u_post_params = g_gl.GetUniformLocation(pprog, "u_post_params");
        } else {
            char plog[512];
            g_gl.GetProgramInfoLog(pprog, sizeof(plog), NULL, plog);
            fprintf(stderr, "[GX] Post shader link error: %s\n", plog);
            g_gl.DeleteProgram(pprog);
        }
    } else {
        if (pvs) g_gl.DeleteShader(pvs);
        if (pfs) g_gl.DeleteShader(pfs);
    }
}

static void gx_reset_draw_list(WiiGxDrawList* list) {
    if (!list) return;
    list->count = 0;
    list->vtx_used = 0;
    list->idx_used = 0;
    list->tlut_used = 0;
    list->tlut_ref_cnt = 0;
    list->tex_snap_used = 0;
    list->tex_snap_ref_cnt = 0;
    list->copy_phys_cnt = 0;
    memset(list->tex_memo, 0, sizeof(list->tex_memo));
    for (uint32_t i = 0; i < GX_FRAME_TLUT_BUCKETS; ++i) list->tlut_hash_tbl[i] = -1;
    if (list == &g_hw.gx_staging) {
        ++g_hw.gx_staging_frame_id;
        if (g_hw.gx_staging_frame_id == 0u) g_hw.gx_staging_frame_id = 1u;
        g_hw.gx_state_dirty = 1u;
    }
}

static void gx_free_draw_list(WiiGxDrawList* list) {
    if (!list) return;
    free(list->draws);
    free(list->vtx_arena);
    free(list->idx_arena);
    free(list->tlut_arena);
    free(list->tlut_refs);
    free(list->tex_snap_arena);
    free(list->tex_snap_refs);
    list->draws = NULL;
    list->vtx_arena = NULL;
    list->idx_arena = NULL;
    list->tlut_arena = NULL;
    list->tlut_refs = NULL;
    list->tex_snap_arena = NULL;
    list->tex_snap_refs = NULL;
    list->count = 0;
    list->cap = 0;
    list->vtx_used = 0;
    list->vtx_cap = 0;
    list->idx_used = 0;
    list->idx_cap = 0;
    list->tlut_used = 0;
    list->tlut_cap = 0;
    list->tlut_ref_cnt = 0;
    list->tlut_ref_cap = 0;
    list->tex_snap_used = 0;
    list->tex_snap_cap = 0;
    list->tex_snap_ref_cnt = 0;
    list->tex_snap_ref_cap = 0;
    list->copy_phys_cnt = 0;
}

static void gx_shutdown_gl(void) {
    gx_free_draw_list(&g_hw.gx_staging);
    gx_free_draw_list(&g_hw.gx_present);
    free(g_hw.gx_vtx_buf);
    g_hw.gx_vtx_buf = NULL;
    g_hw.gx_vtx_cap = 0;
    free(g_hw.gx_decode_buf);
    g_hw.gx_decode_buf = NULL;
    g_hw.gx_decode_cap = 0;
    if (g_gl.DeleteBuffers) {
        if (g_hw.gx_vbo) {
            g_gl.DeleteBuffers(1, &g_hw.gx_vbo);
            g_hw.gx_vbo = 0;
            g_hw.gx_vbo_cap = 0;
        }
        if (g_hw.gx_ebo) {
            g_gl.DeleteBuffers(1, &g_hw.gx_ebo);
            g_hw.gx_ebo = 0;
        }
    }
    for (uint32_t i = 0; i < GX_TEX_CACHE_CAP; ++i) {
        if (g_hw.gx_tex_cache[i].gl_tex) {
            glDeleteTextures(1, &g_hw.gx_tex_cache[i].gl_tex);
            g_hw.gx_tex_cache[i].gl_tex = 0;
        }
    }
    for (uint32_t i = 0; i < GX_COPY_CACHE_CAP; ++i) {
        if (g_hw.gx_copy_cache[i].gl_tex) {
            glDeleteTextures(1, &g_hw.gx_copy_cache[i].gl_tex);
            g_hw.gx_copy_cache[i].gl_tex = 0;
        }
        g_hw.gx_copy_cache[i].valid = 0;
    }
    if (g_hw.gx_white_tex) {
        glDeleteTextures(1, &g_hw.gx_white_tex);
        g_hw.gx_white_tex = 0;
    }
    if (g_hw.gx_efb_color_tex) {
        glDeleteTextures(1, &g_hw.gx_efb_color_tex);
        g_hw.gx_efb_color_tex = 0;
    }
    if (g_hw.gx_efb_depth_tex) {
        glDeleteTextures(1, &g_hw.gx_efb_depth_tex);
        g_hw.gx_efb_depth_tex = 0;
    }
    if (g_hw.gx_efb_fbo && g_gl.DeleteFramebuffers) {
        g_gl.DeleteFramebuffers(1, &g_hw.gx_efb_fbo);
        g_hw.gx_efb_fbo = 0;
    }
    g_hw.gx_efb_fbo_w = 0;
    g_hw.gx_efb_fbo_h = 0;
    g_hw.gx_efb_has_content = 0u;
    g_hw.gx_present_dirty = 0u;
    if (g_hw.gx_post_prog && g_gl.DeleteProgram) {
        g_gl.DeleteProgram(g_hw.gx_post_prog);
        g_hw.gx_post_prog = 0;
    }
    g_hw.gx_post_ready = 0;
    if (g_hw.gx_shader_prog && g_gl.DeleteProgram) {
        g_gl.DeleteProgram(g_hw.gx_shader_prog);
        g_hw.gx_shader_prog = 0;
    }
    g_hw.gx_shader_ready = 0;
}

static inline uint32_t pack_rgba8(uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    return ((uint32_t)a << 24) | ((uint32_t)b << 16) | ((uint32_t)g << 8) | (uint32_t)r;
}

static inline uint8_t exp5(uint32_t v) { return (uint8_t)((v << 3) | (v >> 2)); }
static inline uint8_t exp6(uint32_t v) { return (uint8_t)((v << 2) | (v >> 4)); }

static uint32_t gx_decode_rgb565(uint16_t c) {
    return pack_rgba8(exp5((c >> 11) & 31u), exp6((c >> 5) & 63u), exp5(c & 31u), 255u);
}

static uint32_t gx_decode_rgb5a3(uint16_t c) {
    if (c & 0x8000u) {
        return pack_rgba8(exp5((c >> 10) & 31u), exp5((c >> 5) & 31u), exp5(c & 31u), 255u);
    }
    uint8_t a = (uint8_t)(((c >> 12) & 7u) * 255u / 7u);
    uint8_t r = (uint8_t)(((c >> 8) & 15u) * 17u);
    uint8_t g = (uint8_t)(((c >> 4) & 15u) * 17u);
    uint8_t b = (uint8_t)((c & 15u) * 17u);
    return pack_rgba8(r, g, b, a);
}

static inline uint32_t gx_decode_tlut_snap(const uint8_t* tlut_data, uint32_t tlut_bytes,
                                           uint32_t tlut_fmt, uint32_t idx) {
    uint32_t off = idx * 2u;
    if (!tlut_data || off + 1u >= tlut_bytes) return pack_rgba8(255u, 0u, 255u, 255u);
    uint16_t v = ((uint16_t)tlut_data[off] << 8) | tlut_data[off + 1u];
    if (tlut_fmt == 0u) { // IA8
        uint8_t a = (uint8_t)(v >> 8);
        uint8_t i = (uint8_t)(v & 0xFFu);
        return pack_rgba8(i, i, i, a);
    }
    if (tlut_fmt == 1u) return gx_decode_rgb565(v);
    return gx_decode_rgb5a3(v);
}

static uint32_t gx_tex_byte_size(uint32_t fmt, uint32_t w, uint32_t h) {
    uint32_t bw = 4u, bh = 4u, bpb = 32u;
    switch (fmt) {
        case 0x0u: case 0x8u: bw = 8u; bh = 8u; bpb = 32u; break; // I4, C4
        case 0x1u: case 0x2u: case 0x9u: case 0xBu: bw = 8u; bh = 4u; bpb = 32u; break; // I8 / Y8, IA4, C8
        case 0x3u: case 0x4u: case 0x5u: case 0xAu: case 0xCu: case 0xDu: bw = 4u; bh = 4u; bpb = 32u; break; // IA8 / U8_V8, RGB565, RGB5A3, C14X2, YUV422
        case 0x6u: bw = 4u; bh = 4u; bpb = 64u; break; // RGBA8
        case 0xEu: bw = 8u; bh = 8u; bpb = 32u; break; // CMPR
        default: return w * h * 2u;
    }
    uint32_t nx = (w + bw - 1u) / bw;
    uint32_t ny = (h + bh - 1u) / bh;
    return nx * ny * bpb;
}

static void gx_decode_texture(const uint8_t* src, uint32_t fmt, uint32_t w, uint32_t h,
                              const uint8_t* tlut_data, uint32_t tlut_bytes, uint32_t tlut_fmt,
                              uint32_t* out_rgba) {
    if (fmt == 0x0u || fmt == 0x8u) { // I4 / C4: 8x8 tiles
        uint32_t pal16[16];
        if (fmt == 0x8u) {
            for (uint32_t k = 0; k < 16u; ++k) pal16[k] = gx_decode_tlut_snap(tlut_data, tlut_bytes, tlut_fmt, k);
        }
        uint32_t nx = (w + 7u) / 8u, ny = (h + 7u) / 8u;
        for (uint32_t by = 0; by < ny; ++by) {
            for (uint32_t bx = 0; bx < nx; ++bx) {
                const uint8_t* blk = src + (by * nx + bx) * 32u;
                for (uint32_t y = 0; y < 8u; ++y) {
                    uint32_t py = by * 8u + y;
                    if (py >= h) continue;
                    for (uint32_t x = 0; x < 8u; ++x) {
                        uint32_t px = bx * 8u + x;
                        if (px >= w) continue;
                        uint8_t b = blk[y * 4u + (x >> 1)];
                        uint32_t nib = (x & 1u) ? (b & 0xFu) : (b >> 4);
                        out_rgba[py * w + px] = (fmt == 0x0u)
                            ? pack_rgba8((uint8_t)(nib * 17u), (uint8_t)(nib * 17u), (uint8_t)(nib * 17u), (uint8_t)(nib * 17u))
                            : pal16[nib];
                    }
                }
            }
        }
    } else if (fmt == 0x1u || fmt == 0xBu || fmt == 0x2u || fmt == 0x9u) { // I8 / Y8 / IA4 / C8: 8x4 tiles
        uint32_t pal256[256];
        if (fmt == 0x9u) {
            for (uint32_t k = 0; k < 256u; ++k) pal256[k] = gx_decode_tlut_snap(tlut_data, tlut_bytes, tlut_fmt, k);
        }
        uint32_t nx = (w + 7u) / 8u, ny = (h + 3u) / 4u;
        for (uint32_t by = 0; by < ny; ++by) {
            for (uint32_t bx = 0; bx < nx; ++bx) {
                const uint8_t* blk = src + (by * nx + bx) * 32u;
                for (uint32_t y = 0; y < 4u; ++y) {
                    uint32_t py = by * 4u + y;
                    if (py >= h) continue;
                    for (uint32_t x = 0; x < 8u; ++x) {
                        uint32_t px = bx * 8u + x;
                        if (px >= w) continue;
                        uint8_t v = blk[y * 8u + x];
                        if (fmt == 0x1u || fmt == 0xBu) out_rgba[py * w + px] = pack_rgba8(v, v, v, v);
                        else if (fmt == 0x2u) {
                            uint8_t a = (uint8_t)((v >> 4) * 17u), i = (uint8_t)((v & 0xFu) * 17u);
                            out_rgba[py * w + px] = pack_rgba8(i, i, i, a);
                        } else out_rgba[py * w + px] = pal256[v];
                    }
                }
            }
        }
    } else if (fmt == 0x3u || fmt == 0xCu || fmt == 0xDu || fmt == 0x4u || fmt == 0x5u || fmt == 0xAu) { // 4x4 16bpp tiles
        uint32_t nx = (w + 3u) / 4u, ny = (h + 3u) / 4u;
        for (uint32_t by = 0; by < ny; ++by) {
            for (uint32_t bx = 0; bx < nx; ++bx) {
                const uint8_t* blk = src + (by * nx + bx) * 32u;
                for (uint32_t y = 0; y < 4u; ++y) {
                    uint32_t py = by * 4u + y;
                    if (py >= h) continue;
                    for (uint32_t x = 0; x < 4u; ++x) {
                        uint32_t px = bx * 4u + x;
                        if (px >= w) continue;
                        uint32_t off = (y * 4u + x) * 2u;
                        uint16_t v = ((uint16_t)blk[off] << 8) | blk[off + 1u];
                        if (fmt == 0x3u || fmt == 0xCu) {
                            uint8_t a = (uint8_t)(v >> 8), i = (uint8_t)(v & 0xFFu);
                            out_rgba[py * w + px] = pack_rgba8(i, i, i, a);
                        } else if (fmt == 0xDu) {
                            uint32_t pair_off = (y * 2u + (x >> 1)) * 4u;
                            int yv = (x & 1u) ? (int)blk[pair_off + 2u] : (int)blk[pair_off + 0u];
                            int cb = (int)blk[pair_off + 1u] - 128;
                            int cr = (int)blk[pair_off + 3u] - 128;
                            int r = yv + ((359 * cr) >> 8);
                            int g = yv - ((88 * cb + 183 * cr) >> 8);
                            int b = yv + ((454 * cb) >> 8);
                            if (r < 0) r = 0; else if (r > 255) r = 255;
                            if (g < 0) g = 0; else if (g > 255) g = 255;
                            if (b < 0) b = 0; else if (b > 255) b = 255;
                            out_rgba[py * w + px] = pack_rgba8((uint8_t)r, (uint8_t)g, (uint8_t)b, 255u);
                        } else if (fmt == 0x4u) out_rgba[py * w + px] = gx_decode_rgb565(v);
                        else if (fmt == 0x5u) out_rgba[py * w + px] = gx_decode_rgb5a3(v);
                        else out_rgba[py * w + px] = gx_decode_tlut_snap(tlut_data, tlut_bytes, tlut_fmt, v & 0x3FFFu);
                    }
                }
            }
        }
    } else if (fmt == 0x6u) { // RGBA8: 4x4 64-byte tiles (AR then GB)
        uint32_t nx = (w + 3u) / 4u, ny = (h + 3u) / 4u;
        for (uint32_t by = 0; by < ny; ++by) {
            for (uint32_t bx = 0; bx < nx; ++bx) {
                const uint8_t* blk = src + (by * nx + bx) * 64u;
                for (uint32_t y = 0; y < 4u; ++y) {
                    uint32_t py = by * 4u + y;
                    if (py >= h) continue;
                    for (uint32_t x = 0; x < 4u; ++x) {
                        uint32_t px = bx * 4u + x;
                        if (px >= w) continue;
                        uint32_t off = (y * 4u + x) * 2u;
                        out_rgba[py * w + px] = pack_rgba8(blk[off + 1u], blk[32u + off], blk[32u + off + 1u], blk[off]);
                    }
                }
            }
        }
    } else if (fmt == 0xEu) { // CMPR: 8x8 macro-tiles (four 4x4 DXT1 sub-blocks)
        uint32_t nx = (w + 7u) / 8u, ny = (h + 7u) / 8u;
        for (uint32_t by = 0; by < ny; ++by) {
            for (uint32_t bx = 0; bx < nx; ++bx) {
                const uint8_t* mblk = src + (by * nx + bx) * 32u;
                for (uint32_t sb = 0; sb < 4u; ++sb) {
                    const uint8_t* sub = mblk + sb * 8u;
                    uint16_t c0 = ((uint16_t)sub[0] << 8) | sub[1];
                    uint16_t c1 = ((uint16_t)sub[2] << 8) | sub[3];
                    uint32_t bits = ((uint32_t)sub[4] << 24) | ((uint32_t)sub[5] << 16) |
                                    ((uint32_t)sub[6] << 8)  | (uint32_t)sub[7];
                    uint32_t r0 = exp5((c0 >> 11) & 31u), g0 = exp6((c0 >> 5) & 63u), b0 = exp5(c0 & 31u);
                    uint32_t r1 = exp5((c1 >> 11) & 31u), g1 = exp6((c1 >> 5) & 63u), b1 = exp5(c1 & 31u);
                    uint32_t pal[4];
                    pal[0] = pack_rgba8((uint8_t)r0, (uint8_t)g0, (uint8_t)b0, 255u);
                    pal[1] = pack_rgba8((uint8_t)r1, (uint8_t)g1, (uint8_t)b1, 255u);
                    if (c0 > c1) {
                        pal[2] = pack_rgba8((uint8_t)((2u*r0 + r1)/3u), (uint8_t)((2u*g0 + g1)/3u), (uint8_t)((2u*b0 + b1)/3u), 255u);
                        pal[3] = pack_rgba8((uint8_t)((r0 + 2u*r1)/3u), (uint8_t)((g0 + 2u*g1)/3u), (uint8_t)((b0 + 2u*b1)/3u), 255u);
                    } else {
                        pal[2] = pack_rgba8((uint8_t)((r0 + r1)/2u), (uint8_t)((g0 + g1)/2u), (uint8_t)((b0 + b1)/2u), 255u);
                        pal[3] = pack_rgba8(0u, 0u, 0u, 0u);
                    }
                    uint32_t sx0 = (sb & 1u) * 4u, sy0 = (sb >> 1) * 4u;
                    for (uint32_t y = 0; y < 4u; ++y) {
                        uint32_t py = by * 8u + sy0 + y;
                        if (py >= h) continue;
                        for (uint32_t x = 0; x < 4u; ++x) {
                            uint32_t px = bx * 8u + sx0 + x;
                            if (px >= w) continue;
                            uint32_t idx = (bits >> (30u - 2u * (y * 4u + x))) & 3u;
                            out_rgba[py * w + px] = pal[idx];
                        }
                    }
                }
            }
        }
    } else {
        static uint32_t s_fmt_warns = 0u;
        if (s_fmt_warns < 16u) {
            ++s_fmt_warns;
            fprintf(stderr, "[DIAG-TEX] Unsupported tex fmt=0x%X (%ux%u)\n", fmt, w, h);
        }
        for (uint32_t i = 0; i < w * h; ++i) out_rgba[i] = pack_rgba8(255u, 255u, 255u, 255u);
    }
}

static GLenum gx_wrap_gl(uint32_t wmode) {
    if (wmode == 1u) return GL_REPEAT;
    if (wmode == 2u) return GL_MIRRORED_REPEAT;
    return GL_CLAMP_TO_EDGE;
}

static uint64_t gx_sample_hash64(const uint8_t* p, uint32_t len) {
    uint64_t h = 0xCBF29CE484222325ULL ^ (uint64_t)len;
    if (!p || len == 0u) return h;
    if (len <= 1024u) {
        uint32_t i = 0u;
        for (; i + 8u <= len; i += 8u) {
            uint64_t v;
            memcpy(&v, p + i, 8u);
            h = (h ^ v) * 0x100000001B3ULL;
        }
        for (; i < len; ++i) h = (h ^ p[i]) * 0x100000001B3ULL;
        return h;
    }
    // Full-coverage 4-lane hash (sparse sampling missed per-frame video/dynamic texture updates)
    uint64_t h0 = h, h1 = h ^ 0x9E3779B97F4A7C15ULL, h2 = h ^ 0xC2B2AE3D27D4EB4FULL, h3 = h ^ 0x165667B19E3779F9ULL;
    uint32_t i = 0u;
    for (; i + 32u <= len; i += 32u) {
        uint64_t v0, v1, v2, v3;
        memcpy(&v0, p + i, 8u); memcpy(&v1, p + i + 8u, 8u);
        memcpy(&v2, p + i + 16u, 8u); memcpy(&v3, p + i + 24u, 8u);
        h0 = (h0 ^ v0) * 0x100000001B3ULL; h0 ^= h0 >> 29;
        h1 = (h1 ^ v1) * 0x100000001B3ULL; h1 ^= h1 >> 29;
        h2 = (h2 ^ v2) * 0x100000001B3ULL; h2 ^= h2 >> 29;
        h3 = (h3 ^ v3) * 0x100000001B3ULL; h3 ^= h3 >> 29;
    }
    for (; i < len; ++i) h0 = (h0 ^ p[i]) * 0x100000001B3ULL;
    h = h0 ^ (h1 * 31u) ^ (h2 * 131u) ^ (h3 * 1313u);
    return h ^ (h >> 32);
}

static uint32_t gx_hash_bytes32(const uint8_t* p, uint32_t len) {
    uint64_t h = gx_sample_hash64(p, len);
    return (uint32_t)(h ^ (h >> 32));
}

static inline uint32_t gx_tex_key_bucket(uint32_t img3, uint32_t img0,
                                         uint32_t tlut_fmt, uint32_t tlut_hash,
                                         uint64_t data_hash) {
    uint32_t dh = (uint32_t)(data_hash ^ (data_hash >> 32));
    uint32_t h = img3 * 2654435761u ^ img0 * 2246822519u ^
                 (tlut_fmt * 3266489917u) ^ (tlut_hash * 668265263u) ^ (dh * 2246822519u);
    h ^= (h >> 16);
    return h & (GX_TEX_HASH_BUCKETS - 1u);
}

static void gx_tex_hash_rebuild(void) {
    for (uint32_t i = 0; i < GX_TEX_HASH_BUCKETS; ++i) g_hw.gx_tex_hash[i] = -1;
    for (uint32_t i = 0; i < GX_TEX_CACHE_CAP; ++i) {
        const WiiGxTexCacheEntry* e = &g_hw.gx_tex_cache[i];
        if (!e->gl_tex) continue;
        uint32_t b = gx_tex_key_bucket(e->img3, e->img0, e->tlut_fmt, e->tlut_hash, e->data_hash);
        while (g_hw.gx_tex_hash[b] >= 0) b = (b + 1u) & (GX_TEX_HASH_BUCKETS - 1u);
        g_hw.gx_tex_hash[b] = (int32_t)i;
    }
}

static int gx_tex_cache_find(uint32_t img3, uint32_t img0, uint32_t tlut_fmt,
                             uint32_t tlut_hash, uint64_t data_hash, uint32_t* out_bucket) {
    uint32_t b = gx_tex_key_bucket(img3, img0, tlut_fmt, tlut_hash, data_hash);
    for (uint32_t probe = 0; probe < GX_TEX_HASH_BUCKETS; ++probe) {
        int32_t idx = g_hw.gx_tex_hash[b];
        if (idx < 0) {
            if (out_bucket) *out_bucket = b;
            return -1;
        }
        const WiiGxTexCacheEntry* e = &g_hw.gx_tex_cache[idx];
        if (e->gl_tex && e->img3 == img3 && e->img0 == img0 &&
            e->tlut_fmt == tlut_fmt && e->tlut_hash == tlut_hash &&
            e->data_hash == data_hash) {
            if (out_bucket) *out_bucket = b;
            return idx;
        }
        b = (b + 1u) & (GX_TEX_HASH_BUCKETS - 1u);
    }
    if (out_bucket) *out_bucket = 0u;
    return -1;
}

#ifndef GL_GENERATE_MIPMAP
#define GL_GENERATE_MIPMAP 0x8191
#endif

static inline void gx_select_tex_unit(int unit, int* io_active_unit) {
    if (*io_active_unit != unit) {
        if (g_gl.ActiveTexture) g_gl.ActiveTexture(GL_TEXTURE0 + unit);
        *io_active_unit = unit;
    }
}

static inline void gx_apply_tex_mode0(GLuint gl_tex, uint32_t mode0, uint32_t* cached_mode0, int has_mips,
                                      int unit, int* io_active_unit, GLuint* bound_tex) {
    mode0 &= 0xFFu;
    uint32_t key = mode0 | (has_mips ? 0x100u : 0u);
    if (*cached_mode0 == key) return;
    *cached_mode0 = key;
    gx_select_tex_unit(unit, io_active_unit);
    if (bound_tex[unit] != gl_tex) {
        glEnable(GL_TEXTURE_2D);
        glBindTexture(GL_TEXTURE_2D, gl_tex);
        if (!g_hw.gx_shader_ready) glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
        bound_tex[unit] = gl_tex;
    }
    GLenum mag_f = ((mode0 >> 4) & 1u) ? GL_LINEAR : GL_NEAREST;
    uint32_t mf = (mode0 >> 5) & 7u;
    GLenum min_f;
    if (has_mips) {
        switch (mf) {
            case 0u: min_f = GL_NEAREST; break;
            case 1u: min_f = GL_NEAREST_MIPMAP_NEAREST; break;
            case 2u: min_f = GL_NEAREST_MIPMAP_LINEAR; break;
            case 4u: min_f = GL_LINEAR; break;
            case 5u: min_f = GL_LINEAR_MIPMAP_NEAREST; break;
            case 6u: min_f = GL_LINEAR_MIPMAP_LINEAR; break;
            default: min_f = ((mf & 4u) != 0u) ? GL_LINEAR : GL_NEAREST; break;
        }
    } else {
        min_f = ((mf & 4u) != 0u) ? GL_LINEAR : GL_NEAREST;
    }
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, (GLint)min_f);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, (GLint)mag_f);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, (GLint)gx_wrap_gl(mode0 & 3u));
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, (GLint)gx_wrap_gl((mode0 >> 2) & 3u));
    if (g_hw.gx_max_aniso > 1.0f && g_hw.gfx_anisotropy > 1) {
        int want_af = (has_mips && ((mf & 4u) != 0u || mf == 2u || mf == 5u || mf == 6u));
        float af = want_af ? (float)g_hw.gfx_anisotropy : 1.0f;
        if (af > g_hw.gx_max_aniso) af = g_hw.gx_max_aniso;
        glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAX_ANISOTROPY_EXT, af);
    }
}

static inline uint32_t gx_tex_fmt_bpp_group(uint32_t fmt) {
    switch (fmt) {
        case 0x0u: case 0x8u: return 4u;
        case 0x1u: case 0x2u: case 0x9u: case 0xBu: return 8u;
        case 0x3u: case 0x4u: case 0x5u: case 0xAu: case 0xCu: case 0xDu: return 16u;
        case 0x6u: return 32u;
        default: return 0u;
    }
}

static inline uint32_t gx_copy_fmt_bpp_group(uint8_t copy_fmt) {
    switch (copy_fmt) {
        case 0x0u: return 4u;
        case 0x1u: case 0x2u: case 0x7u: case 0x8u: case 0x9u: case 0xAu: return 8u;
        case 0x3u: case 0x4u: case 0x5u: case 0xBu: case 0xCu: return 16u;
        case 0x6u: return 32u;
        default: return 32u;
    }
}

static void gx_copy_fmt_tile_info(uint8_t copy_fmt, uint32_t* out_bw, uint32_t* out_bh, uint32_t* out_bpt);

static void gx_copy_stamp_write(CPUState* cpu, uint32_t phys, uint32_t byte_len,
                                uint64_t* out_stamp, uint32_t* out_slen) {
    *out_stamp = 0ULL;
    *out_slen = 0u;
    if (!cpu || phys == 0u || byte_len == 0u) return;
    if (byte_len >= 64u) {
        uint8_t* dst = wii_translate_ptr(cpu, phys, byte_len);
        if (dst) {
            uint64_t stamp = 0xC0977E8500000000ULL | (uint64_t)(++g_hw.gx_copy_stamp_seq);
            if ((stamp & 0xFFFFFFFFULL) == 0ULL) {
                stamp |= (uint64_t)(++g_hw.gx_copy_stamp_seq);
            }
            uint32_t mid = (byte_len >> 1) & ~7u;
            uint32_t tail = byte_len - 8u;
            memcpy(dst, &stamp, 8u);
            memcpy(dst + mid, &stamp, 8u);
            memcpy(dst + tail, &stamp, 8u);
            *out_stamp = stamp;
            *out_slen = byte_len;
            return;
        }
    }
    uint32_t chk_len = (byte_len >= 32u) ? 32u : byte_len;
    const uint8_t* src = wii_translate_ptr(cpu, phys, chk_len);
    if (src) {
        *out_stamp = gx_sample_hash64(src, chk_len);
        *out_slen = chk_len | 0x80000000u;
    }
}

static int gx_copy_stamp_ok(CPUState* cpu, uint32_t phys, uint64_t stamp, uint32_t slen) {
    if (!cpu || phys == 0u) return 0;
    if (slen == 0u) return 1;
    if ((slen & 0x80000000u) != 0u) {
        uint32_t hlen = slen & 0x7FFFFFFFu;
        const uint8_t* src = wii_translate_ptr(cpu, phys, hlen);
        return (src && gx_sample_hash64(src, hlen) == stamp) ? 1 : 0;
    }
    if (slen < 64u) return 0;
    const uint8_t* src = wii_translate_ptr(cpu, phys, slen);
    if (!src) return 0;
    uint64_t v0, v1, v2;
    uint32_t mid = (slen >> 1) & ~7u;
    uint32_t tail = slen - 8u;
    memcpy(&v0, src, 8u);
    memcpy(&v1, src + mid, 8u);
    memcpy(&v2, src + tail, 8u);
    return (v0 == stamp && v1 == stamp && v2 == stamp) ? 1 : 0;
}

static int gx_match_copy_rect(uint32_t c_phys, uint32_t c_w, uint32_t c_h,
                              uint16_t c_stride, uint8_t c_fmt,
                              uint32_t tex_phys, uint32_t tex_w, uint32_t tex_h,
                              uint32_t want_bpp,
                              uint32_t* out_tx, uint32_t* out_ty) {
    if (c_phys == 0u || c_w == 0u || c_h == 0u || tex_phys < c_phys) return 0;
    if (want_bpp == 0u || want_bpp != gx_copy_fmt_bpp_group(c_fmt)) return 0;
    uint32_t bw = 4u, bh = 4u, bpt = 2u;
    gx_copy_fmt_tile_info(c_fmt, &bw, &bh, &bpt);
    uint32_t nat_c_stride = ((c_w + bw - 1u) / bw) * bpt;
    uint32_t eff_c_stride = (c_stride >= nat_c_stride) ? (uint32_t)c_stride : nat_c_stride;
    if (tex_phys == c_phys) {
        if ((tex_w == c_w && tex_h == c_h) ||
            (tex_w >= c_w && tex_h >= c_h) ||
            (tex_w == c_w && tex_h <= c_h && eff_c_stride == nat_c_stride) ||
            (tex_h <= bh && tex_w <= c_w && tex_h <= c_h)) {
            if (out_tx) *out_tx = 0u;
            if (out_ty) *out_ty = 0u;
            return 1;
        }
        return 0;
    }
    uint32_t row_bytes = eff_c_stride * 32u;
    uint32_t tile_bytes = bpt * 32u;
    uint32_t diff = tex_phys - c_phys;
    if (row_bytes == 0u || tile_bytes == 0u || (diff % tile_bytes) != 0u) return 0;
    uint32_t tile_y = diff / row_bytes;
    uint32_t tile_x = (diff % row_bytes) / tile_bytes;
    uint32_t tx = tile_x * bw;
    uint32_t ty = tile_y * bh;
    if (tx >= c_w || ty >= c_h) return 0;
    if ((tx == 0u && tex_w == c_w && eff_c_stride == nat_c_stride && ty + tex_h <= c_h) ||
        (tex_h <= bh && tx + tex_w <= c_w && ty + tex_h <= c_h)) {
        if (out_tx) *out_tx = tx;
        if (out_ty) *out_ty = ty;
        return 1;
    }
    return 0;
}

static GLuint gx_get_or_decode_texture(CPUState* cpu, uint32_t img0, uint32_t img3,
                                       uint32_t tlut_reg, uint32_t mode0, int no_mips,
                                       const uint8_t* tlut_data, uint32_t tlut_bytes, uint32_t tlut_hash,
                                       const uint8_t* snap_data, uint64_t snap_hash,
                                       int unit, int* io_active_unit, GLuint* bound_tex,
                                       int* out_w, int* out_h, int* out_flip, float* out_rect4) {
    uint32_t w = (img0 & 0x3FFu) + 1u;
    uint32_t h = ((img0 >> 10) & 0x3FFu) + 1u;
    uint32_t fmt = (img0 >> 20) & 0xFu;
    uint32_t phys = (img3 & 0x0FFFFFFFu) << 5;
    int is_ci = (fmt == 0x8u || fmt == 0x9u || fmt == 0xAu);
    if (out_w) *out_w = (int)w;
    if (out_h) *out_h = (int)h;
    if (out_flip) *out_flip = 0;
    if (out_rect4) {
        out_rect4[0] = (float)w;
        out_rect4[1] = (float)h;
        out_rect4[2] = 0.0f;
        out_rect4[3] = 0.0f;
    }
    if (!cpu || phys == 0u || w > 1024u || h > 1024u) {
        ++g_hw.diag_tex_fails;
        static uint32_t s_tex_fail_logs = 0u;
        if (s_tex_fail_logs < 16u) {
            ++s_tex_fail_logs;
            fprintf(stderr, "[DIAG-TEX] Invalid tex img0=0x%06X img3=0x%06X phys=0x%08X %ux%u fmt=%u\n",
                    img0, img3, phys, w, h, fmt);
        }
        return 0u;
    }

    // Check EFB-to-Texture copy cache BEFORE reading/hashing full texture RAM (skip for CMPR, paletted CI, or snapshotted CPU tex)
    if (fmt != 0xEu && !is_ci && !snap_data && snap_hash == 0ULL) {
        uint32_t want_bpp = gx_tex_fmt_bpp_group(fmt);
        for (int pass = 0; pass < 2; ++pass) {
            for (int i = 0; i < (int)GX_COPY_CACHE_CAP; ++i) {
                WiiGxCopyTexEntry* ce = &g_hw.gx_copy_cache[i];
                if (!ce->valid || !ce->gl_tex) continue;
                int is_exact = (ce->phys == phys && ce->w == w && ce->h == h);
                if ((pass == 0) != is_exact) continue;
                uint32_t sub_tx = 0u, sub_ty = 0u;
                if (!gx_match_copy_rect(ce->phys, ce->w, ce->h, ce->copy_stride, ce->copy_fmt,
                                        phys, w, h, want_bpp, &sub_tx, &sub_ty)) {
                    continue;
                }
                int match = (ce->frame_id == g_hw.present_count);
                if (!match) {
                    if (ce->copy_stamp_len != 0u) {
                        if (gx_copy_stamp_ok(cpu, ce->phys, ce->copy_stamp, ce->copy_stamp_len)) {
                            ce->verified_frame = g_hw.present_count;
                            ce->verified_gen = g_hw.gx_tex_gen;
                            match = 1;
                        } else {
                            ce->valid = 0u;
                        }
                    } else if (ce->src_hlen == 0u) {
                        const uint8_t* ram_src = wii_translate_ptr(cpu, ce->phys, 32u);
                        if (!ram_src) {
                            ce->valid = 0u;
                        } else {
                            ce->src_hash = gx_sample_hash64(ram_src, 32u);
                            ce->src_hlen = 32u;
                            ce->verified_frame = g_hw.present_count;
                            ce->verified_gen = g_hw.gx_tex_gen;
                            match = 1;
                        }
                    } else {
                        const uint8_t* ram_src = wii_translate_ptr(cpu, ce->phys, ce->src_hlen);
                        uint64_t copy_hash = ram_src ? gx_sample_hash64(ram_src, ce->src_hlen) : 0ULL;
                        if (ram_src && ce->src_hash == copy_hash) {
                            ce->verified_frame = g_hw.present_count;
                            ce->verified_gen = g_hw.gx_tex_gen;
                            match = 1;
                        } else {
                            // CPU overwrote this RAM region with a normal texture; evict stale CopyTex entry
                            ce->valid = 0u;
                        }
                    }
                }
                if (match) {
                    ++g_hw.diag_tex_copy_hits;
                    gx_apply_tex_mode0(ce->gl_tex, mode0, &ce->last_mode0, 0, unit, io_active_unit, bound_tex);
                    if (out_w) *out_w = (int)ce->w;
                    if (out_h) *out_h = (int)ce->h;
                    if (out_rect4) {
                        out_rect4[0] = (float)w;
                        out_rect4[1] = (float)h;
                        out_rect4[2] = (ce->w > 0u) ? ((float)sub_tx / (float)ce->w) : 0.0f;
                        out_rect4[3] = (ce->h > 0u) ? ((float)sub_ty / (float)ce->h) : 0.0f;
                    }
                    if (out_flip) {
                        int fm = 1;
                        if (ce->is_z) {
                            switch (ce->copy_fmt) {
                                case 0x6u: fm = 15; break; // Z24X8
                                case 0x3u: fm = 16; break; // Z16
                                case 0x9u: fm = 17; break; // CTF_Z8M
                                case 0xAu: fm = 18; break; // CTF_Z8L
                                case 0xCu: fm = 19; break; // CTF_Z16L
                                default:   fm = 2;  break; // Z8 / Z4 / CTF_Z8H
                            }
                        } else {
                            switch (ce->copy_fmt) {
                                case 0x0u: case 0x1u:            fm = ce->copy_intensity ? 10 : 2; break; // I4/I8 (luma) vs R4/R8
                                case 0x8u:                       fm = 2; break; // CTF_R8
                                case 0x2u: case 0x3u:
                                    fm = ce->efb_has_alpha ? (ce->copy_intensity ? 11 : 3) : (ce->copy_intensity ? 12 : 13);
                                    break; // IA4/IA8 (luma+A) vs RA4/RA8
                                case 0x4u:                       fm = 4; break; // RGB565
                                case 0x7u:                       fm = ce->efb_has_alpha ? 5 : 14; break; // A8
                                case 0x9u:                       fm = 6; break; // CTF_G8
                                case 0xAu:                       fm = 7; break; // CTF_B8
                                case 0xBu:                       fm = 8; break; // CTF_RG8
                                case 0xCu:                       fm = 9; break; // CTF_GB8
                                default:                         fm = ce->efb_has_alpha ? 1 : 4; break; // RGB5A3/RGBA8
                            }
                            if (fmt == 0x4u) { // GX_TF_RGB565 always has alpha=1.0
                                if (fm == 1) fm = 4;
                                else if (fm == 11) fm = 12;
                                else if (fm == 3) fm = 13;
                            }
                        }
                        *out_flip = fm;
                    }
                    return ce->gl_tex;
                }
            }
        }
    }

    uint32_t byte_sz = gx_tex_byte_size(fmt, w, h);
    const uint8_t* src = snap_data ? snap_data : wii_translate_ptr(cpu, phys, byte_sz);
    if (!src) {
        ++g_hw.diag_tex_fails;
        static uint32_t s_tex_unmap_logs = 0u;
        if (s_tex_unmap_logs < 16u) {
            ++s_tex_unmap_logs;
            fprintf(stderr, "[DIAG-TEX] Unmapped tex phys=0x%08X sz=%u (%ux%u fmt=%u)\n",
                    phys, byte_sz, w, h, fmt);
        }
        return 0u;
    }
    ++g_hw.diag_tex_fmt_counts[fmt & 15u];

    uint32_t mf = (mode0 >> 5) & 7u;
    int want_mips = !no_mips && (w > 1u || h > 1u) && (mf == 1u || mf == 2u || mf == 5u || mf == 6u);
    uint32_t cmp_tlut_fmt  = is_ci ? ((tlut_reg >> 10) & 3u) : 0u;
    uint32_t cmp_tlut_hash = is_ci ? tlut_hash : 0u;
    uint64_t dhash = (snap_hash != 0ULL) ? snap_hash : gx_sample_hash64(src, byte_sz);
    if (dhash == 0ULL) dhash = 1ULL;
    ++g_hw.gx_tex_lru_tick;

    uint32_t b = 0u;
    int found_slot = gx_tex_cache_find(img3, img0, cmp_tlut_fmt, cmp_tlut_hash, dhash, &b);
    if (found_slot < 0 && !snap_data && snap_hash != 0ULL) {
        uint64_t live_hash = gx_sample_hash64(src, byte_sz);
        if (live_hash == 0ULL) live_hash = 1ULL;
        if (live_hash != dhash) {
            dhash = live_hash;
            found_slot = gx_tex_cache_find(img3, img0, cmp_tlut_fmt, cmp_tlut_hash, dhash, &b);
        }
    }
    if (found_slot >= 0) {
        WiiGxTexCacheEntry* e = &g_hw.gx_tex_cache[found_slot];
        ++g_hw.diag_tex_hits;
        e->verified_frame = g_hw.present_count;
        e->verified_gen = g_hw.gx_tex_gen;
        e->last_used = g_hw.gx_tex_lru_tick;
        if (want_mips && !e->has_mips && g_gl.GenerateMipmap) {
            gx_select_tex_unit(unit, io_active_unit);
            if (bound_tex[unit] != e->gl_tex) {
                glEnable(GL_TEXTURE_2D);
                glBindTexture(GL_TEXTURE_2D, e->gl_tex);
                if (!g_hw.gx_shader_ready) glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
                bound_tex[unit] = e->gl_tex;
            }
            g_gl.GenerateMipmap(GL_TEXTURE_2D);
            e->has_mips = 1u;
            e->last_mode0 = 0xFFFFFFFFu;
        }
        gx_apply_tex_mode0(e->gl_tex, mode0, &e->last_mode0, (want_mips && e->has_mips), unit, io_active_unit, bound_tex);
        return e->gl_tex;
    }

    // Cache miss: first reuse an older frame's slot for the exact same dynamic/video texture
    int lru_slot = -1;
    uint32_t min_tick = UINT32_MAX;
    int evicted = 1;
    for (int i = 0; i < (int)GX_TEX_CACHE_CAP; ++i) {
        WiiGxTexCacheEntry* e = &g_hw.gx_tex_cache[i];
        if (e->gl_tex && e->img3 == img3 && e->img0 == img0 &&
            e->tlut_fmt == cmp_tlut_fmt && e->tlut_hash == cmp_tlut_hash &&
            e->verified_frame != g_hw.present_count) {
            lru_slot = i;
            evicted = 1;
            break;
        }
    }
    if (lru_slot < 0) {
        for (int i = 0; i < (int)GX_TEX_CACHE_CAP; ++i) {
            WiiGxTexCacheEntry* e = &g_hw.gx_tex_cache[i];
            if (!e->gl_tex) { lru_slot = i; evicted = 0; break; }
            if (e->verified_frame != g_hw.present_count && e->last_used < min_tick) {
                min_tick = e->last_used;
                lru_slot = i;
            }
        }
    }
    if (lru_slot < 0) {
        lru_slot = 0;
        min_tick = g_hw.gx_tex_cache[0].last_used;
        for (int i = 1; i < (int)GX_TEX_CACHE_CAP; ++i) {
            if (g_hw.gx_tex_cache[i].last_used < min_tick) {
                min_tick = g_hw.gx_tex_cache[i].last_used;
                lru_slot = i;
            }
        }
    }

    ++g_hw.diag_tex_misses;
    uint64_t dt0 = SDL_GetPerformanceCounter();
    uint32_t npix = w * h;
    if (npix > g_hw.gx_decode_cap) {
        uint32_t* nb = (uint32_t*)realloc(g_hw.gx_decode_buf, (size_t)npix * sizeof(uint32_t));
        if (!nb) return 0u;
        g_hw.gx_decode_buf = nb;
        g_hw.gx_decode_cap = npix;
    }
    gx_decode_texture(src, fmt, w, h, tlut_data, tlut_bytes, cmp_tlut_fmt, g_hw.gx_decode_buf);

    WiiGxTexCacheEntry* slot = &g_hw.gx_tex_cache[lru_slot];
    int gen_mips = (w > 1u || h > 1u) && (want_mips || !g_gl.GenerateMipmap);
    int same_dims = (slot->gl_tex != 0 && slot->w == w && slot->h == h && slot->has_mips == (uint8_t)gen_mips);
    if (slot->gl_tex) {
        for (int u = 0; u < 8; ++u) {
            if (u != unit && bound_tex[u] == slot->gl_tex) bound_tex[u] = 0u;
        }
    }
    if (!slot->gl_tex) glGenTextures(1, &slot->gl_tex);
    slot->img3 = img3;
    slot->img0 = img0;
    slot->tlut_fmt = cmp_tlut_fmt;
    slot->tlut_hash = cmp_tlut_hash;
    slot->data_hash = dhash;
    slot->verified_frame = g_hw.present_count;
    slot->verified_gen = g_hw.gx_tex_gen;
    slot->last_mode0 = 0xFFFFFFFFu;
    slot->w = w;
    slot->h = h;
    slot->has_mips = (uint8_t)gen_mips;
    slot->last_used = g_hw.gx_tex_lru_tick;

    if (evicted) {
        gx_tex_hash_rebuild();
    } else {
        g_hw.gx_tex_hash[b] = (int32_t)lru_slot;
    }

    gx_select_tex_unit(unit, io_active_unit);
    glEnable(GL_TEXTURE_2D);
    glBindTexture(GL_TEXTURE_2D, slot->gl_tex);
    if (!g_hw.gx_shader_ready) glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
    bound_tex[unit] = slot->gl_tex;
    if (g_gl.GenerateMipmap) {
        glTexParameteri(GL_TEXTURE_2D, GL_GENERATE_MIPMAP, GL_FALSE);
    } else {
        glTexParameteri(GL_TEXTURE_2D, GL_GENERATE_MIPMAP, gen_mips ? GL_TRUE : GL_FALSE);
    }
    if (same_dims) {
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, (GLsizei)w, (GLsizei)h, GL_RGBA, GL_UNSIGNED_BYTE, g_hw.gx_decode_buf);
    } else {
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, (GLsizei)w, (GLsizei)h, 0, GL_RGBA, GL_UNSIGNED_BYTE, g_hw.gx_decode_buf);
    }
    if (gen_mips && g_gl.GenerateMipmap) {
        g_gl.GenerateMipmap(GL_TEXTURE_2D);
    }
    gx_apply_tex_mode0(slot->gl_tex, mode0, &slot->last_mode0, (want_mips && slot->has_mips), unit, io_active_unit, bound_tex);
    g_hw.diag_decode_ticks += (SDL_GetPerformanceCounter() - dt0);
    return slot->gl_tex;
}

static GLenum gx_blend_factor_gl(uint32_t f, int is_src, int efb_has_alpha) {
    switch (f & 7u) {
        case 0u: return GL_ZERO;
        case 1u: return GL_ONE;
        case 2u: return is_src ? GL_DST_COLOR : GL_SRC_COLOR;
        case 3u: return is_src ? GL_ONE_MINUS_DST_COLOR : GL_ONE_MINUS_SRC_COLOR;
        case 4u: return GL_SRC_ALPHA;
        case 5u: return GL_ONE_MINUS_SRC_ALPHA;
        case 6u: return efb_has_alpha ? GL_DST_ALPHA : GL_ONE;
        case 7u: return efb_has_alpha ? GL_ONE_MINUS_DST_ALPHA : GL_ZERO;
        default: return GL_ONE;
    }
}

static GLenum gx_depth_func_gl(uint32_t f) {
    static const GLenum kFuncs[8] = {
        GL_NEVER, GL_LESS, GL_EQUAL, GL_LEQUAL, GL_GREATER, GL_NOTEQUAL, GL_GEQUAL, GL_ALWAYS
    };
    return kFuncs[f & 7u];
}

static GLenum gx_prim_gl(uint8_t prim) {
    switch (prim & 0xF8u) {
        case 0x80u: case 0x88u: return GL_QUADS;
        case 0x90u: return GL_TRIANGLES;
        case 0x98u: return GL_TRIANGLE_STRIP;
        case 0xA0u: return GL_TRIANGLE_FAN;
        case 0xA8u: return GL_LINES;
        case 0xB0u: return GL_LINE_STRIP;
        case 0xB8u: return GL_POINTS;
        default: return GL_TRIANGLES;
    }
}

static uint32_t gx_copy_tex_byte_size(uint8_t copy_fmt, uint32_t out_w, uint32_t out_h) {
    uint32_t copy_bpp_fmt = 0x6u;
    switch (copy_fmt) {
        case 0x0u: copy_bpp_fmt = 0x0u; break; // 4bpp
        case 0x1u: case 0x2u: case 0x7u: case 0x8u: case 0x9u: case 0xAu:
            copy_bpp_fmt = 0x1u; break; // 8bpp
        case 0x3u: case 0x4u: case 0x5u: case 0xBu: case 0xCu:
            copy_bpp_fmt = 0x4u; break; // 16bpp
        default:
            copy_bpp_fmt = 0x6u; break; // 32bpp
    }
    return gx_tex_byte_size(copy_bpp_fmt, out_w, out_h);
}

static void gx_copy_fmt_tile_info(uint8_t copy_fmt, uint32_t* out_bw, uint32_t* out_bh, uint32_t* out_bpt) {
    switch (copy_fmt) {
        case 0x0u:
            *out_bw = 8u; *out_bh = 8u; *out_bpt = 1u; break; // 4bpp (32B/tile)
        case 0x1u: case 0x2u: case 0x7u: case 0x8u: case 0x9u: case 0xAu:
            *out_bw = 8u; *out_bh = 4u; *out_bpt = 1u; break; // 8bpp (32B/tile)
        case 0x3u: case 0x4u: case 0x5u: case 0xBu: case 0xCu:
            *out_bw = 4u; *out_bh = 4u; *out_bpt = 1u; break; // 16bpp (32B/tile)
        default:
            *out_bw = 4u; *out_bh = 4u; *out_bpt = 2u; break; // 32bpp RGBA8/Z24X8 (64B/tile)
    }
}

static void gx_exec_copy_tex(CPUState* cpu, const WiiGxDrawList* list, uint32_t di, const WiiGxDrawCmd* dc,
                             float sx, float sy, int target_w, int target_h) {
    if (!dc->copy_phys || sx <= 0.0f || sy <= 0.0f || target_w <= 0 || target_h <= 0) return;

    float eff_sx = dc->copy_half ? (sx * 2.0f) : sx;
    float eff_sy = dc->copy_half ? (sy * 2.0f) : sy;
    int gx_x0 = (int)lrintf((float)dc->copy_x * sx);
    int gx_x1 = (int)lrintf((float)(dc->copy_x + dc->copy_w) * sx);
    int gx_top = target_h - (int)lrintf((float)dc->copy_y * sy);
    int gx_bot = target_h - (int)lrintf((float)(dc->copy_y + dc->copy_h) * sy);
    int gx_x = gx_x0;
    int gx_w = gx_x1 - gx_x0;
    int gx_y = gx_bot;
    int gx_h = gx_top - gx_bot;
    if (gx_x < 0) { gx_w += gx_x; gx_x = 0; }
    if (gx_y < 0) { gx_h += gx_y; gx_y = 0; }
    if (gx_w < 1) gx_w = 1;
    if (gx_h < 1) gx_h = 1;
    if (gx_x + gx_w > target_w) gx_w = target_w - gx_x;
    if (gx_y + gx_h > target_h) gx_h = target_h - gx_y;
    if (gx_w < 1 || gx_h < 1) return;

    uint32_t out_w = (dc->copy_half && dc->copy_w > 1u) ? (dc->copy_w >> 1) : dc->copy_w;
    uint32_t out_h = (dc->copy_half && dc->copy_h > 1u) ? (dc->copy_h >> 1) : dc->copy_h;
    uint32_t bw = 4u, bh = 4u, bpt = 2u;
    gx_copy_fmt_tile_info(dc->copy_fmt, &bw, &bh, &bpt);
    uint32_t nat_stride = ((out_w + bw - 1u) / bw) * bpt;
    uint32_t copy_bpp = gx_copy_fmt_bpp_group(dc->copy_fmt);

    // Check if any subsequent draw binds dc->copy_phys directly as its own standalone texture
    int bound_directly_standalone = 0;
    if (list && dc->copy_stride == nat_stride) {
        for (uint32_t ni = di + 1u; ni < list->count; ++ni) {
            const WiiGxDrawCmd* ndc = &list->draws[ni];
            if (ndc->is_copy_tex) {
                if (ndc->copy_phys == dc->copy_phys) break;
                continue;
            }
            for (int t = 0; t < 8; ++t) {
                if (((ndc->used_tmaps >> t) & 1u) != 0u &&
                    ((ndc->tex_img3[t] & 0x0FFFFFFFu) << 5) == dc->copy_phys) {
                    uint32_t tw = (ndc->tex_img0[t] & 0x3FFu) + 1u;
                    uint32_t th = ((ndc->tex_img0[t] >> 10) & 0x3FFu) + 1u;
                    if (tw == out_w && th == out_h) {
                        bound_directly_standalone = 1;
                        break;
                    }
                }
            }
            if (bound_directly_standalone) break;
        }
    }

    int slot = -1;
    int is_subrect = 0;
    uint32_t dst_x = 0u, dst_y = 0u;
    if (!bound_directly_standalone && dc->copy_stride >= nat_stride && dc->copy_stride > 0u) {
        uint32_t row_bytes = (uint32_t)dc->copy_stride * 32u;
        uint32_t tile_bytes = bpt * 32u;
        for (int i = 0; i < (int)GX_COPY_CACHE_CAP; ++i) {
            WiiGxCopyTexEntry* ae = &g_hw.gx_copy_cache[i];
            if (!ae->valid || !ae->gl_tex) continue;
            if (ae->copy_stride != dc->copy_stride || ae->copy_fmt != dc->copy_fmt ||
                ae->is_z != dc->copy_is_z || ae->copy_half != dc->copy_half) continue;
            if (dc->copy_stride == nat_stride && ae->h <= out_h) continue;
            if (dc->copy_phys <= ae->phys) continue;
            uint32_t diff_bytes = dc->copy_phys - ae->phys;
            if (row_bytes == 0u || tile_bytes == 0u || (diff_bytes % tile_bytes) != 0u) continue;
            uint32_t tile_y = diff_bytes / row_bytes;
            uint32_t tile_x = (diff_bytes % row_bytes) / tile_bytes;
            uint32_t tx = tile_x * bw;
            uint32_t ty = tile_y * bh;
            if (tx + out_w <= ae->w && ty + out_h <= ae->h) {
                slot = i;
                is_subrect = 1;
                dst_x = tx;
                dst_y = ty;
                break;
            }
        }
    }

    if (slot < 0) {
        uint64_t oldest = UINT64_MAX;
        int oldest_idx = 0;
        for (int i = 0; i < (int)GX_COPY_CACHE_CAP; ++i) {
            if (g_hw.gx_copy_cache[i].valid && g_hw.gx_copy_cache[i].phys == dc->copy_phys) {
                slot = i;
                break;
            }
            if (!g_hw.gx_copy_cache[i].valid && slot < 0) slot = i;
            if (g_hw.gx_copy_cache[i].frame_id < oldest) {
                oldest = g_hw.gx_copy_cache[i].frame_id;
                oldest_idx = i;
            }
        }
        if (slot < 0) slot = oldest_idx;
    }

    WiiGxCopyTexEntry* ce = &g_hw.gx_copy_cache[slot];
    if (!ce->gl_tex) glGenTextures(1, &ce->gl_tex);

    if (g_gl.ActiveTexture) g_gl.ActiveTexture(GL_TEXTURE0);
    glDisable(GL_SCISSOR_TEST);
    glViewport(0, 0, target_w, target_h);
    glBindTexture(GL_TEXTURE_2D, ce->gl_tex);
    ++g_hw.diag_copy_execs;

    if (is_subrect) {
        if (dc->copy_is_z) ++g_hw.diag_copy_z_execs;
        float tex_sx = (ce->w > 0u) ? ((float)ce->tex_w / (float)ce->w) : eff_sx;
        float tex_sy = (ce->h > 0u) ? ((float)ce->tex_h / (float)ce->h) : eff_sy;
        int sub_x = (int)lrintf((float)dst_x * tex_sx);
        int sub_y = (int)ce->tex_h - (int)lrintf((float)(dst_y + out_h) * tex_sy);
        int cw = gx_w, ch = gx_h;
        if (sub_x < 0) sub_x = 0;
        if (sub_y < 0) sub_y = 0;
        if (sub_x < (int)ce->tex_w && sub_y < (int)ce->tex_h) {
            if (sub_x + cw > (int)ce->tex_w) cw = (int)ce->tex_w - sub_x;
            if (sub_y + ch > (int)ce->tex_h) ch = (int)ce->tex_h - sub_y;
            if (cw > 0 && ch > 0) {
                glCopyTexSubImage2D(GL_TEXTURE_2D, 0, sub_x, sub_y, gx_x, gx_y, cw, ch);
            }
        }
        ce->frame_id = g_hw.present_count;
        ce->verified_frame = g_hw.present_count;
        ce->verified_gen = g_hw.gx_tex_gen;
    } else {
        uint32_t atlas_w = out_w;
        uint32_t atlas_h = out_h;
        if (dc->copy_stride > nat_stride && bpt > 0u) {
            uint32_t aw = ((uint32_t)dc->copy_stride / bpt) * bw;
            if (aw > out_w && aw <= 1024u) atlas_w = aw;
        }
        if (list && dc->copy_stride >= nat_stride && dc->copy_stride > 0u && bpt > 0u) {
            for (uint32_t ni = di + 1u; ni < list->count; ++ni) {
                const WiiGxDrawCmd* ndc = &list->draws[ni];
                if (ndc->is_copy_tex) {
                    if (ndc->copy_phys == dc->copy_phys) break;
                    continue;
                }
                for (int t = 0; t < 8; ++t) {
                    if (((ndc->used_tmaps >> t) & 1u) != 0u &&
                        ((ndc->tex_img3[t] & 0x0FFFFFFFu) << 5) == dc->copy_phys) {
                        uint32_t tfmt = (ndc->tex_img0[t] >> 20) & 0xFu;
                        if (gx_tex_fmt_bpp_group(tfmt) != copy_bpp) continue;
                        uint32_t tw = (ndc->tex_img0[t] & 0x3FFu) + 1u;
                        uint32_t th = ((ndc->tex_img0[t] >> 10) & 0x3FFu) + 1u;
                        if (dc->copy_stride > nat_stride && tw > atlas_w && tw <= 1024u) {
                            atlas_w = tw;
                        }
                        if (tw == atlas_w && th > atlas_h && th <= 1024u) {
                            atlas_h = th;
                        }
                    }
                }
            }
            if (dc->copy_stride > nat_stride || atlas_h > out_h) {
                uint32_t row_bytes = (uint32_t)dc->copy_stride * 32u;
                uint32_t tile_bytes = bpt * 32u;
                for (uint32_t ni = di + 1u; ni < list->count; ++ni) {
                    const WiiGxDrawCmd* ndc = &list->draws[ni];
                    if (!ndc->is_copy_tex) continue;
                    if (ndc->copy_phys == dc->copy_phys) break;
                    if (ndc->copy_stride != dc->copy_stride || ndc->copy_fmt != dc->copy_fmt ||
                        ndc->copy_is_z != dc->copy_is_z || ndc->copy_half != dc->copy_half ||
                        ndc->copy_phys < dc->copy_phys) {
                        continue;
                    }
                    uint32_t diff_bytes = ndc->copy_phys - dc->copy_phys;
                    if (row_bytes == 0u || tile_bytes == 0u || (diff_bytes % tile_bytes) != 0u) continue;
                    uint32_t tile_y = diff_bytes / row_bytes;
                    uint32_t tile_x = (diff_bytes % row_bytes) / tile_bytes;
                    uint32_t tx = tile_x * bw;
                    uint32_t ty = tile_y * bh;
                    uint32_t nout_w = (ndc->copy_half && ndc->copy_w > 1u) ? (ndc->copy_w >> 1) : ndc->copy_w;
                    uint32_t nout_h = (ndc->copy_half && ndc->copy_h > 1u) ? (ndc->copy_h >> 1) : ndc->copy_h;
                    if (tx + nout_w <= atlas_w && ty + nout_h <= 1024u) {
                        if (ty + nout_h > atlas_h) atlas_h = ty + nout_h;
                    }
                }
            }
        }
        // Preserve existing valid multi-frame 2D atlas height when only tile (0, 0) is refreshed
        if (ce->valid && ce->phys == dc->copy_phys && dc->copy_stride > nat_stride &&
            ce->copy_stride == dc->copy_stride && ce->copy_fmt == dc->copy_fmt &&
            ce->is_z == dc->copy_is_z && ce->copy_half == dc->copy_half &&
            ce->w == atlas_w && ce->h > atlas_h) {
            atlas_h = ce->h;
        }
        int is_atlas = (atlas_w > out_w || atlas_h > out_h);
        uint32_t want_tex_w = (atlas_w > out_w) ? (uint32_t)lrintf((float)atlas_w * eff_sx) : (uint32_t)gx_w;
        uint32_t want_tex_h = (atlas_h > out_h) ? (uint32_t)lrintf((float)atlas_h * eff_sy) : (uint32_t)gx_h;
        if (want_tex_w < (uint32_t)gx_w) want_tex_w = (uint32_t)gx_w;
        if (want_tex_h < (uint32_t)gx_h) want_tex_h = (uint32_t)gx_h;
        if (want_tex_w < 1u) want_tex_w = 1u;
        if (want_tex_h < 1u) want_tex_h = 1u;
        uint32_t max_tex = (g_hw.gx_max_tex_size >= 4096u) ? g_hw.gx_max_tex_size : 4096u;
        if (want_tex_w > max_tex) want_tex_w = max_tex;
        if (want_tex_h > max_tex) want_tex_h = max_tex;
        int init_sub_y = (int)want_tex_h - gx_h;
        if (init_sub_y < 0) init_sub_y = 0;

        if (dc->copy_is_z) {
            ++g_hw.diag_copy_z_execs;
            if (ce->is_z && ce->tex_w == want_tex_w && ce->tex_h == want_tex_h) {
                glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, init_sub_y, gx_x, gx_y, gx_w, gx_h);
            } else if (is_atlas) {
                void* zbuf = calloc((size_t)want_tex_w * want_tex_h, 4u);
                glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, (GLsizei)want_tex_w, (GLsizei)want_tex_h,
                             0, GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, zbuf);
                free(zbuf);
                glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, init_sub_y, gx_x, gx_y, gx_w, gx_h);
                ce->tex_w = want_tex_w;
                ce->tex_h = want_tex_h;
            } else {
                glCopyTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, gx_x, gx_y, gx_w, gx_h, 0);
                ce->tex_w = (uint32_t)gx_w;
                ce->tex_h = (uint32_t)gx_h;
            }
            ce->is_z = 1u;
        } else {
            if (!ce->is_z && ce->tex_w == want_tex_w && ce->tex_h == want_tex_h) {
                glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, init_sub_y, gx_x, gx_y, gx_w, gx_h);
            } else if (is_atlas) {
                void* zbuf = calloc((size_t)want_tex_w * want_tex_h, 4u);
                glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, (GLsizei)want_tex_w, (GLsizei)want_tex_h,
                             0, GL_RGBA, GL_UNSIGNED_BYTE, zbuf);
                free(zbuf);
                glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, init_sub_y, gx_x, gx_y, gx_w, gx_h);
                ce->tex_w = want_tex_w;
                ce->tex_h = want_tex_h;
            } else {
                glCopyTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, gx_x, gx_y, gx_w, gx_h, 0);
                ce->tex_w = (uint32_t)gx_w;
                ce->tex_h = (uint32_t)gx_h;
            }
            ce->is_z = 0u;
        }
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

        uint32_t byte_sz = gx_copy_tex_byte_size(dc->copy_fmt, atlas_w, atlas_h);
        uint64_t src_hash = dc->copy_src_hash;
        uint32_t src_hlen = dc->copy_src_hlen;
        if (src_hlen == 0u && byte_sz > 0u) {
            uint32_t chk_len = byte_sz;
            const uint8_t* src = cpu ? wii_translate_ptr(cpu, dc->copy_phys, chk_len) : NULL;
            if (!src && cpu) {
                chk_len = 32u;
                src = wii_translate_ptr(cpu, dc->copy_phys, chk_len);
            }
            src_hash = src ? gx_sample_hash64(src, chk_len) : 0ULL;
            src_hlen = src ? chk_len : 0u;
        }
        ce->phys = dc->copy_phys;
        ce->w = atlas_w;
        ce->h = atlas_h;
        ce->byte_sz = byte_sz;
        ce->src_hash = src_hash;
        ce->src_hlen = src_hlen;
        ce->copy_stamp = dc->copy_stamp;
        ce->copy_stamp_len = dc->copy_stamp_len;
        ce->frame_id = g_hw.present_count;
        ce->verified_frame = g_hw.present_count;
        ce->verified_gen = g_hw.gx_tex_gen;
        ce->last_mode0 = 0xFFFFFFFFu;
        ce->copy_stride = dc->copy_stride;
        ce->copy_fmt = dc->copy_fmt;
        ce->copy_intensity = dc->copy_intensity;
        ce->copy_half = dc->copy_half;
        ce->efb_has_alpha = (uint8_t)(dc->bp_pe_fmt == 1u);
        ce->valid = 1u;

        uint64_t new_start = (uint64_t)dc->copy_phys;
        uint64_t new_end = new_start + (uint64_t)(byte_sz ? byte_sz : 32u);
        for (int j = 0; j < (int)GX_COPY_CACHE_CAP; ++j) {
            if (j == slot) continue;
            WiiGxCopyTexEntry* ce2 = &g_hw.gx_copy_cache[j];
            if (!ce2->valid) continue;
            uint64_t old_start = (uint64_t)ce2->phys;
            uint64_t old_end = old_start + (uint64_t)(ce2->byte_sz ? ce2->byte_sz : 32u);
            if (old_start < new_end && old_end > new_start) {
                ce2->valid = 0u;
            }
        }
    }
    {
        typedef struct {
            uint32_t phys;
            uint16_t w, h, stride;
            uint8_t fmt, inten, pefmt, half, clr;
        } DiagCopySig;
        static DiagCopySig s_seen[16];
        static uint32_t s_seen_cnt = 0u;
        int seen = 0;
        for (uint32_t si = 0u; si < s_seen_cnt; ++si) {
            if (s_seen[si].phys == dc->copy_phys && s_seen[si].w == (uint16_t)out_w && s_seen[si].h == (uint16_t)out_h &&
                s_seen[si].fmt == dc->copy_fmt && s_seen[si].inten == dc->copy_intensity &&
                s_seen[si].pefmt == dc->bp_pe_fmt && s_seen[si].half == dc->copy_half &&
                s_seen[si].clr == dc->copy_clear && s_seen[si].stride == dc->copy_stride) {
                seen = 1;
                break;
            }
        }
        if (!seen && s_seen_cnt < 16u) {
            s_seen[s_seen_cnt].phys = dc->copy_phys;
            s_seen[s_seen_cnt].w = (uint16_t)out_w;
            s_seen[s_seen_cnt].h = (uint16_t)out_h;
            s_seen[s_seen_cnt].stride = dc->copy_stride;
            s_seen[s_seen_cnt].fmt = dc->copy_fmt;
            s_seen[s_seen_cnt].inten = dc->copy_intensity;
            s_seen[s_seen_cnt].pefmt = dc->bp_pe_fmt;
            s_seen[s_seen_cnt].half = dc->copy_half;
            s_seen[s_seen_cnt].clr = dc->copy_clear;
            ++s_seen_cnt;
            fprintf(stderr, "[DIAG-COPY #%u] phys=0x%08X src=(%u,%u %ux%u) out=%ux%u fmt=0x%X int=%u pe=%u half=%u clr=%u z=%u stride=%u\n",
                    s_seen_cnt, dc->copy_phys, dc->copy_x, dc->copy_y, dc->copy_w, dc->copy_h,
                    out_w, out_h, dc->copy_fmt, dc->copy_intensity, dc->bp_pe_fmt,
                    dc->copy_half, dc->copy_clear, dc->copy_is_z, dc->copy_stride);
        }
    }

    if (dc->copy_clear) {
        int have_masks = (dc->bp_blend != 0u || dc->bp_zmode != 0u);
        GLboolean cmask = (!have_masks || ((dc->bp_blend >> 3) & 1u)) ? GL_TRUE : GL_FALSE;
        GLboolean amask = (!have_masks || ((dc->bp_blend >> 4) & 1u)) ? GL_TRUE : GL_FALSE;
        GLboolean zmask = (!have_masks || ((dc->bp_zmode >> 4) & 1u)) ? GL_TRUE : GL_FALSE;
        GLbitfield clear_bits = 0u;
        if (cmask || amask) clear_bits |= GL_COLOR_BUFFER_BIT;
        if (zmask) clear_bits |= GL_DEPTH_BUFFER_BIT;
        if (clear_bits != 0u) {
            glEnable(GL_SCISSOR_TEST);
            glScissor(gx_x, gx_y, gx_w, gx_h);
            glColorMask(cmask, cmask, cmask, amask);
            glDepthMask(zmask);
            glClearDepth(dc->copy_clear_z);
            glClearColor(dc->copy_clear_r, dc->copy_clear_g, dc->copy_clear_b, dc->copy_clear_a);
            glClear(clear_bits);
            glDisable(GL_SCISSOR_TEST);
        }
    }
}

static int gx_can_batch_draws(const WiiGxDrawCmd* a, const WiiGxDrawCmd* b) {
    if (a->is_copy_tex || b->is_copy_tex || a->use_idx != b->use_idx) return 0;
    if (a->use_idx) {
        if (a->idx_offset + a->idx_count != b->idx_offset) return 0;
    } else {
        if (a->prim != b->prim || a->bp_linept != b->bp_linept) return 0;
        uint8_t p = a->prim & 0xF8u;
        if (p != 0xA8u && p != 0xB8u) return 0;
        if (a->vtx_offset + a->vtx_count != b->vtx_offset) return 0;
    }
    if ((a->bp_gen & 0x7FC00u) != (b->bp_gen & 0x7FC00u)) return 0;
    if (a->bp_blend != b->bp_blend || a->bp_const_alpha != b->bp_const_alpha ||
        a->bp_zmode != b->bp_zmode || a->bp_alphafunc != b->bp_alphafunc ||
        a->bp_pe_fmt != b->bp_pe_fmt || a->tex_no_mips != b->tex_no_mips ||
        a->bp_scissor_tl != b->bp_scissor_tl || a->bp_scissor_br != b->bp_scissor_br ||
        a->bp_scissor_off != b->bp_scissor_off) return 0;
    if (a->nind > 0 && (a->bp_iref != b->bp_iref ||
        a->bp_ind_scale[0] != b->bp_ind_scale[0] || a->bp_ind_scale[1] != b->bp_ind_scale[1])) return 0;
    if (a->has_vp != b->has_vp || a->vp_flip != b->vp_flip) return 0;
    if (a->has_vp && (a->vp_x != b->vp_x || a->vp_y != b->vp_y || a->vp_w != b->vp_w ||
                      a->vp_h != b->vp_h || a->vp_znear != b->vp_znear || a->vp_zfar != b->vp_zfar)) return 0;
    if (a->used_tmaps != b->used_tmaps || a->su_written != b->su_written) return 0;
    if (memcmp(a->proj, b->proj, sizeof(a->proj)) != 0) return 0;
    uint32_t um = a->used_tmaps;
    for (int t = 0; t < 8; ++t) {
        if (((um >> t) & 1u) == 0u) continue;
        if ((a->tex_mode0[t] & 0xFFu) != (b->tex_mode0[t] & 0xFFu) ||
            a->tex_img0[t] != b->tex_img0[t] || a->tex_img3[t] != b->tex_img3[t] ||
            a->tex_snap_hash[t] != b->tex_snap_hash[t]) return 0;
        uint32_t fmt = (a->tex_img0[t] >> 20) & 0xFu;
        if (fmt == 0x8u || fmt == 0x9u || fmt == 0xAu) {
            if (a->tex_tlut[t] != b->tex_tlut[t] || a->tex_tlut_hash[t] != b->tex_tlut_hash[t]) return 0;
        }
    }
    if (a->su_written && memcmp(a->su_size, b->su_size, sizeof(a->su_size)) != 0) return 0;
    int ntev = a->ntev;
    if (memcmp(a->tev_c, b->tev_c, (size_t)ntev * sizeof(uint32_t)) != 0) return 0;
    if (memcmp(a->tev_a, b->tev_a, (size_t)ntev * sizeof(uint32_t)) != 0) return 0;
    int nord = (ntev + 1) >> 1;
    for (int k = 0; k < nord; ++k) {
        uint32_t oa = a->tev_ord[k], ob = b->tev_ord[k];
        if ((k == nord - 1) && (ntev & 1)) { oa &= 0xFFFu; ob &= 0xFFFu; }
        if (oa != ob) return 0;
    }
    if (memcmp(a->tev_ksel, b->tev_ksel, sizeof(a->tev_ksel)) != 0) return 0;
    if (a->nind > 0) {
        if (memcmp(a->ind_cmd, b->ind_cmd, (size_t)ntev * sizeof(uint32_t)) != 0) return 0;
        if (memcmp(a->ind_mtx, b->ind_mtx, sizeof(a->ind_mtx)) != 0) return 0;
    }
    if (memcmp(a->creg, b->creg, sizeof(a->creg)) != 0) return 0;
    if (memcmp(a->kreg, b->kreg, sizeof(a->kreg)) != 0) return 0;
    return 1;
}

static int gx_tev_state_equal(const WiiGxDrawCmd* a, const WiiGxDrawCmd* b) {
    if (!a) return 0;
    if (a->ntev != b->ntev || a->nind != b->nind) return 0;
    if (a->nind > 0 && (a->bp_iref != b->bp_iref ||
        a->bp_ind_scale[0] != b->bp_ind_scale[0] || a->bp_ind_scale[1] != b->bp_ind_scale[1])) return 0;
    int ntev = a->ntev;
    if (memcmp(a->tev_c, b->tev_c, (size_t)ntev * sizeof(uint32_t)) != 0) return 0;
    if (memcmp(a->tev_a, b->tev_a, (size_t)ntev * sizeof(uint32_t)) != 0) return 0;
    int nord = (ntev + 1) >> 1;
    for (int k = 0; k < nord; ++k) {
        uint32_t oa = a->tev_ord[k], ob = b->tev_ord[k];
        if ((k == nord - 1) && (ntev & 1)) { oa &= 0xFFFu; ob &= 0xFFFu; }
        if (oa != ob) return 0;
    }
    if (memcmp(a->tev_ksel, b->tev_ksel, sizeof(a->tev_ksel)) != 0) return 0;
    if (a->nind > 0) {
        if (memcmp(a->ind_cmd, b->ind_cmd, (size_t)ntev * sizeof(uint32_t)) != 0) return 0;
        if (memcmp(a->ind_mtx, b->ind_mtx, sizeof(a->ind_mtx)) != 0) return 0;
    }
    return 1;
}

static int gx_ensure_efb_fbo(int fbo_w, int fbo_h) {
    if (!g_gl.GenFramebuffers || !g_gl.BindFramebuffer || !g_gl.FramebufferTexture2D ||
        !g_gl.CheckFramebufferStatus || !g_gl.BlitFramebuffer || fbo_w <= 0 || fbo_h <= 0) {
        return 0;
    }
    if (g_hw.gx_efb_fbo && g_hw.gx_efb_fbo_w == fbo_w && g_hw.gx_efb_fbo_h == fbo_h) {
        g_gl.BindFramebuffer(GL_FRAMEBUFFER, g_hw.gx_efb_fbo);
        return 1;
    }
    if (!g_hw.gx_efb_fbo) g_gl.GenFramebuffers(1, &g_hw.gx_efb_fbo);
    if (!g_hw.gx_efb_color_tex) glGenTextures(1, &g_hw.gx_efb_color_tex);
    if (!g_hw.gx_efb_depth_tex) glGenTextures(1, &g_hw.gx_efb_depth_tex);

    glBindTexture(GL_TEXTURE_2D, g_hw.gx_efb_color_tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, fbo_w, fbo_h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);

    glBindTexture(GL_TEXTURE_2D, g_hw.gx_efb_depth_tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, fbo_w, fbo_h, 0, GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, NULL);
    glBindTexture(GL_TEXTURE_2D, 0);

    g_gl.BindFramebuffer(GL_FRAMEBUFFER, g_hw.gx_efb_fbo);
    g_gl.FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, g_hw.gx_efb_color_tex, 0);
    g_gl.FramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, g_hw.gx_efb_depth_tex, 0);
    if (g_gl.CheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
        g_gl.BindFramebuffer(GL_FRAMEBUFFER, 0);
        return 0;
    }
    if (g_hw.gx_efb_fbo_w != 0 && (g_hw.gx_efb_fbo_w != fbo_w || g_hw.gx_efb_fbo_h != fbo_h)) {
        for (uint32_t i = 0; i < GX_COPY_CACHE_CAP; ++i) {
            g_hw.gx_copy_cache[i].valid = 0u;
        }
    }
    g_hw.gx_efb_fbo_w = fbo_w;
    g_hw.gx_efb_fbo_h = fbo_h;
    g_hw.gx_efb_has_content = 0u;
    return 1;
}

static int gx_calc_efb_scale(int win_w, int win_h) {
    if (g_hw.gfx_ir_scale_override >= 1 && g_hw.gfx_ir_scale_override <= 4) {
        return g_hw.gfx_ir_scale_override;
    }
    int sx = (win_w > 640) ? ((win_w + 639) / 640) : 1;
    int sy = (win_h > 528) ? ((win_h + 527) / 528) : 1;
    int sc = (sx > sy) ? sx : sy;
    if (sc < 3) sc = 3; // Default 3x internal supersampling (1920x1584) for modern PC clarity
    if (sc > 4) sc = 4;
    return sc;
}

static void gx_blit_efb_to_window(const WiiGxDrawList* list, int target_w, int target_h,
                                  float efb_sx, float efb_sy, int win_w, int win_h) {
    int dx = (list->disp_w >= 64u && list->disp_x + list->disp_w <= 640u) ? (int)list->disp_x : 0;
    int dy = (list->disp_h >= 64u && list->disp_y + list->disp_h <= 528u) ? (int)list->disp_y : 0;
    int dw = (list->disp_w >= 64u && dx + (int)list->disp_w <= 640) ? (int)list->disp_w :
             ((list->efb_w >= 64u && list->efb_w <= 640u) ? (int)list->efb_w : 640);
    int dh = (list->disp_h >= 64u && dy + (int)list->disp_h <= 528) ? (int)list->disp_h :
             ((list->efb_h >= 64u && list->efb_h <= 528u) ? (int)list->efb_h : 480);

    int sx0 = (int)lrintf((float)dx * efb_sx);
    int sx1 = (int)lrintf((float)(dx + dw) * efb_sx);
    int sy1 = target_h - (int)lrintf((float)dy * efb_sy);
    int sy0 = target_h - (int)lrintf((float)(dy + dh) * efb_sy);
    if (sx0 < 0) sx0 = 0;
    if (sy0 < 0) sy0 = 0;
    if (sx1 > target_w) sx1 = target_w;
    if (sy1 > target_h) sy1 = target_h;
    if (sx1 <= sx0 || sy1 <= sy0) return;

    // Fit full frame rectangle to chosen PC aspect mode (0=16:9, 1=4:3, 2=Stretch)
    int fit_x0 = 0, fit_y0 = 0, fit_w = win_w, fit_h = win_h;
    if (g_hw.gfx_aspect_mode != 2 && win_w > 0 && win_h > 0) {
        float target_ar = (g_hw.gfx_aspect_mode == 1) ? (4.0f / 3.0f) : (16.0f / 9.0f);
        float win_ar = (float)win_w / (float)win_h;
        if (win_ar > target_ar + 0.005f) {
            fit_w = (int)lrintf((float)win_h * target_ar);
            if (fit_w > win_w) fit_w = win_w;
            fit_x0 = (win_w - fit_w) / 2;
        } else if (win_ar < target_ar - 0.005f) {
            fit_h = (int)lrintf((float)win_w / target_ar);
            if (fit_h > win_h) fit_h = win_h;
            fit_y0 = (win_h - fit_h) / 2;
        }
    }

    int dst_x0 = fit_x0, dst_y0 = fit_y0, dst_x1 = fit_x0 + fit_w, dst_y1 = fit_y0 + fit_h;
    if (dx > 0 || dy > 0) {
        int full_w = (dx > 0 && dx * 2 + dw >= 512 && dx * 2 + dw <= 640) ? (dx * 2 + dw) : 640;
        int full_h = (dy > 0 && dy * 2 + dh >= 400 && dy * 2 + dh <= 528) ? (dy * 2 + dh) :
                     ((dy + dh > 480) ? 528 : 480);
        if (dx + dw > full_w) full_w = dx + dw;
        if (dy + dh > full_h) full_h = dy + dh;
        dst_x0 = fit_x0 + (int)lrintf((float)dx * (float)fit_w / (float)full_w);
        dst_x1 = fit_x0 + (int)lrintf((float)(dx + dw) * (float)fit_w / (float)full_w);
        dst_y1 = fit_y0 + fit_h - (int)lrintf((float)dy * (float)fit_h / (float)full_h);
        dst_y0 = fit_y0 + fit_h - (int)lrintf((float)(dy + dh) * (float)fit_h / (float)full_h);
    }
    int dst_w = dst_x1 - dst_x0;
    int dst_h = dst_y1 - dst_y0;
    if (dst_w <= 0 || dst_h <= 0) return;

    g_hw.present_vp_x = dst_x0;
    g_hw.present_vp_y = dst_y0;
    g_hw.present_vp_w = dst_w;
    g_hw.present_vp_h = dst_h;
    int need_border_clear = (dst_x0 > 0 || dst_y0 > 0 || dst_x1 < win_w || dst_y1 < win_h);

    glDisable(GL_SCISSOR_TEST);
    g_gl.BindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
    if (need_border_clear) {
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
    }

    if (g_hw.gfx_shader_mode != 2 && g_hw.gx_post_ready && g_gl.UseProgram && g_gl.Uniform2f && g_gl.Uniform4f) {
        float inv_w = 1.0f / (float)target_w;
        float inv_h = 1.0f / (float)target_h;
        float u0 = (float)sx0 * inv_w;
        float u1 = (float)sx1 * inv_w;
        float v0 = (float)sy0 * inv_h;
        float v1 = (float)sy1 * inv_h;
        float bu0 = u0 + 0.5f * inv_w;
        float bv0 = v0 + 0.5f * inv_h;
        float bu1 = u1 - 0.5f * inv_w;
        float bv1 = v1 - 0.5f * inv_h;
        if (bu1 < bu0) { bu0 = u0; bu1 = u1; }
        if (bv1 < bv0) { bv0 = v0; bv1 = v1; }
        float step_x = (u1 - u0) / (float)dst_w;
        float step_y = (v1 - v0) / (float)dst_h;

        glDisable(GL_DEPTH_TEST);
        glDepthMask(GL_FALSE);
        glDisable(GL_BLEND);
        glDisable(GL_CULL_FACE);
        glDisable(GL_COLOR_LOGIC_OP);
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        glViewport(dst_x0, dst_y0, dst_w, dst_h);

        if (g_gl.ActiveTexture) g_gl.ActiveTexture(GL_TEXTURE0);
        glEnable(GL_TEXTURE_2D);
        glBindTexture(GL_TEXTURE_2D, g_hw.gx_efb_color_tex);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);

        g_gl.UseProgram(g_hw.gx_post_prog);
        if (g_hw.u_post_tex >= 0)    g_gl.Uniform1i(g_hw.u_post_tex, 0);
        if (g_hw.u_post_texel >= 0)  g_gl.Uniform2f(g_hw.u_post_texel, step_x, step_y);
        if (g_hw.u_post_bounds >= 0) g_gl.Uniform4f(g_hw.u_post_bounds, bu0, bv0, bu1, bv1);
        if (g_hw.u_post_params >= 0) {
            if (g_hw.gfx_shader_mode == 0) {
                g_gl.Uniform4f(g_hw.u_post_params, 0.0f, 0.45f, 0.14f, 1.0f); // Modern PC Remaster
            } else {
                g_gl.Uniform4f(g_hw.u_post_params, 1.0f, 0.35f, 0.0f, 0.0f);  // Crisp HD (FXAA+CAS)
            }
        }
        glBegin(GL_QUADS);
        glTexCoord2f(u0, v0); glVertex2f(-1.0f, -1.0f);
        glTexCoord2f(u1, v0); glVertex2f( 1.0f, -1.0f);
        glTexCoord2f(u1, v1); glVertex2f( 1.0f,  1.0f);
        glTexCoord2f(u0, v1); glVertex2f(-1.0f,  1.0f);
        glEnd();
        g_gl.UseProgram(0);
        glBindTexture(GL_TEXTURE_2D, 0);
        glDisable(GL_TEXTURE_2D);
        glViewport(0, 0, win_w, win_h);
        g_gl.BindFramebuffer(GL_FRAMEBUFFER, 0);
        return;
    }

    g_gl.BindFramebuffer(GL_READ_FRAMEBUFFER, g_hw.gx_efb_fbo);
    GLenum filt = ((sx1 - sx0) == dst_w && (sy1 - sy0) == dst_h) ? GL_NEAREST : GL_LINEAR;
    g_gl.BlitFramebuffer(sx0, sy0, sx1, sy1,
                         dst_x0, dst_y0, dst_x1, dst_y1,
                         GL_COLOR_BUFFER_BIT, filt);
    g_gl.BindFramebuffer(GL_FRAMEBUFFER, 0);
}

static void gx_render_frame(CPUState* cpu) {
    WiiGxDrawList* list = &g_hw.gx_present;
    int win_w = g_hw.width, win_h = g_hw.height;
    if (g_hw.window) SDL_GetWindowSize(g_hw.window, &win_w, &win_h);
    int efb_w = (list->efb_w >= 64u && list->efb_w <= 640u) ? (int)list->efb_w : 640;
    int efb_h = (list->efb_h >= 64u && list->efb_h <= 528u) ? (int)list->efb_h : 480;
    int efb_scale = gx_calc_efb_scale(win_w, win_h);
    int rt_w = 640 * efb_scale;
    int rt_h = 528 * efb_scale;
    int use_fbo = gx_ensure_efb_fbo(rt_w, rt_h);
    float efb_sx = use_fbo ? (float)efb_scale : ((float)win_w / (float)efb_w);
    float efb_sy = use_fbo ? (float)efb_scale : ((float)win_h / (float)efb_h);
    int target_w = use_fbo ? rt_w : win_w;
    int target_h = use_fbo ? rt_h : win_h;

    if (use_fbo && g_hw.gx_efb_has_content && !g_hw.gx_present_dirty) {
        gx_blit_efb_to_window(list, target_w, target_h, efb_sx, efb_sy, win_w, win_h);
        glViewport(0, 0, win_w, win_h);
        return;
    }

    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_CULL_FACE);
    glViewport(0, 0, target_w, target_h);
    glDepthRange(0.0, 1.0);
    if (!use_fbo || !g_hw.gx_efb_has_content) {
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        glClearColor(list->clear_r, list->clear_g, list->clear_b, list->clear_a);
        glClearDepth(list->clear_z);
        glDepthMask(GL_TRUE);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    } else if (list->do_clear) {
        GLboolean cmask = list->clear_cmask ? GL_TRUE : GL_FALSE;
        GLboolean amask = list->clear_amask ? GL_TRUE : GL_FALSE;
        GLboolean zmask = list->clear_zmask ? GL_TRUE : GL_FALSE;
        GLbitfield cbits = 0u;
        if (cmask || amask) cbits |= GL_COLOR_BUFFER_BIT;
        if (zmask) cbits |= GL_DEPTH_BUFFER_BIT;
        if (cbits != 0u) {
            int partial_clr = (list->clear_w >= 64u && list->clear_h >= 64u &&
                               (list->clear_x > 0u || list->clear_y > 0u ||
                                list->clear_w < 600u || list->clear_h < 440u));
            if (partial_clr) {
                int cx0 = (int)lrintf((float)list->clear_x * efb_sx);
                int cx1 = (int)lrintf((float)(list->clear_x + list->clear_w) * efb_sx);
                int cy1 = target_h - (int)lrintf((float)list->clear_y * efb_sy);
                int cy0 = target_h - (int)lrintf((float)(list->clear_y + list->clear_h) * efb_sy);
                if (cx0 < 0) cx0 = 0;
                if (cy0 < 0) cy0 = 0;
                if (cx1 > target_w) cx1 = target_w;
                if (cy1 > target_h) cy1 = target_h;
                if (cx1 > cx0 && cy1 > cy0) {
                    glEnable(GL_SCISSOR_TEST);
                    glScissor(cx0, cy0, cx1 - cx0, cy1 - cy0);
                }
            }
            glColorMask(cmask, cmask, cmask, amask);
            glClearColor(list->clear_r, list->clear_g, list->clear_b, list->clear_a);
            glClearDepth(list->clear_z);
            glDepthMask(zmask);
            glClear(cbits);
            if (partial_clr) glDisable(GL_SCISSOR_TEST);
        }
    }
    g_hw.gx_efb_has_content = 1u;
    g_hw.gx_present_dirty = 0u;

    if (list->count == 0u) {
        if (use_fbo) {
            gx_blit_efb_to_window(list, target_w, target_h, efb_sx, efb_sy, win_w, win_h);
            glViewport(0, 0, win_w, win_h);
        }
        return;
    }

    // Upload the entire frame's vertex & index arenas once into streaming VBO/EBO (or use client arrays)
    int have_verts = (list->vtx_used > 0u && list->vtx_arena != NULL);
    int use_vbo = (have_verts && g_hw.gx_vbo != 0 && g_gl.BindBuffer && g_gl.BufferData);
    int use_ebo = (use_vbo && g_hw.gx_ebo != 0 && list->idx_used > 0u);
    const uint8_t* vbase = (const uint8_t*)list->vtx_arena;
    if (use_vbo) {
        size_t vbytes = (size_t)list->vtx_used * sizeof(WiiGxVertex);
        g_gl.BindBuffer(GL_ARRAY_BUFFER, g_hw.gx_vbo);
        g_gl.BufferData(GL_ARRAY_BUFFER, (GLsizeiptr)vbytes, list->vtx_arena, GL_STREAM_DRAW);
        vbase = (const uint8_t*)0;
    }
    if (use_ebo) {
        size_t ibytes = (size_t)list->idx_used * sizeof(uint32_t);
        g_gl.BindBuffer(GL_ELEMENT_ARRAY_BUFFER, g_hw.gx_ebo);
        g_gl.BufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr)ibytes, list->idx_arena, GL_STREAM_DRAW);
    }

    if (have_verts) {
        glEnableClientState(GL_VERTEX_ARRAY);
        glVertexPointer(3, GL_FLOAT, (GLsizei)sizeof(WiiGxVertex), vbase + offsetof(WiiGxVertex, x));
        glEnableClientState(GL_COLOR_ARRAY);
        glColorPointer(4, GL_FLOAT, (GLsizei)sizeof(WiiGxVertex), vbase + offsetof(WiiGxVertex, r));
        if (g_gl.EnableVertexAttribArray && g_gl.VertexAttribPointer) {
            g_gl.EnableVertexAttribArray(6);
            g_gl.VertexAttribPointer(6, 4, GL_FLOAT, GL_FALSE, (GLsizei)sizeof(WiiGxVertex),
                                     vbase + offsetof(WiiGxVertex, r1));
        }
        if (g_gl.ClientActiveTexture) {
            for (int t = 0; t < 8; ++t) {
                g_gl.ClientActiveTexture(GL_TEXTURE0 + t);
                glEnableClientState(GL_TEXTURE_COORD_ARRAY);
                glTexCoordPointer(3, GL_FLOAT, (GLsizei)sizeof(WiiGxVertex),
                                  vbase + offsetof(WiiGxVertex, uv) + (size_t)t * 3u * sizeof(float));
            }
            g_gl.ClientActiveTexture(GL_TEXTURE0);
        } else {
            glEnableClientState(GL_TEXTURE_COORD_ARRAY);
            glTexCoordPointer(3, GL_FLOAT, (GLsizei)sizeof(WiiGxVertex), vbase + offsetof(WiiGxVertex, uv));
        }
    }

    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();

    if (g_hw.gx_shader_ready && g_gl.UseProgram) {
        g_gl.UseProgram(g_hw.gx_shader_prog);
    }

    // Shadow state to eliminate redundant GL API calls and uniform uploads across draws
    int cur_vp_x = 0, cur_vp_y = 0, cur_vp_w = target_w, cur_vp_h = target_h;
    float cur_zn = 0.0f, cur_zf = 1.0f;
    int cur_scis_en = 0, cur_scis_x = 0, cur_scis_y = 0, cur_scis_w = 0, cur_scis_h = 0;
    uint32_t cur_zmode = 0xFFFFFFFFu;
    uint32_t cur_blend = 0xFFFFFFFFu;
    uint8_t  cur_pe_fmt = 0xFFu;
    uint32_t cur_afunc = 0xFFFFFFFFu;
    uint32_t cur_calpha = 0xFFFFFFFFu;
    uint32_t cur_linept = 0xFFFFFFFFu;
    uint32_t cur_cull  = 0u;
    int cur_front_cw   = -1;
    int have_proj = 0;
    float cur_proj[16];
    GLuint bound_tex[8] = {0};
    int cur_tex_w[8] = {-1,-1,-1,-1,-1,-1,-1,-1};
    int cur_tex_h[8] = {-1,-1,-1,-1,-1,-1,-1,-1};
    int cur_tex_flip[8] = {-1,-1,-1,-1,-1,-1,-1,-1};
    GLfloat cur_tex_rect[8][4] = {{0}};
    GLfloat cur_su[16];
    int have_su = 0;
    float cur_creg[4][4], cur_kreg[4][4];
    int have_ck = 0;
    const WiiGxDrawCmd* prev_tev_dc = NULL;
    int max_units = g_hw.gx_shader_ready ? 8 : 1;
    int cur_active_unit = 0;
    if (g_gl.ActiveTexture) g_gl.ActiveTexture(GL_TEXTURE0);

    if (!g_hw.gx_shader_ready && g_gl.ActiveTexture) {
        for (int t = 1; t < 8; ++t) {
            g_gl.ActiveTexture(GL_TEXTURE0 + t);
            glDisable(GL_TEXTURE_2D);
        }
        g_gl.ActiveTexture(GL_TEXTURE0);
    }

    for (uint32_t di = 0; di < list->count; ++di) {
        const WiiGxDrawCmd* dc = &list->draws[di];
        if (dc->is_copy_tex) {
            gx_exec_copy_tex(cpu, list, di, dc, efb_sx, efb_sy, target_w, target_h);
            // Force known GL state after CopyTex even on early return so shadow state never desyncs
            if (g_gl.ActiveTexture) g_gl.ActiveTexture(GL_TEXTURE0);
            glDisable(GL_SCISSOR_TEST);
            cur_vp_x = 0; cur_vp_y = 0; cur_vp_w = -1; cur_vp_h = -1;
            cur_scis_en = 0;
            cur_scis_x = -1; cur_scis_y = -1; cur_scis_w = -1; cur_scis_h = -1;
            cur_active_unit = 0;
            bound_tex[0] = 0;
            cur_zmode = 0xFFFFFFFFu;
            cur_blend = 0xFFFFFFFFu;
            cur_pe_fmt = 0xFFu;
            continue;
        }
        if (!have_verts || dc->vtx_count == 0u || (dc->use_idx && dc->idx_count == 0u)) continue;
        uint32_t cull = (dc->bp_gen >> 14) & 3u;
        if (cull == 3u) continue; // GX_CULL_ALL
        if (cull != cur_cull) {
            cur_cull = cull;
            if (cull == 0u) {
                glDisable(GL_CULL_FACE);
            } else {
                glEnable(GL_CULL_FACE);
                // BP_GENMODE bits 14-15: 1 = CULL_BACK (GX_CULL_BACK), 2 = CULL_FRONT (GX_CULL_FRONT)
                glCullFace(cull == 1u ? GL_BACK : GL_FRONT);
            }
        }
        if (cull != 0u) {
            // GX front-facing winding is CW on screen (standard GX viewport wd > 0, ht < 0 matches GL)
            int want_cw = dc->vp_flip ? 0 : 1;
            if (want_cw != cur_front_cw) {
                cur_front_cw = want_cw;
                glFrontFace(want_cw ? GL_CW : GL_CCW);
            }
        }

        // Coalesce consecutive compatible draws into one glDrawElements / glDrawArrays!
        uint32_t batch_count = dc->use_idx ? dc->idx_count : dc->vtx_count;
        while (di + 1u < list->count && gx_can_batch_draws(&list->draws[di], &list->draws[di + 1u])) {
            ++di;
            batch_count += dc->use_idx ? list->draws[di].idx_count : list->draws[di].vtx_count;
        }

        // Per-draw Viewport (XF 0x101A..0x101F)
        int def_vw = (int)lrintf((float)efb_w * efb_sx);
        int def_vh = (int)lrintf((float)efb_h * efb_sy);
        int vx = 0, vy = target_h - def_vh, vw = def_vw, vh = def_vh;
        float zn = 0.0f, zf = 1.0f;
        if (dc->has_vp && dc->vp_w > 1.0f && dc->vp_h > 1.0f) {
            int vx0 = (int)lrintf(dc->vp_x * efb_sx);
            int vx1 = (int)lrintf((dc->vp_x + dc->vp_w) * efb_sx);
            int vy_top = target_h - (int)lrintf(dc->vp_y * efb_sy);
            int vy_bot = target_h - (int)lrintf((dc->vp_y + dc->vp_h) * efb_sy);
            vx = vx0;
            vw = vx1 - vx0;
            vy = vy_bot;
            vh = vy_top - vy_bot;
            if (vw < 1) vw = 1;
            if (vh < 1) vh = 1;
            zn = dc->vp_znear;
            zf = dc->vp_zfar;
        }
        if (vx != cur_vp_x || vy != cur_vp_y || vw != cur_vp_w || vh != cur_vp_h) {
            glViewport(vx, vy, vw, vh);
            cur_vp_x = vx; cur_vp_y = vy; cur_vp_w = vw; cur_vp_h = vh;
        }
        if (zn != cur_zn || zf != cur_zf) {
            glDepthRange((GLclampd)zn, (GLclampd)zf);
            cur_zn = zn; cur_zf = zf;
        }

        // Per-draw Scissor (BP 0x20 / 0x21 with BP 0x59 ScissorBoxOffset)
        int want_scis = 0, sx = 0, sy = 0, sw_px = 0, sh_px = 0;
        if (dc->bp_scissor_br != 0u) {
            int off_x = (int)((dc->bp_scissor_off & 0x3FFu) * 2u);
            int off_y = (int)(((dc->bp_scissor_off >> 10) & 0x3FFu) * 2u);
            int st = (int)(dc->bp_scissor_tl & 0x7FFu) - off_y;
            int sl = (int)((dc->bp_scissor_tl >> 12) & 0x7FFu) - off_x;
            int sb = (int)(dc->bp_scissor_br & 0x7FFu) - off_y;
            int sr = (int)((dc->bp_scissor_br >> 12) & 0x7FFu) - off_x;
            int sw = sr - sl + 1;
            int sh = sb - st + 1;
            if (sw <= 0 || sh <= 0) {
                sx = 0; sy = 0; sw_px = 0; sh_px = 0;
                want_scis = 1;
            } else if (use_fbo || sl > 0 || st > 0 || (sl + sw) < efb_w || (st + sh) < efb_h) {
                int sc_x0 = (int)lrintf((float)sl * efb_sx);
                int sc_x1 = (int)lrintf((float)(sl + sw) * efb_sx);
                int sc_top = target_h - (int)lrintf((float)st * efb_sy);
                int sc_bot = target_h - (int)lrintf((float)(st + sh) * efb_sy);
                sx = sc_x0;
                sw_px = sc_x1 - sc_x0;
                sy = sc_bot;
                sh_px = sc_top - sc_bot;
                if (sx < 0) { sw_px += sx; sx = 0; }
                if (sy < 0) { sh_px += sy; sy = 0; }
                if (sx + sw_px > target_w) sw_px = target_w - sx;
                if (sy + sh_px > target_h) sh_px = target_h - sy;
                if (sw_px < 0) sw_px = 0;
                if (sh_px < 0) sh_px = 0;
                want_scis = 1;
            }
        }
        if (want_scis) {
            if (!cur_scis_en) { glEnable(GL_SCISSOR_TEST); cur_scis_en = 1; }
            if (sx != cur_scis_x || sy != cur_scis_y || sw_px != cur_scis_w || sh_px != cur_scis_h) {
                glScissor(sx, sy, sw_px, sh_px);
                cur_scis_x = sx; cur_scis_y = sy; cur_scis_w = sw_px; cur_scis_h = sh_px;
            }
        } else if (cur_scis_en) {
            glDisable(GL_SCISSOR_TEST);
            cur_scis_en = 0;
        }

        // ZMode (BP 0x40)
        if (dc->bp_zmode != cur_zmode) {
            cur_zmode = dc->bp_zmode;
            if (dc->bp_zmode & 1u) {
                glEnable(GL_DEPTH_TEST);
                glDepthFunc(gx_depth_func_gl((dc->bp_zmode >> 1) & 7u));
                glDepthMask(((dc->bp_zmode >> 4) & 1u) ? GL_TRUE : GL_FALSE);
            } else {
                glDisable(GL_DEPTH_TEST);
                glDepthMask(GL_FALSE);
            }
        }

        // ColorMask + BlendMode (BP 0x41)
        if (dc->bp_blend != cur_blend || dc->bp_pe_fmt != cur_pe_fmt) {
            cur_blend = dc->bp_blend;
            cur_pe_fmt = dc->bp_pe_fmt;
            GLboolean cmask = ((dc->bp_blend >> 3) & 1u) ? GL_TRUE : GL_FALSE;
            GLboolean amask = ((dc->bp_blend >> 4) & 1u) ? GL_TRUE : GL_FALSE;
            glColorMask(cmask, cmask, cmask, amask);
            if ((dc->bp_blend & 0x800u) != 0u) { // GX_BM_SUBTRACT (bit 11; bit 0 is 0 on GX!): dst = dst - src
                glDisable(GL_COLOR_LOGIC_OP);
                glEnable(GL_BLEND);
                if (g_gl.BlendEquation) g_gl.BlendEquation(GL_FUNC_REVERSE_SUBTRACT);
                glBlendFunc(GL_ONE, GL_ONE);
            } else if (dc->bp_blend & 1u) { // GX_BM_BLEND (bit 0)
                glDisable(GL_COLOR_LOGIC_OP);
                glEnable(GL_BLEND);
                if (g_gl.BlendEquation) g_gl.BlendEquation(GL_FUNC_ADD);
                int efb_has_a = (dc->bp_pe_fmt == 1u);
                glBlendFunc(gx_blend_factor_gl((dc->bp_blend >> 8) & 7u, 1, efb_has_a),
                            gx_blend_factor_gl((dc->bp_blend >> 5) & 7u, 0, efb_has_a));
            } else if (dc->bp_blend & 2u) { // GX_BM_LOGIC (bit 1)
                if (g_gl.BlendEquation) g_gl.BlendEquation(GL_FUNC_ADD);
                glDisable(GL_BLEND);
                static const GLenum kLogicOps[16] = {
                    GL_CLEAR, GL_AND, GL_AND_REVERSE, GL_COPY,
                    GL_AND_INVERTED, GL_NOOP, GL_XOR, GL_OR,
                    GL_NOR, GL_EQUIV, GL_INVERT, GL_OR_REVERSE,
                    GL_COPY_INVERTED, GL_OR_INVERTED, GL_NAND, GL_SET
                };
                glEnable(GL_COLOR_LOGIC_OP);
                glLogicOp(kLogicOps[(dc->bp_blend >> 12) & 0xFu]);
            } else {
                glDisable(GL_COLOR_LOGIC_OP);
                if (g_gl.BlendEquation) g_gl.BlendEquation(GL_FUNC_ADD);
                glDisable(GL_BLEND);
            }
        }

        int ntev = dc->ntev;
        int nind = dc->nind;
        uint32_t used_tmaps = g_hw.gx_shader_ready ? dc->used_tmaps : 1u;

        // Bind only referenced textures whose GL texture ID actually changed
        GLint tex_flip[8], tex_w[8], tex_h[8];
        GLfloat tex_rect[8][4];
        int tex_meta_dirty = 0;
        for (int t = 0; t < 8; ++t) {
            tex_flip[t] = cur_tex_flip[t] >= 0 ? cur_tex_flip[t] : 0;
            tex_w[t]    = cur_tex_w[t]    >= 0 ? cur_tex_w[t]    : 1;
            tex_h[t]    = cur_tex_h[t]    >= 0 ? cur_tex_h[t]    : 1;
            memcpy(tex_rect[t], cur_tex_rect[t], sizeof(tex_rect[t]));
        }
        for (int t = 0; t < max_units; ++t) {
            if (((used_tmaps >> t) & 1u) == 0u) continue;
            GLuint want_tid = 0u;
            int tw = 1, th = 1, tflip = 0;
            float trect[4] = { 1.0f, 1.0f, 0.0f, 0.0f };
            if (dc->tex_img3[t] != 0u) {
                const uint8_t* tlut_ptr = (dc->tex_tlut_off[t] != 0xFFFFFFFFu && list->tlut_arena)
                    ? (list->tlut_arena + dc->tex_tlut_off[t]) : NULL;
                const uint8_t* snap_ptr = (dc->tex_snap_off[t] != 0xFFFFFFFFu && list->tex_snap_arena)
                    ? (list->tex_snap_arena + dc->tex_snap_off[t]) : NULL;
                want_tid = gx_get_or_decode_texture(cpu, dc->tex_img0[t], dc->tex_img3[t],
                                                    dc->tex_tlut[t], dc->tex_mode0[t],
                                                    (int)((dc->tex_no_mips >> t) & 1u),
                                                    tlut_ptr, dc->tex_tlut_len[t], dc->tex_tlut_hash[t],
                                                    snap_ptr, dc->tex_snap_hash[t],
                                                    t, &cur_active_unit, bound_tex,
                                                    &tw, &th, &tflip, trect);
            }
            if (!want_tid && g_hw.gx_white_tex && g_hw.gx_shader_ready) {
                want_tid = g_hw.gx_white_tex;
            }
            if (tw != cur_tex_w[t] || th != cur_tex_h[t] || tflip != cur_tex_flip[t] ||
                memcmp(trect, cur_tex_rect[t], sizeof(trect)) != 0) {
                cur_tex_w[t] = tw; cur_tex_h[t] = th; cur_tex_flip[t] = tflip;
                memcpy(cur_tex_rect[t], trect, sizeof(trect));
                tex_w[t] = tw; tex_h[t] = th; tex_flip[t] = tflip;
                memcpy(tex_rect[t], trect, sizeof(trect));
                tex_meta_dirty = 1;
            }
            if (want_tid != bound_tex[t]) {
                gx_select_tex_unit(t, &cur_active_unit);
                if (want_tid) {
                    glEnable(GL_TEXTURE_2D);
                    glBindTexture(GL_TEXTURE_2D, want_tid);
                    if (!g_hw.gx_shader_ready) glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
                } else {
                    glBindTexture(GL_TEXTURE_2D, 0);
                    glDisable(GL_TEXTURE_2D);
                }
                bound_tex[t] = want_tid;
            }
        }

        if (g_hw.gx_shader_ready && g_gl.UseProgram) {
            if (tex_meta_dirty && g_gl.Uniform1iv) {
                g_gl.Uniform1iv(g_hw.u_tex_flip, 8, tex_flip);
                g_gl.Uniform1iv(g_hw.u_tex_w, 8, tex_w);
                g_gl.Uniform1iv(g_hw.u_tex_h, 8, tex_h);
                if (g_hw.u_tex_rect >= 0 && g_gl.Uniform4fv) {
                    g_gl.Uniform4fv(g_hw.u_tex_rect, 8, &tex_rect[0][0]);
                }
            }
            GLfloat su_sz[16];
            for (int c = 0; c < 8; ++c) {
                int wr_s = (dc->su_written >> (c * 2)) & 1;
                int wr_t = (dc->su_written >> (c * 2 + 1)) & 1;
                su_sz[c * 2 + 0] = wr_s ? (GLfloat)dc->su_size[c][0] : 0.0f;
                su_sz[c * 2 + 1] = wr_t ? (GLfloat)dc->su_size[c][1] : 0.0f;
            }
            if (!have_su || memcmp(cur_su, su_sz, sizeof(su_sz)) != 0) {
                memcpy(cur_su, su_sz, sizeof(su_sz));
                have_su = 1;
                g_gl.Uniform4fv(g_hw.u_su_size, 4, su_sz);
            }
            if (!gx_tev_state_equal(prev_tev_dc, dc)) {
                prev_tev_dc = dc;
                GLint tc_abcd[16 * 4], tc_op[16 * 4], ta_abcd[16 * 4], ta_op[16 * 4];
                GLint t_info[16 * 4], t_ext[16 * 4], t_ind[16 * 4], t_ind2[16 * 4];
                GLfloat t_scale[16 * 4];
                static const float kShifts[4] = { 1.0f, 2.0f, 4.0f, 0.5f };
                static const float kBiases[4] = { 0.0f, 0.5f, -0.5f, 0.0f };
                for (int s = 0; s < ntev; ++s) {
                    uint32_t ce = dc->tev_c[s], ae = dc->tev_a[s];
                    uint32_t ord = dc->tev_ord[s >> 1] >> ((s & 1) ? 12 : 0);
                    uint32_t ks = dc->tev_ksel[s >> 1] >> ((s & 1) ? 10 : 0);
                    tc_abcd[s*4+0] = (GLint)((ce >> 12) & 0xFu);
                    tc_abcd[s*4+1] = (GLint)((ce >> 8) & 0xFu);
                    tc_abcd[s*4+2] = (GLint)((ce >> 4) & 0xFu);
                    tc_abcd[s*4+3] = (GLint)(ce & 0xFu);
                    tc_op[s*4+0] = (GLint)((ce >> 16) & 3u);
                    tc_op[s*4+1] = (GLint)((ce >> 18) & 1u);
                    tc_op[s*4+2] = (GLint)((ce >> 19) & 1u);
                    tc_op[s*4+3] = (GLint)((ce >> 22) & 3u);

                    ta_abcd[s*4+0] = (GLint)((ae >> 13) & 7u);
                    ta_abcd[s*4+1] = (GLint)((ae >> 10) & 7u);
                    ta_abcd[s*4+2] = (GLint)((ae >> 7) & 7u);
                    ta_abcd[s*4+3] = (GLint)((ae >> 4) & 7u);
                    ta_op[s*4+0] = (GLint)((ae >> 16) & 3u);
                    ta_op[s*4+1] = (GLint)((ae >> 18) & 1u);
                    ta_op[s*4+2] = (GLint)((ae >> 19) & 1u);
                    ta_op[s*4+3] = (GLint)((ae >> 22) & 3u);

                    t_scale[s*4+0] = kShifts[(ce >> 20) & 3u];
                    t_scale[s*4+1] = kShifts[(ae >> 20) & 3u];
                    t_scale[s*4+2] = kBiases[(ce >> 16) & 3u];
                    t_scale[s*4+3] = kBiases[(ae >> 16) & 3u];

                    int tex_en = (int)((ord >> 6) & 1u);
                    int tmap = tex_en ? (int)(ord & 7u) : -1;
                    t_info[s*4+0] = (GLint)tmap;
                    t_info[s*4+1] = (GLint)((ord >> 3) & 7u);
                    t_info[s*4+2] = (GLint)((ks >> 4) & 0x1Fu);
                    t_info[s*4+3] = (GLint)((ks >> 9) & 0x1Fu);

                    int rchan = (int)((ord >> 7) & 7u);
                    if (rchan != 0 && rchan != 1) rchan = 7;
                    t_ext[s*4+0] = (GLint)rchan;
                    t_ext[s*4+1] = (GLint)(ae & 3u);
                    t_ext[s*4+2] = (GLint)((ae >> 2) & 3u);
                    t_ext[s*4+3] = (GLint)(((ce >> 20) & 3u) | (((ae >> 20) & 3u) << 2));

                    if (nind > 0) {
                        uint32_t ic = dc->ind_cmd[s];
                        t_ind[s*4+0] = (GLint)(ic & 3u);
                        t_ind[s*4+1] = (GLint)((ic >> 2) & 3u);
                        t_ind[s*4+2] = (GLint)((ic >> 4) & 7u);
                        t_ind[s*4+3] = (GLint)((ic >> 7) & 3u);
                        t_ind2[s*4+0] = (GLint)((ic >> 9) & 0xFu);
                        t_ind2[s*4+1] = (GLint)((ic >> 13) & 7u);
                        t_ind2[s*4+2] = (GLint)((ic >> 16) & 7u);
                        t_ind2[s*4+3] = (GLint)((ic >> 19) & 1u);
                    }
                }
                if (ntev == 1 && dc->tev_c[0] == 0u && dc->tev_a[0] == 0u) {
                    tc_abcd[0] = 15; tc_abcd[1] = 8; tc_abcd[2] = 10; tc_abcd[3] = 15;
                    ta_abcd[0] = 7;  ta_abcd[1] = 4; ta_abcd[2] = 5;  ta_abcd[3] = 7;
                    t_ext[0] = 0;
                }
                GLint swap_tab[4 * 4];
                for (int sw = 0; sw < 4; ++sw) {
                    uint32_t k0 = dc->tev_ksel[sw * 2];
                    uint32_t k1 = dc->tev_ksel[sw * 2 + 1];
                    swap_tab[sw*4+0] = (GLint)(k0 & 3u);
                    swap_tab[sw*4+1] = (GLint)((k0 >> 2) & 3u);
                    swap_tab[sw*4+2] = (GLint)(k1 & 3u);
                    swap_tab[sw*4+3] = (GLint)((k1 >> 2) & 3u);
                }
                g_gl.Uniform1i(g_hw.u_num_tev, ntev);
                g_gl.Uniform1i(g_hw.u_num_ind, nind);
                g_gl.Uniform4iv(g_hw.u_tc_abcd, ntev, tc_abcd);
                g_gl.Uniform4iv(g_hw.u_tc_op, ntev, tc_op);
                g_gl.Uniform4iv(g_hw.u_ta_abcd, ntev, ta_abcd);
                g_gl.Uniform4iv(g_hw.u_ta_op, ntev, ta_op);
                g_gl.Uniform4fv(g_hw.u_t_scale, ntev, t_scale);
                g_gl.Uniform4iv(g_hw.u_t_info, ntev, t_info);
                g_gl.Uniform4iv(g_hw.u_t_ext, ntev, t_ext);
                g_gl.Uniform4iv(g_hw.u_swap_tab, 4, swap_tab);
                if (nind > 0) {
                    GLint ind_tex[4 * 4];
                    for (int is = 0; is < 4; ++is) {
                        uint32_t ir = dc->bp_iref >> (is * 6);
                        uint32_t sc_reg = dc->bp_ind_scale[is >> 1] >> ((is & 1) ? 8 : 0);
                        uint32_t ss = sc_reg & 0xFu;
                        uint32_t ts = (sc_reg >> 4) & 0xFu;
                        ind_tex[is*4+0] = (GLint)(ir & 7u);
                        ind_tex[is*4+1] = (GLint)((ir >> 3) & 7u);
                        ind_tex[is*4+2] = (GLint)((ss <= 8u) ? (1u << ss) : 1u);
                        ind_tex[is*4+3] = (GLint)((ts <= 8u) ? (1u << ts) : 1u);
                    }
                    g_gl.Uniform4iv(g_hw.u_t_ind, ntev, t_ind);
                    g_gl.Uniform4iv(g_hw.u_t_ind2, ntev, t_ind2);
                    g_gl.Uniform4iv(g_hw.u_ind_tex, 4, ind_tex);
                    g_gl.Uniform4fv(g_hw.u_ind_mtx, 6, &dc->ind_mtx[0][0]);
                }
            }
            if (!have_ck || memcmp(cur_creg, dc->creg, sizeof(cur_creg)) != 0) {
                memcpy(cur_creg, dc->creg, sizeof(cur_creg));
                g_gl.Uniform4fv(g_hw.u_creg, 4, &dc->creg[0][0]);
            }
            if (!have_ck || memcmp(cur_kreg, dc->kreg, sizeof(cur_kreg)) != 0) {
                memcpy(cur_kreg, dc->kreg, sizeof(cur_kreg));
                g_gl.Uniform4fv(g_hw.u_kreg, 4, &dc->kreg[0][0]);
            }
            have_ck = 1;
            if (dc->bp_alphafunc != cur_afunc) {
                cur_afunc = dc->bp_alphafunc;
                GLint at[4] = {
                    (GLint)((dc->bp_alphafunc >> 16) & 7u),
                    (GLint)((dc->bp_alphafunc >> 19) & 7u),
                    (GLint)((dc->bp_alphafunc >> 22) & 3u),
                    0
                };
                g_gl.Uniform4iv(g_hw.u_alpha_test, 1, at);
                g_gl.Uniform2f(g_hw.u_alpha_ref,
                               (float)(dc->bp_alphafunc & 0xFFu) / 255.0f,
                               (float)((dc->bp_alphafunc >> 8) & 0xFFu) / 255.0f);
            }
            uint32_t eff_calpha = ((dc->bp_const_alpha & 0x100u) != 0u && (dc->bp_blend & 0x801u) == 0u)
                ? (0x100u | (dc->bp_const_alpha & 0xFFu)) : 0u;
            if (eff_calpha != cur_calpha) {
                cur_calpha = eff_calpha;
                if (g_hw.u_const_alpha >= 0 && g_gl.Uniform2f) {
                    g_gl.Uniform2f(g_hw.u_const_alpha,
                                   (eff_calpha & 0x100u) ? 1.0f : 0.0f,
                                   (float)(eff_calpha & 0xFFu) / 255.0f);
                }
            }
        }

        if (!have_proj || memcmp(cur_proj, dc->proj, sizeof(cur_proj)) != 0) {
            memcpy(cur_proj, dc->proj, sizeof(cur_proj));
            have_proj = 1;
            glMatrixMode(GL_PROJECTION);
            glLoadMatrixf(dc->proj);
        }

        if (dc->use_idx) {
            const void* idx_ptr = use_ebo
                ? (const void*)((uintptr_t)dc->idx_offset * sizeof(uint32_t))
                : (const void*)(list->idx_arena + dc->idx_offset);
            glDrawElements(GL_TRIANGLES, (GLsizei)batch_count, GL_UNSIGNED_INT, idx_ptr);
        } else {
            if (dc->bp_linept != cur_linept) {
                cur_linept = dc->bp_linept;
                float lw = ((float)(dc->bp_linept & 0xFFu) / 6.0f) * efb_sx;
                float ps = ((float)((dc->bp_linept >> 8) & 0xFFu) / 6.0f) * efb_sx;
                glLineWidth(lw >= 1.0f ? lw : 1.0f);
                glPointSize(ps >= 1.0f ? ps : 1.0f);
            }
            glDrawArrays(gx_prim_gl(dc->prim), (GLint)dc->vtx_offset, (GLsizei)batch_count);
        }
        ++g_hw.diag_gl_draws;
    }

    if (have_verts) {
        if (g_gl.ClientActiveTexture) {
            for (int t = 0; t < 8; ++t) {
                g_gl.ClientActiveTexture(GL_TEXTURE0 + t);
                glDisableClientState(GL_TEXTURE_COORD_ARRAY);
            }
            g_gl.ClientActiveTexture(GL_TEXTURE0);
        } else {
            glDisableClientState(GL_TEXTURE_COORD_ARRAY);
        }
        if (g_gl.DisableVertexAttribArray) g_gl.DisableVertexAttribArray(6);
        glDisableClientState(GL_COLOR_ARRAY);
        glDisableClientState(GL_VERTEX_ARRAY);
    }
    if (use_ebo) g_gl.BindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
    if (use_vbo) g_gl.BindBuffer(GL_ARRAY_BUFFER, 0);
    if (cur_linept != 0xFFFFFFFFu) {
        glLineWidth(1.0f);
        glPointSize(1.0f);
    }

    if (g_gl.ActiveTexture) g_gl.ActiveTexture(GL_TEXTURE0);
    if (g_hw.gx_shader_ready && g_gl.UseProgram) g_gl.UseProgram(0);
    if (g_gl.BlendEquation) g_gl.BlendEquation(GL_FUNC_ADD);
    glDisable(GL_SCISSOR_TEST);
    if (use_fbo) {
        gx_blit_efb_to_window(list, target_w, target_h, efb_sx, efb_sy, win_w, win_h);
    }
    glViewport(0, 0, win_w, win_h);
    glDepthRange(0.0, 1.0);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glFrontFace(GL_CCW);
    glDisable(GL_CULL_FACE);
    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);
    glDisable(GL_COLOR_LOGIC_OP);
    glMatrixMode(GL_PROJECTION); glLoadIdentity();
    glMatrixMode(GL_MODELVIEW);  glLoadIdentity();
}

static void gx_maybe_save_screenshot(int win_w, int win_h) {
    if (g_hw.screenshot_done || win_w <= 0 || win_h <= 0) return;
    const char* path = getenv("WII_SCREENSHOT");
    if (!path || !*path) return;
    const char* min_s = getenv("WII_SCREENSHOT_MIN_GX");
    uint64_t min_gx = min_s ? (uint64_t)strtoull(min_s, NULL, 10) : 100u;
    if (g_hw.gx_draw_calls < min_gx || !g_hw.gx_has_present) return;

    uint8_t* px = (uint8_t*)malloc((size_t)win_w * win_h * 3u);
    if (!px) return;
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, win_w, win_h, GL_RGB, GL_UNSIGNED_BYTE, px);
    FILE* f = fopen(path, "wb");
    if (f) {
        fprintf(f, "P6\n%d %d\n255\n", win_w, win_h);
        for (int y = win_h - 1; y >= 0; --y) {
            fwrite(px + (size_t)y * win_w * 3u, 1, (size_t)win_w * 3u, f);
        }
        fclose(f);
        fprintf(stderr, "[GX] Saved screenshot %dx%d -> %s (gx_calls=%llu)\n",
                win_w, win_h, path, (unsigned long long)g_hw.gx_draw_calls);
    }
    free(px);
    g_hw.screenshot_done = 1u;
}

static uint32_t gx_calc_comp_bytes(uint32_t mode, uint32_t comp_cnt, uint32_t comp_fmt, int is_nrm, int nrm_idx3) {
    if (mode == 0u) return 0u;
    if (mode == 2u) return (is_nrm && nrm_idx3) ? 3u : 1u;
    if (mode == 3u) return (is_nrm && nrm_idx3) ? 6u : 2u;
    uint32_t elem = 1u;
    if (comp_fmt == 2u || comp_fmt == 3u) elem = 2u;
    else if (comp_fmt == 4u) elem = 4u;
    return elem * comp_cnt;
}

static uint32_t gx_calc_col_bytes(uint32_t mode, uint32_t col_fmt) {
    if (mode == 0u) return 0u;
    if (mode == 2u) return 1u;
    if (mode == 3u) return 2u;
    switch (col_fmt) {
        case 0u: case 3u: return 2u; // RGB565, RGBA4
        case 1u: case 4u: return 3u; // RGB8, RGBA6
        case 2u: case 5u: return 4u; // RGBX8, RGBA8
        default: return 4u;
    }
}

static uint32_t gx_calc_vertex_stride(uint8_t vtxfmt) {
    uint32_t lo = g_hw.cp_regs[0x50u];
    uint32_t hi = g_hw.cp_regs[0x60u];
    uint32_t va = g_hw.cp_regs[0x70u + (vtxfmt & 7u)];
    uint32_t vb = g_hw.cp_regs[0x80u + (vtxfmt & 7u)];
    uint32_t vc = g_hw.cp_regs[0x90u + (vtxfmt & 7u)];
    uint32_t sz = 0u;

    for (uint32_t i = 0; i < 9u; ++i) {
        if ((lo >> i) & 1u) sz += 1u; // PMTXIDX + T0..T7MTXIDX
    }
    int nrm_idx3 = (int)(((va >> 31) & 1u) && ((va >> 9) & 1u));
    uint32_t pos_m = (lo >> 9) & 3u;
    uint32_t nrm_m = (lo >> 11) & 3u;
    uint32_t col0_m = (lo >> 13) & 3u;
    uint32_t col1_m = (lo >> 15) & 3u;

    sz += gx_calc_comp_bytes(pos_m, (va & 1u) ? 3u : 2u, (va >> 1) & 7u, 0, 0);
    sz += gx_calc_comp_bytes(nrm_m, ((va >> 9) & 1u) ? 9u : 3u, (va >> 10) & 7u, 1, nrm_idx3);
    sz += gx_calc_col_bytes(col0_m, (va >> 14) & 7u);
    sz += gx_calc_col_bytes(col1_m, (va >> 18) & 7u);

    uint32_t tex_cnt[8], tex_fmt[8];
    tex_cnt[0] = ((va >> 21) & 1u) ? 2u : 1u; tex_fmt[0] = (va >> 22) & 7u;
    tex_cnt[1] = ((vb >> 0) & 1u) ? 2u : 1u;  tex_fmt[1] = (vb >> 1) & 7u;
    tex_cnt[2] = ((vb >> 9) & 1u) ? 2u : 1u;  tex_fmt[2] = (vb >> 10) & 7u;
    tex_cnt[3] = ((vb >> 18) & 1u) ? 2u : 1u; tex_fmt[3] = (vb >> 19) & 7u;
    tex_cnt[4] = ((vb >> 27) & 1u) ? 2u : 1u; tex_fmt[4] = (vb >> 28) & 7u;
    tex_cnt[5] = ((vc >> 5) & 1u) ? 2u : 1u;  tex_fmt[5] = (vc >> 6) & 7u;
    tex_cnt[6] = ((vc >> 14) & 1u) ? 2u : 1u; tex_fmt[6] = (vc >> 15) & 7u;
    tex_cnt[7] = ((vc >> 23) & 1u) ? 2u : 1u; tex_fmt[7] = (vc >> 24) & 7u;
    for (uint32_t t = 0; t < 8u; ++t) {
        sz += gx_calc_comp_bytes((hi >> (t * 2u)) & 3u, tex_cnt[t], tex_fmt[t], 0, 0);
    }
    return sz;
}

static const float kInvPow2[32] = {
    1.0f, 0.5f, 0.25f, 0.125f,
    0.0625f, 0.03125f, 0.015625f, 0.0078125f,
    0.00390625f, 0.001953125f, 0.0009765625f, 0.00048828125f,
    0.000244140625f, 0.0001220703125f, 6.103515625e-5f, 3.0517578125e-5f,
    1.52587890625e-5f, 7.62939453125e-6f, 3.814697265625e-6f, 1.9073486328125e-6f,
    9.5367431640625e-7f, 4.76837158203125e-7f, 2.384185791015625e-7f, 1.1920928955078125e-7f,
    5.960464477539063e-8f, 2.9802322387695312e-8f, 1.4901161193847656e-8f, 7.450580596923828e-9f,
    3.725290298461914e-9f, 1.862645149230957e-9f, 9.313225746154785e-10f, 4.656612873077393e-10f
};

static inline void gx_read_comp_floats_scaled(const uint8_t* src, uint32_t cnt, uint32_t fmt, float scale, float* out) {
    for (uint32_t i = 0; i < cnt; ++i) {
        if (fmt == 0u) out[i] = (float)src[i] * scale;
        else if (fmt == 1u) out[i] = (float)(int8_t)src[i] * scale;
        else if (fmt == 2u) {
            uint16_t u = ((uint16_t)src[i*2] << 8) | src[i*2+1];
            out[i] = (float)u * scale;
        } else if (fmt == 3u) {
            int16_t s = (int16_t)(((uint16_t)src[i*2] << 8) | src[i*2+1]);
            out[i] = (float)s * scale;
        } else if (fmt == 4u) {
            uint32_t u = ((uint32_t)src[i*4] << 24) | ((uint32_t)src[i*4+1] << 16) |
                         ((uint32_t)src[i*4+2] << 8) | src[i*4+3];
            out[i] = u32_bits_to_f32(u);
        } else {
            out[i] = 0.0f;
        }
    }
}

static void gx_read_color(const uint8_t* src, uint32_t fmt, float* rgba) {
    rgba[0] = 1.0f; rgba[1] = 1.0f; rgba[2] = 1.0f; rgba[3] = 1.0f;
    if (fmt == 0u) { // RGB565
        uint16_t v = ((uint16_t)src[0] << 8) | src[1];
        rgba[0] = (float)exp5((v >> 11) & 31u) / 255.0f;
        rgba[1] = (float)exp6((v >> 5) & 63u) / 255.0f;
        rgba[2] = (float)exp5(v & 31u) / 255.0f;
    } else if (fmt == 1u) { // RGB8
        rgba[0] = src[0] / 255.0f; rgba[1] = src[1] / 255.0f; rgba[2] = src[2] / 255.0f;
    } else if (fmt == 2u || fmt == 5u) { // RGBX8 / RGBA8
        rgba[0] = src[0] / 255.0f; rgba[1] = src[1] / 255.0f; rgba[2] = src[2] / 255.0f;
        rgba[3] = (fmt == 5u) ? (src[3] / 255.0f) : 1.0f;
    } else if (fmt == 3u) { // RGBA4
        uint16_t v = ((uint16_t)src[0] << 8) | src[1];
        rgba[0] = (float)(((v >> 12) & 0xFu) * 17u) / 255.0f;
        rgba[1] = (float)(((v >> 8) & 0xFu) * 17u) / 255.0f;
        rgba[2] = (float)(((v >> 4) & 0xFu) * 17u) / 255.0f;
        rgba[3] = (float)((v & 0xFu) * 17u) / 255.0f;
    } else if (fmt == 4u) { // RGBA6
        uint32_t v = ((uint32_t)src[0] << 16) | ((uint32_t)src[1] << 8) | src[2];
        rgba[0] = (float)((v >> 18) & 63u) / 63.0f;
        rgba[1] = (float)((v >> 12) & 63u) / 63.0f;
        rgba[2] = (float)((v >> 6) & 63u) / 63.0f;
        rgba[3] = (float)(v & 63u) / 63.0f;
    }
}

typedef struct {
    const uint8_t* ptr;
    uint32_t       avail;
    uint32_t       stride;
    uint32_t       adv;
} WiiGxArrCache;

static inline void gx_prep_arr_cache(CPUState* cpu, uint32_t mode, uint32_t slot,
                                     uint32_t byte_len, WiiGxArrCache* out) {
    if (mode <= 1u) {
        out->ptr = NULL; out->avail = 0u; out->stride = 0u;
        out->adv = (mode == 1u) ? byte_len : 0u;
        return;
    }
    out->adv = (mode == 2u) ? 1u : 2u;
    uint32_t base = g_hw.cp_regs[0xA0u + slot];
    out->stride = g_hw.cp_regs[0xB0u + slot] & 0xFFu;
    if (!cpu || base == 0u) { out->ptr = NULL; out->avail = 0u; return; }
    uint32_t va = 0x80000000u | (base & 0x3FFFFFFFu);
    out->ptr = wii_translate_ptr(cpu, va, 1u);
    if (!out->ptr) { out->avail = 0u; return; }
    if (va - 0x80000000u < WII_MEM1_SIZE) {
        out->avail = WII_MEM1_SIZE - (va - 0x80000000u);
    } else if (va - 0x90000000u < WII_MEM2_SIZE) {
        out->avail = WII_MEM2_SIZE - (va - 0x90000000u);
    } else {
        out->ptr = NULL;
        out->avail = 0u;
    }
}

static inline const uint8_t* gx_fetch_arr_ptr(const uint8_t* vptr, uint32_t mode,
                                              const WiiGxArrCache* ac, uint32_t byte_len) {
    if (mode == 1u) return vptr;
    if (!ac->ptr) return NULL;
    uint32_t idx = (mode == 2u) ? (uint32_t)vptr[0] : (((uint32_t)vptr[0] << 8) | vptr[1]);
    uint32_t off = idx * ac->stride;
    if (off + byte_len > ac->avail) return NULL;
    return ac->ptr + off;
}

static void gx_build_proj(float* out_proj) {
    float p0 = u32_bits_to_f32(g_hw.xf_mem[0x1020u]);
    float p1 = u32_bits_to_f32(g_hw.xf_mem[0x1021u]);
    float p2 = u32_bits_to_f32(g_hw.xf_mem[0x1022u]);
    float p3 = u32_bits_to_f32(g_hw.xf_mem[0x1023u]);
    float p4 = u32_bits_to_f32(g_hw.xf_mem[0x1024u]);
    float p5 = u32_bits_to_f32(g_hw.xf_mem[0x1025u]);
    uint32_t pty = g_hw.xf_mem[0x1026u] & 1u;
    memset(out_proj, 0, 16u * sizeof(float));
    int proj_ok = isfinite(p0) && isfinite(p1) && isfinite(p2) && isfinite(p3) && isfinite(p4) && isfinite(p5);
    if (!proj_ok || (p0 == 0.0f && p2 == 0.0f)) {
        out_proj[0] = out_proj[5] = out_proj[10] = out_proj[15] = 1.0f;
    } else if (pty == 1u) { // Orthographic: GX z_ndc = p4*z + p5 in [-1..0] -> GL = 2*z_gx + 1
        out_proj[0] = p0;  out_proj[12] = p1;
        out_proj[5] = p2;  out_proj[13] = p3;
        out_proj[10] = 2.0f * p4;
        out_proj[14] = 2.0f * p5 + 1.0f;
        out_proj[15] = 1.0f;
    } else { // Perspective: w_gx = -z, z_gx = p4*z + p5 -> GL z_clip = (2*p4 - 1)*z + 2*p5
        out_proj[0] = p0; out_proj[8]  = p1;
        out_proj[5] = p2; out_proj[9]  = p3;
        out_proj[10] = 2.0f * p4 - 1.0f;
        out_proj[14] = 2.0f * p5;
        out_proj[11] = -1.0f;
    }
}

static void gx_xf_transform_pos(uint8_t mtx_idx, float ox, float oy, float oz, float* vx, float* vy, float* vz) {
    uint32_t m = (uint32_t)(mtx_idx & 0x3Fu) * 4u;
    int nonzero = 0;
    int finite_m = 1;
    float pm[12];
    if (m + 11u < 0x100u) {
        for (uint32_t i = 0; i < 12u; ++i) {
            pm[i] = u32_bits_to_f32(g_hw.xf_mem[m + i]);
            if (!isfinite(pm[i])) { finite_m = 0; break; }
            if (g_hw.xf_mem[m + i] != 0u) nonzero = 1;
        }
    }
    if (nonzero && finite_m) {
        *vx = pm[0]*ox + pm[1]*oy + pm[2]*oz + pm[3];
        *vy = pm[4]*ox + pm[5]*oy + pm[6]*oz + pm[7];
        *vz = pm[8]*ox + pm[9]*oy + pm[10]*oz + pm[11];
    } else {
        *vx = ox; *vy = oy; *vz = oz;
    }
}

static void gx_xf_transform_nrm(uint8_t mtx_idx, float nx, float ny, float nz, float* vnx, float* vny, float* vnz) {
    uint32_t nm = 0x0400u + (uint32_t)(mtx_idx & 0x3Fu) * 3u;
    float x = isfinite(nx) ? nx : 0.0f;
    float y = isfinite(ny) ? ny : 0.0f;
    float z = isfinite(nz) ? nz : 1.0f;
    int nonzero = 0;
    int finite_m = 1;
    float m9[9];
    if (nm + 8u < 0x0460u) {
        for (uint32_t i = 0; i < 9u; ++i) {
            m9[i] = u32_bits_to_f32(g_hw.xf_mem[nm + i]);
            if (!isfinite(m9[i])) { finite_m = 0; break; }
            if (g_hw.xf_mem[nm + i] != 0u) nonzero = 1;
        }
    }
    if (nonzero && finite_m) {
        float ox = x, oy = y, oz = z;
        x = m9[0]*ox + m9[1]*oy + m9[2]*oz;
        y = m9[3]*ox + m9[4]*oy + m9[5]*oz;
        z = m9[6]*ox + m9[7]*oy + m9[8]*oz;
    }
    if (!isfinite(x) || !isfinite(y) || !isfinite(z)) {
        x = 0.0f; y = 0.0f; z = 1.0f;
    }
    float len = sqrtf(x*x + y*y + z*z);
    if (isfinite(len) && len > 1e-6f) { x /= len; y /= len; z /= len; }
    *vnx = x; *vny = y; *vnz = z;
}

static void gx_eval_xf_chan(uint32_t cntrl_c, uint32_t cntrl_a, uint32_t amb_u, uint32_t mat_u,
                             const float* vtx_col, int has_vtx_col,
                             float vx, float vy, float vz, float vnx, float vny, float vnz,
                             float* out_rgba) {
    float mat[4] = {
        ((mat_u >> 24) & 0xFFu) / 255.0f, ((mat_u >> 16) & 0xFFu) / 255.0f,
        ((mat_u >> 8) & 0xFFu) / 255.0f,  (mat_u & 0xFFu) / 255.0f
    };
    float amb[4] = {
        ((amb_u >> 24) & 0xFFu) / 255.0f, ((amb_u >> 16) & 0xFFu) / 255.0f,
        ((amb_u >> 8) & 0xFFu) / 255.0f,  (amb_u & 0xFFu) / 255.0f
    };
    if (has_vtx_col) {
        if (cntrl_c & 1u) { mat[0] = vtx_col[0]; mat[1] = vtx_col[1]; mat[2] = vtx_col[2]; }
        if (cntrl_a & 1u) { mat[3] = vtx_col[3]; }
        if ((cntrl_c >> 6) & 1u) { amb[0] = vtx_col[0]; amb[1] = vtx_col[1]; amb[2] = vtx_col[2]; }
        if ((cntrl_a >> 6) & 1u) { amb[3] = vtx_col[3]; }
    }

    int len_c = (int)((cntrl_c >> 1) & 1u);
    int len_a = (int)((cntrl_a >> 1) & 1u);
    if (!len_c && !len_a) {
        out_rgba[0] = mat[0]; out_rgba[1] = mat[1]; out_rgba[2] = mat[2]; out_rgba[3] = mat[3];
        return;
    }

    float acc_rgb[3] = { amb[0], amb[1], amb[2] };
    float acc_a = amb[3];
    uint32_t lmask_c = ((cntrl_c >> 2) & 0xFu) | (((cntrl_c >> 11) & 0xFu) << 4);
    uint32_t lmask_a = ((cntrl_a >> 2) & 0xFu) | (((cntrl_a >> 11) & 0xFu) << 4);
    uint32_t dfn_c = (cntrl_c >> 7) & 3u, attn_c = (cntrl_c >> 9) & 3u;
    uint32_t dfn_a = (cntrl_a >> 7) & 3u, attn_a = (cntrl_a >> 9) & 3u;

    for (int li = 0; li < 8; ++li) {
        int do_c = len_c && ((lmask_c >> li) & 1u);
        int do_a = len_a && ((lmask_a >> li) & 1u);
        if (!do_c && !do_a) continue;
        uint32_t lb = 0x0600u + (uint32_t)li * 16u;
        uint32_t lc_u = g_hw.xf_mem[lb + 3u];
        float lc[4] = {
            ((lc_u >> 24) & 0xFFu) / 255.0f, ((lc_u >> 16) & 0xFFu) / 255.0f,
            ((lc_u >> 8) & 0xFFu) / 255.0f,  (lc_u & 0xFFu) / 255.0f
        };
        double lx = (double)u32_bits_to_f32(g_hw.xf_mem[lb + 10u]) - ((attn_c == 1u) ? 0.0 : (double)vx);
        double ly = (double)u32_bits_to_f32(g_hw.xf_mem[lb + 11u]) - ((attn_c == 1u) ? 0.0 : (double)vy);
        double lz = (double)u32_bits_to_f32(g_hw.xf_mem[lb + 12u]) - ((attn_c == 1u) ? 0.0 : (double)vz);
        if (!isfinite(lx)) lx = 0.0;
        if (!isfinite(ly)) ly = 0.0;
        if (!isfinite(lz)) lz = 0.0;
        double max_l = fmax(fabs(lx), fmax(fabs(ly), fabs(lz)));
        double ux = 0.0, uy = 0.0, uz = 1.0;
        double dist = 1.0, dist2 = 1.0;
        if (max_l > 1e-12) {
            double sx = lx / max_l, sy = ly / max_l, sz = lz / max_l;
            double snorm = sqrt(sx*sx + sy*sy + sz*sz);
            if (snorm > 1e-12) {
                ux = sx / snorm;
                uy = sy / snorm;
                uz = sz / snorm;
            }
            dist = max_l * snorm;
            dist2 = (dist < 1e150) ? (dist * dist) : 1e300;
        }
        float ndl = (float)((double)vnx*ux + (double)vny*uy + (double)vnz*uz);
        if (!isfinite(ndl)) ndl = 0.0f;

        float att = 1.0f;
        if ((attn_c & 1u) && (attn_c & 2u)) { // Spotlight / Distance attn
            double a0 = (double)u32_bits_to_f32(g_hw.xf_mem[lb + 4u]);
            double a1 = (double)u32_bits_to_f32(g_hw.xf_mem[lb + 5u]);
            double a2 = (double)u32_bits_to_f32(g_hw.xf_mem[lb + 6u]);
            double k0 = (double)u32_bits_to_f32(g_hw.xf_mem[lb + 7u]);
            double k1 = (double)u32_bits_to_f32(g_hw.xf_mem[lb + 8u]);
            double k2 = (double)u32_bits_to_f32(g_hw.xf_mem[lb + 9u]);
            double dx = (double)u32_bits_to_f32(g_hw.xf_mem[lb + 13u]);
            double dy = (double)u32_bits_to_f32(g_hw.xf_mem[lb + 14u]);
            double dz = (double)u32_bits_to_f32(g_hw.xf_mem[lb + 15u]);
            double ca = -(ux*dx + uy*dy + uz*dz);
            double ang = a0 + (a1 != 0.0 ? a1 * ca : 0.0) + (a2 != 0.0 ? a2 * ca * ca : 0.0);
            if (!isfinite(ang) || ang < 0.0) ang = 0.0;
            double den = k0 + (k1 != 0.0 ? k1 * dist : 0.0) + (k2 != 0.0 ? k2 * dist2 : 0.0);
            double att_d = (isfinite(den) && den > 1e-6) ? (ang / den) : (den == 0.0 ? ang : 0.0);
            if (!isfinite(att_d) || att_d < 0.0) att_d = 0.0;
            if (att_d > 1.0) att_d = 1.0;
            att = (float)att_d;
        } else if (attn_c == 1u) { // Specular attenuation (half-angle in lb+13..15)
            double a0 = (double)u32_bits_to_f32(g_hw.xf_mem[lb + 4u]);
            double a1 = (double)u32_bits_to_f32(g_hw.xf_mem[lb + 5u]);
            double a2 = (double)u32_bits_to_f32(g_hw.xf_mem[lb + 6u]);
            double k0 = (double)u32_bits_to_f32(g_hw.xf_mem[lb + 7u]);
            double k1 = (double)u32_bits_to_f32(g_hw.xf_mem[lb + 8u]);
            double k2 = (double)u32_bits_to_f32(g_hw.xf_mem[lb + 9u]);
            double hx = (double)u32_bits_to_f32(g_hw.xf_mem[lb + 13u]);
            double hy = (double)u32_bits_to_f32(g_hw.xf_mem[lb + 14u]);
            double hz = (double)u32_bits_to_f32(g_hw.xf_mem[lb + 15u]);
            double ndh = (double)vnx*hx + (double)vny*hy + (double)vnz*hz;
            if (!isfinite(ndh) || ndh < 0.0) {
                att = 0.0f;
            } else {
                double ang = a0 + a1 * ndh + a2 * ndh * ndh;
                if (!isfinite(ang) || ang < 0.0) ang = 0.0;
                double den = k0 + k1 * ndh + k2 * ndh * ndh;
                double att_d = (isfinite(den) && den > 1e-6) ? (ang / den) : 0.0;
                if (!isfinite(att_d) || att_d < 0.0) att_d = 0.0;
                if (att_d > 1.0) att_d = 1.0;
                att = (float)att_d;
            }
        }
        if (do_c) {
            float d = (attn_c == 1u)
                ? ((dfn_c == 0u || ndl >= 0.0f) ? 1.0f : 0.0f)
                : ((dfn_c == 0u) ? 1.0f : (dfn_c == 1u) ? ndl : (ndl > 0.0f ? ndl : 0.0f));
            float f = d * att;
            if (isfinite(f)) {
                acc_rgb[0] += lc[0] * f; acc_rgb[1] += lc[1] * f; acc_rgb[2] += lc[2] * f;
            }
        }
        if (do_a) {
            float d = (attn_a == 1u)
                ? ((dfn_a == 0u || ndl >= 0.0f) ? 1.0f : 0.0f)
                : ((dfn_a == 0u) ? 1.0f : (dfn_a == 1u) ? ndl : (ndl > 0.0f ? ndl : 0.0f));
            float f = d * ((attn_a & 1u) ? att : 1.0f);
            if (isfinite(f)) acc_a += lc[3] * f;
        }
    }
    for (int i = 0; i < 3; ++i) {
        if (!isfinite(acc_rgb[i]) || acc_rgb[i] < 0.0f) acc_rgb[i] = 0.0f;
        if (acc_rgb[i] > 1.0f) acc_rgb[i] = 1.0f;
    }
    if (!isfinite(acc_a) || acc_a < 0.0f) acc_a = 0.0f;
    if (acc_a > 1.0f) acc_a = 1.0f;

    out_rgba[0] = len_c ? (mat[0] * acc_rgb[0]) : mat[0];
    out_rgba[1] = len_c ? (mat[1] * acc_rgb[1]) : mat[1];
    out_rgba[2] = len_c ? (mat[2] * acc_rgb[2]) : mat[2];
    out_rgba[3] = len_a ? (mat[3] * acc_a)      : mat[3];
}

static float gx_ind_s11(uint32_t v) {
    int32_t s = (int32_t)(v & 0x7FFu);
    if (s & 0x400) s |= ~0x7FF;
    return (float)s;
}

static uint32_t gx_staging_snap_tlut(uint32_t tlut_reg, uint32_t tex_fmt, uint32_t* out_len, uint32_t* out_hash) {
    uint32_t slot = tlut_reg & 0x3FFu;
    uint32_t tmem_off = slot * 512u;
    uint32_t want_len = (tex_fmt == 0x8u) ? 32u : (tex_fmt == 0x9u) ? 512u : 32768u;
    if (tmem_off >= sizeof(g_hw.gx_tmem)) {
        *out_len = 0u; *out_hash = 0u; return 0xFFFFFFFFu;
    }
    if (tmem_off + want_len > sizeof(g_hw.gx_tmem)) {
        want_len = (uint32_t)(sizeof(g_hw.gx_tmem) - tmem_off);
    }
    uint32_t cur_slot_gen = (want_len <= 512u) ? g_hw.gx_tmem_slot_gen[slot] : g_hw.gx_tmem_gen;
    WiiGxTlutSlotCache* sc = &g_hw.gx_tlut_slot_cache[slot];
    if (sc->frame_id == g_hw.gx_staging_frame_id && sc->slot_gen == cur_slot_gen && sc->len == want_len) {
        *out_len = want_len;
        *out_hash = sc->hash;
        return sc->off;
    }

    const uint8_t* src = g_hw.gx_tmem + tmem_off;
    uint32_t h = gx_hash_bytes32(src, want_len);
    *out_len = want_len;
    *out_hash = h;

    WiiGxDrawList* st = &g_hw.gx_staging;
    uint32_t b = (h ^ (want_len * 2654435761u)) & (GX_FRAME_TLUT_BUCKETS - 1u);
    for (uint32_t probe = 0; probe < GX_FRAME_TLUT_BUCKETS; ++probe) {
        int32_t idx = st->tlut_hash_tbl[b];
        if (idx < 0) break;
        const WiiGxTlutRef* r = &st->tlut_refs[idx];
        if (r->hash == h && r->len == want_len &&
            memcmp(st->tlut_arena + r->off, src, want_len) == 0) {
            sc->frame_id = g_hw.gx_staging_frame_id;
            sc->slot_gen = cur_slot_gen;
            sc->len = want_len;
            sc->off = r->off;
            sc->hash = h;
            return r->off;
        }
        b = (b + 1u) & (GX_FRAME_TLUT_BUCKETS - 1u);
    }

    if (st->tlut_used + want_len > st->tlut_cap) {
        uint32_t ncap = st->tlut_cap ? (st->tlut_cap * 2u) : 16384u;
        while (ncap < st->tlut_used + want_len) ncap *= 2u;
        uint8_t* nb = (uint8_t*)realloc(st->tlut_arena, ncap);
        if (!nb) return 0xFFFFFFFFu;
        st->tlut_arena = nb;
        st->tlut_cap = ncap;
    }
    uint32_t off = st->tlut_used;
    memcpy(st->tlut_arena + off, src, want_len);
    st->tlut_used += want_len;
    if (st->tlut_ref_cnt >= st->tlut_ref_cap) {
        uint32_t ncap = st->tlut_ref_cap ? (st->tlut_ref_cap * 2u) : 64u;
        WiiGxTlutRef* nr = (WiiGxTlutRef*)realloc(st->tlut_refs, ncap * sizeof(WiiGxTlutRef));
        if (nr) { st->tlut_refs = nr; st->tlut_ref_cap = ncap; }
    }
    if (st->tlut_ref_cnt < st->tlut_ref_cap) {
        uint32_t new_idx = st->tlut_ref_cnt++;
        st->tlut_refs[new_idx].off = off;
        st->tlut_refs[new_idx].len = want_len;
        st->tlut_refs[new_idx].hash = h;
        if (st->tlut_hash_tbl[b] < 0) st->tlut_hash_tbl[b] = (int32_t)new_idx;
    }
    sc->frame_id = g_hw.gx_staging_frame_id;
    sc->slot_gen = cur_slot_gen;
    sc->len = want_len;
    sc->off = off;
    sc->hash = h;
    return off;
}

static uint32_t gx_staging_prepare_tex(CPUState* cpu, uint32_t img0, uint32_t img3,
                                       uint32_t tlut_fmt, uint32_t tlut_hash,
                                       int preload_slot, uint16_t preload_tmem_odd,
                                       uint32_t* out_len, uint64_t* out_hash) {
    *out_len = 0u;
    *out_hash = 0ULL;
    if (!cpu || img3 == 0u) return 0xFFFFFFFFu;
    uint32_t w = (img0 & 0x3FFu) + 1u;
    uint32_t h = ((img0 >> 10) & 0x3FFu) + 1u;
    uint32_t fmt = (img0 >> 20) & 0xFu;
    if (w > 1024u || h > 1024u) return 0xFFFFFFFFu;
    uint32_t phys = (img3 & 0x0FFFFFFFu) << 5;
    if (phys == 0u) return 0xFFFFFFFFu;
    uint32_t len = gx_tex_byte_size(fmt, w, h);
    if (len == 0u) return 0xFFFFFFFFu;

    WiiGxDrawList* st = &g_hw.gx_staging;
    g_hw.gx_tex_dirty_pending = 0u;
    int is_ci = (fmt == 0x8u || fmt == 0x9u || fmt == 0xAu);
    int use_preload = (preload_slot >= 0 && preload_slot < (int)GX_PRELOAD_CACHE_CAP &&
                       g_hw.gx_tmem_preloads[preload_slot].valid &&
                       g_hw.gx_tmem_preloads[preload_slot].backed);

    if (!use_preload && fmt != 0xEu && !is_ci) {
        uint32_t want_bpp = gx_tex_fmt_bpp_group(fmt);
        int copy_matched = 0;
        for (uint32_t ci = 0; ci < st->copy_phys_cnt; ++ci) {
            if (st->copy_phys_list[ci] == 0u) continue;
            if (!gx_match_copy_rect(st->copy_phys_list[ci], st->copy_w_list[ci], st->copy_h_list[ci],
                                    st->copy_stride_list[ci], st->copy_fmt_list[ci],
                                    phys, w, h, want_bpp, NULL, NULL)) {
                continue;
            }
            uint32_t cphys = st->copy_phys_list[ci];
            int ram_ok = 1;
            if (st->copy_slen_list[ci] != 0u) {
                ram_ok = gx_copy_stamp_ok(cpu, cphys, st->copy_stamp_list[ci], st->copy_slen_list[ci]);
            } else if (st->copy_hlen_list[ci] > 0u && st->copy_gen_list[ci] != g_hw.gx_tex_gen) {
                const uint8_t* ram_src = wii_translate_ptr(cpu, cphys, st->copy_hlen_list[ci]);
                uint64_t chash = ram_src ? gx_sample_hash64(ram_src, st->copy_hlen_list[ci]) : 0ULL;
                ram_ok = (ram_src && chash == st->copy_hash_list[ci]) ? 1 : 0;
            }
            if (!ram_ok) {
                static uint32_t s_mid_copy_ovw_logs = 0u;
                if (s_mid_copy_ovw_logs < 8u) {
                    ++s_mid_copy_ovw_logs;
                    fprintf(stderr, "[DIAG-COPY] mid-frame CPU overwrite phys=0x%08X %ux%u fmt=0x%X\n",
                            cphys, w, h, fmt);
                }
                st->copy_phys_list[ci] = 0u;
                for (int k = 0; k < (int)GX_COPY_CACHE_CAP; ++k) {
                    if (g_hw.gx_copy_cache[k].valid && g_hw.gx_copy_cache[k].phys == cphys) {
                        g_hw.gx_copy_cache[k].valid = 0u;
                    }
                }
                copy_matched = -1;
                break;
            }
            st->copy_gen_list[ci] = g_hw.gx_tex_gen;
            return 0xFFFFFFFFu;
        }
        if (copy_matched == 0) {
            for (int ci = 0; ci < (int)GX_COPY_CACHE_CAP; ++ci) {
                WiiGxCopyTexEntry* ce = &g_hw.gx_copy_cache[ci];
                if (!ce->valid || !ce->gl_tex) continue;
                if (!gx_match_copy_rect(ce->phys, ce->w, ce->h, ce->copy_stride, ce->copy_fmt,
                                        phys, w, h, want_bpp, NULL, NULL)) {
                    continue;
                }
                if (ce->copy_stamp_len != 0u) {
                    if (gx_copy_stamp_ok(cpu, ce->phys, ce->copy_stamp, ce->copy_stamp_len)) {
                        return 0xFFFFFFFFu;
                    }
                    ce->valid = 0u;
                    continue;
                }
                if (ce->src_hlen == 0u) {
                    if (ce->frame_id == g_hw.present_count) return 0xFFFFFFFFu;
                    const uint8_t* ram_src = wii_translate_ptr(cpu, ce->phys, 32u);
                    if (ram_src) {
                        ce->src_hash = gx_sample_hash64(ram_src, 32u);
                        ce->src_hlen = 32u;
                        return 0xFFFFFFFFu;
                    }
                    ce->valid = 0u;
                    continue;
                }
                const uint8_t* ram_src = wii_translate_ptr(cpu, ce->phys, ce->src_hlen);
                uint64_t chash = ram_src ? gx_sample_hash64(ram_src, ce->src_hlen) : 0ULL;
                if (ram_src && chash == ce->src_hash) {
                    return 0xFFFFFFFFu;
                }
                ce->valid = 0u;
            }
        }
    }

    if (use_preload && fmt == 0x6u && g_hw.gx_tmem_preloads[preload_slot].preload_type == 3u) {
        uint32_t ntiles = len / 64u;
        uint16_t odd_slot = preload_tmem_odd ? preload_tmem_odd : g_hw.gx_tmem_preloads[preload_slot].tmem_odd;
        uint32_t even_off = (uint32_t)g_hw.gx_tmem_preloads[preload_slot].tmem_even * 32u;
        uint32_t odd_off  = (uint32_t)odd_slot * 32u;
        if (ntiles > 0u && len <= 4194304u &&
            even_off + ntiles * 32u <= sizeof(g_hw.gx_preload_tmem) &&
            odd_off  + ntiles * 32u <= sizeof(g_hw.gx_preload_tmem)) {
            if (st->tex_snap_used + len > st->tex_snap_cap) {
                uint32_t ncap = st->tex_snap_cap ? (st->tex_snap_cap * 2u) : 65536u;
                while (ncap < st->tex_snap_used + len) ncap *= 2u;
                if (ncap <= 64u * 1024u * 1024u) {
                    uint8_t* nb = (uint8_t*)realloc(st->tex_snap_arena, ncap);
                    if (nb) { st->tex_snap_arena = nb; st->tex_snap_cap = ncap; }
                }
            }
            if (st->tex_snap_used + len <= st->tex_snap_cap) {
                uint32_t off = st->tex_snap_used;
                uint8_t* dst = st->tex_snap_arena + off;
                for (uint32_t ti = 0u; ti < ntiles; ++ti) {
                    memcpy(dst + ti * 64u,        g_hw.gx_preload_tmem + even_off + ti * 32u, 32u);
                    memcpy(dst + ti * 64u + 32u,  g_hw.gx_preload_tmem + odd_off  + ti * 32u, 32u);
                }
                uint64_t thash = gx_sample_hash64(dst, len);
                if (thash == 0ULL) thash = 1ULL;
                *out_hash = thash;
                int cached_slot = gx_tex_cache_find(img3, img0, tlut_fmt, tlut_hash, thash, NULL);
                if (cached_slot >= 0) {
                    g_hw.gx_tex_cache[cached_slot].verified_frame = g_hw.present_count;
                    g_hw.gx_tex_cache[cached_slot].last_used = ++g_hw.gx_tex_lru_tick;
                    return 0xFFFFFFFFu;
                }
                st->tex_snap_used += len;
                ++g_hw.diag_tex_snaps;
                *out_len = len;
                return off;
            }
        }
    }

    const uint8_t* src = NULL;
    if (use_preload) {
        uint32_t even_off = (uint32_t)g_hw.gx_tmem_preloads[preload_slot].tmem_even * 32u;
        if (even_off + len <= sizeof(g_hw.gx_preload_tmem)) {
            src = g_hw.gx_preload_tmem + even_off;
        }
    }
    if (!src) {
        use_preload = 0;
        src = wii_translate_ptr(cpu, phys, len);
    }
    if (!src) return 0xFFFFFFFFu;

    WiiGxFrameTexMemo* memo = NULL;
    if (!use_preload) {
        uint32_t mb = ((phys >> 5) * 2654435761u ^ len * 2246822519u) & (GX_FRAME_TEX_BUCKETS - 1u);
        for (uint32_t probe = 0; probe < 32u; ++probe) {
            WiiGxFrameTexMemo* m = &st->tex_memo[(mb + probe) & (GX_FRAME_TEX_BUCKETS - 1u)];
            if (!m->valid) { memo = m; break; }
            if (m->phys == phys && m->len == len) { memo = m; break; }
        }
    }
    uint64_t thash = 0ULL;
    if (memo && memo->valid && memo->gen == g_hw.gx_tex_gen) {
        thash = memo->hash;
    } else {
        thash = gx_sample_hash64(src, len);
        if (thash == 0ULL) thash = 1ULL;
        if (memo) {
            if (memo->valid && memo->hash != thash) {
                memo->snap_off = 0xFFFFFFFFu;
                memo->snap_len = 0u;
            }
            memo->phys = phys;
            memo->len = len;
            memo->gen = g_hw.gx_tex_gen;
            memo->hash = thash;
            if (!memo->valid) {
                memo->snap_off = 0xFFFFFFFFu;
                memo->snap_len = 0u;
                memo->valid = 1u;
            }
        }
    }
    *out_hash = thash;

    int cached_slot = gx_tex_cache_find(img3, img0, tlut_fmt, tlut_hash, thash, NULL);
    if (cached_slot >= 0) {
        g_hw.gx_tex_cache[cached_slot].verified_frame = g_hw.present_count;
        g_hw.gx_tex_cache[cached_slot].last_used = ++g_hw.gx_tex_lru_tick;
        return 0xFFFFFFFFu;
    }

    if (memo && memo->valid && memo->snap_off != 0xFFFFFFFFu && memo->snap_len == len) {
        *out_len = len;
        return memo->snap_off;
    }
    if (len > 4194304u) {
        return 0xFFFFFFFFu;
    }
    if (st->tex_snap_used + len > st->tex_snap_cap) {
        uint32_t ncap = st->tex_snap_cap ? (st->tex_snap_cap * 2u) : 65536u;
        while (ncap < st->tex_snap_used + len) ncap *= 2u;
        if (ncap > 64u * 1024u * 1024u) {
            return 0xFFFFFFFFu;
        }
        uint8_t* nb = (uint8_t*)realloc(st->tex_snap_arena, ncap);
        if (!nb) return 0xFFFFFFFFu;
        st->tex_snap_arena = nb;
        st->tex_snap_cap = ncap;
    }
    uint32_t off = st->tex_snap_used;
    memcpy(st->tex_snap_arena + off, src, len);
    st->tex_snap_used += len;
    ++g_hw.diag_tex_snaps;
    if (memo && memo->valid) {
        memo->snap_off = off;
        memo->snap_len = len;
    }
    *out_len = len;
    return off;
}

static void gx_queue_draw_call(CPUState* cpu, uint8_t cmd, uint16_t cnt, uint32_t stride) {
    if (cnt == 0u || stride == 0u || !g_hw.gx_vtx_buf) return;
    if (g_hw.gx_staging.count >= 65536u) return;
    uint32_t bp_gen = g_hw.bp_regs[0x00u];
    if (((bp_gen >> 14) & 3u) == 3u) return; // GX_CULL_ALL

    uint8_t prim = cmd & 0xF8u;
    int is_poly = (prim == 0x80u || prim == 0x88u || prim == 0x90u || prim == 0x98u || prim == 0xA0u);
    uint32_t added_idx = 0u;
    if (is_poly) {
        if (prim == 0x80u || prim == 0x88u) added_idx = ((uint32_t)cnt >> 2) * 6u;
        else if (prim == 0x90u) added_idx = ((uint32_t)cnt / 3u) * 3u;
        else added_idx = (cnt >= 3u) ? ((uint32_t)cnt - 2u) * 3u : 0u;
        if (added_idx == 0u) return;
    }

    uint64_t q0 = SDL_GetPerformanceCounter();

    uint8_t fmt = cmd & 7u;
    uint32_t lo = g_hw.cp_regs[0x50u];
    uint32_t hi = g_hw.cp_regs[0x60u];
    uint32_t va = g_hw.cp_regs[0x70u + fmt];
    uint32_t vb = g_hw.cp_regs[0x80u + fmt];
    uint32_t vc = g_hw.cp_regs[0x90u + fmt];
    int bytedeq = (int)((va >> 30) & 1u);
    int nrm_idx3 = (int)(((va >> 31) & 1u) && ((va >> 9) & 1u));

    uint32_t pos_m = (lo >> 9) & 3u, nrm_m = (lo >> 11) & 3u;
    uint32_t col0_m = (lo >> 13) & 3u, col1_m = (lo >> 15) & 3u;
    uint32_t pos_cnt = (va & 1u) ? 3u : 2u, pos_fmt = (va >> 1) & 7u, pos_shft = (va >> 4) & 31u;
    int nrm_nbt = (int)((va >> 9) & 1u);
    uint32_t nrm_fmt = (va >> 10) & 7u;
    uint32_t nrm_shft = (nrm_fmt == 0u || nrm_fmt == 1u) ? 6u : 14u;
    uint32_t nrm_sz = gx_calc_comp_bytes(nrm_m, nrm_nbt ? 9u : 3u, nrm_fmt, 1, nrm_idx3);
    uint32_t col0_fmt = (va >> 14) & 7u, col1_fmt = (va >> 18) & 7u;
    uint32_t tex_cnt[8], tex_fmt[8], tex_shft[8];
    tex_cnt[0] = ((va >> 21) & 1u) ? 2u : 1u; tex_fmt[0] = (va >> 22) & 7u; tex_shft[0] = (va >> 25) & 31u;
    tex_cnt[1] = ((vb >> 0) & 1u) ? 2u : 1u;  tex_fmt[1] = (vb >> 1) & 7u;  tex_shft[1] = (vb >> 4) & 31u;
    tex_cnt[2] = ((vb >> 9) & 1u) ? 2u : 1u;  tex_fmt[2] = (vb >> 10) & 7u; tex_shft[2] = (vb >> 13) & 31u;
    tex_cnt[3] = ((vb >> 18) & 1u) ? 2u : 1u; tex_fmt[3] = (vb >> 19) & 7u; tex_shft[3] = (vb >> 22) & 31u;
    tex_cnt[4] = ((vb >> 27) & 1u) ? 2u : 1u; tex_fmt[4] = (vb >> 28) & 7u; tex_shft[4] = (vc >> 0) & 31u;
    tex_cnt[5] = ((vc >> 5) & 1u) ? 2u : 1u;  tex_fmt[5] = (vc >> 6) & 7u;  tex_shft[5] = (vc >> 9) & 31u;
    tex_cnt[6] = ((vc >> 14) & 1u) ? 2u : 1u; tex_fmt[6] = (vc >> 15) & 7u; tex_shft[6] = (vc >> 18) & 31u;
    tex_cnt[7] = ((vc >> 23) & 1u) ? 2u : 1u; tex_fmt[7] = (vc >> 24) & 7u; tex_shft[7] = (vc >> 27) & 31u;

    uint32_t pos_blen = gx_calc_comp_bytes(1u, pos_cnt, pos_fmt, 0, 0);
    uint32_t one_nrm_blen = gx_calc_comp_bytes(1u, 3u, nrm_fmt, 0, 0);
    uint32_t col0_blen = gx_calc_col_bytes(1u, col0_fmt);
    uint32_t col1_blen = gx_calc_col_bytes(1u, col1_fmt);
    float pos_scale = (pos_fmt == 4u || (pos_fmt <= 1u && !bytedeq)) ? 1.0f : kInvPow2[pos_shft & 31u];
    float nrm_scale = (nrm_fmt == 4u) ? 1.0f : kInvPow2[nrm_shft & 31u];
    uint32_t tex_blen[8];
    float tex_scale[8];
    for (uint32_t t = 0u; t < 8u; ++t) {
        tex_blen[t] = gx_calc_comp_bytes(1u, tex_cnt[t], tex_fmt[t], 0, 0);
        tex_scale[t] = (tex_fmt[t] == 4u || (tex_fmt[t] <= 1u && !bytedeq)) ? 1.0f : kInvPow2[tex_shft[t] & 31u];
    }

    WiiGxArrCache pos_ac, nrm_ac, col0_ac, col1_ac, tex_ac[8];
    gx_prep_arr_cache(cpu, pos_m, 0u, pos_blen, &pos_ac);
    gx_prep_arr_cache(cpu, nrm_m, 1u, one_nrm_blen, &nrm_ac);
    uint32_t nrm_step = (nrm_m == 1u) ? nrm_sz : (nrm_idx3 ? nrm_ac.adv * 3u : nrm_ac.adv);
    gx_prep_arr_cache(cpu, col0_m, 2u, col0_blen, &col0_ac);
    gx_prep_arr_cache(cpu, col1_m, 3u, col1_blen, &col1_ac);
    for (uint32_t t = 0u; t < 8u; ++t) {
        gx_prep_arr_cache(cpu, (hi >> (t * 2u)) & 3u, 4u + t, tex_blen[t], &tex_ac[t]);
    }

    // Determine active TEV/indirect stages, referenced texture maps/coords, and whether COLOR1 is used
    int ntev = (int)(((bp_gen >> 10) & 0xFu) + 1u);
    if (ntev > (int)GX_MAX_TEV_STAGES) ntev = (int)GX_MAX_TEV_STAGES;
    int nind = (int)((bp_gen >> 16) & 7u);
    if (nind > 4) nind = 4;
    uint32_t used_tmaps = 0u;
    uint32_t used_tcoords = 0u;
    int need_col1 = (col1_m != 0u);
    for (int s = 0; s < ntev; ++s) {
        uint32_t ord = g_hw.bp_regs[0x28u + (s >> 1)] >> ((s & 1) ? 12 : 0);
        if ((ord >> 6) & 1u) {
            used_tmaps |= (1u << (ord & 7u));
            used_tcoords |= (1u << ((ord >> 3) & 7u));
        }
        if (((ord >> 7) & 7u) == 1u) need_col1 = 1;
    }
    uint32_t bp_iref = g_hw.bp_regs[0x27u];
    for (int is = 0; is < nind; ++is) {
        uint32_t ir = bp_iref >> (is * 6);
        used_tmaps |= (1u << (ir & 7u));
        used_tcoords |= (1u << ((ir >> 3) & 7u));
    }
    if (!g_hw.gx_shader_ready) { used_tmaps |= 1u; used_tcoords |= 1u; }
    for (uint32_t t = 0; t < 8u; ++t) {
        uint32_t tg = g_hw.xf_mem[0x1040u + t];
        uint32_t gt = (tg >> 4) & 7u;
        if (gt == 3u) need_col1 = 1;
        if (((used_tcoords >> t) & 1u) != 0u && gt == 1u) {
            uint32_t src_tc = (tg >> 12) & 7u;
            used_tcoords |= (1u << src_tc);
        }
    }
    uint32_t read_raw_st = used_tcoords;
    for (uint32_t t = 0; t < 8u; ++t) {
        if (((used_tcoords >> t) & 1u) != 0u) {
            uint32_t tg = g_hw.xf_mem[0x1040u + t];
            uint32_t gt = (tg >> 4) & 7u;
            if (gt == 1u) {
                uint32_t src_tc = (tg >> 12) & 7u;
                read_raw_st |= (1u << src_tc);
            } else {
                uint32_t srcrow = (tg >> 7) & 0x1Fu;
                if (srcrow >= 5u && srcrow <= 12u) read_raw_st |= (1u << (srcrow - 5u));
            }
        }
    }

    // Reserve contiguous vertices & indices in persistent staging arenas
    WiiGxDrawList* st = &g_hw.gx_staging;
    if (st->vtx_used + (uint32_t)cnt > st->vtx_cap) {
        uint32_t ncap = st->vtx_cap ? (st->vtx_cap * 2u) : 4096u;
        while (ncap < st->vtx_used + (uint32_t)cnt) ncap *= 2u;
        WiiGxVertex* nv = (WiiGxVertex*)realloc(st->vtx_arena, (size_t)ncap * sizeof(WiiGxVertex));
        if (!nv) return;
        st->vtx_arena = nv;
        st->vtx_cap = ncap;
    }
    if (added_idx > 0u && st->idx_used + added_idx > st->idx_cap) {
        uint32_t ncap = st->idx_cap ? (st->idx_cap * 2u) : 8192u;
        while (ncap < st->idx_used + added_idx) ncap *= 2u;
        uint32_t* ni = (uint32_t*)realloc(st->idx_arena, (size_t)ncap * sizeof(uint32_t));
        if (!ni) return;
        st->idx_arena = ni;
        st->idx_cap = ncap;
    }
    uint32_t vtx_offset = st->vtx_used;
    WiiGxVertex* verts = st->vtx_arena + vtx_offset;

    uint32_t amb0 = g_hw.xf_mem[0x100Au], amb1 = g_hw.xf_mem[0x100Bu];
    uint32_t mat0 = g_hw.xf_mem[0x100Cu], mat1 = g_hw.xf_mem[0x100Du];
    uint32_t cc0  = g_hw.xf_mem[0x100Eu], cc1  = g_hw.xf_mem[0x100Fu];
    uint32_t ca0  = g_hw.xf_mem[0x1010u], ca1  = g_hw.xf_mem[0x1011u];
    uint32_t bp_nchans = (bp_gen >> 4) & 7u;
    uint32_t xf_nchans = g_hw.xf_mem[0x1009u] & 3u;
    int en_chan0 = !(bp_nchans == 0u && xf_nchans == 0u);
    int en_chan1 = !(bp_nchans < 2u && xf_nchans < 2u);
    int len_c0 = (int)((cc0 >> 1) & 1u), len_a0 = (int)((ca0 >> 1) & 1u);
    int len_c1 = (int)((cc1 >> 1) & 1u), len_a1 = (int)((ca1 >> 1) & 1u);
    float mat0_f[4] = {
        ((mat0 >> 24) & 0xFFu) / 255.0f, ((mat0 >> 16) & 0xFFu) / 255.0f,
        ((mat0 >> 8) & 0xFFu) / 255.0f,  (mat0 & 0xFFu) / 255.0f
    };
    float mat1_f[4] = {
        ((mat1 >> 24) & 0xFFu) / 255.0f, ((mat1 >> 16) & 0xFFu) / 255.0f,
        ((mat1 >> 8) & 0xFFu) / 255.0f,  (mat1 & 0xFFu) / 255.0f
    };

    uint32_t matidx_a = g_hw.cp_regs[0x30u] ? g_hw.cp_regs[0x30u] : g_hw.xf_mem[0x1018u];
    uint32_t matidx_b = g_hw.cp_regs[0x40u] ? g_hw.cp_regs[0x40u] : g_hw.xf_mem[0x1019u];
    uint8_t default_pmtx = (uint8_t)(matidx_a & 0x3Fu);
    int per_vtx_pmtx = (int)(lo & 1u);
    float def_pm[12];
    int def_pm_nz = 0;
    float def_nm[9];
    int def_nm_nz = 0;
    if (!per_vtx_pmtx) {
        uint32_t m = (uint32_t)default_pmtx * 4u;
        if (m + 11u < 0x100u) {
            int pm_finite = 1;
            for (uint32_t k = 0; k < 12u; ++k) {
                def_pm[k] = u32_bits_to_f32(g_hw.xf_mem[m + k]);
                if (!isfinite(def_pm[k])) { pm_finite = 0; break; }
                if (g_hw.xf_mem[m + k] != 0u) def_pm_nz = 1;
            }
            if (!pm_finite) def_pm_nz = 0;
        }
        if (nrm_m) {
            uint32_t nm = 0x0400u + (uint32_t)default_pmtx * 3u;
            if (nm + 8u < 0x0460u) {
                int nm_finite = 1;
                for (uint32_t k = 0; k < 9u; ++k) {
                    def_nm[k] = u32_bits_to_f32(g_hw.xf_mem[nm + k]);
                    if (!isfinite(def_nm[k])) { nm_finite = 0; break; }
                    if (g_hw.xf_mem[nm + k] != 0u) def_nm_nz = 1;
                }
                if (!nm_finite) def_nm_nz = 0;
            }
        }
    }
    int dualtex_en = (int)(g_hw.xf_mem[0x1012u] & 1u);
    uint32_t n_xf_tex = g_hw.xf_mem[0x103Fu] & 0xFu;
    if (n_xf_tex > 8u || n_xf_tex == 0u) n_xf_tex = 8u;

    uint8_t bad_vtx_stack[1024];
    uint8_t* bad_vtx = NULL;
    int has_bad_vtx = 0;

    for (uint32_t vi = 0; vi < cnt; ++vi) {
        const uint8_t* p = g_hw.gx_vtx_buf + vi * stride;
        WiiGxVertex* dst = &verts[vi];
        uint8_t v_pmtx = default_pmtx;
        if (per_vtx_pmtx) {
            v_pmtx = (*p & 0x3Fu);
            p += 1u;
        }
        uint8_t tmtx_idx[8];
        for (uint32_t t = 0; t < 8u; ++t) {
            tmtx_idx[t] = (t < 4u)
                ? (uint8_t)((matidx_a >> (6u + t * 6u)) & 0x3Fu)
                : (uint8_t)((matidx_b >> ((t - 4u) * 6u)) & 0x3Fu);
            if ((lo >> (1u + t)) & 1u) { tmtx_idx[t] = (*p & 0x3Fu); p += 1u; }
        }
        float ox = 0.0f, oy = 0.0f, oz = 0.0f;
        if (pos_m) {
            const uint8_t* ap = gx_fetch_arr_ptr(p, pos_m, &pos_ac, pos_blen);
            p += pos_ac.adv;
            float xyz[3] = { 0.0f, 0.0f, 0.0f };
            if (ap) gx_read_comp_floats_scaled(ap, pos_cnt, pos_fmt, pos_scale, xyz);
            ox = xyz[0]; oy = xyz[1]; oz = xyz[2];
        }
        float vx = ox, vy = oy, vz = oz;
        int vtx_finite = isfinite(ox) && isfinite(oy) && isfinite(oz);
        if (vtx_finite) {
            if (!per_vtx_pmtx) {
                if (def_pm_nz) {
                    vx = def_pm[0]*ox + def_pm[1]*oy + def_pm[2]*oz + def_pm[3];
                    vy = def_pm[4]*ox + def_pm[5]*oy + def_pm[6]*oz + def_pm[7];
                    vz = def_pm[8]*ox + def_pm[9]*oy + def_pm[10]*oz + def_pm[11];
                }
            } else {
                gx_xf_transform_pos(v_pmtx, ox, oy, oz, &vx, &vy, &vz);
            }
            vtx_finite = isfinite(vx) && isfinite(vy) && isfinite(vz);
        }
        if (!vtx_finite) {
            static uint32_t s_nan_vtx_logs = 0u;
            if (s_nan_vtx_logs < 8u) {
                ++s_nan_vtx_logs;
                fprintf(stderr, "[DIAG-NAN #%u] prim=0x%02X cnt=%u vi=%u pos_m=%u fmt=%u pmtx=%u o=(%.3g,%.3g,%.3g) v=(%.3g,%.3g,%.3g)\n",
                        s_nan_vtx_logs, (unsigned)prim, (unsigned)cnt, (unsigned)vi,
                        (unsigned)pos_m, (unsigned)pos_fmt, (unsigned)v_pmtx, ox, oy, oz, vx, vy, vz);
            }
            if (!has_bad_vtx) {
                has_bad_vtx = 1;
                if (cnt <= 1024u) {
                    memset(bad_vtx_stack, 0, cnt);
                    bad_vtx = bad_vtx_stack;
                } else {
                    bad_vtx = (uint8_t*)calloc(cnt, 1u);
                }
            }
            if (bad_vtx) bad_vtx[vi] = 1u;
            ox = 0.0f; oy = 0.0f; oz = 0.0f;
            vx = 0.0f; vy = 0.0f; vz = -1.0f;
        }
        // Always store view-space coordinates so GL_MODELVIEW stays identity and draws can batch!
        dst->x = vx; dst->y = vy; dst->z = vz;

        float onx = 0.0f, ony = 0.0f, onz = 1.0f;
        float vnx = 0.0f, vny = 0.0f, vnz = 1.0f;
        if (nrm_m) {
            const uint8_t* ap = gx_fetch_arr_ptr(p, nrm_m, &nrm_ac, one_nrm_blen);
            p += nrm_step;
            if (ap) {
                float n3[3] = { 0.0f, 0.0f, 1.0f };
                gx_read_comp_floats_scaled(ap, 3u, nrm_fmt, nrm_scale, n3);
                onx = isfinite(n3[0]) ? n3[0] : 0.0f;
                ony = isfinite(n3[1]) ? n3[1] : 0.0f;
                onz = isfinite(n3[2]) ? n3[2] : 1.0f;
                if (!per_vtx_pmtx) {
                    float nx = onx, ny = ony, nz = onz;
                    if (def_nm_nz) {
                        nx = def_nm[0]*onx + def_nm[1]*ony + def_nm[2]*onz;
                        ny = def_nm[3]*onx + def_nm[4]*ony + def_nm[5]*onz;
                        nz = def_nm[6]*onx + def_nm[7]*ony + def_nm[8]*onz;
                    }
                    if (!isfinite(nx) || !isfinite(ny) || !isfinite(nz)) {
                        nx = 0.0f; ny = 0.0f; nz = 1.0f;
                    }
                    float len = sqrtf(nx*nx + ny*ny + nz*nz);
                    if (isfinite(len) && len > 1e-6f) { nx /= len; ny /= len; nz /= len; }
                    vnx = nx; vny = ny; vnz = nz;
                } else {
                    gx_xf_transform_nrm(v_pmtx, onx, ony, onz, &vnx, &vny, &vnz);
                }
            }
        }

        float c0[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
        if (col0_m) {
            const uint8_t* ap = gx_fetch_arr_ptr(p, col0_m, &col0_ac, col0_blen);
            p += col0_ac.adv;
            if (ap) gx_read_color(ap, col0_fmt, c0);
        }
        float c1[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
        if (col1_m) {
            const uint8_t* ap = gx_fetch_arr_ptr(p, col1_m, &col1_ac, col1_blen);
            p += col1_ac.adv;
            if (ap) gx_read_color(ap, col1_fmt, c1);
        }
        float out_c0[4];
        if (!en_chan0) {
            out_c0[0] = 0.0f; out_c0[1] = 0.0f; out_c0[2] = 0.0f; out_c0[3] = 0.0f;
        } else if (!len_c0 && !len_a0) {
            out_c0[0] = (col0_m && (cc0 & 1u)) ? c0[0] : mat0_f[0];
            out_c0[1] = (col0_m && (cc0 & 1u)) ? c0[1] : mat0_f[1];
            out_c0[2] = (col0_m && (cc0 & 1u)) ? c0[2] : mat0_f[2];
            out_c0[3] = (col0_m && (ca0 & 1u)) ? c0[3] : mat0_f[3];
        } else {
            gx_eval_xf_chan(cc0, ca0, amb0, mat0, c0, (col0_m != 0u), vx, vy, vz, vnx, vny, vnz, out_c0);
        }
        dst->r = out_c0[0]; dst->g = out_c0[1]; dst->b = out_c0[2]; dst->a = out_c0[3];
        float out_c1[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
        if (need_col1 && en_chan1) {
            if (!len_c1 && !len_a1) {
                out_c1[0] = (col1_m && (cc1 & 1u)) ? c1[0] : mat1_f[0];
                out_c1[1] = (col1_m && (cc1 & 1u)) ? c1[1] : mat1_f[1];
                out_c1[2] = (col1_m && (cc1 & 1u)) ? c1[2] : mat1_f[2];
                out_c1[3] = (col1_m && (ca1 & 1u)) ? c1[3] : mat1_f[3];
            } else {
                gx_eval_xf_chan(cc1, ca1, amb1, mat1, c1, (col1_m != 0u), vx, vy, vz, vnx, vny, vnz, out_c1);
            }
        }
        dst->r1 = out_c1[0]; dst->g1 = out_c1[1]; dst->b1 = out_c1[2]; dst->a1 = out_c1[3];

        float raw_st[8][2];
        for (uint32_t t = 0; t < 8u; ++t) {
            uint32_t tm = (hi >> (t * 2u)) & 3u;
            raw_st[t][0] = 0.0f; raw_st[t][1] = 0.0f;
            if (!tm) continue;
            if ((read_raw_st >> t) & 1u) {
                const uint8_t* ap = gx_fetch_arr_ptr(p, tm, &tex_ac[t], tex_blen[t]);
                if (ap) gx_read_comp_floats_scaled(ap, tex_cnt[t], tex_fmt[t], tex_scale[t], raw_st[t]);
            }
            p += tex_ac[t].adv;
        }

        uint32_t bump_mask = 0u;
        for (uint32_t t = 0; t < 8u; ++t) {
            if (((used_tcoords >> t) & 1u) == 0u) {
                dst->uv[t][0] = 0.0f; dst->uv[t][1] = 0.0f; dst->uv[t][2] = 1.0f;
                continue;
            }
            uint32_t tm = (hi >> (t * 2u)) & 3u;
            uint32_t tg = g_hw.xf_mem[0x1040u + t];
            uint32_t gentype = (tg >> 4) & 7u;
            uint32_t srcrow = (tg >> 7) & 0x1Fu;
            uint32_t inputform = (tg >> 2) & 1u;
            uint32_t proj = (tg >> 1) & 1u;
            if (!tm && t >= n_xf_tex && srcrow >= 5u && srcrow <= 12u) {
                dst->uv[t][0] = 0.0f; dst->uv[t][1] = 0.0f; dst->uv[t][2] = 1.0f;
                continue;
            }

            if (gentype == 1u) { // GX_TG_BUMP: resolve after all base texcoords are computed
                bump_mask |= (1u << t);
                continue;
            }
            if (gentype == 2u || gentype == 3u) { // GX_TG_SRTG (COLOR0 / COLOR1)
                const float* sc = (gentype == 2u) ? out_c0 : out_c1;
                dst->uv[t][0] = sc[0];
                dst->uv[t][1] = sc[1];
                dst->uv[t][2] = 1.0f;
                continue;
            }
            float in4[4] = { 0.0f, 0.0f, 1.0f, 1.0f };
            if (srcrow == 0u) {
                in4[0] = ox; in4[1] = oy; in4[2] = inputform ? oz : 1.0f; in4[3] = 1.0f;
            } else if (srcrow == 1u) {
                in4[0] = onx; in4[1] = ony; in4[2] = inputform ? onz : 1.0f; in4[3] = 1.0f;
            } else if (srcrow == 2u) {
                in4[0] = c0[0]; in4[1] = c0[1]; in4[2] = c0[2]; in4[3] = c0[3];
            } else if (srcrow >= 5u && srcrow <= 12u) {
                uint32_t si = srcrow - 5u;
                in4[0] = raw_st[si][0];
                in4[1] = raw_st[si][1];
                in4[2] = inputform ? 0.0f : 1.0f;
                in4[3] = 1.0f;
            } else if (tm) {
                in4[0] = raw_st[t][0];
                in4[1] = raw_st[t][1];
            }

            float os = in4[0], ot = in4[1], oq = in4[2];
            uint32_t chk = proj ? 12u : 8u;
            if (tmtx_idx[t] < 60u && ((uint32_t)tmtx_idx[t] * 4u + chk) <= 0x100u) {
                uint32_t m = (uint32_t)tmtx_idx[t] * 4u;
                float tm_f[12];
                int tm_nz = 0, tm_fin = 1;
                for (uint32_t k = 0; k < chk; ++k) {
                    tm_f[k] = u32_bits_to_f32(g_hw.xf_mem[m + k]);
                    if (!isfinite(tm_f[k])) { tm_fin = 0; break; }
                    if (g_hw.xf_mem[m + k] != 0u) tm_nz = 1;
                }
                if (tm_nz && tm_fin) {
                    os = tm_f[0]*in4[0] + tm_f[1]*in4[1] + tm_f[2]*in4[2] + tm_f[3]*in4[3];
                    ot = tm_f[4]*in4[0] + tm_f[5]*in4[1] + tm_f[6]*in4[2] + tm_f[7]*in4[3];
                    if (proj) {
                        oq = tm_f[8]*in4[0] + tm_f[9]*in4[1] + tm_f[10]*in4[2] + tm_f[11]*in4[3];
                    }
                }
            }
            int has_q = (int)proj;
            if (!proj) oq = 1.0f;
            if (dualtex_en) {
                uint32_t dt = g_hw.xf_mem[0x1050u + t];
                if ((dt >> 8) & 1u) {
                    float dlen = sqrtf(os*os + ot*ot + oq*oq);
                    if (isfinite(dlen) && dlen > 1e-6f) { os /= dlen; ot /= dlen; oq /= dlen; }
                }
                uint32_t dt_slot = dt & 0x3Fu;
                uint32_t dm = 0x0500u + dt_slot * 4u;
                if (dt_slot != 61u && dm + 11u < 0x0600u) {
                    float dm_f[12];
                    int dm_nz = 0, dm_fin = 1, dm_q_nz = 0;
                    for (uint32_t k = 0; k < 12u; ++k) {
                        dm_f[k] = u32_bits_to_f32(g_hw.xf_mem[dm + k]);
                        if (!isfinite(dm_f[k])) { dm_fin = 0; break; }
                        if (g_hw.xf_mem[dm + k] != 0u) {
                            dm_nz = 1;
                            if (k >= 8u) dm_q_nz = 1;
                        }
                    }
                    if (dm_nz && dm_fin) {
                        float ds  = dm_f[0]*os + dm_f[1]*ot + dm_f[2]*oq  + dm_f[3];
                        float dt2 = dm_f[4]*os + dm_f[5]*ot + dm_f[6]*oq  + dm_f[7];
                        float dq  = dm_f[8]*os + dm_f[9]*ot + dm_f[10]*oq + dm_f[11];
                        os = ds; ot = dt2;
                        if (dm_q_nz) { oq = dq; has_q = 1; }
                        else { oq = 1.0f; has_q = 0; }
                    }
                }
            }
            if (!isfinite(os)) os = 0.0f;
            if (!isfinite(ot)) ot = 0.0f;
            if (!isfinite(oq)) { oq = 1.0f; has_q = 0; }
            dst->uv[t][0] = os;
            dst->uv[t][1] = ot;
            dst->uv[t][2] = has_q ? oq : 1.0f;
        }
        if (bump_mask != 0u) {
            for (uint32_t t = 0; t < 8u; ++t) {
                if (((bump_mask >> t) & 1u) == 0u) continue;
                uint32_t src_tc = (g_hw.xf_mem[0x1040u + t] >> 12) & 7u;
                if (src_tc != t && ((used_tcoords >> src_tc) & 1u) != 0u) {
                    dst->uv[t][0] = dst->uv[src_tc][0];
                    dst->uv[t][1] = dst->uv[src_tc][1];
                    dst->uv[t][2] = dst->uv[src_tc][2];
                } else {
                    dst->uv[t][0] = raw_st[src_tc][0];
                    dst->uv[t][1] = raw_st[src_tc][1];
                    dst->uv[t][2] = 1.0f;
                }
            }
        }
    }

    uint32_t idx_offset = st->idx_used;
    if (added_idx > 0u) {
        uint32_t* idst = st->idx_arena + idx_offset;
        if (prim == 0x80u || prim == 0x88u) {
            uint32_t nq = (uint32_t)cnt >> 2;
            for (uint32_t q = 0u; q < nq; ++q) {
                uint32_t b = vtx_offset + q * 4u;
                idst[0] = b + 0u; idst[1] = b + 1u; idst[2] = b + 2u;
                idst[3] = b + 0u; idst[4] = b + 2u; idst[5] = b + 3u;
                idst += 6;
            }
        } else if (prim == 0x90u) {
            uint32_t ntr = ((uint32_t)cnt / 3u) * 3u;
            for (uint32_t k = 0u; k < ntr; ++k) idst[k] = vtx_offset + k;
        } else if (prim == 0x98u) {
            uint32_t ntr = (uint32_t)cnt - 2u;
            for (uint32_t k = 0u; k < ntr; ++k) {
                if ((k & 1u) == 0u) {
                    idst[0] = vtx_offset + k;
                    idst[1] = vtx_offset + k + 1u;
                    idst[2] = vtx_offset + k + 2u;
                } else {
                    idst[0] = vtx_offset + k + 1u;
                    idst[1] = vtx_offset + k;
                    idst[2] = vtx_offset + k + 2u;
                }
                idst += 3;
            }
        } else { // 0xA0 GX_TRIANGLE_FAN
            uint32_t ntr = (uint32_t)cnt - 2u;
            for (uint32_t k = 0u; k < ntr; ++k) {
                idst[0] = vtx_offset;
                idst[1] = vtx_offset + k + 1u;
                idst[2] = vtx_offset + k + 2u;
                idst += 3;
            }
        }
        if (has_bad_vtx && bad_vtx) {
            uint32_t* ip = st->idx_arena + idx_offset;
            for (uint32_t k = 0u; k + 2u < added_idx; k += 3u) {
                if (bad_vtx[ip[k] - vtx_offset] || bad_vtx[ip[k + 1u] - vtx_offset] || bad_vtx[ip[k + 2u] - vtx_offset]) {
                    ip[k + 1u] = ip[k];
                    ip[k + 2u] = ip[k];
                }
            }
        }
        st->idx_used += added_idx;
    }
    if (bad_vtx && bad_vtx != bad_vtx_stack) free(bad_vtx);
    st->vtx_used += (uint32_t)cnt;

    if (!g_hw.gx_state_dirty && !g_hw.gx_tex_dirty_pending && st->count > 0u) {
        WiiGxDrawCmd* prev = &st->draws[st->count - 1u];
        if (!prev->is_copy_tex) {
            if (is_poly && prev->use_idx && prev->idx_offset + prev->idx_count == idx_offset) {
                prev->vtx_count += cnt;
                prev->idx_count += added_idx;
                ++g_hw.diag_q_coalesced;
                g_hw.diag_queue_ticks += (SDL_GetPerformanceCounter() - q0);
                return;
            }
            if (!is_poly && !prev->use_idx && prev->prim == prim &&
                (prim == 0xA8u || prim == 0xB8u) &&
                prev->vtx_offset + prev->vtx_count == vtx_offset) {
                prev->vtx_count += cnt;
                ++g_hw.diag_q_coalesced;
                g_hw.diag_queue_ticks += (SDL_GetPerformanceCounter() - q0);
                return;
            }
        }
    }

    if (st->count >= st->cap) {
        uint32_t ncap = st->cap ? (st->cap * 2u) : 64u;
        WiiGxDrawCmd* nd = (WiiGxDrawCmd*)realloc(st->draws, ncap * sizeof(WiiGxDrawCmd));
        if (!nd) return;
        st->draws = nd;
        st->cap = ncap;
    }

    WiiGxDrawCmd* dc = &st->draws[st->count++];
    dc->is_copy_tex = 0u;
    dc->copy_is_z = 0u;
    dc->use_idx = is_poly ? 1u : 0u;
    dc->prim = prim;
    dc->ntev = (uint8_t)ntev;
    dc->nind = (uint8_t)nind;
    dc->vtx_offset = vtx_offset;
    dc->vtx_count = cnt;
    dc->idx_offset = idx_offset;
    dc->idx_count = added_idx;
    dc->has_col0 = col0_m;
    dc->used_tmaps = used_tmaps;
    gx_build_proj(dc->proj);
    dc->bp_gen = bp_gen;
    dc->bp_pe_fmt = (uint8_t)(g_hw.bp_regs[0x43u] & 7u);
    dc->bp_blend = g_hw.bp_regs[0x41u];
    dc->bp_const_alpha = g_hw.bp_regs[0x42u];
    dc->bp_zmode = g_hw.bp_regs[0x40u];
    dc->bp_alphafunc = g_hw.bp_regs[0xF3u];
    dc->bp_iref = bp_iref;
    dc->bp_scissor_tl = g_hw.bp_regs[0x20u];
    dc->bp_scissor_br = g_hw.bp_regs[0x21u];
    dc->bp_scissor_off = g_hw.bp_regs[0x59u];
    dc->bp_linept = (uint16_t)(g_hw.bp_regs[0x22u] & 0xFFFFu);
    dc->bp_ind_scale[0] = g_hw.bp_regs[0x25u];
    dc->bp_ind_scale[1] = g_hw.bp_regs[0x26u];
    {
        float wd = u32_bits_to_f32(g_hw.xf_mem[0x101Au]);
        float ht = u32_bits_to_f32(g_hw.xf_mem[0x101Bu]);
        float zs = u32_bits_to_f32(g_hw.xf_mem[0x101Cu]);
        float xo = u32_bits_to_f32(g_hw.xf_mem[0x101Du]);
        float yo = u32_bits_to_f32(g_hw.xf_mem[0x101Eu]);
        float zo = u32_bits_to_f32(g_hw.xf_mem[0x101Fu]);
        float aw = fabsf(wd) * 2.0f;
        float ah = fabsf(ht) * 2.0f;
        dc->vp_znear = 0.0f;
        dc->vp_zfar  = 1.0f;
        dc->has_vp   = 0u;
        dc->vp_flip  = 0u;
        if (isfinite(wd) && isfinite(ht) && isfinite(xo) && isfinite(yo) &&
            aw > 1.0f && ah > 1.0f && aw <= 1280.0f && ah <= 1280.0f) {
            float off_x = (float)((dc->bp_scissor_off & 0x3FFu) * 2u);
            float off_y = (float)(((dc->bp_scissor_off >> 10) & 0x3FFu) * 2u);
            dc->vp_w = aw;
            dc->vp_h = ah;
            dc->vp_x = (xo - off_x) - fabsf(wd);
            dc->vp_y = (yo - off_y) - fabsf(ht);
            // Eliminate GXSetViewportJitter 0.5-pixel interlaced field vertical bounce on progressive OpenGL
            if (fabsf(dc->vp_x - roundf(dc->vp_x)) < 0.01f &&
                fabsf(dc->vp_w - roundf(dc->vp_w)) < 0.01f &&
                fabsf(dc->vp_h - roundf(dc->vp_h)) < 0.01f) {
                float y_half = dc->vp_y + 0.5f;
                if (fabsf(y_half - roundf(y_half)) < 0.02f) {
                    dc->vp_y = roundf(y_half);
                }
            }
            dc->vp_flip = (uint8_t)(((wd < 0.0f) ? 1 : 0) ^ ((ht > 0.0f) ? 1 : 0));
            if (isfinite(zs) && isfinite(zo) && (fabsf(zs) > 1.0f || fabsf(zo) > 1.0f)) {
                float zf = zo / 16777215.0f;
                float zn = zf - (zs / 16777215.0f);
                if (zn < 0.0f) zn = 0.0f; else if (zn > 1.0f) zn = 1.0f;
                if (zf < 0.0f) zf = 0.0f; else if (zf > 1.0f) zf = 1.0f;
                dc->vp_znear = zn;
                dc->vp_zfar  = zf;
            }
            dc->has_vp = 1u;
            if (wd < 0.0f) { dc->proj[0] = -dc->proj[0]; dc->proj[8] = -dc->proj[8]; dc->proj[12] = -dc->proj[12]; }
            if (ht > 0.0f) { dc->proj[5] = -dc->proj[5]; dc->proj[9] = -dc->proj[9]; dc->proj[13] = -dc->proj[13]; }
        }
    }
    dc->su_written = g_hw.bp_su_written;
    for (int c = 0; c < 8; ++c) {
        dc->su_size[c][0] = (g_hw.bp_regs[0x30u + c * 2] & 0xFFFFu) + 1u;
        dc->su_size[c][1] = (g_hw.bp_regs[0x31u + c * 2] & 0xFFFFu) + 1u;
    }
    dc->tex_no_mips = 0u;
    for (int t = 0; t < 4; ++t) {
        dc->tex_mode0[t] = g_hw.bp_regs[0x80u + t];
        dc->tex_img0[t]  = g_hw.bp_regs[0x88u + t];
        dc->tex_img3[t]  = g_hw.bp_regs[0x94u + t];
        dc->tex_tlut[t]  = g_hw.bp_regs[0x98u + t];
        dc->tex_mode0[4 + t] = g_hw.bp_regs[0xA0u + t];
        dc->tex_img0[4 + t]  = g_hw.bp_regs[0xA8u + t];
        dc->tex_img3[4 + t]  = g_hw.bp_regs[0xB4u + t];
        dc->tex_tlut[4 + t]  = g_hw.bp_regs[0xB8u + t];
    }
    int preload_slot[8] = { -1, -1, -1, -1, -1, -1, -1, -1 };
    uint16_t preload_odd[8] = { 0 };
    for (int t = 0; t < 8; ++t) {
        if ((g_hw.bp_tex_img1_written >> t) & 1u) {
            uint32_t img1 = (t < 4) ? g_hw.bp_regs[0x8Cu + t] : g_hw.bp_regs[0xACu + (t - 4)];
            uint32_t img2 = (t < 4) ? g_hw.bp_regs[0x90u + t] : g_hw.bp_regs[0xB0u + (t - 4)];
            if (((img1 >> 21) & 1u) != 0u) {
                uint16_t tmem_even = (uint16_t)(img1 & 0x7FFFu);
                for (int pi = 0; pi < (int)GX_PRELOAD_CACHE_CAP; ++pi) {
                    if (g_hw.gx_tmem_preloads[pi].valid && g_hw.gx_tmem_preloads[pi].tmem_even == tmem_even) {
                        dc->tex_img3[t] = g_hw.gx_tmem_preloads[pi].img3;
                        preload_slot[t] = pi;
                        preload_odd[t] = (uint16_t)(img2 & 0x7FFFu);
                        break;
                    }
                }
            }
        }
        if ((g_hw.bp_tex_mode1_written >> t) & 1u) {
            uint32_t m1 = (t < 4) ? g_hw.bp_regs[0x84u + t] : g_hw.bp_regs[0xA4u + (t - 4)];
            if (((m1 >> 8) & 0xFFu) == 0u) {
                dc->tex_no_mips |= (uint8_t)(1u << t);
            }
        }
    }
    // Snapshot TLUT palette contents first, then prepare/memoize textures (snapshot only on cache miss)
    for (int t = 0; t < 8; ++t) {
        dc->tex_tlut_off[t] = 0xFFFFFFFFu;
        dc->tex_tlut_len[t] = 0u;
        dc->tex_tlut_hash[t] = 0u;
        dc->tex_snap_off[t] = 0xFFFFFFFFu;
        dc->tex_snap_len[t] = 0u;
        dc->tex_snap_hash[t] = 0ULL;
        if (((used_tmaps >> t) & 1u) == 0u || dc->tex_img3[t] == 0u) continue;
        uint32_t tfmt = (dc->tex_img0[t] >> 20) & 0xFu;
        int is_ci = (tfmt == 0x8u || tfmt == 0x9u || tfmt == 0xAu);
        uint32_t tlut_fmt = is_ci ? ((dc->tex_tlut[t] >> 10) & 3u) : 0u;
        if (is_ci) {
            dc->tex_tlut_off[t] = gx_staging_snap_tlut(dc->tex_tlut[t], tfmt,
                                                       &dc->tex_tlut_len[t], &dc->tex_tlut_hash[t]);
            uint32_t slot = dc->tex_tlut[t] & 0x3FFu;
            g_hw.diag_frame_tlut_mask[slot >> 5] |= (1u << (slot & 31u));
        }
        dc->tex_snap_off[t] = gx_staging_prepare_tex(cpu, dc->tex_img0[t], dc->tex_img3[t],
                                                     tlut_fmt, dc->tex_tlut_hash[t],
                                                     preload_slot[t], preload_odd[t],
                                                     &dc->tex_snap_len[t], &dc->tex_snap_hash[t]);
    }
    for (int s = 0; s < ntev; ++s) {
        dc->tev_c[s] = g_hw.bp_regs[0xC0u + s * 2];
        dc->tev_a[s] = g_hw.bp_regs[0xC1u + s * 2];
        if (nind > 0) dc->ind_cmd[s] = g_hw.bp_regs[0x10u + s];
    }
    if (nind > 0) {
        for (int m = 0; m < 3; ++m) {
            uint32_t ma = g_hw.bp_regs[0x06u + m * 3];
            uint32_t mb = g_hw.bp_regs[0x07u + m * 3];
            uint32_t mc = g_hw.bp_regs[0x08u + m * 3];
            uint32_t sexp = ((ma >> 22) & 3u) | (((mb >> 22) & 3u) << 2) | (((mc >> 22) & 3u) << 4);
            float sc = ldexpf(1.0f, (int)sexp - 27);
            dc->ind_mtx[m][0] = gx_ind_s11(ma);
            dc->ind_mtx[m][1] = gx_ind_s11(mb);
            dc->ind_mtx[m][2] = gx_ind_s11(mc);
            dc->ind_mtx[m][3] = sc;
            dc->ind_mtx[m][4] = gx_ind_s11(ma >> 11);
            dc->ind_mtx[m][5] = gx_ind_s11(mb >> 11);
            dc->ind_mtx[m][6] = gx_ind_s11(mc >> 11);
            dc->ind_mtx[m][7] = 0.0f;
        }
    }
    for (int s = 0; s < 8; ++s) {
        dc->tev_ord[s] = g_hw.bp_regs[0x28u + s];
        dc->tev_ksel[s] = g_hw.bp_regs[0xF6u + s];
    }
    for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 4; ++c) {
            dc->creg[r][c] = (float)g_hw.gx_tev_creg[r][c] / 255.0f;
            dc->kreg[r][c] = (float)g_hw.gx_tev_kreg[r][c] / 255.0f;
        }
    }
    g_hw.gx_state_dirty = 0u;
    g_hw.diag_queue_ticks += (SDL_GetPerformanceCounter() - q0);
}

static void gx_commit_copy_disp(CPUState* cpu, uint32_t copy_val) {
    if ((copy_val & 0x4000u) == 0u) { // EFB -> Texture copy (GXCopyTex)
        if (g_hw.gx_staging.count >= 65536u) return;
        if (g_hw.gx_staging.count >= g_hw.gx_staging.cap) {
            uint32_t ncap = g_hw.gx_staging.cap ? (g_hw.gx_staging.cap * 2u) : 64u;
            WiiGxDrawCmd* nd = (WiiGxDrawCmd*)realloc(g_hw.gx_staging.draws, ncap * sizeof(WiiGxDrawCmd));
            if (!nd) return;
            g_hw.gx_staging.draws = nd;
            g_hw.gx_staging.cap = ncap;
        }
        uint32_t tl = g_hw.bp_regs[0x49u];
        uint32_t wh = g_hw.bp_regs[0x4Au];
        WiiGxDrawCmd* dc = &g_hw.gx_staging.draws[g_hw.gx_staging.count++];
        memset(dc, 0, sizeof(*dc));
        dc->is_copy_tex = 1u;
        dc->bp_pe_fmt = (uint8_t)(g_hw.bp_regs[0x43u] & 7u);
        dc->copy_is_z = (uint8_t)(dc->bp_pe_fmt == 3u);
        dc->copy_phys = (g_hw.bp_regs[0x4Bu] & 0x0FFFFFFFu) << 5;
        dc->copy_stride = (uint16_t)(g_hw.bp_regs[0x4Du] & 0x3FFu);
        g_hw.gx_state_dirty = 1u;
        dc->copy_x = (uint16_t)(tl & 0x3FFu);
        dc->copy_y = (uint16_t)((tl >> 10) & 0x3FFu);
        dc->copy_w = (uint16_t)((wh & 0x3FFu) + 1u);
        dc->copy_h = (uint16_t)(((wh >> 10) & 0x3FFu) + 1u);
        dc->copy_clear = (uint8_t)((copy_val >> 11) & 1u);
        dc->copy_half  = (uint8_t)((copy_val >> 9) & 1u);
        dc->copy_fmt   = (uint8_t)(((copy_val >> 4) & 7u) | (copy_val & 8u));
        dc->copy_intensity = (uint8_t)((copy_val >> 15) & 1u);
        {
            uint16_t out_w = (dc->copy_half && dc->copy_w > 1u) ? (uint16_t)(dc->copy_w >> 1) : dc->copy_w;
            uint16_t out_h = (dc->copy_half && dc->copy_h > 1u) ? (uint16_t)(dc->copy_h >> 1) : dc->copy_h;
            uint32_t bw = 4u, bh = 4u, bpt = 2u;
            gx_copy_fmt_tile_info(dc->copy_fmt, &bw, &bh, &bpt);
            uint32_t nat_stride = ((out_w + bw - 1u) / bw) * bpt;
            uint16_t list_w = out_w;
            if (dc->copy_stride > nat_stride && bpt > 0u) {
                uint32_t aw = ((uint32_t)dc->copy_stride / bpt) * bw;
                if (aw > out_w && aw <= 1024u) list_w = (uint16_t)aw;
            }
            uint32_t copy_bsz = gx_copy_tex_byte_size(dc->copy_fmt, list_w, out_h);
            uint32_t first_row_bytes = nat_stride * 32u;
            uint32_t stamp_span = (dc->copy_stride > nat_stride) ? first_row_bytes : copy_bsz;
            gx_copy_stamp_write(cpu, dc->copy_phys, stamp_span, &dc->copy_stamp, &dc->copy_stamp_len);
            uint32_t hash_len = copy_bsz;
            const uint8_t* csrc = (cpu && dc->copy_phys && hash_len > 0u)
                ? wii_translate_ptr(cpu, dc->copy_phys, hash_len) : NULL;
            if (!csrc && cpu && dc->copy_phys) {
                hash_len = 32u;
                csrc = wii_translate_ptr(cpu, dc->copy_phys, hash_len);
            }
            dc->copy_src_hash = csrc ? gx_sample_hash64(csrc, hash_len) : 0ULL;
            dc->copy_src_hlen = csrc ? hash_len : 0u;
            WiiGxDrawList* st = &g_hw.gx_staging;
            int sub_extended = 0;
            if (dc->copy_stride > nat_stride && dc->copy_stride > 0u && bpt > 0u) {
                uint32_t row_bytes = (uint32_t)dc->copy_stride * 32u;
                uint32_t tile_bytes = bpt * 32u;
                for (uint32_t ci = 0; ci < st->copy_phys_cnt; ++ci) {
                    if (st->copy_phys_list[ci] == 0u || dc->copy_phys <= st->copy_phys_list[ci]) continue;
                    if (st->copy_stride_list[ci] != dc->copy_stride ||
                        st->copy_fmt_list[ci] != dc->copy_fmt ||
                        st->copy_half_list[ci] != dc->copy_half ||
                        st->copy_z_list[ci] != dc->copy_is_z) continue;
                    uint32_t diff_bytes = dc->copy_phys - st->copy_phys_list[ci];
                    if ((diff_bytes % tile_bytes) != 0u) continue;
                    uint32_t tile_y = diff_bytes / row_bytes;
                    uint32_t tile_x = (diff_bytes % row_bytes) / tile_bytes;
                    uint32_t tx = tile_x * bw;
                    uint32_t ty = tile_y * bh;
                    if (tx + out_w <= st->copy_w_list[ci] && ty + out_h <= 1024u) {
                        if (ty + out_h > st->copy_h_list[ci]) {
                            st->copy_h_list[ci] = (uint16_t)(ty + out_h);
                            st->copy_bsz_list[ci] = gx_copy_tex_byte_size(st->copy_fmt_list[ci],
                                                                          st->copy_w_list[ci],
                                                                          st->copy_h_list[ci]);
                        }
                        st->copy_gen_list[ci] = g_hw.gx_tex_gen;
                        sub_extended = 1;
                        break;
                    }
                }
            }
            if (!sub_extended) {
                int seen = 0;
                uint32_t idx = 0u;
                for (uint32_t ci = 0; ci < st->copy_phys_cnt; ++ci) {
                    if (st->copy_phys_list[ci] == dc->copy_phys) {
                        idx = ci;
                        seen = 1;
                        break;
                    }
                }
                if (!seen) {
                    for (uint32_t ci = 0; ci < st->copy_phys_cnt; ++ci) {
                        if (st->copy_phys_list[ci] == 0u) {
                            idx = ci;
                            seen = 1;
                            break;
                        }
                    }
                }
                if (!seen && st->copy_phys_cnt < GX_COPY_CACHE_CAP) {
                    idx = st->copy_phys_cnt++;
                    seen = 1;
                }
                if (seen) {
                    st->copy_phys_list[idx] = dc->copy_phys;
                    st->copy_w_list[idx] = list_w;
                    st->copy_h_list[idx] = out_h;
                    st->copy_bsz_list[idx] = copy_bsz;
                    st->copy_stride_list[idx] = dc->copy_stride;
                    st->copy_fmt_list[idx] = dc->copy_fmt;
                    st->copy_half_list[idx] = dc->copy_half;
                    st->copy_z_list[idx] = dc->copy_is_z;
                    st->copy_gen_list[idx] = g_hw.gx_tex_gen;
                    st->copy_hash_list[idx] = dc->copy_src_hash;
                    st->copy_hlen_list[idx] = dc->copy_src_hlen;
                    st->copy_stamp_list[idx] = dc->copy_stamp;
                    st->copy_slen_list[idx] = dc->copy_stamp_len;
                    uint64_t new_start = (uint64_t)dc->copy_phys;
                    uint64_t new_end = new_start + (uint64_t)(copy_bsz ? copy_bsz : 32u);
                    for (uint32_t cj = 0; cj < st->copy_phys_cnt; ++cj) {
                        if (cj == idx || st->copy_phys_list[cj] == 0u) continue;
                        uint64_t old_start = (uint64_t)st->copy_phys_list[cj];
                        uint64_t old_end = old_start + (uint64_t)(st->copy_bsz_list[cj] ? st->copy_bsz_list[cj] : 32u);
                        if (old_start < new_end && old_end > new_start) {
                            st->copy_phys_list[cj] = 0u;
                        }
                    }
                }
            }
            g_hw.gx_tex_dirty_pending = 0u;
        }
        dc->bp_blend   = g_hw.bp_regs[0x41u];
        dc->bp_zmode   = g_hw.bp_regs[0x40u];
        if (dc->copy_clear) {
            uint32_t ar = g_hw.bp_regs[0x4Fu], gb = g_hw.bp_regs[0x50u];
            uint32_t cz = g_hw.bp_regs[0x51u] & 0xFFFFFFu;
            dc->copy_clear_r = (float)(ar & 0xFFu) / 255.0f;
            dc->copy_clear_g = (float)((gb >> 8) & 0xFFu) / 255.0f;
            dc->copy_clear_b = (float)(gb & 0xFFu) / 255.0f;
            dc->copy_clear_a = (float)((ar >> 8) & 0xFFu) / 255.0f;
            dc->copy_clear_z = (double)cz / 16777215.0;
        }
        return;
    }
    uint32_t copy_tl = g_hw.bp_regs[0x49u];
    uint32_t copy_wh = g_hw.bp_regs[0x4Au];
    uint16_t raw_x = (uint16_t)(copy_tl & 0x3FFu);
    uint16_t raw_y = (uint16_t)((copy_tl >> 10) & 0x3FFu);
    uint16_t raw_w = (uint16_t)((copy_wh & 0x3FFu) + 1u);
    uint16_t raw_h = (uint16_t)(((copy_wh >> 10) & 0x3FFu) + 1u);
    uint16_t efb_w = raw_w;
    uint16_t efb_h = raw_h;
    if (raw_x + raw_w <= 640u && raw_x > 0u) efb_w = (uint16_t)(raw_x + raw_w);
    if (raw_y + raw_h <= 528u && raw_y > 0u) efb_h = (uint16_t)(raw_y + raw_h);
    if (efb_w < 320u || efb_w > 640u) {
        efb_w = (g_hw.gx_present.efb_w >= 320u && g_hw.gx_present.efb_w <= 640u)
            ? g_hw.gx_present.efb_w : 640u;
    }
    if (efb_h < 200u || efb_h > 528u) {
        efb_h = (g_hw.gx_present.efb_h >= 200u && g_hw.gx_present.efb_h <= 528u)
            ? g_hw.gx_present.efb_h : 480u;
    }
    uint16_t disp_x = (raw_x < 640u && raw_w >= 64u && raw_x + raw_w <= 640u) ? raw_x : 0u;
    uint16_t disp_y = (raw_y < 528u && raw_h >= 64u && raw_y + raw_h <= 528u) ? raw_y : 0u;
    uint16_t disp_w = (raw_w >= 64u && disp_x + raw_w <= 640u) ? raw_w : efb_w;
    uint16_t disp_h = (raw_h >= 64u && disp_y + raw_h <= 528u) ? raw_h : efb_h;
    uint8_t want_clear = (uint8_t)((copy_val >> 11) & 1u);
    if (g_hw.gx_staging.count > 0u || want_clear != 0u) {
        g_hw.gx_staging.efb_w = efb_w;
        g_hw.gx_staging.efb_h = efb_h;
        g_hw.gx_staging.disp_x = disp_x;
        g_hw.gx_staging.disp_y = disp_y;
        g_hw.gx_staging.disp_w = disp_w;
        g_hw.gx_staging.disp_h = disp_h;
        // Ping-pong staging and present draw lists so their arenas stay pre-allocated (zero per-frame malloc/free!)
        WiiGxDrawList tmp = g_hw.gx_present;
        g_hw.gx_present = g_hw.gx_staging;
        g_hw.gx_staging = tmp;
        gx_reset_draw_list(&g_hw.gx_staging);
        g_hw.gx_has_present = 1u;
        g_hw.gx_present_dirty = 1u;
        g_hw.gx_staging.do_clear = want_clear;
        if (want_clear) {
            uint32_t ar = g_hw.bp_regs[0x4Fu], gb = g_hw.bp_regs[0x50u];
            uint32_t cz = g_hw.bp_regs[0x51u] & 0xFFFFFFu;
            uint32_t bl = g_hw.bp_regs[0x41u], zm = g_hw.bp_regs[0x40u];
            int have_masks = (bl != 0u || zm != 0u);
            g_hw.gx_staging.clear_r = (float)(ar & 0xFFu) / 255.0f;
            g_hw.gx_staging.clear_g = (float)((gb >> 8) & 0xFFu) / 255.0f;
            g_hw.gx_staging.clear_b = (float)(gb & 0xFFu) / 255.0f;
            g_hw.gx_staging.clear_a = (float)((ar >> 8) & 0xFFu) / 255.0f;
            g_hw.gx_staging.clear_z = (double)cz / 16777215.0;
            g_hw.gx_staging.clear_cmask = (!have_masks || ((bl >> 3) & 1u)) ? 1u : 0u;
            g_hw.gx_staging.clear_amask = (!have_masks || ((bl >> 4) & 1u)) ? 1u : 0u;
            g_hw.gx_staging.clear_zmask = (!have_masks || ((zm >> 4) & 1u)) ? 1u : 0u;
            g_hw.gx_staging.clear_x = disp_x;
            g_hw.gx_staging.clear_y = disp_y;
            g_hw.gx_staging.clear_w = disp_w;
            g_hw.gx_staging.clear_h = disp_h;
        }
    } else {
        gx_reset_draw_list(&g_hw.gx_staging);
    }
    g_hw.gx_staging.efb_w = efb_w;
    g_hw.gx_staging.efb_h = efb_h;
    g_hw.gx_staging.disp_x = disp_x;
    g_hw.gx_staging.disp_y = disp_y;
    g_hw.gx_staging.disp_w = disp_w;
    g_hw.gx_staging.disp_h = disp_h;
    memset(g_hw.diag_frame_tlut_mask, 0, sizeof(g_hw.diag_frame_tlut_mask));

    if (!g_hw.headless && g_hw.window) {
        g_hw.last_copy_disp_tick = SDL_GetPerformanceCounter();
        hw_present_window_gl(cpu, 1);
    }
}

static void gx_fifo_exec_byte(CPUState* cpu, uint8_t v);

static void gx_fifo_exec_span(CPUState* cpu, const uint8_t* data, uint32_t len) {
    uint32_t i = 0u;
    while (i < len) {
        if (g_hw.gx_vtx_need > 0u) {
            uint32_t rem_vtx = g_hw.gx_vtx_need - g_hw.gx_vtx_got;
            uint32_t avail = len - i;
            uint32_t take = (avail < rem_vtx) ? avail : rem_vtx;
            if (g_hw.gx_vtx_got + take <= g_hw.gx_vtx_cap && g_hw.gx_vtx_buf) {
                memcpy(g_hw.gx_vtx_buf + g_hw.gx_vtx_got, data + i, take);
            }
            g_hw.gx_vtx_got += take;
            g_hw.gx_fifo_bytes += take;
            i += take;
            if (g_hw.gx_vtx_got >= g_hw.gx_vtx_need) {
                gx_queue_draw_call(cpu, g_hw.gx_prim_cmd, g_hw.gx_prim_cnt, g_hw.gx_prim_stride);
                g_hw.gx_vtx_need = 0u;
                g_hw.gx_vtx_got = 0u;
            }
            continue;
        }
        if (g_hw.gx_xf_active && g_hw.gx_xf_word_pos == 0u && i + 4u <= len) {
            uint32_t avail_words = (len - i) >> 2;
            uint32_t take_w = (avail_words < g_hw.gx_xf_words_left) ? avail_words : g_hw.gx_xf_words_left;
            for (uint32_t wi = 0; wi < take_w; ++wi) {
                const uint8_t* p = data + i + wi * 4u;
                uint32_t w = ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
                             ((uint32_t)p[2] << 8)  | (uint32_t)p[3];
                if (g_hw.gx_xf_addr < 4352u) {
                    if (g_hw.gx_xf_addr >= 0x101Au && g_hw.gx_xf_addr <= 0x1026u &&
                        g_hw.xf_mem[g_hw.gx_xf_addr] != w) {
                        g_hw.gx_state_dirty = 1u;
                    }
                    g_hw.xf_mem[g_hw.gx_xf_addr] = w;
                    if (g_hw.gx_xf_addr == 0x1018u) g_hw.cp_regs[0x30u] = w;
                    else if (g_hw.gx_xf_addr == 0x1019u) g_hw.cp_regs[0x40u] = w;
                }
                ++g_hw.gx_xf_addr;
            }
            i += take_w * 4u;
            g_hw.gx_fifo_bytes += take_w * 4u;
            g_hw.gx_xf_words_left -= take_w;
            if (g_hw.gx_xf_words_left == 0u) g_hw.gx_xf_active = 0u;
            continue;
        }
        gx_fifo_exec_byte(cpu, data[i++]);
    }
}

static void gx_drain_cp_fifo(CPUState* cpu) {
    if (!cpu || (g_hw.cp_cr & 0x01u) == 0u) return;
    if (g_hw.cp_fifo_base == 0u || g_hw.cp_fifo_end < g_hw.cp_fifo_base) return;
    uint32_t base = g_hw.cp_fifo_base & 0x1FFFFFFFu;
    uint32_t end_excl = (g_hw.cp_fifo_end & 0x1FFFFFFFu) + 32u;
    uint32_t rp = g_hw.cp_fifo_rp & 0x1FFFFFFFu;
    uint32_t wp = g_hw.cp_fifo_wp & 0x1FFFFFFFu;
    if (rp == wp || rp < base || rp >= end_excl || wp < base || wp >= end_excl) return;
    if ((rp & 0x1FFFFFE0u) == (wp & 0x1FFFFFE0u) && wp <= rp) {
        g_hw.cp_fifo_rp = wp;
        return;
    }
    uint32_t guard = 0u;
    while (rp != wp && guard < 2u) {
        ++guard;
        uint32_t chunk_end = (wp > rp) ? wp : end_excl;
        uint32_t len = chunk_end - rp;
        if (len > (16u * 1024u * 1024u)) break;
        const uint8_t* ptr = wii_translate_ptr(cpu, 0x80000000u | rp, len);
        rp = (chunk_end >= end_excl) ? base : chunk_end;
        g_hw.cp_fifo_rp = rp;
        if (ptr) gx_fifo_exec_span(cpu, ptr, len);
    }
}

void wii_gx_fifo_write8(CPUState* cpu, uint8_t v) {
    // Always mirror PI_FIFO writes into the backing ring buffer in guest RAM so any mid-block
    // GP link/unlink transition or multi-buffered GXSetGPFifo handoff sees exact FIFO bytes.
    if (g_hw.pi_fifo_base != 0u) {
        int dl_record = (g_hw.cp_fifo_base != 0u &&
                         ((g_hw.cp_cr & 0x10u) == 0u || g_hw.pi_fifo_base != g_hw.cp_fifo_base));
        uint32_t wrap = g_hw.pi_fifo_wp & 0x20000000u;
        uint32_t phys = g_hw.pi_fifo_wp & 0x1FFFFFFFu;
        uint32_t end_excl = g_hw.pi_fifo_end + 32u;
        if (cpu && g_hw.pi_fifo_end >= g_hw.pi_fifo_base && phys >= g_hw.pi_fifo_base && phys < end_excl) {
            uint8_t* dst = wii_translate_ptr(cpu, 0x80000000u | phys, 1u);
            if (dst) *dst = v;
        }
        ++phys;
        if (g_hw.pi_fifo_end >= g_hw.pi_fifo_base && phys >= end_excl) {
            phys = g_hw.pi_fifo_base;
            wrap = 0x20000000u;
        }
        g_hw.pi_fifo_wp = wrap | (phys & 0x1FFFFFFFu);
        if (dl_record) {
            return;
        }
        if ((g_hw.cp_cr & 0x10u) != 0u && g_hw.pi_fifo_base == g_hw.cp_fifo_base) {
            g_hw.cp_fifo_wp = g_hw.pi_fifo_wp & 0x1FFFFFFFu;
            g_hw.cp_fifo_rp = g_hw.cp_fifo_wp;
        }
    }
    gx_fifo_exec_byte(cpu, v);
}

static void gx_fifo_exec_byte(CPUState* cpu, uint8_t v) {
    g_hw.gx_fifo_bytes += 1;
    if (g_hw.gx_vtx_need > 0u) {
        if (g_hw.gx_vtx_got < g_hw.gx_vtx_cap) {
            g_hw.gx_vtx_buf[g_hw.gx_vtx_got] = v;
        }
        ++g_hw.gx_vtx_got;
        if (g_hw.gx_vtx_got >= g_hw.gx_vtx_need) {
            gx_queue_draw_call(cpu, g_hw.gx_prim_cmd, g_hw.gx_prim_cnt, g_hw.gx_prim_stride);
            g_hw.gx_vtx_need = 0u;
            g_hw.gx_vtx_got = 0u;
        }
        return;
    }
    if (g_hw.gx_xf_active) {
        g_hw.gx_xf_word_buf[g_hw.gx_xf_word_pos++] = v;
        if (g_hw.gx_xf_word_pos >= 4u) {
            uint32_t w = ((uint32_t)g_hw.gx_xf_word_buf[0] << 24) |
                         ((uint32_t)g_hw.gx_xf_word_buf[1] << 16) |
                         ((uint32_t)g_hw.gx_xf_word_buf[2] << 8)  |
                         (uint32_t)g_hw.gx_xf_word_buf[3];
            if (g_hw.gx_xf_addr < 4352u) {
                if (g_hw.gx_xf_addr >= 0x101Au && g_hw.gx_xf_addr <= 0x1026u &&
                    g_hw.xf_mem[g_hw.gx_xf_addr] != w) {
                    g_hw.gx_state_dirty = 1u;
                }
                g_hw.xf_mem[g_hw.gx_xf_addr] = w;
                if (g_hw.gx_xf_addr == 0x1018u) g_hw.cp_regs[0x30u] = w;
                else if (g_hw.gx_xf_addr == 0x1019u) g_hw.cp_regs[0x40u] = w;
            }
            ++g_hw.gx_xf_addr;
            g_hw.gx_xf_word_pos = 0u;
            if (--g_hw.gx_xf_words_left == 0u) {
                g_hw.gx_xf_active = 0u;
            }
        }
        return;
    }
    if (g_hw.gx_fifo_pos < sizeof(g_hw.gx_fifo_buf)) {
        g_hw.gx_fifo_buf[g_hw.gx_fifo_pos++] = v;
    }
    uint8_t cmd = g_hw.gx_fifo_buf[0];
    if (cmd == 0x00u || cmd == 0x48u) { // NOP (0x00) / Invalidate vertex cache (0x48)
        g_hw.gx_fifo_pos = 0;
    } else if (cmd == 0x40u) { // Call Display List: 9 bytes (cmd + u32 addr + u32 len)
        if (g_hw.gx_fifo_pos >= 9u) {
            uint32_t dl_addr = ((uint32_t)g_hw.gx_fifo_buf[1] << 24) |
                               ((uint32_t)g_hw.gx_fifo_buf[2] << 16) |
                               ((uint32_t)g_hw.gx_fifo_buf[3] << 8)  |
                               (uint32_t)g_hw.gx_fifo_buf[4];
            uint32_t dl_len = ((uint32_t)g_hw.gx_fifo_buf[5] << 24) |
                              ((uint32_t)g_hw.gx_fifo_buf[6] << 16) |
                              ((uint32_t)g_hw.gx_fifo_buf[7] << 8)  |
                              (uint32_t)g_hw.gx_fifo_buf[8];
            g_hw.gx_fifo_pos = 0;
            if (cpu && dl_addr && dl_len > 0u && dl_len <= (4u * 1024u * 1024u)) {
                const uint8_t* dl = wii_translate_ptr(cpu, 0x80000000u | (dl_addr & 0x3FFFFFFFu), dl_len);
                if (dl) {
                    if (g_hw.dl_call_count < 8u) {
                        ++g_hw.dl_call_count;
                        fprintf(stderr, "[GX-DL] CallDisplayList #%u addr=0x%08X len=%u\n",
                                g_hw.dl_call_count, dl_addr, dl_len);
                    }
                    gx_fifo_exec_span(cpu, dl, dl_len);
                } else {
                    static uint32_t s_dl_fail_logs = 0u;
                    if (s_dl_fail_logs < 16u) {
                        ++s_dl_fail_logs;
                        fprintf(stderr, "[DIAG-GX] Unmapped CallDisplayList addr=0x%08X len=%u\n",
                                dl_addr, dl_len);
                    }
                }
            }
        }
    } else if ((cmd & 0xF8u) == 0x08u) { // CP register write: 6 bytes
        if (g_hw.gx_fifo_pos >= 6u) {
            uint8_t reg = g_hw.gx_fifo_buf[1];
            uint32_t val = ((uint32_t)g_hw.gx_fifo_buf[2] << 24) |
                           ((uint32_t)g_hw.gx_fifo_buf[3] << 16) |
                           ((uint32_t)g_hw.gx_fifo_buf[4] << 8)  |
                           (uint32_t)g_hw.gx_fifo_buf[5];
            g_hw.cp_regs[reg] = val;
            if (reg == 0x30u) g_hw.xf_mem[0x1018u] = val;
            else if (reg == 0x40u) g_hw.xf_mem[0x1019u] = val;
            g_hw.gx_fifo_pos = 0;
        }
    } else if ((cmd & 0xF8u) == 0x10u) { // XF register block load: 5-byte hdr + (count+1)*4 bytes
        if (g_hw.gx_fifo_pos >= 5u) {
            uint32_t words = ((((uint32_t)g_hw.gx_fifo_buf[1] << 8) | g_hw.gx_fifo_buf[2]) & 0xFFFFu) + 1u;
            uint16_t addr = ((uint16_t)g_hw.gx_fifo_buf[3] << 8) | g_hw.gx_fifo_buf[4];
            g_hw.gx_xf_active = 1u;
            g_hw.gx_xf_addr = addr;
            g_hw.gx_xf_words_left = words;
            g_hw.gx_xf_word_pos = 0u;
            g_hw.gx_fifo_pos = 0;
        }
    } else if ((cmd & 0xF8u) == 0x20u || (cmd & 0xF8u) == 0x28u ||
               (cmd & 0xF8u) == 0x30u || (cmd & 0xF8u) == 0x38u) {
        if (g_hw.gx_fifo_pos >= 5u) {
            uint8_t cmd_hi = cmd & 0xF8u;
            uint16_t idx = ((uint16_t)g_hw.gx_fifo_buf[1] << 8) | g_hw.gx_fifo_buf[2];
            uint16_t info = ((uint16_t)g_hw.gx_fifo_buf[3] << 8) | g_hw.gx_fifo_buf[4];
            uint32_t count = ((uint32_t)(info >> 12) & 0xFu) + 1u;
            uint16_t xf_addr = info & 0x0FFFu;
            uint32_t arr = (cmd_hi == 0x20u) ? 0xCu : (cmd_hi == 0x28u) ? 0xDu : (cmd_hi == 0x30u) ? 0xEu : 0xFu;
            uint32_t base = g_hw.cp_regs[0xA0u + arr];
            uint32_t stride = g_hw.cp_regs[0xB0u + arr] & 0xFFu;
            if (cpu && base && stride > 0u) {
                const uint8_t* src = wii_translate_ptr(cpu, 0x80000000u | ((base + idx * stride) & 0x3FFFFFFFu), count * 4u);
                if (src) {
                    for (uint32_t i = 0; i < count; ++i) {
                        uint32_t w = ((uint32_t)src[i*4+0] << 24) | ((uint32_t)src[i*4+1] << 16) |
                                     ((uint32_t)src[i*4+2] << 8)  | (uint32_t)src[i*4+3];
                        if ((uint32_t)(xf_addr + i) < 4352u) {
                            uint32_t xa = (uint32_t)(xf_addr + i);
                            if (xa >= 0x101Au && xa <= 0x1026u && g_hw.xf_mem[xa] != w) {
                                g_hw.gx_state_dirty = 1u;
                            }
                            g_hw.xf_mem[xa] = w;
                        }
                    }
                }
            }
            g_hw.gx_fifo_pos = 0;
        }
    } else if (cmd == 0x61u) { // BP register write: [0x61, reg, d2, d1, d0]
        if (g_hw.gx_fifo_pos >= 5u) {
            uint8_t reg = g_hw.gx_fifo_buf[1];
            uint32_t raw_val = ((uint32_t)g_hw.gx_fifo_buf[2] << 16) |
                               ((uint32_t)g_hw.gx_fifo_buf[3] << 8) |
                               (uint32_t)g_hw.gx_fifo_buf[4];
            if (reg == 0xFEu) { // BPMEM_BP_MASK: masks bits of the immediately following BP write
                g_hw.bp_mask = raw_val & 0xFFFFFFu;
                g_hw.gx_fifo_pos = 0;
                return;
            }
            uint32_t old_val = g_hw.bp_regs[reg];
            uint32_t val = (old_val & ~g_hw.bp_mask) | (raw_val & g_hw.bp_mask);
            g_hw.bp_mask = 0xFFFFFFu;
            g_hw.bp_regs[reg] = val;
            if (reg >= 0x30u && reg <= 0x3Fu) {
                uint16_t bit = (uint16_t)(1u << (reg - 0x30u));
                if ((g_hw.bp_su_written & bit) == 0u || val != old_val) {
                    g_hw.gx_state_dirty = 1u;
                }
                g_hw.bp_su_written |= bit;
            }
            if ((reg >= 0x8Cu && reg <= 0x8Fu) || (reg >= 0xACu && reg <= 0xAFu)) {
                uint8_t unit = (reg <= 0x8Fu) ? (uint8_t)(reg - 0x8Cu) : (uint8_t)(4u + (reg - 0xACu));
                uint8_t bit = (uint8_t)(1u << unit);
                if ((g_hw.bp_tex_img1_written & bit) == 0u || val != old_val) {
                    g_hw.gx_state_dirty = 1u;
                }
                g_hw.bp_tex_img1_written |= bit;
            }
            if ((reg >= 0x84u && reg <= 0x87u) || (reg >= 0xA4u && reg <= 0xA7u)) {
                uint8_t unit = (reg <= 0x87u) ? (uint8_t)(reg - 0x84u) : (uint8_t)(4u + (reg - 0xA4u));
                uint8_t m1_bit = (uint8_t)(1u << unit);
                if ((g_hw.bp_tex_mode1_written & m1_bit) == 0u || val != old_val) {
                    g_hw.gx_state_dirty = 1u;
                }
                g_hw.bp_tex_mode1_written |= m1_bit;
            }
            if ((reg >= 0x94u && reg <= 0x97u) || (reg >= 0xB4u && reg <= 0xB7u)) {
                uint32_t img_phys = (val & 0x0FFFFFFFu) << 5;
                g_hw.gx_state_dirty = 1u;
                if (img_phys != 0u) {
                    for (uint32_t mi = 0; mi < GX_FRAME_TEX_BUCKETS; ++mi) {
                        if (g_hw.gx_staging.tex_memo[mi].valid && g_hw.gx_staging.tex_memo[mi].phys == img_phys) {
                            g_hw.gx_staging.tex_memo[mi].valid = 0u;
                        }
                    }
                }
            }
            if (reg >= 0xE0u && reg <= 0xE7u) {
                uint32_t idx = (uint32_t)(reg - 0xE0u) >> 1;
                int odd = (reg - 0xE0u) & 1;
                if (val & 0x800000u) { // KONST (K0..K3)
                    uint8_t c_lo = (uint8_t)(val & 0xFFu);
                    uint8_t c_hi = (uint8_t)((val >> 12) & 0xFFu);
                    if (!odd) {
                        if (g_hw.gx_tev_kreg[idx][0] != c_lo || g_hw.gx_tev_kreg[idx][3] != c_hi) g_hw.gx_state_dirty = 1u;
                        g_hw.gx_tev_kreg[idx][0] = c_lo; g_hw.gx_tev_kreg[idx][3] = c_hi;
                    } else {
                        if (g_hw.gx_tev_kreg[idx][2] != c_lo || g_hw.gx_tev_kreg[idx][1] != c_hi) g_hw.gx_state_dirty = 1u;
                        g_hw.gx_tev_kreg[idx][2] = c_lo; g_hw.gx_tev_kreg[idx][1] = c_hi;
                    }
                } else { // TEVREG (C0..C3 signed 11-bit)
                    int32_t c_lo = (int32_t)(val & 0x7FFu);
                    int32_t c_hi = (int32_t)((val >> 12) & 0x7FFu);
                    if (c_lo & 0x400) c_lo |= ~0x7FF;
                    if (c_hi & 0x400) c_hi |= ~0x7FF;
                    if (!odd) {
                        if (g_hw.gx_tev_creg[idx][0] != c_lo || g_hw.gx_tev_creg[idx][3] != c_hi) g_hw.gx_state_dirty = 1u;
                        g_hw.gx_tev_creg[idx][0] = c_lo; g_hw.gx_tev_creg[idx][3] = c_hi;
                    } else {
                        if (g_hw.gx_tev_creg[idx][2] != c_lo || g_hw.gx_tev_creg[idx][1] != c_hi) g_hw.gx_state_dirty = 1u;
                        g_hw.gx_tev_creg[idx][2] = c_lo; g_hw.gx_tev_creg[idx][1] = c_hi;
                    }
                }
            } else if (reg == 0x65u && cpu) { // LOADTLUT1
                uint32_t phys = (g_hw.bp_regs[0x64u] & 0x0FFFFFFFu) << 5;
                uint32_t slot = val & 0x3FFu;
                uint32_t tmem_off = slot * 512u;
                uint32_t cnt = ((val >> 10) & 0x7FFu) * 32u;
                ++g_hw.diag_tlut_loads;
                if (phys && cnt > 0u && tmem_off + cnt <= sizeof(g_hw.gx_tmem)) {
                    const uint8_t* src = wii_translate_ptr(cpu, phys, cnt);
                    if (src) {
                        if (memcmp(g_hw.gx_tmem + tmem_off, src, cnt) != 0) {
                            memcpy(g_hw.gx_tmem + tmem_off, src, cnt);
                            ++g_hw.gx_tmem_gen;
                            uint32_t nslots = (cnt + 511u) >> 9;
                            if (nslots == 0u) nslots = 1u;
                            for (uint32_t s = 0u; s < nslots && (slot + s) < 1024u; ++s) {
                                ++g_hw.gx_tmem_slot_gen[slot + s];
                            }
                            g_hw.gx_state_dirty = 1u;
                            if ((g_hw.diag_frame_tlut_mask[slot >> 5] & (1u << (slot & 31u))) != 0u) {
                                ++g_hw.diag_tlut_overwrites;
                            }
                        }
                    } else {
                        ++g_hw.diag_tex_fails;
                        static uint32_t s_tlut_unmap = 0u;
                        if (s_tlut_unmap < 16u) {
                            ++s_tlut_unmap;
                            fprintf(stderr, "[DIAG-TLUT] Unmapped TLUT phys=0x%08X cnt=%u slot=%u\n", phys, cnt, slot);
                        }
                    }
                } else if (cnt > 0u) {
                    ++g_hw.diag_tex_fails;
                    static uint32_t s_tlut_oob = 0u;
                    if (s_tlut_oob < 16u) {
                        ++s_tlut_oob;
                        fprintf(stderr, "[DIAG-TLUT] Out-of-bounds TLUT phys=0x%08X tmem_off=%u cnt=%u\n", phys, tmem_off, cnt);
                    }
                }
            } else if (reg == 0x63u) { // TX_LOADBLOCK3 (GXPreloadEntireTexture)
                uint16_t tmem_even = (uint16_t)(g_hw.bp_regs[0x61u] & 0x7FFFu);
                uint16_t tmem_odd  = (uint16_t)(g_hw.bp_regs[0x62u] & 0x7FFFu);
                uint32_t load_img3 = g_hw.bp_regs[0x60u] & 0x0FFFFFFFu;
                uint16_t blk_cnt   = (uint16_t)(val & 0x7FFFu);
                uint8_t  ptype     = (uint8_t)((val >> 15) & 3u);
                int pslot = -1;
                for (int pi = 0; pi < (int)GX_PRELOAD_CACHE_CAP; ++pi) {
                    if (g_hw.gx_tmem_preloads[pi].valid && g_hw.gx_tmem_preloads[pi].tmem_even == tmem_even) {
                        pslot = pi;
                        break;
                    }
                }
                if (pslot < 0) {
                    pslot = (int)(g_hw.gx_tmem_preload_wr++ % GX_PRELOAD_CACHE_CAP);
                }
                uint8_t backed = 0u;
                uint32_t load_phys = load_img3 << 5;
                if (cpu && load_phys != 0u && blk_cnt > 0u) {
                    if (ptype == 3u) {
                        uint32_t ram_bytes = (uint32_t)blk_cnt * 64u;
                        uint32_t even_off  = (uint32_t)tmem_even * 32u;
                        uint32_t odd_off   = (uint32_t)tmem_odd  * 32u;
                        const uint8_t* psrc = wii_translate_ptr(cpu, load_phys, ram_bytes);
                        if (psrc &&
                            even_off + (uint32_t)blk_cnt * 32u <= sizeof(g_hw.gx_preload_tmem) &&
                            odd_off  + (uint32_t)blk_cnt * 32u <= sizeof(g_hw.gx_preload_tmem)) {
                            for (uint32_t bi = 0u; bi < blk_cnt; ++bi) {
                                memcpy(g_hw.gx_preload_tmem + even_off + bi * 32u, psrc + bi * 64u,       32u);
                                memcpy(g_hw.gx_preload_tmem + odd_off  + bi * 32u, psrc + bi * 64u + 32u, 32u);
                            }
                            backed = 1u;
                        }
                    } else {
                        uint32_t ram_bytes = (uint32_t)blk_cnt * 32u;
                        uint32_t even_off  = (uint32_t)tmem_even * 32u;
                        const uint8_t* psrc = wii_translate_ptr(cpu, load_phys, ram_bytes);
                        if (psrc && even_off + ram_bytes <= sizeof(g_hw.gx_preload_tmem)) {
                            memcpy(g_hw.gx_preload_tmem + even_off, psrc, ram_bytes);
                            backed = 1u;
                        }
                    }
                }
                g_hw.gx_tmem_preloads[pslot].tmem_even = tmem_even;
                g_hw.gx_tmem_preloads[pslot].tmem_odd = tmem_odd;
                g_hw.gx_tmem_preloads[pslot].blk_cnt = blk_cnt;
                g_hw.gx_tmem_preloads[pslot].img3 = load_img3;
                g_hw.gx_tmem_preloads[pslot].preload_type = ptype;
                g_hw.gx_tmem_preloads[pslot].backed = backed;
                g_hw.gx_tmem_preloads[pslot].valid = 1u;
                g_hw.gx_state_dirty = 1u;
                ++g_hw.diag_bp_tex_invals;
                wii_hw_invalidate_tex_cache();
            } else if (reg == 0x66u) { // TX_INVALTAGS (GXInvalidateTexAll)
                ++g_hw.diag_bp_tex_invals;
                wii_hw_invalidate_tex_cache();
            } else if (reg == 0x45u) {
                g_hw.pe_sr |= 0x0008u; // PE_SR FINISH_INT
            } else if (reg == 0x47u || reg == 0x48u) {
                g_hw.pe_token = (uint16_t)(val & 0xFFFFu);
                g_hw.pe_sr |= 0x0004u; // PE_SR TOKEN_INT
            } else if (reg == 0x52u) {
                gx_commit_copy_disp(cpu, val);
            } else if (reg != 0x46u && reg != 0x64u && val != old_val) {
                g_hw.gx_state_dirty = 1u;
            }
            if (reg == 0x45u || reg == 0x46u || reg == 0x52u) {
                note_gx_draw_call(reg == 0x52u ? "GXCopyDisp" : "GXDrawDone", reg);
            }
            g_hw.gx_fifo_pos = 0;
        }
    } else if ((cmd & 0xC0u) == 0x80u) { // Primitive draw command (GXBegin 0x80..0xBF)
        if (g_hw.gx_fifo_pos >= 3u) {
            uint16_t vtx_cnt = ((uint16_t)g_hw.gx_fifo_buf[1] << 8) | g_hw.gx_fifo_buf[2];
            uint32_t stride = gx_calc_vertex_stride(cmd & 7u);
            uint32_t total = (uint32_t)vtx_cnt * stride;
            g_hw.gx_begin_calls += 1;
            note_gx_draw_call("GXBegin", cmd);
            g_hw.gx_fifo_pos = 0;
            g_hw.gx_prim_cmd = cmd;
            g_hw.gx_prim_cnt = vtx_cnt;
            g_hw.gx_prim_stride = stride;
            if (total > 0u) {
                if (total > g_hw.gx_vtx_cap) {
                    uint8_t* nb = (uint8_t*)realloc(g_hw.gx_vtx_buf, total);
                    if (nb) {
                        g_hw.gx_vtx_buf = nb;
                        g_hw.gx_vtx_cap = total;
                    }
                }
                g_hw.gx_vtx_need = total;
                g_hw.gx_vtx_got = 0u;
            }
        }
    } else {
        static uint32_t s_unk_gx_logs = 0u;
        if (s_unk_gx_logs < 16u) {
            ++s_unk_gx_logs;
            fprintf(stderr, "[DIAG-FIFO] Unknown GX cmd=0x%02X pos=%u fifo_bytes=%llu\n",
                    cmd, g_hw.gx_fifo_pos, (unsigned long long)g_hw.gx_fifo_bytes);
        }
        g_hw.gx_fifo_pos = 0;
    }
}

void wii_gx_fifo_write16(CPUState* cpu, uint16_t v) {
    wii_gx_fifo_write8(cpu, (uint8_t)(v >> 8));
    wii_gx_fifo_write8(cpu, (uint8_t)(v & 0xFFu));
}

void wii_gx_fifo_write32(CPUState* cpu, uint32_t v) {
    uint8_t b[4] = {
        (uint8_t)((v >> 24) & 0xFFu),
        (uint8_t)((v >> 16) & 0xFFu),
        (uint8_t)((v >> 8) & 0xFFu),
        (uint8_t)(v & 0xFFu)
    };
    int dl_record = (g_hw.pi_fifo_base != 0u && g_hw.cp_fifo_base != 0u &&
                     ((g_hw.cp_cr & 0x10u) == 0u || g_hw.pi_fifo_base != g_hw.cp_fifo_base));
    if (dl_record) {
        wii_gx_fifo_write8(cpu, b[0]);
        wii_gx_fifo_write8(cpu, b[1]);
        wii_gx_fifo_write8(cpu, b[2]);
        wii_gx_fifo_write8(cpu, b[3]);
        return;
    }
    if (g_hw.pi_fifo_base != 0u) {
        uint32_t wrap = g_hw.pi_fifo_wp & 0x20000000u;
        uint32_t cur_phys = g_hw.pi_fifo_wp & 0x1FFFFFFFu;
        uint32_t end_excl = g_hw.pi_fifo_end + 32u;
        if (g_hw.pi_fifo_end >= g_hw.pi_fifo_base && cur_phys >= g_hw.pi_fifo_base && cur_phys + 4u <= end_excl) {
            if (cpu) {
                uint8_t* dst = wii_translate_ptr(cpu, 0x80000000u | cur_phys, 4u);
                if (dst) memcpy(dst, b, 4u);
            }
            uint32_t phys = cur_phys + 4u;
            if (phys >= end_excl) {
                phys = g_hw.pi_fifo_base;
                wrap = 0x20000000u;
            }
            g_hw.pi_fifo_wp = wrap | (phys & 0x1FFFFFFFu);
            if ((g_hw.cp_cr & 0x10u) != 0u && g_hw.pi_fifo_base == g_hw.cp_fifo_base) {
                g_hw.cp_fifo_wp = g_hw.pi_fifo_wp & 0x1FFFFFFFu;
                g_hw.cp_fifo_rp = g_hw.cp_fifo_wp;
            }
        } else {
            wii_gx_fifo_write8(cpu, b[0]);
            wii_gx_fifo_write8(cpu, b[1]);
            wii_gx_fifo_write8(cpu, b[2]);
            wii_gx_fifo_write8(cpu, b[3]);
            return;
        }
    }
    gx_fifo_exec_span(cpu, b, 4u);
}

void wii_gx_fifo_write64(CPUState* cpu, uint64_t v) {
    wii_gx_fifo_write32(cpu, (uint32_t)(v >> 32));
    wii_gx_fifo_write32(cpu, (uint32_t)(v & 0xFFFFFFFFu));
}

static uint32_t compute_pi_intsr(void) {
    uint32_t sr = g_hw.pi_intsr;
    if (((g_hw.ipc_ppcctrl & 0x04u) && (g_hw.ipc_ppcctrl & 0x10u)) ||
        ((g_hw.ipc_ppcctrl & 0x02u) && (g_hw.ipc_ppcctrl & 0x20u))) {
        g_hw.ppc_irq_flag |= 0x40000000u; // Level-triggered IRQ_IPC_BROADWAY while Y1/Y2 remain asserted
    }
    if ((g_hw.ppc_irq_flag & g_hw.ppc_irq_mask) != 0u) {
        sr |= (1u << 14); // PI_INT_ACR (Hollywood / IPC)
    }
    for (int di = 0; di < 4; ++di) {
        uint16_t r = g_hw.vi_regs[0x18 + di * 2];
        if ((r & 0x9000u) == 0x9000u) {
            sr |= (1u << 8); // PI_INT_VI
            break;
        }
    }
    if ((g_hw.di_sr & ((g_hw.di_sr & 0x2Au) << 1)) != 0u) {
        sr |= (1u << 2); // PI_INT_DI
    }
    if ((g_hw.pe_sr & 0x0005u) == 0x0005u) {
        sr |= (1u << 9); // PI_INT_PE_TOKEN
    }
    if ((g_hw.pe_sr & 0x000Au) == 0x000Au) {
        sr |= (1u << 10); // PI_INT_PE_FINISH
    }
    if (((g_hw.dsp_csr & 0x0008u) && (g_hw.dsp_csr & 0x0010u)) ||
        ((g_hw.dsp_csr & 0x0020u) && (g_hw.dsp_csr & 0x0040u)) ||
        ((g_hw.dsp_csr & 0x0080u) && (g_hw.dsp_csr & 0x0100u))) {
        sr |= (1u << 6); // PI_INT_DSP
    }
    for (int ch = 0; ch < 3; ++ch) {
        uint32_t c = g_hw.exi_regs[ch][0];
        if (((c & 0x02u) && (c & 0x01u)) ||
            ((c & 0x08u) && (c & 0x04u)) ||
            ((c & 0x0800u) && (c & 0x0400u))) {
            sr |= (1u << 4); // PI_INT_EXI
            break;
        }
    }
    if (((g_hw.si_regs[0x34 >> 2] & 0xC0000000u) == 0xC0000000u) ||
        ((g_hw.si_regs[0x34 >> 2] & 0x0C000000u) == 0x0C000000u)) {
        sr |= (1u << 3); // PI_INT_SI (TCINT or RDSTINT)
    }
    if ((g_hw.ai_ctrl & 0x0Cu) == 0x0Cu) {
        sr |= (1u << 5); // PI_INT_AI
    }
    return sr;
}

int wii_hw_irq_pending(void) {
    return (compute_pi_intsr() & g_hw.pi_intmr) != 0u;
}

static void decode_hollywood_mmio(uint32_t addr, uint32_t* out_block, uint32_t* out_off) {
    uint32_t norm = addr;
    // Hollywood mirrors 0x0D003000..0x0D006FFF to 0x0C003000..0x0C006FFF
    if ((norm & 0xFFFF0000u) == 0xCD000000u && (norm & 0xF000u) >= 0x3000u) {
        norm &= 0xFEFFFFFFu;
    }
    // DI (0x6000), SI (0x6400), EXI (0x6800), AI (0x6C00) share page 0xCC006000 in 0x400 blocks
    if ((norm & 0xFFFFF000u) == 0xCC006000u) {
        *out_block = norm & 0xFFFFFC00u;
        *out_off   = norm & 0x03FFu;
        return;
    }
    *out_block = norm & 0xFFFFF000u;
    *out_off   = norm & 0x0FFFu;
}

static void ipc_pump_replies(CPUState* cpu) {
    if (!cpu) return;
    if ((g_hw.ipc_ppcctrl & 0x04u) != 0u) return; // Wait until PPC clears Y1
    if (g_hw.ipc_reply_rd == g_hw.ipc_reply_wr) return;

    WiiIpcReply r = g_hw.ipc_reply_q[g_hw.ipc_reply_rd % IPC_REPLY_QUEUE_CAP];
    g_hw.ipc_reply_rd += 1u;
    uint32_t r_va = 0x80000000u | (r.req_phys & 0x3FFFFFFFu);
    wii_write32(cpu, r_va + 0x00u, 4u); // IOS_REPLY
    wii_write32(cpu, r_va + 0x04u, (uint32_t)r.result);
    wii_write32(cpu, r_va + 0x08u, r.cmd);
    g_hw.ipc_armmsg = r.req_phys;
    g_hw.ipc_ppcctrl |= 0x04u;         // Set Y1
    g_hw.ppc_irq_flag |= 0x40000000u;  // IRQ_IPC_BROADWAY
}

static void ipc_enqueue_reply(CPUState* cpu, uint32_t req_phys, uint32_t cmd, int32_t result) {
    if ((g_hw.ipc_reply_wr - g_hw.ipc_reply_rd) < IPC_REPLY_QUEUE_CAP) {
        WiiIpcReply* slot = &g_hw.ipc_reply_q[g_hw.ipc_reply_wr % IPC_REPLY_QUEUE_CAP];
        slot->req_phys = req_phys;
        slot->cmd = cmd;
        slot->result = result;
        g_hw.ipc_reply_wr += 1u;
    } else {
        static uint32_t s_ipc_drop_logs = 0u;
        if (s_ipc_drop_logs < 16u) {
            ++s_ipc_drop_logs;
            fprintf(stderr, "[DIAG-IPC] Reply queue FULL (cap=%u), DROPPED cmd=%u req=0x%08X res=%d\n",
                    IPC_REPLY_QUEUE_CAP, cmd, req_phys, result);
        }
    }
    ipc_pump_replies(cpu);
}

static void bt_push_hci_event(const uint8_t* ev, uint16_t len) {
    if (!ev || len == 0 || len > sizeof(g_hw.bt_hci_events[0].data)) return;
    if ((g_hw.bt_ev_wr - g_hw.bt_ev_rd) >= BT_EVT_CAP) return;
    WiiBtPacket* pkt = &g_hw.bt_hci_events[g_hw.bt_ev_wr % BT_EVT_CAP];
    memcpy(pkt->data, ev, len);
    pkt->len = len;
    g_hw.bt_ev_wr += 1u;
}

static void bt_push_cmd_complete(uint16_t opcode, uint8_t status, const uint8_t* extra, uint8_t extra_len) {
    uint8_t ev[264];
    ev[0] = 0x0Eu; // HCI Command Complete
    ev[1] = (uint8_t)(4u + extra_len);
    ev[2] = 0x01u; // Num_HCI_Command_Packets
    ev[3] = (uint8_t)(opcode & 0xFFu);
    ev[4] = (uint8_t)((opcode >> 8) & 0xFFu);
    ev[5] = status;
    if (extra && extra_len > 0) {
        memcpy(ev + 6u, extra, extra_len);
    }
    bt_push_hci_event(ev, (uint16_t)(6u + extra_len));
}

static void bt_push_cmd_status(uint16_t opcode, uint8_t status) {
    uint8_t ev[6];
    ev[0] = 0x0Fu; // HCI Command Status
    ev[1] = 0x04u;
    ev[2] = status;
    ev[3] = 0x01u; // Num_HCI_Command_Packets
    ev[4] = (uint8_t)(opcode & 0xFFu);
    ev[5] = (uint8_t)((opcode >> 8) & 0xFFu);
    bt_push_hci_event(ev, 6u);
}

static void bt_flush_intr_urbs(CPUState* cpu) {
    while (g_hw.bt_intr_rd != g_hw.bt_intr_wr && g_hw.bt_ev_rd != g_hw.bt_ev_wr) {
        WiiBtUrb urb = g_hw.bt_intr_urbs[g_hw.bt_intr_rd % BT_URB_CAP];
        g_hw.bt_intr_rd += 1u;
        WiiBtPacket* pkt = &g_hw.bt_hci_events[g_hw.bt_ev_rd % BT_EVT_CAP];
        g_hw.bt_ev_rd += 1u;
        uint32_t copy_len = (pkt->len < urb.buf_len) ? pkt->len : urb.buf_len;
        if (urb.buf_phys && copy_len > 0) {
            uint8_t* dst = wii_translate_ptr(cpu, 0x80000000u | (urb.buf_phys & 0x3FFFFFFFu), copy_len);
            if (dst) {
                memcpy(dst, pkt->data, copy_len);
            }
        }
        ipc_enqueue_reply(cpu, urb.req_phys, urb.cmd, (int32_t)copy_len);
    }
}

static void bt_push_acl_in(const uint8_t* acl, uint16_t len) {
    if (!acl || len == 0 || len > sizeof(g_hw.bt_acl_in[0].data)) return;
    if ((g_hw.bt_acl_wr - g_hw.bt_acl_rd) >= BT_EVT_CAP) return;
    WiiBtPacket* pkt = &g_hw.bt_acl_in[g_hw.bt_acl_wr % BT_EVT_CAP];
    memcpy(pkt->data, acl, len);
    pkt->len = len;
    g_hw.bt_acl_wr += 1u;
}

static void bt_flush_bulk_urbs(CPUState* cpu) {
    while (g_hw.bt_bulk_rd != g_hw.bt_bulk_wr && g_hw.bt_acl_rd != g_hw.bt_acl_wr) {
        WiiBtUrb urb = g_hw.bt_bulk_urbs[g_hw.bt_bulk_rd % BT_URB_CAP];
        g_hw.bt_bulk_rd += 1u;
        WiiBtPacket* pkt = &g_hw.bt_acl_in[g_hw.bt_acl_rd % BT_EVT_CAP];
        g_hw.bt_acl_rd += 1u;
        uint32_t copy_len = (pkt->len < urb.buf_len) ? pkt->len : urb.buf_len;
        if (urb.buf_phys && copy_len > 0) {
            uint8_t* dst = wii_translate_ptr(cpu, 0x80000000u | (urb.buf_phys & 0x3FFFFFFFu), copy_len);
            if (dst) {
                memcpy(dst, pkt->data, copy_len);
            }
        }
        ipc_enqueue_reply(cpu, urb.req_phys, urb.cmd, (int32_t)copy_len);
    }
}

static void bt_send_acl_l2cap(uint16_t handle, uint16_t cid, const uint8_t* payload, uint16_t plen) {
    uint8_t pkt[264];
    if (!payload || (uint32_t)plen + 8u > sizeof(pkt)) return;
    uint16_t l2_len = plen;
    uint16_t acl_len = (uint16_t)(4u + l2_len);
    pkt[0] = (uint8_t)(handle & 0xFFu);
    pkt[1] = (uint8_t)(0x20u | ((handle >> 8) & 0x0Fu));
    pkt[2] = (uint8_t)(acl_len & 0xFFu);
    pkt[3] = (uint8_t)(acl_len >> 8);
    pkt[4] = (uint8_t)(l2_len & 0xFFu);
    pkt[5] = (uint8_t)(l2_len >> 8);
    pkt[6] = (uint8_t)(cid & 0xFFu);
    pkt[7] = (uint8_t)(cid >> 8);
    memcpy(pkt + 8u, payload, plen);
    if (g_hw.trace && g_hw.bt_log_count < 192u &&
        (cid == 0x0001u || cid == g_hw.bt_hid_ctrl_scid ||
         (cid == g_hw.bt_hid_intr_scid && (plen < 2u || (payload[1] != 0x30u && payload[1] != 0x31u))))) {
        ++g_hw.bt_log_count;
        fprintf(stderr, "[BT] ACL IN  cid=0x%04X len=%u:", cid, plen);
        for (uint16_t i = 0; i < plen && i < 16u; ++i) fprintf(stderr, " %02X", payload[i]);
        fprintf(stderr, "\n");
    }
    bt_push_acl_in(pkt, (uint16_t)(8u + plen));
}

static void bt_send_wiimote_report(CPUState* cpu, uint8_t report_id, const uint8_t* data, uint16_t data_len) {
    if (!g_hw.bt_wiimote_connected || g_hw.bt_hid_intr_scid == 0u) return;
    uint8_t rep[32];
    if ((uint32_t)data_len + 2u > sizeof(rep)) return;
    rep[0] = 0xA1u;
    rep[1] = report_id;
    if (data && data_len > 0u) memcpy(rep + 2u, data, data_len);
    bt_send_acl_l2cap(g_hw.bt_wiimote_handle, g_hw.bt_hid_intr_scid, rep, (uint16_t)(2u + data_len));
    bt_flush_bulk_urbs(cpu);
}

static void bt_send_wiimote_input_report(CPUState* cpu) {
    uint32_t wpad_mask = (g_hw.si_pad_active && g_hw.input_cfg.input_transport != 2)
        ? WII_WPAD_HOME : 0x9F1Fu;
    uint16_t btns = (uint16_t)(g_hw.wpad_buttons[0] & wpad_mask);
    uint8_t buf[22];
    memset(buf, 0, sizeof(buf));
    buf[0] = (uint8_t)(btns & 0xFFu);
    buf[1] = (uint8_t)((btns >> 8) & 0xFFu);
    uint8_t mode = g_hw.bt_report_mode ? g_hw.bt_report_mode : 0x30u;
    uint16_t payload_len = 2u;
    switch (mode) {
        case 0x30u: payload_len = 2u; break;
        case 0x31u:
            buf[2] = 0x80u; buf[3] = 0x80u; buf[4] = 0x9Au;
            payload_len = 5u;
            break;
        case 0x32u: payload_len = 10u; break;
        case 0x33u:
            buf[2] = 0x80u; buf[3] = 0x80u; buf[4] = 0x9Au;
            memset(buf + 5u, 0xFFu, 12u);
            payload_len = 17u;
            break;
        case 0x35u:
            buf[2] = 0x80u; buf[3] = 0x80u; buf[4] = 0x9Au;
            payload_len = 21u;
            break;
        case 0x36u:
            memset(buf + 2u, 0xFFu, 10u);
            payload_len = 21u;
            break;
        case 0x37u:
            buf[2] = 0x80u; buf[3] = 0x80u; buf[4] = 0x9Au;
            memset(buf + 5u, 0xFFu, 10u);
            payload_len = 21u;
            break;
        default:
            mode = 0x30u;
            payload_len = 2u;
            break;
    }
    bt_send_wiimote_report(cpu, mode, buf, payload_len);
}

static void bt_handle_hci_cmd(CPUState* cpu, uint32_t buf_phys, uint32_t buf_len) {
    if (!buf_phys || buf_len < 3u) return;
    const uint8_t* cmd = wii_translate_ptr(cpu, 0x80000000u | (buf_phys & 0x3FFFFFFFu), buf_len);
    if (!cmd) return;

    uint16_t opcode = (uint16_t)cmd[0] | ((uint16_t)cmd[1] << 8);
    uint8_t plen = cmd[2];
    if (g_hw.trace && g_hw.bt_log_count < 128u) {
        ++g_hw.bt_log_count;
        fprintf(stderr, "[BT] HCI cmd opcode=0x%04X plen=%u\n", opcode, plen);
    }

    // Wii Remote #1 BD_ADDR 00:17:AB:11:22:33 in HCI little-endian byte order
    static const uint8_t kWiimoteBdAddr[6] = { 0x33u, 0x22u, 0x11u, 0xABu, 0x17u, 0x00u };

    switch (opcode) {
        case 0x0C03u: // HCI_Reset
            g_hw.bt_ev_rd = g_hw.bt_ev_wr;
            g_hw.bt_acl_rd = g_hw.bt_acl_wr;
            g_hw.bt_wiimote_conn_sent = 0;
            g_hw.bt_wiimote_connected = 0;
            g_hw.bt_wiimote_handle = 0;
            g_hw.bt_hid_ctrl_dcid = 0;
            g_hw.bt_hid_ctrl_scid = 0;
            g_hw.bt_hid_intr_dcid = 0;
            g_hw.bt_hid_intr_scid = 0;
            g_hw.bt_l2cap_next_id = 1u;
            g_hw.bt_report_mode = 0x30u;
            bt_push_cmd_complete(opcode, 0x00u, NULL, 0);
            break;
        case 0x0C0Du: { // HCI_Read_Stored_Link_Key
            uint8_t read_all = (plen >= 7u && buf_len >= 10u) ? cmd[9] : 1u;
            uint8_t match_wiimote = (plen >= 6u && buf_len >= 9u && memcmp(cmd + 3u, kWiimoteBdAddr, 6u) == 0);
            if (read_all || match_wiimote) {
                // Return_Link_Keys_Event (0x15): 1 key for kWiimoteBdAddr (00:17:AB:11:22:33)
                static const uint8_t kLinkKey[16] = {
                    0x4Bu, 0x65u, 0x79u, 0x57u, 0x69u, 0x69u, 0x31u, 0x00u,
                    0x01u, 0x02u, 0x03u, 0x04u, 0x05u, 0x06u, 0x07u, 0x08u
                };
                uint8_t rlk[25];
                rlk[0] = 0x15u; // Return_Link_Keys
                rlk[1] = 23u;   // 1 + 6 + 16
                rlk[2] = 0x01u; // Num_Keys = 1
                memcpy(rlk + 3u, kWiimoteBdAddr, 6u);
                memcpy(rlk + 9u, kLinkKey, 16u);
                bt_push_hci_event(rlk, sizeof(rlk));
                static const uint8_t p[4] = { 0x10u, 0x00u, 0x01u, 0x00u };
                bt_push_cmd_complete(opcode, 0x00u, p, sizeof(p));
            } else {
                static const uint8_t p[4] = { 0x10u, 0x00u, 0x00u, 0x00u };
                bt_push_cmd_complete(opcode, 0x00u, p, sizeof(p));
            }
            break;
        }
        case 0x0C11u: { // HCI_Write_Stored_Link_Key
            uint8_t p[1] = { (plen >= 1u && buf_len >= 4u) ? cmd[3] : 1u };
            bt_push_cmd_complete(opcode, 0x00u, p, 1u);
            break;
        }
        case 0x0C12u: { // HCI_Delete_Stored_Link_Key
            static const uint8_t p[2] = { 0x00u, 0x00u };
            bt_push_cmd_complete(opcode, 0x00u, p, sizeof(p));
            break;
        }
        case 0x0C1Au: // HCI_Write_Scan_Enable
            bt_push_cmd_complete(opcode, 0x00u, NULL, 0);
            if (plen >= 1u && buf_len >= 4u && (cmd[3] & 0x02u) != 0u && !g_hw.bt_wiimote_conn_sent) {
                g_hw.bt_wiimote_conn_sent = 1u;
                uint8_t cr[12] = {
                    0x04u, 0x0Au,
                    kWiimoteBdAddr[0], kWiimoteBdAddr[1], kWiimoteBdAddr[2],
                    kWiimoteBdAddr[3], kWiimoteBdAddr[4], kWiimoteBdAddr[5],
                    0x04u, 0x25u, 0x00u, // Class of Device: Wii Remote (0x002504)
                    0x01u                // Link type: ACL
                };
                bt_push_hci_event(cr, sizeof(cr));
            }
            break;
        case 0x1001u: { // HCI_Read_Local_Version_Information
            static const uint8_t p[8] = { 0x03u, 0xA7u, 0x40u, 0x03u, 0x0Fu, 0x00u, 0x0Eu, 0x22u };
            bt_push_cmd_complete(opcode, 0x00u, p, sizeof(p));
            break;
        }
        case 0x1002u: { // HCI_Read_Local_Supported_Commands
            uint8_t p[64];
            memset(p, 0xFFu, sizeof(p));
            bt_push_cmd_complete(opcode, 0x00u, p, sizeof(p));
            break;
        }
        case 0x1003u: { // HCI_Read_Local_Supported_Features
            static const uint8_t p[8] = { 0xFFu, 0xFEu, 0x8Fu, 0xFEu, 0x9Bu, 0xFFu, 0x79u, 0x83u };
            bt_push_cmd_complete(opcode, 0x00u, p, sizeof(p));
            break;
        }
        case 0x1005u: { // HCI_Read_Buffer_Size
            static const uint8_t p[7] = { 0x53u, 0x01u, 0x40u, 0x0Au, 0x00u, 0x00u, 0x00u };
            bt_push_cmd_complete(opcode, 0x00u, p, sizeof(p));
            break;
        }
        case 0x1009u: { // HCI_Read_BD_ADDR (Nintendo OUI 00:19:1D:01:02:03)
            static const uint8_t p[6] = { 0x03u, 0x02u, 0x01u, 0x1Du, 0x19u, 0x00u };
            bt_push_cmd_complete(opcode, 0x00u, p, sizeof(p));
            break;
        }
        case 0x0C14u: { // HCI_Read_Local_Name
            uint8_t p[248];
            memset(p, 0, sizeof(p));
            snprintf((char*)p, sizeof(p), "Wii");
            bt_push_cmd_complete(opcode, 0x00u, p, sizeof(p));
            break;
        }
        case 0x0C23u: { // HCI_Read_Class_Of_Device
            static const uint8_t p[3] = { 0x04u, 0x02u, 0x00u };
            bt_push_cmd_complete(opcode, 0x00u, p, sizeof(p));
            break;
        }
        case 0x0C25u: { // HCI_Read_Voice_Setting
            static const uint8_t p[2] = { 0x60u, 0x00u };
            bt_push_cmd_complete(opcode, 0x00u, p, sizeof(p));
            break;
        }
        case 0x0C38u: { // HCI_Read_Number_Of_Supported_IAC
            uint8_t p[1] = { 0x01u };
            bt_push_cmd_complete(opcode, 0x00u, p, 1u);
            break;
        }
        case 0x0C39u: { // HCI_Read_Current_IAC_LAP
            static const uint8_t p[4] = { 0x01u, 0x33u, 0x8Bu, 0x9Eu };
            bt_push_cmd_complete(opcode, 0x00u, p, sizeof(p));
            break;
        }
        case 0x0401u: { // HCI_Inquiry
            bt_push_cmd_status(opcode, 0x00u);
            // Report the emulated Wiimote so the game's WPAD discovery can find it:
            // HCI Inquiry Result (event 0x02, param_len 15, num_responses 1)
            static const uint8_t inq_res[] = {
                0x02u, 0x0Fu, 0x01u,
                0x33u, 0x22u, 0x11u, 0xABu, 0x17u, 0x00u,
                0x01u,
                0x00u, 0x00u,
                0x04u, 0x25u, 0x00u,
                0x00u, 0x00u
            };
            bt_push_hci_event(inq_res, sizeof(inq_res));
            static const uint8_t inq_done[3] = { 0x01u, 0x01u, 0x00u };
            bt_push_hci_event(inq_done, sizeof(inq_done));
            break;
        }
        case 0x0405u:   // HCI_Create_Connection
        case 0x0409u: { // HCI_Accept_Connection_Request
            bt_push_cmd_status(opcode, 0x00u);
            uint8_t cc[13] = { 0x03u, 0x0Bu, 0x00u, 0x01u, 0x00u,
                               kWiimoteBdAddr[0], kWiimoteBdAddr[1], kWiimoteBdAddr[2],
                               kWiimoteBdAddr[3], kWiimoteBdAddr[4], kWiimoteBdAddr[5],
                               0x01u, 0x00u };
            if (plen >= 6u && buf_len >= 9u) {
                memcpy(cc + 5u, cmd + 3u, 6u);
            }
            g_hw.bt_wiimote_connected = 1u;
            g_hw.bt_wiimote_handle = 0x0001u;
            if (g_hw.trace && g_hw.bt_log_count < 128u) {
                ++g_hw.bt_log_count;
                fprintf(stderr, "[BT] 0x%04X role=%u\n", opcode, (plen >= 7u && buf_len >= 10u) ? cmd[9] : 0u);
            }
            bt_push_hci_event(cc, sizeof(cc));
            // Our side's channel IDs for the HID channels; wait until HCI link setup (0x0C37) completes:
            g_hw.bt_hid_ctrl_dcid = 0x0040u;
            g_hw.bt_hid_intr_dcid = 0x0041u;
            g_hw.bt_l2cap_phase = 0u;
            g_hw.bt_l2cap_defer = 0u;
            break;
        }
        case 0x0406u: { // HCI_Disconnect
            bt_push_cmd_status(opcode, 0x00u);
            if (g_hw.trace && g_hw.bt_log_count < 192u) {
                ++g_hw.bt_log_count;
                fprintf(stderr, "[BT] Disconnect reason=0x%02X frame=%llu lr=0x%08X\n",
                        (plen >= 3u && buf_len >= 6u) ? cmd[5] : 0u,
                        (unsigned long long)g_hw.frame_count, cpu ? cpu->lr : 0u);
            }
            uint8_t dc[6] = { 0x05u, 0x04u, 0x00u, 0x01u, 0x00u, 0x16u };
            if (plen >= 2u && buf_len >= 5u) {
                dc[3] = cmd[3];
                dc[4] = cmd[4];
            }
            g_hw.bt_wiimote_connected = 0;
            g_hw.bt_wiimote_conn_sent = 0;
            g_hw.bt_hid_ctrl_scid = 0;
            g_hw.bt_hid_intr_scid = 0;
            bt_push_hci_event(dc, sizeof(dc));
            break;
        }
        case 0x040Bu:   // HCI_Link_Key_Request_Reply
        case 0x040Cu: { // HCI_Link_Key_Request_Negative_Reply
            uint8_t bd[6];
            memcpy(bd, kWiimoteBdAddr, 6u);
            if (plen >= 6u && buf_len >= 9u) memcpy(bd, cmd + 3u, 6u);
            bt_push_cmd_complete(opcode, 0x00u, bd, 6u);
            break;
        }
        case 0x0411u: { // HCI_Authentication_Requested
            bt_push_cmd_status(opcode, 0x00u);
            uint8_t ev[5] = { 0x06u, 0x03u, 0x00u, 0x01u, 0x00u };
            if (plen >= 2u && buf_len >= 5u) { ev[3] = cmd[3]; ev[4] = cmd[4]; }
            bt_push_hci_event(ev, sizeof(ev));
            break;
        }
        case 0x0419u: { // HCI_Remote_Name_Request
            bt_push_cmd_status(opcode, 0x00u);
            uint8_t ev[257];
            memset(ev, 0, sizeof(ev));
            ev[0] = 0x07u; ev[1] = 255u; ev[2] = 0x00u;
            memcpy(ev + 3u, (plen >= 6u && buf_len >= 9u) ? (cmd + 3u) : kWiimoteBdAddr, 6u);
            snprintf((char*)(ev + 9u), 248u, "Nintendo RVL-CNT-01");
            bt_push_hci_event(ev, sizeof(ev));
            break;
        }
        case 0x041Bu: { // HCI_Read_Remote_Supported_Features
            bt_push_cmd_status(opcode, 0x00u);
            uint8_t ev[13] = { 0x0Bu, 0x0Bu, 0x00u, 0x01u, 0x00u,
                               0xBCu, 0x02u, 0x04u, 0x38u, 0x08u, 0x00u, 0x00u, 0x00u };
            if (plen >= 2u && buf_len >= 5u) { ev[3] = cmd[3]; ev[4] = cmd[4]; }
            bt_push_hci_event(ev, sizeof(ev));
            break;
        }
        case 0x041Du: { // HCI_Read_Remote_Version_Information
            bt_push_cmd_status(opcode, 0x00u);
            uint8_t ev[10] = { 0x0Cu, 0x08u, 0x00u, 0x01u, 0x00u, 0x02u, 0x0Fu, 0x00u, 0x00u, 0x03u };
            if (plen >= 2u && buf_len >= 5u) { ev[3] = cmd[3]; ev[4] = cmd[4]; }
            bt_push_hci_event(ev, sizeof(ev));
            break;
        }
        case 0x041Fu: { // HCI_Read_Clock_Offset
            bt_push_cmd_status(opcode, 0x00u);
            uint8_t ev[7] = { 0x1Cu, 0x05u, 0x00u, 0x01u, 0x00u, 0x00u, 0x00u };
            if (plen >= 2u && buf_len >= 5u) { ev[3] = cmd[3]; ev[4] = cmd[4]; }
            bt_push_hci_event(ev, sizeof(ev));
            break;
        }
        case 0x0809u: { // HCI_Role_Discovery
            uint8_t p[3] = { 0x01u, 0x00u, 0x00u }; // handle, role=Master
            if (plen >= 2u && buf_len >= 5u) { p[0] = cmd[3]; p[1] = cmd[4]; }
            bt_push_cmd_complete(opcode, 0x00u, p, sizeof(p));
            break;
        }
        case 0x080Bu: { // HCI_Switch_Role
            bt_push_cmd_status(opcode, 0x00u);
            uint8_t ev[10] = { 0x12u, 0x08u, 0x00u,
                               kWiimoteBdAddr[0], kWiimoteBdAddr[1], kWiimoteBdAddr[2],
                               kWiimoteBdAddr[3], kWiimoteBdAddr[4], kWiimoteBdAddr[5],
                               0x00u };
            if (plen >= 7u && buf_len >= 10u) {
                memcpy(ev + 3u, cmd + 3u, 6u);
                ev[9] = cmd[9];
            }
            bt_push_hci_event(ev, sizeof(ev));
            break;
        }
        case 0x040Fu: { // HCI_Change_Connection_Packet_Type
            bt_push_cmd_status(opcode, 0x00u);
            uint8_t ev[7] = { 0x1Du, 0x05u, 0x00u, 0x01u, 0x00u, 0x18u, 0xCCu };
            if (plen >= 4u && buf_len >= 7u) {
                ev[3] = cmd[3]; ev[4] = cmd[4];
                ev[5] = cmd[5]; ev[6] = cmd[6];
            }
            bt_push_hci_event(ev, sizeof(ev));
            break;
        }
        case 0x0C37u: { // HCI_Write_Link_Supervision_Timeout
            uint8_t p[2] = { 0x01u, 0x00u };
            if (plen >= 2u && buf_len >= 5u) { p[0] = cmd[3]; p[1] = cmd[4]; }
            bt_push_cmd_complete(opcode, 0x00u, p, sizeof(p));
            if (g_hw.bt_wiimote_connected && g_hw.bt_l2cap_phase == 0u && g_hw.bt_l2cap_defer == 0u) {
                g_hw.bt_l2cap_defer = 2u; // Start HID Control/Interrupt L2CAP after link setup completes
            }
            break;
        }
        case 0x080Du: { // HCI_Write_Link_Policy_Settings
            uint8_t p[2] = { 0x01u, 0x00u };
            if (plen >= 2u && buf_len >= 5u) { p[0] = cmd[3]; p[1] = cmd[4]; }
            bt_push_cmd_complete(opcode, 0x00u, p, sizeof(p));
            break;
        }
        case 0xFC4Cu: // Broadcom vendor-specific patch RAM write
        case 0xFC4Eu: // Broadcom vendor-specific patch launch
        case 0xFC4Fu: // Broadcom vendor-specific patch mode control
            bt_push_cmd_complete(opcode, 0x00u, NULL, 0);
            break;
        default:
            bt_push_cmd_complete(opcode, 0x00u, NULL, 0);
            break;
    }
    bt_flush_intr_urbs(cpu);
}

static uint8_t wiimote_eeprom_read_u8(uint32_t addr) {
    // Wii Remote EEPROM calibration & user-area blocks with Nintendo (sum + 0x55) & 0xFF checksums
    static uint8_t eeprom[0x1800];
    static int inited = 0;
    if (!inited) {
        memset(eeprom, 0, sizeof(eeprom));
        // IR calibration blocks [0x0000..0x000A] and [0x000B..0x0015]
        eeprom[0x000Au] = 0x55u;
        eeprom[0x0015u] = 0x55u;
        // Accelerometer zero-g (0x80) and +1g (0x9A) blocks at 0x0016..0x001F and mirror 0x0020..0x0029
        static const uint8_t kAccelCal[9] = { 0x80u, 0x80u, 0x80u, 0x00u, 0x9Au, 0x9Au, 0x9Au, 0x00u, 0x00u };
        memcpy(&eeprom[0x0016u], kAccelCal, sizeof(kAccelCal));
        memcpy(&eeprom[0x0020u], kAccelCal, sizeof(kAccelCal));
        uint8_t acc_sum = 0x55u;
        for (int i = 0; i < 9; ++i) acc_sum = (uint8_t)(acc_sum + kAccelCal[i]);
        eeprom[0x001Fu] = acc_sum;
        eeprom[0x0029u] = acc_sum;
        // WPAD 0x002A..0x0061 user/calibration block (47 payload bytes + checksum at offset +47 = 0x0059)
        // and mirror block 0x0062..0x0099 (checksum at offset +47 = 0x0091)
        eeprom[0x0059u] = 0x55u;
        eeprom[0x0091u] = 0x55u;
        inited = 1;
    }
    return (addr < sizeof(eeprom)) ? eeprom[addr] : 0x00u;
}

static void bt_handle_acl_out(CPUState* cpu, uint32_t buf_phys, uint32_t buf_len) {
    if (!buf_phys || buf_len < 8u) return;
    const uint8_t* acl = wii_translate_ptr(cpu, 0x80000000u | (buf_phys & 0x3FFFFFFFu), buf_len);
    if (!acl) return;

    uint16_t handle_flags = (uint16_t)acl[0] | ((uint16_t)acl[1] << 8);
    uint16_t hci_h = handle_flags & 0x0FFFu;
    uint16_t cid = (uint16_t)acl[6] | ((uint16_t)acl[7] << 8);
    uint8_t nocp[7] = {
        0x13u, 0x05u, 0x01u,
        (uint8_t)(hci_h & 0xFFu), (uint8_t)((hci_h >> 8) & 0x0Fu),
        0x01u, 0x00u
    };
    bt_push_hci_event(nocp, sizeof(nocp));
    bt_flush_intr_urbs(cpu);
    if (g_hw.trace && g_hw.bt_log_count < 192u) {
        ++g_hw.bt_log_count;
        fprintf(stderr, "[BT] ACL OUT cid=0x%04X len=%u:", cid, buf_len);
        for (uint32_t i = 8u; i < buf_len && i < 24u; ++i) fprintf(stderr, " %02X", acl[i]);
        fprintf(stderr, "\n");
    }
    if (cid == 0x0001u && buf_len >= 12u) { // L2CAP Signaling
        uint8_t sig_code = acl[8];
        uint8_t sig_id = acl[9];
        if (sig_code == 0x03u && buf_len >= 20u && g_hw.bt_l2cap_phase >= 1u && g_hw.bt_l2cap_phase <= 3u) {
            // L2CAP_CONN_RSP for our remote-initiated channel request:
            // [dcid (responder/peer, 2B), scid (initiator/us, 2B), result (2B), status (2B)]
            uint16_t peer_cid = (uint16_t)acl[12] | ((uint16_t)acl[13] << 8);
            uint16_t our_cid  = (uint16_t)acl[14] | ((uint16_t)acl[15] << 8);
            uint16_t result   = (uint16_t)acl[16] | ((uint16_t)acl[17] << 8);
            if (result == 0u) {
                uint8_t cfg[12] = {
                    0x04u, g_hw.bt_l2cap_next_id++, 8u, 0u, // L2CAP_CFG_REQ
                    (uint8_t)(peer_cid & 0xFFu), (uint8_t)(peer_cid >> 8),
                    0u, 0u,
                    0x01u, 0x02u, 0x40u, 0x00u // MTU option, len 2, 64
                };
                if (g_hw.bt_l2cap_phase == 1u && our_cid == 0x0040u) {
                    g_hw.bt_hid_ctrl_scid = peer_cid;
                    g_hw.bt_l2cap_phase = 2u;
                    bt_send_acl_l2cap(hci_h, 0x0001u, cfg, sizeof(cfg));
                } else if (g_hw.bt_l2cap_phase == 3u && our_cid == 0x0041u) {
                    g_hw.bt_hid_intr_scid = peer_cid;
                    g_hw.bt_l2cap_phase = 4u;
                    bt_send_acl_l2cap(hci_h, 0x0001u, cfg, sizeof(cfg));
                }
                if (g_hw.bt_l2cap_next_id == 0u) g_hw.bt_l2cap_next_id = 1u;
            }
            bt_flush_bulk_urbs(cpu);
            return;
        }
        if (sig_code == 0x05u && buf_len >= 18u && (g_hw.bt_l2cap_phase == 2u || g_hw.bt_l2cap_phase == 4u)) {
            // L2CAP_CFG_RSP
            uint16_t result = (uint16_t)acl[16] | ((uint16_t)acl[17] << 8);
            if (result == 0u) {
                if (g_hw.bt_l2cap_phase == 2u) {
                    g_hw.bt_l2cap_phase = 3u;
                    uint8_t req[8] = { 0x02u, g_hw.bt_l2cap_next_id++, 4u, 0u, 0x13u, 0x00u, 0x41u, 0x00u };
                    if (g_hw.bt_l2cap_next_id == 0u) g_hw.bt_l2cap_next_id = 1u;
                    bt_send_acl_l2cap(hci_h, 0x0001u, req, sizeof(req));
                } else {
                    g_hw.bt_l2cap_phase = 5u; // HID control + interrupt both configured
                }
            }
            bt_flush_bulk_urbs(cpu);
            return;
        }
        if (sig_code == 0x02u && buf_len >= 16u) { // L2CAP Connection Request (host-initiated)
            uint16_t psm  = (uint16_t)acl[12] | ((uint16_t)acl[13] << 8);
            uint16_t scid = (uint16_t)acl[14] | ((uint16_t)acl[15] << 8);
            uint16_t dcid = (psm == 0x0013u) ? 0x0041u : 0x0040u;
            if (psm == 0x0013u) {
                g_hw.bt_hid_intr_dcid = dcid;
                g_hw.bt_hid_intr_scid = scid;
            } else {
                g_hw.bt_hid_ctrl_dcid = dcid;
                g_hw.bt_hid_ctrl_scid = scid;
            }
            uint8_t rsp[12] = {
                0x03u, sig_id, 8u, 0u, // L2CAP_CONN_RSP
                (uint8_t)(dcid & 0xFFu), (uint8_t)(dcid >> 8),
                (uint8_t)(scid & 0xFFu), (uint8_t)(scid >> 8),
                0u, 0u, 0u, 0u
            };
            bt_send_acl_l2cap(hci_h, 0x0001u, rsp, sizeof(rsp));

            // Send peer L2CAP Config Request for this channel
            uint8_t cfg_req[12] = {
                0x04u, g_hw.bt_l2cap_next_id++, 8u, 0u, // L2CAP_CFG_REQ
                (uint8_t)(scid & 0xFFu), (uint8_t)(scid >> 8),
                0u, 0u,
                0x01u, 0x02u, 0x40u, 0x00u // MTU = 64
            };
            if (g_hw.bt_l2cap_next_id == 0u) g_hw.bt_l2cap_next_id = 1u;
            bt_send_acl_l2cap(hci_h, 0x0001u, cfg_req, sizeof(cfg_req));
        } else if (sig_code == 0x04u && buf_len >= 16u) { // L2CAP Config Request
            uint16_t dcid = (uint16_t)acl[12] | ((uint16_t)acl[13] << 8);
            uint16_t scid = (dcid == g_hw.bt_hid_intr_dcid) ? g_hw.bt_hid_intr_scid :
                            (dcid == g_hw.bt_hid_ctrl_dcid) ? g_hw.bt_hid_ctrl_scid : dcid;
            uint8_t rsp[10] = {
                0x05u, sig_id, 6u, 0u, // L2CAP_CFG_RSP
                (uint8_t)(scid & 0xFFu), (uint8_t)(scid >> 8),
                0u, 0u, 0u, 0u
            };
            bt_send_acl_l2cap(hci_h, 0x0001u, rsp, sizeof(rsp));
        } else if (sig_code == 0x06u && buf_len >= 16u) { // L2CAP Disconnect Request
            uint16_t dcid = (uint16_t)acl[12] | ((uint16_t)acl[13] << 8);
            uint16_t scid = (uint16_t)acl[14] | ((uint16_t)acl[15] << 8);
            uint8_t rsp[8] = {
                0x07u, sig_id, 4u, 0u, // L2CAP_DISC_RSP
                (uint8_t)(dcid & 0xFFu), (uint8_t)(dcid >> 8),
                (uint8_t)(scid & 0xFFu), (uint8_t)(scid >> 8)
            };
            bt_send_acl_l2cap(hci_h, 0x0001u, rsp, sizeof(rsp));
        } else if (sig_code == 0x0Au && buf_len >= 14u) { // L2CAP Information Request
            uint8_t rsp[12] = { 0x0Bu, sig_id, 8u, 0u, acl[12], acl[13], 0u, 0u, 0u, 0u, 0u, 0u };
            bt_send_acl_l2cap(hci_h, 0x0001u, rsp, sizeof(rsp));
        }
        bt_flush_bulk_urbs(cpu);
        return;
    }

    // HID Control / Interrupt output reports to Wii Remote
    if (buf_len >= 10u && (cid == g_hw.bt_hid_ctrl_dcid || cid == g_hw.bt_hid_intr_dcid)) {
        uint8_t hdr = acl[8];
        uint8_t rep_id = acl[9];
        if (cid == g_hw.bt_hid_ctrl_dcid && g_hw.bt_hid_ctrl_scid != 0u) {
            uint8_t hs = 0x00u; // HID HANDSHAKE SUCCESS
            bt_send_acl_l2cap(hci_h, g_hw.bt_hid_ctrl_scid, &hs, 1u);
        }
        if ((hdr & 0xF0u) == 0x50u || hdr == 0xA2u) {
            if (rep_id >= 0x10u && rep_id <= 0x17u && buf_len >= 11u) {
                hw_set_controller_rumble((acl[10] & 0x01u) != 0u);
            }
            uint16_t btns = (uint16_t)(g_hw.wpad_buttons[0] & 0x9F1Fu);
            if (rep_id == 0x12u && buf_len >= 12u) {
                g_hw.bt_report_mode = acl[11];
            } else if (rep_id == 0x15u) { // Status Request
                uint8_t st[6] = {
                    (uint8_t)(btns & 0xFFu), (uint8_t)((btns >> 8) & 0xFFu),
                    0x00u, 0x00u, 0x00u, 0xFFu
                };
                bt_send_wiimote_report(cpu, 0x20u, st, sizeof(st));
                return;
            } else if (rep_id == 0x17u && buf_len >= 16u) { // Read Memory/Registers
                uint8_t is_reg = (acl[10] & 0x04u) != 0u;
                uint32_t addr = ((uint32_t)acl[11] << 16) | ((uint32_t)acl[12] << 8) | acl[13];
                uint16_t rem = ((uint16_t)acl[14] << 8) | acl[15];
                uint8_t err = (is_reg && (addr & 0xFF0000u) == 0xA40000u) ? 0x07u : 0x00u; // No extension plugged
                if (rem == 0u) rem = 1u;
                uint32_t cur = addr;
                while (rem > 0u) {
                    uint8_t chunk = (rem > 16u) ? 16u : (uint8_t)rem;
                    uint8_t rd[21];
                    memset(rd, 0, sizeof(rd));
                    rd[0] = (uint8_t)(btns & 0xFFu);
                    rd[1] = (uint8_t)((btns >> 8) & 0xFFu);
                    rd[2] = (uint8_t)(((chunk - 1u) << 4) | err);
                    rd[3] = (uint8_t)((cur >> 8) & 0xFFu);
                    rd[4] = (uint8_t)(cur & 0xFFu);
                    if (err == 0u && !is_reg) {
                        for (uint8_t i = 0u; i < chunk; ++i) {
                            rd[5u + i] = wiimote_eeprom_read_u8(cur + i);
                        }
                    }
                    bt_send_wiimote_report(cpu, 0x21u, rd, sizeof(rd));
                    if (err != 0u) break;
                    cur += chunk;
                    rem = (uint16_t)(rem - chunk);
                }
                return;
            }
            // Acknowledge Output Report (0x22)
            uint8_t ack[4] = {
                (uint8_t)(btns & 0xFFu), (uint8_t)((btns >> 8) & 0xFFu),
                rep_id, 0x00u
            };
            bt_send_wiimote_report(cpu, 0x22u, ack, sizeof(ack));
        }
    }
}

static void sjis_to_utf8_path(const char* src, char* dst, size_t dst_sz) {
    size_t j = 0;
    for (size_t i = 0; src[i] && j + 4 < dst_sz; ++i) {
        uint8_t c0 = (uint8_t)src[i];
        uint8_t c1 = (uint8_t)src[i + 1];
        // Handle Shift-JIS 0x82 fullwidth ASCII digits/uppercase/lowercase (used in Radiant Dawn ymu/ paths)
        if (c0 == 0x82u && c1 != 0u) {
            uint32_t cp = 0u;
            if (c1 >= 0x4Fu && c1 <= 0x58u) cp = 0xFF10u + (uint32_t)(c1 - 0x4Fu);      // ０..９
            else if (c1 >= 0x60u && c1 <= 0x79u) cp = 0xFF21u + (uint32_t)(c1 - 0x60u); // Ａ..Ｚ
            else if (c1 >= 0x81u && c1 <= 0x9Au) cp = 0xFF41u + (uint32_t)(c1 - 0x81u); // ａ..ｚ
            if (cp != 0u) {
                dst[j++] = (char)(0xE0u | ((cp >> 12) & 0x0Fu));
                dst[j++] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
                dst[j++] = (char)(0x80u | (cp & 0x3Fu));
                ++i;
                continue;
            }
        }
        dst[j++] = (char)c0;
    }
    dst[j] = '\0';
}

void wii_hw_invalidate_copy_cache_range(uint32_t dst_phys, uint32_t len) {
    uint64_t start_phys = (uint64_t)(dst_phys & 0x1FFFFFFFu);
    uint64_t end_phys = start_phys + (uint64_t)len;
    for (int i = 0; i < (int)GX_COPY_CACHE_CAP; ++i) {
        WiiGxCopyTexEntry* ce = &g_hw.gx_copy_cache[i];
        if (!ce->valid) continue;
        uint64_t ce_start = (uint64_t)ce->phys;
        uint64_t ce_end = ce_start + (uint64_t)(ce->byte_sz ? ce->byte_sz : 32u);
        if (ce_start < end_phys && ce_end > start_phys) {
            ce->valid = 0u;
        }
    }
    for (uint32_t ci = 0; ci < g_hw.gx_staging.copy_phys_cnt; ++ci) {
        if (g_hw.gx_staging.copy_phys_list[ci] == 0u) continue;
        uint64_t ce_start = (uint64_t)g_hw.gx_staging.copy_phys_list[ci];
        uint64_t ce_end = ce_start + (uint64_t)(g_hw.gx_staging.copy_bsz_list[ci] ? g_hw.gx_staging.copy_bsz_list[ci] : 32u);
        if (ce_start < end_phys && ce_end > start_phys) {
            g_hw.gx_staging.copy_phys_list[ci] = 0u;
        }
    }
}

static void di_serve_disc_read(CPUState* cpu, uint64_t byte_off, uint32_t dst_addr, uint32_t len) {
    if (!dst_addr || len == 0 || len > 0x02000000u) {
        ++g_hw.diag_dvd_fails;
        return;
    }
    uint32_t dst_phys = dst_addr & 0x1FFFFFFFu;
    uint32_t dst_va = 0x80000000u | (dst_addr & 0x3FFFFFFFu);
    uint8_t* dst = wii_translate_ptr(cpu, dst_va, len);
    if (!dst) {
        ++g_hw.diag_dvd_fails;
        static uint32_t s_dvd_dst_logs = 0u;
        if (s_dvd_dst_logs < 16u) {
            ++s_dvd_dst_logs;
            fprintf(stderr, "[DIAG-DVD] Unmapped dst=0x%08X (va=0x%08X) len=%u off=0x%llX\n",
                    dst_addr, dst_va, len, (unsigned long long)byte_off);
        }
        return;
    }
    memset(dst, 0, len);
    wii_hw_invalidate_copy_cache_range(dst_phys, len);
    wii_hw_invalidate_tex_cache();

    if (byte_off < 0x440u) {
        FILE* bf = open_hw_sys_file("boot.bin");
        if (bf) {
            fseek(bf, (long)byte_off, SEEK_SET);
            size_t nr = fread(dst, 1, len, bf);
            (void)nr;
            fclose(bf);
            return;
        }
    }

    if (g_hw.fst_blob && g_hw.fst_disc_off > 0 &&
        byte_off >= g_hw.fst_disc_off &&
        byte_off < g_hw.fst_disc_off + g_hw.fst_blob_len) {
        uint64_t foff = byte_off - g_hw.fst_disc_off;
        uint32_t avail = g_hw.fst_blob_len - (uint32_t)foff;
        uint32_t cpy = (len < avail) ? len : avail;
        memcpy(dst, g_hw.fst_blob + foff, cpy);
        if (g_hw.trace) {
            fprintf(stderr, "[DVD] DVDOpen('sys/fst.bin', off=0x%llX, len=%u)\n",
                    (unsigned long long)byte_off, len);
        }
        return;
    }

    if (g_hw.fst_entries && g_hw.fst_count > 0) {
        uint32_t lo = 0;
        uint32_t hi = g_hw.fst_count;
        while (lo < hi) {
            uint32_t mid = lo + ((hi - lo) >> 1);
            if (g_hw.fst_entries[mid].disc_offset <= byte_off) {
                lo = mid + 1u;
            } else {
                hi = mid;
            }
        }
        if (lo > 0) {
            uint32_t fidx = lo - 1u;
            WiiFstEntry* fe = &g_hw.fst_entries[fidx];
            if (byte_off < fe->disc_offset + fe->length) {
                const char* rel = g_hw.fst_path_pool + fe->path_off;
                uint64_t rel_off = byte_off - fe->disc_offset;
                uint64_t avail = fe->length - rel_off;
                uint32_t to_read = (len < avail) ? len : (uint32_t)avail;
                if (rel_off == 0 || !fe->logged) {
                    fe->logged = 1u;
                    fprintf(stderr, "[DVD] DVDOpen('files/%s', off=0x%llX, len=%u)\n",
                            rel, (unsigned long long)byte_off, len);
                }
                if (!g_hw.dvd_cache_fp || g_hw.dvd_cache_idx != (int32_t)fidx) {
                    if (g_hw.dvd_cache_fp) {
                        fclose(g_hw.dvd_cache_fp);
                        g_hw.dvd_cache_fp = NULL;
                    }
                    char full_path[2064];
                    g_hw.dvd_cache_fp = NULL;
                    // Check enabled mods/<mod>/files/<rel> overrides first
                    for (int mi = 0; mi < g_hw.mod_count; ++mi) {
                        if (g_hw.mods[mi].enabled && g_hw.mods[mi].has_files) {
                            snprintf(full_path, sizeof(full_path), "%s/files/%s", g_hw.mods[mi].root_path, rel);
                            g_hw.dvd_cache_fp = fopen(full_path, "rb");
                            if (g_hw.dvd_cache_fp) break;
                            char utf8_m[1024];
                            sjis_to_utf8_path(rel, utf8_m, sizeof(utf8_m));
                            if (strcmp(utf8_m, rel) != 0) {
                                snprintf(full_path, sizeof(full_path), "%s/files/%s", g_hw.mods[mi].root_path, utf8_m);
                                g_hw.dvd_cache_fp = fopen(full_path, "rb");
                                if (g_hw.dvd_cache_fp) break;
                            }
                        }
                    }
                    if (!g_hw.dvd_cache_fp) {
                        snprintf(full_path, sizeof(full_path), "%s/%s", g_hw.data_files_dir, rel);
                        g_hw.dvd_cache_fp = fopen(full_path, "rb");
                    }
                    if (!g_hw.dvd_cache_fp) {
                        char utf8_rel[1024];
                        sjis_to_utf8_path(rel, utf8_rel, sizeof(utf8_rel));
                        if (strcmp(utf8_rel, rel) != 0) {
                            snprintf(full_path, sizeof(full_path), "%s/%s", g_hw.data_files_dir, utf8_rel);
                            g_hw.dvd_cache_fp = fopen(full_path, "rb");
                        }
                    }
                    g_hw.dvd_cache_idx = g_hw.dvd_cache_fp ? (int32_t)fidx : -1;
                }
                if (g_hw.dvd_cache_fp) {
                    if (wii_fseek64(g_hw.dvd_cache_fp, rel_off, SEEK_SET) == 0) {
                        size_t nr = fread(dst, 1, to_read, g_hw.dvd_cache_fp);
                        if (nr == (size_t)to_read) {
                            ++g_hw.diag_dvd_reads;
                        } else {
                            ++g_hw.diag_dvd_fails;
                            static uint32_t s_dvd_short_logs = 0u;
                            if (s_dvd_short_logs < 16u) {
                                ++s_dvd_short_logs;
                                fprintf(stderr, "[DIAG-DVD] Short read '%s' rel=0x%llX got=%zu want=%u\n",
                                        rel, (unsigned long long)rel_off, nr, to_read);
                            }
                        }
                    } else {
                        ++g_hw.diag_dvd_fails;
                    }
                } else {
                    ++g_hw.diag_dvd_fails;
                    static uint32_t s_dvd_open_logs = 0u;
                    if (s_dvd_open_logs < 32u) {
                        ++s_dvd_open_logs;
                        fprintf(stderr, "[DIAG-DVD] fopen FAILED 'files/%s' off=0x%llX len=%u\n",
                                rel, (unsigned long long)byte_off, len);
                    }
                }
                return;
            }
        }
    }

    ++g_hw.diag_dvd_fails;
    if (g_hw.di_log_count < 32u) {
        ++g_hw.di_log_count;
        fprintf(stderr, "[DIAG-DVD] Unmapped/raw DI read off=0x%llX len=%u dst=0x%08X\n",
                (unsigned long long)byte_off, len, dst_addr);
    }
}

static int nand_mkdir_p(const char* path) {
    if (!path || !*path) return -1;
    char tmp[1200];
    snprintf(tmp, sizeof(tmp), "%s", path);
    size_t len = strlen(tmp);
    while (len > 1 && (tmp[len - 1] == '/' || tmp[len - 1] == '\\')) {
        tmp[--len] = '\0';
    }
    for (char* p = tmp + 1; *p; ++p) {
        if (*p == '/' || *p == '\\') {
#ifdef _WIN32
            if ((p - tmp) == 2 && tmp[1] == ':') continue;
#endif
            char sep = *p;
            *p = '\0';
            if (wii_mkdir_one(tmp) != 0 && errno != EEXIST) return -1;
            *p = sep;
        }
    }
    if (wii_mkdir_one(tmp) != 0 && errno != EEXIST) return -1;
    return 0;
}

static int nand_map_path(const char* vpath, char* host_out, size_t host_sz) {
    if (!vpath || vpath[0] != '/') return 0;
    if (strstr(vpath, "..") != NULL) return 0;
    size_t vlen = strlen(vpath);
    if (vlen >= 64u) return 0;
    if (vlen == 1u) {
        snprintf(host_out, host_sz, "%s", g_hw.nand_root);
        return 1;
    }
    char clean[68];
    snprintf(clean, sizeof(clean), "%s", vpath);
    size_t clen = strlen(clean);
    while (clen > 1 && clean[clen - 1] == '/') {
        clean[--clen] = '\0';
    }
    snprintf(host_out, host_sz, "%s%s", g_hw.nand_root, clean);
    return 1;
}

static int nand_meta_path(const char* vpath, char* meta_out, size_t meta_sz) {
    if (!vpath || vpath[0] != '/') return 0;
    char esc[140];
    size_t j = 0;
    for (size_t i = 0; vpath[i] && j + 2 < sizeof(esc); ++i) {
        char c = vpath[i];
        esc[j++] = (c == '/') ? '_' : c;
    }
    esc[j] = '\0';
    snprintf(meta_out, meta_sz, "%s/.meta/%s", g_hw.nand_root, esc);
    return 1;
}

typedef struct {
    uint32_t owner_id;
    uint16_t group_id;
    uint8_t  owner_perm;
    uint8_t  group_perm;
    uint8_t  other_perm;
    uint8_t  attr;
} NandMetaRecord;

static void nand_save_meta(const char* vpath, const NandMetaRecord* m) {
    char mp[1200];
    if (!nand_meta_path(vpath, mp, sizeof(mp))) return;
    FILE* f = fopen(mp, "wb");
    if (f) {
        fwrite(m, sizeof(*m), 1, f);
        fclose(f);
    }
}

static void nand_load_meta(const char* vpath, NandMetaRecord* m) {
    m->owner_id = (strncmp(vpath, "/title/0001", 11) == 0) ? 0x00010000u : 0x00000001u;
    m->group_id = 0x3031u;
    m->owner_perm = 3u;
    m->group_perm = 3u;
    m->other_perm = 3u;
    m->attr = 0u;
    char mp[1200];
    if (!nand_meta_path(vpath, mp, sizeof(mp))) return;
    FILE* f = fopen(mp, "rb");
    if (f) {
        NandMetaRecord tmp;
        if (fread(&tmp, sizeof(tmp), 1, f) == 1) {
            *m = tmp;
        }
        fclose(f);
    }
}

static int nand_parent_exists(const char* vpath) {
    if (!vpath || vpath[0] != '/') return 0;
    char pbuf[68];
    snprintf(pbuf, sizeof(pbuf), "%s", vpath);
    size_t len = strlen(pbuf);
    while (len > 1 && pbuf[len - 1] == '/') pbuf[--len] = '\0';
    char* slash = strrchr(pbuf, '/');
    if (!slash) return 0;
    if (slash == pbuf) pbuf[1] = '\0';
    else *slash = '\0';
    char hbuf[1200];
    if (!nand_map_path(pbuf, hbuf, sizeof(hbuf))) return 0;
    struct stat st;
    return (stat(hbuf, &st) == 0 && S_ISDIR(st.st_mode));
}

static int nand_delete_recursive(const char* host_path) {
    struct stat st;
    if (stat(host_path, &st) != 0) return -1;
    if (!S_ISDIR(st.st_mode)) {
        return wii_unlink_file(host_path);
    }
    WiiDirIter it;
    if (!wii_dir_open(&it, host_path)) return -1;
    const char* name;
    while ((name = wii_dir_next(&it)) != NULL) {
        if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0) continue;
        char child[1400];
        snprintf(child, sizeof(child), "%s/%s", host_path, name);
        nand_delete_recursive(child);
    }
    wii_dir_close(&it);
    return wii_rmdir_one(host_path);
}

static void nand_calc_usage(const char* host_path, uint32_t* blocks, uint32_t* inodes) {
    struct stat st;
    if (stat(host_path, &st) != 0) return;
    *inodes += 1u;
    if (!S_ISDIR(st.st_mode)) {
        if (st.st_size > 0) {
            *blocks += (uint32_t)((st.st_size + 16383LL) / 16384LL);
        }
        return;
    }
    WiiDirIter it;
    if (!wii_dir_open(&it, host_path)) return;
    const char* name;
    while ((name = wii_dir_next(&it)) != NULL) {
        if (name[0] == '.') continue;
        char child[1400];
        snprintf(child, sizeof(child), "%s/%s", host_path, name);
        nand_calc_usage(child, blocks, inodes);
    }
    wii_dir_close(&it);
}

static void nand_seed_files(void) {
    const char* env_nand = getenv("WII_NAND_DIR");
    if (env_nand && *env_nand) {
        snprintf(g_hw.nand_root, sizeof(g_hw.nand_root), "%s", env_nand);
    } else {
        snprintf(g_hw.nand_root, sizeof(g_hw.nand_root), "nand");
    }
    static const char* kInitDirs[] = {
        "",
        "/.meta",
        "/shared2/sys",
        "/shared2/title",
        "/title/00000001/00000002/data",
        "/title/00010000/52464550/data",
        "/tmp/sys",
        "/meta",
        "/ticket",
        "/sys"
    };
    for (size_t i = 0; i < sizeof(kInitDirs) / sizeof(kInitDirs[0]); ++i) {
        char dpath[1200];
        snprintf(dpath, sizeof(dpath), "%s%s", g_hw.nand_root, kInitDirs[i]);
        nand_mkdir_p(dpath);
    }
    char sc_path[1200];
    if (nand_map_path("/shared2/sys/SYSCONF", sc_path, sizeof(sc_path))) {
        uint8_t want_ar = (g_hw.gfx_aspect_mode == 1) ? 0u : 1u; // 1=16:9 Widescreen, 0=4:3
        struct stat st;
        if (stat(sc_path, &st) != 0 || st.st_size != (off_t)sizeof(g_hw.sysconf_blob)) {
            FILE* f = fopen(sc_path, "wb");
            if (f) {
                fwrite(g_hw.sysconf_blob, 1, sizeof(g_hw.sysconf_blob), f);
                fclose(f);
            }
        } else {
            FILE* f = fopen(sc_path, "rb+");
            if (f) {
                uint8_t buf[sizeof(g_hw.sysconf_blob)];
                size_t nr = fread(buf, 1, sizeof(buf), f);
                if (nr == sizeof(buf)) {
                    static const uint8_t kTag[7] = { 0x65u, 'I', 'P', 'L', '.', 'A', 'R' };
                    for (size_t i = 0; i + 8u <= nr; ++i) {
                        if (memcmp(buf + i, kTag, sizeof(kTag)) == 0) {
                            if (buf[i + 7u] != want_ar) {
                                buf[i + 7u] = want_ar;
                                fseek(f, (long)(i + 7u), SEEK_SET);
                                fwrite(&want_ar, 1, 1, f);
                            }
                            break;
                        }
                    }
                }
                fclose(f);
            }
        }
    }
    char st_path[1200];
    if (nand_map_path("/title/00000001/00000002/data/setting.txt", st_path, sizeof(st_path))) {
        struct stat st;
        if (stat(st_path, &st) != 0) {
            FILE* f = fopen(st_path, "wb");
            if (f) {
                fwrite(g_hw.setting_txt_blob, 1, g_hw.setting_txt_len, f);
                fclose(f);
            }
        }
    }
}

static void fs_read_str(CPUState* cpu, uint32_t phys, uint32_t max_len, char* out, size_t out_sz) {
    memset(out, 0, out_sz);
    if (!phys || max_len == 0u || out_sz == 0u) return;
    uint32_t va = 0x80000000u | (phys & 0x3FFFFFFFu);
    size_t lim = out_sz - 1u;
    if (max_len < lim) lim = max_len;
    for (size_t i = 0; i < lim; ++i) {
        uint8_t c = wii_read8(cpu, va + (uint32_t)i);
        out[i] = (char)c;
        if (c == 0u) break;
    }
}

static int32_t alloc_ipc_fd(void) {
    for (int32_t i = 1; i < 64; ++i) {
        if (!g_hw.fd_in_use[i]) {
            g_hw.fd_in_use[i] = 1u;
            return i;
        }
    }
    return -109; // too many open files
}

static void handle_ios_ipc_request(CPUState* cpu, uint32_t req_phys) {
    uint32_t req_va = 0x80000000u | (req_phys & 0x3FFFFFFFu);
    uint32_t cmd = wii_read32(cpu, req_va + 0x00u);
    int32_t  fd  = (int32_t)wii_read32(cpu, req_va + 0x08u);
    int32_t  result = 0;
    int      defer_reply = 0;

    if (cmd == 1u) { // IOS_OPEN
        uint32_t path_phys = wii_read32(cpu, req_va + 0x0Cu);
        uint32_t flags = wii_read32(cpu, req_va + 0x10u);
        char path[128];
        fs_read_str(cpu, path_phys, sizeof(path), path, sizeof(path));

        if (strncmp(path, "/dev/", 5) == 0) {
            int32_t new_fd = alloc_ipc_fd();
            if (new_fd > 0) {
                g_hw.fd_kind[new_fd] = 0u;
                g_hw.fd_pos[new_fd] = 0u;
                snprintf(g_hw.fd_paths[new_fd], sizeof(g_hw.fd_paths[new_fd]), "%s", path);
                if (strcmp(path, "/dev/stm/eventhook") == 0) g_hw.stm_event_fd = new_fd;
                else if (strcmp(path, "/dev/di") == 0) g_hw.di_fd = new_fd;
                else if (strcmp(path, "/dev/es") == 0) g_hw.es_fd = new_fd;
                else if (strcmp(path, "/dev/fs") == 0) g_hw.fs_fd = new_fd;
                else if (strncmp(path, "/dev/usb/oh1", 12) == 0) g_hw.oh1_fd = new_fd;
            }
            result = new_fd;
        } else {
            char host_path[1200];
            struct stat st;
            if (!nand_map_path(path, host_path, sizeof(host_path))) {
                result = -101; // ISFS_EINVAL
            } else if (stat(host_path, &st) != 0) {
                result = -106; // ISFS_ENOENT
            } else if (S_ISDIR(st.st_mode)) {
                result = -101; // ISFS_EINVAL
            } else {
                const char* fmode = (flags == 1u) ? "rb" : "r+b";
                FILE* fp = fopen(host_path, fmode);
                if (!fp) {
                    result = -102; // ISFS_EACCESS
                } else {
                    int32_t new_fd = alloc_ipc_fd();
                    if (new_fd <= 0) {
                        fclose(fp);
                        result = new_fd;
                    } else {
                        g_hw.fd_kind[new_fd] = 3u;
                        g_hw.fd_files[new_fd] = fp;
                        g_hw.fd_pos[new_fd] = 0u;
                        g_hw.fd_mode[new_fd] = flags;
                        snprintf(g_hw.fd_paths[new_fd], sizeof(g_hw.fd_paths[new_fd]), "%s", path);
                        result = new_fd;
                    }
                }
            }
        }
        if (g_hw.trace && g_hw.ipc_log_count < 64u) {
            ++g_hw.ipc_log_count;
            fprintf(stderr, "[IPC] OPEN('%s', flags=0x%X) -> %d\n", path, flags, result);
        }
    } else if (cmd == 2u) { // IOS_CLOSE
        if (fd >= 0 && fd < 64 && g_hw.fd_in_use[fd]) {
            if (fd == g_hw.stm_event_fd) g_hw.stm_event_fd = -1;
            if (fd == g_hw.di_fd)        g_hw.di_fd = -1;
            if (fd == g_hw.es_fd)        g_hw.es_fd = -1;
            if (fd == g_hw.fs_fd)        g_hw.fs_fd = -1;
            if (fd == g_hw.oh1_fd)       g_hw.oh1_fd = -1;
            if (g_hw.fd_files[fd]) {
                fclose(g_hw.fd_files[fd]);
                g_hw.fd_files[fd] = NULL;
            }
            g_hw.fd_in_use[fd] = 0u;
            g_hw.fd_kind[fd] = 0u;
            g_hw.fd_pos[fd] = 0u;
            g_hw.fd_mode[fd] = 0u;
            g_hw.fd_paths[fd][0] = '\0';
        }
        result = 0;
    } else if (cmd == 3u || cmd == 4u) { // IOS_READ / IOS_WRITE
        uint32_t buf_phys = wii_read32(cpu, req_va + 0x0Cu);
        uint32_t len = wii_read32(cpu, req_va + 0x10u);
        result = (int32_t)len;
        if (fd >= 0 && fd < 64 && g_hw.fd_kind[fd] == 3u && g_hw.fd_files[fd]) {
            FILE* fp = g_hw.fd_files[fd];
            if (fseek(fp, (long)g_hw.fd_pos[fd], SEEK_SET) != 0) {
                result = -101;
            } else if (len == 0u) {
                result = 0;
            } else if (buf_phys) {
                uint8_t* ptr = wii_translate_ptr(cpu, 0x80000000u | (buf_phys & 0x3FFFFFFFu), len);
                if (!ptr) {
                    result = -101;
                } else if (cmd == 3u) {
                    size_t nr = fread(ptr, 1, len, fp);
                    g_hw.fd_pos[fd] += (uint32_t)nr;
                    result = (int32_t)nr;
                    wii_hw_invalidate_copy_cache_range(buf_phys & 0x1FFFFFFFu, len);
                    wii_hw_invalidate_tex_cache();
                } else {
                    size_t nw = fwrite(ptr, 1, len, fp);
                    fflush(fp);
                    g_hw.fd_pos[fd] += (uint32_t)nw;
                    result = (int32_t)nw;
                }
            } else {
                result = 0;
            }
        }
    } else if (cmd == 5u) { // IOS_SEEK
        int32_t off = (int32_t)wii_read32(cpu, req_va + 0x0Cu);
        uint32_t whence = wii_read32(cpu, req_va + 0x10u);
        if (fd >= 0 && fd < 64 && g_hw.fd_kind[fd] == 3u && g_hw.fd_files[fd]) {
            FILE* fp = g_hw.fd_files[fd];
            struct stat st;
            uint32_t total = 0u;
            if (fstat(fileno(fp), &st) == 0 && st.st_size >= 0) {
                total = (uint32_t)st.st_size;
            }
            int64_t np = (whence == 0u) ? (int64_t)off :
                         (whence == 1u) ? ((int64_t)g_hw.fd_pos[fd] + (int64_t)off) :
                         ((int64_t)total + (int64_t)off);
            if (np < 0) np = -101;
            else {
                if (np > (int64_t)total) np = (int64_t)total;
                g_hw.fd_pos[fd] = (uint32_t)np;
                fseek(fp, (long)np, SEEK_SET);
            }
            result = (int32_t)np;
        } else {
            result = off;
        }
    } else if (cmd == 6u) { // IOS_IOCTL
        uint32_t ioctl = wii_read32(cpu, req_va + 0x0Cu);
        uint32_t in_phys = wii_read32(cpu, req_va + 0x10u);
        uint32_t in_len = wii_read32(cpu, req_va + 0x14u);
        uint32_t out_phys = wii_read32(cpu, req_va + 0x18u);
        uint32_t out_len = wii_read32(cpu, req_va + 0x1Cu);
        if (fd == g_hw.stm_event_fd && ioctl == 0x1000u) {
            // Defer power/reset eventhook indefinitely so OS doesn't shutdown
            defer_reply = 1;
        } else if (fd >= 0 && fd < 64 && g_hw.fd_kind[fd] == 3u && g_hw.fd_files[fd] && ioctl == 0x0Bu && out_phys && out_len >= 8u) {
            struct stat st;
            uint32_t total = 0u;
            if (fstat(fileno(g_hw.fd_files[fd]), &st) == 0 && st.st_size >= 0) {
                total = (uint32_t)st.st_size;
            }
            uint32_t out_va = 0x80000000u | (out_phys & 0x3FFFFFFFu);
            wii_write32(cpu, out_va + 0x00u, total);
            wii_write32(cpu, out_va + 0x04u, g_hw.fd_pos[fd]);
            result = 0;
        } else if (fd == g_hw.fs_fd) {
            uint32_t in_va = in_phys ? (0x80000000u | (in_phys & 0x3FFFFFFFu)) : 0u;
            uint32_t out_va = out_phys ? (0x80000000u | (out_phys & 0x3FFFFFFFu)) : 0u;
            if (ioctl == 0x01u || ioctl == 0x0Du) { // FORMAT / SHUTDOWN
                result = 0;
            } else if (ioctl == 0x02u && out_va && out_len >= 0x1Cu) { // GETSTATS
                wii_write32(cpu, out_va + 0x00u, 16384u);
                wii_write32(cpu, out_va + 0x04u, 0x4000u);
                wii_write32(cpu, out_va + 0x08u, 0x0400u);
                wii_write32(cpu, out_va + 0x0Cu, 0u);
                wii_write32(cpu, out_va + 0x10u, 0u);
                wii_write32(cpu, out_va + 0x14u, 4000u);
                wii_write32(cpu, out_va + 0x18u, 200u);
                result = 0;
            } else if ((ioctl == 0x03u || ioctl == 0x05u || ioctl == 0x09u) && in_phys && in_len >= 76u) {
                // CreateDir (3), SetAttr (5), CreateFile (9): 76-byte FSAttr
                char vpath[68];
                fs_read_str(cpu, in_phys + 6u, 64u, vpath, sizeof(vpath));
                char host_path[1200];
                if (!nand_map_path(vpath, host_path, sizeof(host_path))) {
                    result = -101;
                } else {
                    NandMetaRecord m;
                    m.owner_id = wii_read32(cpu, in_va + 0x00u);
                    m.group_id = wii_read16(cpu, in_va + 0x04u);
                    m.owner_perm = wii_read8(cpu, in_va + 0x46u);
                    m.group_perm = wii_read8(cpu, in_va + 0x47u);
                    m.other_perm = wii_read8(cpu, in_va + 0x48u);
                    m.attr = wii_read8(cpu, in_va + 0x49u);
                    struct stat st;
                    int exists = (stat(host_path, &st) == 0);
                    if (ioctl == 0x05u) {
                        if (!exists) result = -106;
                        else { nand_save_meta(vpath, &m); result = 0; }
                    } else if (ioctl == 0x03u) { // CreateDir
                        if (exists && S_ISDIR(st.st_mode)) {
                            nand_save_meta(vpath, &m);
                            result = 0; // Pre-seeded save directory already exists -> succeed cleanly
                        } else if (exists) {
                            result = -105; // ISFS_EEXIST (file exists at dir path)
                        } else if (nand_mkdir_p(host_path) == 0) {
                            nand_save_meta(vpath, &m);
                            result = 0;
                        } else {
                            result = -119;
                        }
                    } else if (exists) {
                        result = -105; // ISFS_EEXIST
                    } else { // CreateFile 0x09
                        char pdir[1200];
                        snprintf(pdir, sizeof(pdir), "%s", host_path);
                        char* sl = strrchr(pdir, '/');
                        if (sl && sl != pdir) { *sl = '\0'; nand_mkdir_p(pdir); }
                        FILE* fp = fopen(host_path, "wb");
                        if (fp) {
                            fclose(fp);
                            nand_save_meta(vpath, &m);
                            result = 0;
                        } else {
                            result = -119;
                        }
                    }
                }
            } else if (ioctl == 0x06u && in_phys && in_len >= 64u && out_va && out_len >= 76u) { // GETATTR
                char vpath[68];
                fs_read_str(cpu, in_phys, 64u, vpath, sizeof(vpath));
                char host_path[1200];
                struct stat st;
                if (!nand_map_path(vpath, host_path, sizeof(host_path))) {
                    result = -101;
                } else if (stat(host_path, &st) != 0) {
                    result = -106; // ISFS_ENOENT
                } else {
                    NandMetaRecord m;
                    nand_load_meta(vpath, &m);
                    uint8_t* dst = wii_translate_ptr(cpu, out_va, 76u);
                    if (dst) memset(dst, 0, 76u);
                    wii_write32(cpu, out_va + 0x00u, m.owner_id);
                    wii_write16(cpu, out_va + 0x04u, m.group_id);
                    for (size_t i = 0; i < 64u; ++i) {
                        wii_write8(cpu, out_va + 0x06u + (uint32_t)i, (uint8_t)vpath[i]);
                        if (vpath[i] == '\0') break;
                    }
                    wii_write8(cpu, out_va + 0x46u, m.owner_perm);
                    wii_write8(cpu, out_va + 0x47u, m.group_perm);
                    wii_write8(cpu, out_va + 0x48u, m.other_perm);
                    wii_write8(cpu, out_va + 0x49u, m.attr);
                    result = 0;
                }
            } else if (ioctl == 0x07u && in_phys && in_len >= 64u) { // DELETE
                char vpath[68], host_path[1200], mp[1200];
                fs_read_str(cpu, in_phys, 64u, vpath, sizeof(vpath));
                struct stat st;
                if (!nand_map_path(vpath, host_path, sizeof(host_path))) result = -101;
                else if (stat(host_path, &st) != 0) result = -106;
                else if (nand_delete_recursive(host_path) == 0) {
                    if (nand_meta_path(vpath, mp, sizeof(mp))) unlink(mp);
                    result = 0;
                } else {
                    result = -119;
                }
            } else if (ioctl == 0x08u && in_phys && in_len >= 128u) { // RENAME
                char oldv[68], newv[68], oldh[1200], newh[1200], oldm[1200], newm[1200];
                fs_read_str(cpu, in_phys, 64u, oldv, sizeof(oldv));
                fs_read_str(cpu, in_phys + 64u, 64u, newv, sizeof(newv));
                struct stat st;
                if (!nand_map_path(oldv, oldh, sizeof(oldh)) || !nand_map_path(newv, newh, sizeof(newh))) result = -101;
                else if (stat(oldh, &st) != 0) result = -106;
                else if (!nand_parent_exists(newv)) result = -106;
                else {
                    struct stat nst;
                    if (stat(newh, &nst) == 0 && !S_ISDIR(nst.st_mode)) unlink(newh);
                    if (rename(oldh, newh) == 0) {
                        if (nand_meta_path(oldv, oldm, sizeof(oldm)) && nand_meta_path(newv, newm, sizeof(newm))) {
                            rename(oldm, newm);
                        }
                        result = 0;
                    } else {
                        result = -119;
                    }
                }
            } else {
                result = -101;
            }
        } else if (fd == g_hw.di_fd && (ioctl == 0x71u || ioctl == 0x8Du || ioctl == 0xD0u || ioctl == 0xA8u)) {
            uint64_t byte_off = 0;
            uint32_t read_len = out_len;
            if (in_phys && in_len >= 12u) {
                uint32_t in_va = 0x80000000u | (in_phys & 0x3FFFFFFFu);
                uint32_t w1 = wii_read32(cpu, in_va + 0x04u);
                uint32_t w2 = wii_read32(cpu, in_va + 0x08u);
                if (w1 > 0 && w1 <= out_len) read_len = w1;
                byte_off = (uint64_t)w2 << 2;
            }
            di_serve_disc_read(cpu, byte_off, out_phys, read_len);
            result = 1; // DI_SUCCESS
        } else {
            if (out_phys && out_len > 0 && out_len <= 0x10000u) {
                uint8_t* p = wii_translate_ptr(cpu, 0x80000000u | (out_phys & 0x3FFFFFFFu), out_len);
                if (p) memset(p, 0, out_len);
            }
            if (fd == g_hw.di_fd) {
                if (ioctl == 0x88u && out_phys && out_len >= 4u) {
                    wii_write32(cpu, 0x80000000u | (out_phys & 0x3FFFFFFFu), 2u); // Disc inserted
                    result = 1;
                } else if ((ioctl == 0x12u || ioctl == 0x70u) && out_phys && out_len >= 0x20u && cpu->mem1) {
                    uint8_t* p = wii_translate_ptr(cpu, 0x80000000u | (out_phys & 0x3FFFFFFFu), 0x20u);
                    if (p) memcpy(p, cpu->mem1, 0x20u);
                    result = 1;
                } else if (ioctl == 0x7Au && out_phys && out_len >= 0x20u) {
                    uint32_t out_va = 0x80000000u | (out_phys & 0x3FFFFFFFu);
                    // DI command 0x7A ("disc ticket check") reply: bit 2 (0x4) = ticket state ready
                    wii_write32(cpu, out_va + 0x00u, 0x00000004u);
                    wii_write32(cpu, out_va + 0x04u, 0x20060526u);
                    wii_write32(cpu, out_va + 0x08u, 0x41000000u);
                    result = 1;
                } else {
                    result = 1;
                }
            }
        }
        if (g_hw.trace && g_hw.ipc_log_count < 64u) {
            ++g_hw.ipc_log_count;
            fprintf(stderr, "[IPC] IOCTL(fd=%d, ioctl=0x%X, out_len=%u) -> %d%s\n",
                    fd, ioctl, out_len, result, defer_reply ? " [DEFERRED]" : "");
        }
    } else if (cmd == 7u) { // IOS_IOCTLV
        uint32_t ioctl = wii_read32(cpu, req_va + 0x0Cu);
        uint32_t argc_in = wii_read32(cpu, req_va + 0x10u);
        uint32_t argc_io = wii_read32(cpu, req_va + 0x14u);
        uint32_t vec_phys = wii_read32(cpu, req_va + 0x18u);
        uint32_t vec_va = vec_phys ? (0x80000000u | (vec_phys & 0x3FFFFFFFu)) : 0u;

        if (fd == g_hw.oh1_fd && vec_va) {
            if (ioctl == 0u && argc_in >= 6u && argc_io >= 1u) {
                uint32_t buf_phys = wii_read32(cpu, vec_va + argc_in * 8u);
                uint32_t buf_len  = wii_read32(cpu, vec_va + argc_in * 8u + 4u);
                bt_handle_hci_cmd(cpu, buf_phys, buf_len);
                result = (int32_t)(8u + buf_len);
            } else if ((ioctl == 1u || ioctl == 2u) && argc_in >= 2u && argc_io >= 1u) {
                uint32_t ep_phys = wii_read32(cpu, vec_va);
                uint8_t  ep      = ep_phys ? wii_read8(cpu, 0x80000000u | (ep_phys & 0x3FFFFFFFu)) : 0u;
                uint32_t buf_phys = wii_read32(cpu, vec_va + argc_in * 8u);
                uint32_t buf_len  = wii_read32(cpu, vec_va + argc_in * 8u + 4u);
                if ((ep & 0x80u) != 0u) {
                    defer_reply = 1;
                    if (ioctl == 2u) {
                        if ((g_hw.bt_intr_wr - g_hw.bt_intr_rd) < BT_URB_CAP) {
                            WiiBtUrb* u = &g_hw.bt_intr_urbs[g_hw.bt_intr_wr % BT_URB_CAP];
                            u->req_phys = req_phys;
                            u->cmd = cmd;
                            u->buf_phys = buf_phys;
                            u->buf_len = buf_len;
                            g_hw.bt_intr_wr += 1u;
                        }
                    } else {
                        if ((g_hw.bt_bulk_wr - g_hw.bt_bulk_rd) < BT_URB_CAP) {
                            WiiBtUrb* u = &g_hw.bt_bulk_urbs[g_hw.bt_bulk_wr % BT_URB_CAP];
                            u->req_phys = req_phys;
                            u->cmd = cmd;
                            u->buf_phys = buf_phys;
                            u->buf_len = buf_len;
                            g_hw.bt_bulk_wr += 1u;
                        }
                    }
                } else {
                    bt_handle_acl_out(cpu, buf_phys, buf_len);
                    result = (int32_t)buf_len;
                }
            }
        } else if (fd == g_hw.es_fd && vec_va) {
            if (ioctl == 0x20u && argc_io >= 1u) { // ES_GetTitleID
                uint32_t out0_p = wii_read32(cpu, vec_va + argc_in * 8u);
                uint32_t out0_l = wii_read32(cpu, vec_va + argc_in * 8u + 4u);
                if (out0_p && out0_l >= 8u) {
                    uint32_t out0_va = 0x80000000u | (out0_p & 0x3FFFFFFFu);
                    uint32_t gid = (cpu && cpu->mem1)
                        ? (((uint32_t)cpu->mem1[0] << 24) | ((uint32_t)cpu->mem1[1] << 16) |
                           ((uint32_t)cpu->mem1[2] << 8) | (uint32_t)cpu->mem1[3])
                        : 0x52464550u;
                    wii_write32(cpu, out0_va + 0x00u, 0x00010000u);
                    wii_write32(cpu, out0_va + 0x04u, gid);
                }
                result = 0;
            } else if (ioctl == 0x1Du && argc_in >= 1u && argc_io >= 1u) { // ES_GetDataDir
                uint32_t in0_p = wii_read32(cpu, vec_va + 0u);
                uint32_t in0_l = wii_read32(cpu, vec_va + 4u);
                uint32_t out0_p = wii_read32(cpu, vec_va + argc_in * 8u);
                uint32_t out0_l = wii_read32(cpu, vec_va + argc_in * 8u + 4u);
                uint32_t hi = 0x00010000u, lo = 0x52464550u;
                if (in0_p && in0_l >= 8u) {
                    uint32_t in0_va = 0x80000000u | (in0_p & 0x3FFFFFFFu);
                    hi = wii_read32(cpu, in0_va + 0u);
                    lo = wii_read32(cpu, in0_va + 4u);
                }
                char vdir[64];
                snprintf(vdir, sizeof(vdir), "/title/%08x/%08x/data", hi, lo);
                char hdir[1200];
                if (nand_map_path(vdir, hdir, sizeof(hdir))) {
                    nand_mkdir_p(hdir);
                }
                if (out0_p && out0_l > 0u) {
                    uint32_t out0_va = 0x80000000u | (out0_p & 0x3FFFFFFFu);
                    size_t n = strlen(vdir) + 1u;
                    if (n > out0_l) n = out0_l;
                    for (size_t i = 0; i < n; ++i) {
                        wii_write8(cpu, out0_va + (uint32_t)i, (i + 1u == n) ? 0u : (uint8_t)vdir[i]);
                    }
                }
                result = 0;
            } else if (ioctl == 0x07u && argc_io >= 1u) { // ES_GetDeviceID
                uint32_t out0_p = wii_read32(cpu, vec_va + argc_in * 8u);
                uint32_t out0_l = wii_read32(cpu, vec_va + argc_in * 8u + 4u);
                if (out0_p && out0_l >= 4u) {
                    wii_write32(cpu, 0x80000000u | (out0_p & 0x3FFFFFFFu), 0x04030201u);
                }
                result = 0;
            } else {
                for (uint32_t v = 0; v < argc_io && argc_in <= 16u && argc_io <= 16u; ++v) {
                    uint32_t buf_phys = wii_read32(cpu, vec_va + (argc_in + v) * 8u);
                    uint32_t buf_len  = wii_read32(cpu, vec_va + (argc_in + v) * 8u + 4u);
                    if (buf_phys && buf_len > 0 && buf_len <= 0x10000u) {
                        uint8_t* p = wii_translate_ptr(cpu, 0x80000000u | (buf_phys & 0x3FFFFFFFu), buf_len);
                        if (p) memset(p, 0, buf_len);
                    }
                }
                result = 0;
            }
        } else if (fd == g_hw.fs_fd && vec_va) {
            if (ioctl == 0x04u && argc_in >= 1u && argc_io >= 1u) { // ISFS_ReadDir
                uint32_t in0_p = wii_read32(cpu, vec_va);
                uint32_t in0_l = wii_read32(cpu, vec_va + 4u);
                char vpath[68], host_path[1200];
                fs_read_str(cpu, in0_p, in0_l, vpath, sizeof(vpath));
                struct stat st;
                if (!nand_map_path(vpath, host_path, sizeof(host_path))) {
                    result = -101;
                } else if (stat(host_path, &st) != 0) {
                    result = -106; // ISFS_ENOENT
                } else if (!S_ISDIR(st.st_mode)) {
                    result = -101; // ISFS_EINVAL (NANDGetType relies on this)
                } else {
                    WiiDirIter it;
                    if (!wii_dir_open(&it, host_path)) {
                        result = -101;
                    } else if (argc_in == 1u && argc_io == 1u) {
                        uint32_t count = 0u;
                        const char* fn;
                        while ((fn = wii_dir_next(&it)) != NULL) {
                            if (fn[0] == '.') continue;
                            ++count;
                        }
                        wii_dir_close(&it);
                        uint32_t out0_p = wii_read32(cpu, vec_va + argc_in * 8u);
                        uint32_t out0_l = wii_read32(cpu, vec_va + argc_in * 8u + 4u);
                        if (out0_p && out0_l >= 4u) {
                            wii_write32(cpu, 0x80000000u | (out0_p & 0x3FFFFFFFu), count);
                        }
                        result = 0;
                    } else if (argc_in >= 2u && argc_io >= 2u) {
                        uint32_t in1_p = wii_read32(cpu, vec_va + 8u);
                        uint32_t in1_l = wii_read32(cpu, vec_va + 12u);
                        uint32_t max_cnt = (in1_p && in1_l >= 4u)
                            ? wii_read32(cpu, 0x80000000u | (in1_p & 0x3FFFFFFFu)) : 0xFFFFFFFFu;
                        uint32_t out0_p = wii_read32(cpu, vec_va + argc_in * 8u);
                        uint32_t out0_l = wii_read32(cpu, vec_va + argc_in * 8u + 4u);
                        uint32_t out1_p = wii_read32(cpu, vec_va + (argc_in + 1u) * 8u);
                        uint32_t out1_l = wii_read32(cpu, vec_va + (argc_in + 1u) * 8u + 4u);
                        uint32_t out0_va = out0_p ? (0x80000000u | (out0_p & 0x3FFFFFFFu)) : 0u;
                        uint32_t written = 0u, pos = 0u;
                        const char* fn;
                        while ((fn = wii_dir_next(&it)) != NULL && written < max_cnt) {
                            if (fn[0] == '.') continue;
                            size_t nlen = strlen(fn) + 1u;
                            if (out0_va && pos + nlen <= out0_l) {
                                for (size_t i = 0; i < nlen; ++i) {
                                    wii_write8(cpu, out0_va + pos + (uint32_t)i, (uint8_t)fn[i]);
                                }
                                pos += (uint32_t)nlen;
                            }
                            ++written;
                        }
                        wii_dir_close(&it);
                        if (out1_p && out1_l >= 4u) {
                            wii_write32(cpu, 0x80000000u | (out1_p & 0x3FFFFFFFu), written);
                        }
                        result = 0;
                    } else {
                        wii_dir_close(&it);
                        result = -101;
                    }
                }
            } else if (ioctl == 0x0Cu && argc_in >= 1u && argc_io >= 1u) { // ISFS_GetUsage
                uint32_t in0_p = wii_read32(cpu, vec_va);
                uint32_t in0_l = wii_read32(cpu, vec_va + 4u);
                char vpath[68], host_path[1200];
                fs_read_str(cpu, in0_p, in0_l, vpath, sizeof(vpath));
                struct stat st;
                if (!nand_map_path(vpath, host_path, sizeof(host_path))) {
                    result = -101;
                } else if (stat(host_path, &st) != 0) {
                    result = -106;
                } else {
                    uint32_t blocks = 0u, inodes = 0u;
                    nand_calc_usage(host_path, &blocks, &inodes);
                    uint32_t out0_p = wii_read32(cpu, vec_va + argc_in * 8u);
                    uint32_t out0_l = wii_read32(cpu, vec_va + argc_in * 8u + 4u);
                    if (argc_io >= 2u) {
                        uint32_t out1_p = wii_read32(cpu, vec_va + (argc_in + 1u) * 8u);
                        uint32_t out1_l = wii_read32(cpu, vec_va + (argc_in + 1u) * 8u + 4u);
                        if (out0_p && out0_l >= 4u) wii_write32(cpu, 0x80000000u | (out0_p & 0x3FFFFFFFu), blocks);
                        if (out1_p && out1_l >= 4u) wii_write32(cpu, 0x80000000u | (out1_p & 0x3FFFFFFFu), inodes);
                    } else if (out0_p && out0_l >= 8u) {
                        uint32_t out0_va = 0x80000000u | (out0_p & 0x3FFFFFFFu);
                        wii_write32(cpu, out0_va + 0u, blocks);
                        wii_write32(cpu, out0_va + 4u, inodes);
                    }
                    result = 0;
                }
            } else {
                result = -101;
            }
        } else if (fd == g_hw.di_fd && vec_va) {
            if ((ioctl == 0x71u || ioctl == 0x8Du || ioctl == 0xD0u || ioctl == 0xA8u) && argc_in >= 1u && argc_io >= 1u) {
                uint32_t in_phys = wii_read32(cpu, vec_va);
                uint32_t in_len  = wii_read32(cpu, vec_va + 4u);
                uint32_t out_phys = wii_read32(cpu, vec_va + argc_in * 8u);
                uint32_t out_len  = wii_read32(cpu, vec_va + argc_in * 8u + 4u);
                uint64_t byte_off = 0;
                uint32_t read_len = out_len;
                if (in_phys && in_len >= 12u) {
                    uint32_t in_va = 0x80000000u | (in_phys & 0x3FFFFFFFu);
                    uint32_t w1 = wii_read32(cpu, in_va + 0x04u);
                    uint32_t w2 = wii_read32(cpu, in_va + 0x08u);
                    if (w1 > 0 && w1 <= out_len) read_len = w1;
                    byte_off = (uint64_t)w2 << 2;
                }
                di_serve_disc_read(cpu, byte_off, out_phys, read_len);
                result = 1;
            } else {
                for (uint32_t v = 0; v < argc_io && argc_in <= 16u && argc_io <= 16u; ++v) {
                    uint32_t buf_phys = wii_read32(cpu, vec_va + (argc_in + v) * 8u);
                    uint32_t buf_len  = wii_read32(cpu, vec_va + (argc_in + v) * 8u + 4u);
                    if (buf_phys && buf_len > 0 && buf_len <= 0x10000u) {
                        uint8_t* p = wii_translate_ptr(cpu, 0x80000000u | (buf_phys & 0x3FFFFFFFu), buf_len);
                        if (p) memset(p, 0, buf_len);
                    }
                }
                result = 1;
            }
        } else if (vec_va && argc_io > 0 && argc_io <= 16u && argc_in <= 16u) {
            for (uint32_t v = 0; v < argc_io; ++v) {
                uint32_t buf_phys = wii_read32(cpu, vec_va + (argc_in + v) * 8u);
                uint32_t buf_len  = wii_read32(cpu, vec_va + (argc_in + v) * 8u + 4u);
                if (buf_phys && buf_len > 0 && buf_len <= 0x10000u) {
                    uint8_t* p = wii_translate_ptr(cpu, 0x80000000u | (buf_phys & 0x3FFFFFFFu), buf_len);
                    if (p) memset(p, 0, buf_len);
                }
            }
        }
        if (g_hw.trace && g_hw.ipc_log_count < 64u) {
            ++g_hw.ipc_log_count;
            fprintf(stderr, "[IPC] IOCTLV(fd=%d, ioctl=0x%X, in=%u, io=%u)%s\n",
                    fd, ioctl, argc_in, argc_io, defer_reply ? " [DEFERRED]" : "");
        }
    }

    // Acknowledge PPC request (clear X1, set Y2) and raise IPC IRQ
    g_hw.ipc_ppcctrl = (g_hw.ipc_ppcctrl & ~0x01u) | 0x02u;
    g_hw.ppc_irq_flag |= 0x40000000u;

    if (!defer_reply) {
        ipc_enqueue_reply(cpu, req_phys, cmd, result);
    } else if (fd == g_hw.oh1_fd) {
        bt_flush_intr_urbs(cpu);
        bt_flush_bulk_urbs(cpu);
    }
}

uint32_t wii_mmio_read32(CPUState* cpu, uint32_t addr) {
    (void)cpu;
    uint32_t block = 0;
    uint32_t off = 0;
    decode_hollywood_mmio(addr, &block, &off);
    switch (block) {
        case 0xCC000000u: // CP
        case 0xCC001000u: // PE
            return ((uint32_t)wii_mmio_read16(cpu, addr) << 16) | (uint32_t)wii_mmio_read16(cpu, addr + 2u);
        case 0xCC002000u: // VI
            if (off + 2 < sizeof(g_hw.vi_regs)) {
                return ((uint32_t)g_hw.vi_regs[off >> 1] << 16) | g_hw.vi_regs[(off >> 1) + 1];
            }
            return 0;
        case 0xCC003000u: // PI
            if (off == 0x00u) return compute_pi_intsr();
            if (off == 0x04u) return g_hw.pi_intmr;
            if (off == 0x0Cu) return g_hw.pi_fifo_base;
            if (off == 0x10u) return g_hw.pi_fifo_end;
            if (off == 0x14u) return g_hw.pi_fifo_wp & 0x3FFFFFE0u;
            if (off == 0x2Cu) return 0x246500B1u; // Flipper/Hollywood Console Revision
            return 0;
        case 0xCC005000u: // DSP
            if (off == 0x00u) return g_hw.dsp_mail_to_dsp;
            if (off == 0x04u) {
                uint32_t m = g_hw.dsp_mail_from_dsp;
                g_hw.dsp_mail_from_dsp &= 0x7FFFFFFFu;
                return m;
            }
            return 0;
        case 0xCC006000u: // DI
            if (off == 0x00u) return g_hw.di_sr;
            if (off == 0x04u) return g_hw.di_cvr;
            if (off == 0x18u) return g_hw.di_len;
            if (off == 0x1Cu) return g_hw.di_cr & ~1u; // Transfer complete
            return 0;
        case 0xCC006400u: { // SI (4 GameCube PAD channels 0x00..0x2C + poll/comcsr/sr + SI IO buffer 0x80+)
            if (off < 0x30u) {
                uint32_t ch = off / 0x0Cu;
                uint32_t reg = off % 0x0Cu;
                if (reg == 0x00u) {
                    return g_hw.si_regs[off >> 2]; // SICxOUTBUF
                }
                if (reg == 0x04u) { // SICxINBUFH
                    if (ch == 0u && g_hw.input_cfg.input_transport != 2) {
                        if (!g_hw.si_pad_active) {
                            g_hw.si_pad_active = 1u;
                            if (!g_hw.si_pad_logged) {
                                g_hw.si_pad_logged = 1u;
                                fprintf(stderr, "[SI] GameCube PAD[0] active\n");
                            }
                        }
                        g_hw.si_regs[0x38 >> 2] &= ~0x20000000u; // Clear RDST0 on read
                        return ((g_hw.pad_buttons[0] & 0x1F7Fu) << 16) |
                               ((uint32_t)(uint8_t)(128 + g_hw.pad_stick_x[0]) << 8) |
                               (uint32_t)(uint8_t)(128 + g_hw.pad_stick_y[0]);
                    }
                    return 0x80000000u; // ERRSTAT on unconnected ports
                }
                if (reg == 0x08u) { // SICxINBUFL
                    if (ch == 0u && g_hw.input_cfg.input_transport != 2) {
                        return ((uint32_t)(uint8_t)(128 + g_hw.pad_cstick_x[0]) << 24) |
                               ((uint32_t)(uint8_t)(128 + g_hw.pad_cstick_y[0]) << 16) |
                               ((uint32_t)g_hw.pad_trig_l[0] << 8) |
                               (uint32_t)g_hw.pad_trig_r[0];
                    }
                    return 0u;
                }
            }
            if (off == 0x38u) { // SISR: ports 1..3 NOREP, port 0 connected unless forced WPAD
                uint32_t sr = g_hw.si_regs[0x38 >> 2] | 0x00080808u;
                if (g_hw.input_cfg.input_transport == 2) sr |= 0x08000000u;
                return sr;
            }
            if (off < sizeof(g_hw.si_regs)) return g_hw.si_regs[off >> 2];
            return 0;
        }
        case 0xCC006800u: { // EXI
            uint32_t ch = off / 0x14u;
            uint32_t reg = (off % 0x14u) >> 2;
            if (ch < 3 && reg < 5) {
                if (reg == 4 && ch == 0) {
                    return (uint32_t)time(NULL); // RTC seconds
                }
                return g_hw.exi_regs[ch][reg];
            }
            return 0;
        }
        case 0xCC006C00u: // AI
            if (off == 0x00u) return g_hw.ai_ctrl;
            if (off == 0x04u) return g_hw.ai_vol;
            if (off == 0x08u) return g_hw.ai_scnt++;
            return 0;
        case 0xCD000000u: // Hollywood IPC / IRQs / GPIO
            if (off == 0x00u) return g_hw.ipc_ppcmsg;
            if (off == 0x04u) return g_hw.ipc_ppcctrl;
            if (off == 0x08u) return g_hw.ipc_armmsg;
            if (off == 0x0Cu) return g_hw.ipc_armctrl;
            if (off == 0x30u) return g_hw.ppc_irq_flag;
            if (off == 0x34u) return g_hw.ppc_irq_mask;
            if (off == 0xC0u || off == 0xC8u) return g_hw.holly_gpio;
            return 0;
        default:
            return 0;
    }
}

static inline int16_t dsp_clamp_s16(int32_t v) {
    if (v > 32767) return 32767;
    if (v < -32768) return -32768;
    return (int16_t)v;
}

static inline uint16_t dsp_clamp_vol(int32_t v) {
    if (v < 0) return 0u;
    if (v > 0xFFFF) return 0xFFFFu;
    return (uint16_t)v;
}

static inline uint32_t dsp_phys_to_va(uint32_t phys) {
    // Map Wii physical MEM1 (0x00..0x01 -> 0x80..0x81) and MEM2 (0x10..0x13 -> 0x90..0x93)
    return 0x80000000u | (phys & 0x1FFFFFFFu);
}

static inline void dsp_reload_adpcm_loop(CPUState* cpu, uint32_t pb_va, uint16_t type,
                                         uint32_t curr_addr, uint16_t* io_pred_scale,
                                         int16_t* io_yn1, int16_t* io_yn2) {
    if (type == 0u) {
        *io_pred_scale = wii_read16(cpu, pb_va + 180u);
        *io_yn1 = (int16_t)wii_read16(cpu, pb_va + 182u);
        *io_yn2 = (int16_t)wii_read16(cpu, pb_va + 184u);
    } else if ((curr_addr & 0x0Fu) >= 2u) {
        uint32_t lhva = dsp_phys_to_va((curr_addr & ~0x0Fu) >> 1);
        *io_pred_scale = wii_translate_ptr(cpu, lhva, 1u) ? (uint16_t)wii_read8(cpu, lhva) : 0u;
    }
}

static void dsp_exec_ax_cmd_list(CPUState* cpu, uint32_t cl_addr) {
    if (!cpu || !cl_addr) return;
    uint32_t cl_va = dsp_phys_to_va(cl_addr);
    int32_t mix_l[96];
    int32_t mix_r[96];
    int32_t mix_s[96];
    int32_t aux_l[3][96];
    int32_t aux_r[3][96];
    int32_t aux_s[3][96];
    memset(mix_l, 0, sizeof(mix_l));
    memset(mix_r, 0, sizeof(mix_r));
    memset(mix_s, 0, sizeof(mix_s));
    memset(aux_l, 0, sizeof(aux_l));
    memset(aux_r, 0, sizeof(aux_r));
    memset(aux_s, 0, sizeof(aux_s));

    uint32_t active_voices = 0u;
    uint32_t sfx_voices = 0u;
    uint32_t strm_voices = 0u;
    uint16_t first_fmt = 0u;
    uint16_t first_srctype = 0u;
    uint32_t first_caddr = 0u;
    uint32_t first_ratio = 0u;
    uint32_t first_mctrl = 0u;
    uint16_t first_vl = 0u, first_vr = 0u, first_ve = 0u;
    uint16_t sfx_fmt = 0u, sfx_srctype = 0u, sfx_vl = 0u, sfx_vr = 0u, sfx_ve = 0u;
    uint16_t sfx_lpf = 0u, sfx_bq = 0u, sfx_loop = 0u;
    int16_t  sfx_ved = 0;
    uint32_t sfx_caddr = 0u, sfx_end = 0u, sfx_ratio = 0u, sfx_mctrl = 0u;
    int32_t  sfx_peak = 0;
    int32_t  sfx_best_peak = -1;
    int      sfx_has_any = 0;

    uint32_t pc = 0u;
    int has_sur_fold = 0;
    for (uint32_t guard = 0u; guard < 128u; ++guard) {
        uint16_t op = wii_read16(cpu, cl_va + pc * 2u);
        if (op == 0x000Eu || op == 0x000Fu) {
            break; // AXCL_OP_END
        } else if (op == 0x0000u) {
            pc += 3u;
        } else if (op == 0x0001u || op == 0x0002u || op == 0x0003u) {
            uint32_t val_addr = ((uint32_t)wii_read16(cpu, cl_va + (pc + 1u) * 2u) << 16) |
                                (uint32_t)wii_read16(cpu, cl_va + (pc + 2u) * 2u);
            pc += 3u;
            if (val_addr != 0u) {
                uint32_t val_va = dsp_phys_to_va(val_addr);
                uint32_t need = (op == 0x0003u) ? (2u * 96u * 4u) : (96u * 4u);
                if (wii_translate_ptr(cpu, val_va, need)) {
                    has_sur_fold = 1;
                    if (op == 0x0001u) {
                        for (int si = 0; si < 96; ++si) {
                            int32_t v = (int32_t)wii_read32(cpu, val_va + (uint32_t)si * 4u);
                            mix_l[si] += v;
                            mix_r[si] += v;
                        }
                    } else if (op == 0x0002u) {
                        for (int si = 0; si < 96; ++si) {
                            int32_t v = (int32_t)wii_read32(cpu, val_va + (uint32_t)si * 4u);
                            mix_l[si] -= v;
                            mix_r[si] += v;
                        }
                    } else {
                        for (int si = 0; si < 96; ++si) {
                            mix_l[si] += (int32_t)wii_read32(cpu, val_va + (uint32_t)si * 4u);
                            mix_r[si] -= (int32_t)wii_read32(cpu, val_va + (uint32_t)(96 + si) * 4u);
                        }
                    }
                }
            }
        } else if (op == 0x0004u) {
            uint32_t pb_addr = ((uint32_t)wii_read16(cpu, cl_va + (pc + 1u) * 2u) << 16) |
                               (uint32_t)wii_read16(cpu, cl_va + (pc + 2u) * 2u);
            pc += 3u;
            uint32_t vcount = 0u;
            while (pb_addr != 0u && vcount < 256u) {
                ++vcount;
                uint32_t pb_va = dsp_phys_to_va(pb_addr);
                if (!wii_translate_ptr(cpu, pb_va, 320u)) break;
                uint32_t next_pb = wii_read32(cpu, pb_va + 0u);
                uint16_t state = wii_read16(cpu, pb_va + 16u);
                if (state == 1u) {
                    // AXPBWii layout (320 bytes / 160 words):
                    //   +12: mixer_ctrl (u32), +16: state, +18: type (0=normal, 1=stream)
                    //   +20..+67: PBMIX (vL=+20, dL=+22, vR=+24, dR=+26, AuxA=+28..35, AuxB=+36..43, AuxC=+44..51, S=+52..55, AuxAS=+56..59, AuxBS=+60..63, AuxCS=+64..67)
                    //   +68..+81: PBITD, +82..+105: PBDPOP
                    //   +106: PBVE (vol=+106, delta=+108)
                    //   +110: PBADDR (loop_flag=+110, format=+112, loop_addr=+114, end_addr=+118, cur_addr=+122)
                    //   +126: PBADPCM (coefs[16]=+126..+157, gain=+158, pred_scale=+160, yn1=+162, yn2=+164)
                    //   +166: PBSRC (ratio_hi=+166, ratio_lo=+168, frac=+170, last[4]=+172..+179)
                    //   +180: PBADPCMLOOP (loop_pred_scale=+180, loop_yn1=+182, loop_yn2=+184)
                    uint16_t src_type = wii_read16(cpu, pb_va + 8u);
                    uint32_t mctrl = wii_read32(cpu, pb_va + 12u);
                    uint16_t type = wii_read16(cpu, pb_va + 18u);
                    uint16_t vL = wii_read16(cpu, pb_va + 20u);
                    int16_t  dL = (int16_t)wii_read16(cpu, pb_va + 22u);
                    uint16_t vR = wii_read16(cpu, pb_va + 24u);
                    int16_t  dR = (int16_t)wii_read16(cpu, pb_va + 26u);
                    uint16_t vAuxL[3], vAuxR[3], vAuxS[3];
                    int16_t  dAuxL[3], dAuxR[3], dAuxS[3];
                    for (int a = 0; a < 3; ++a) {
                        vAuxL[a] = wii_read16(cpu, pb_va + 28u + (uint32_t)a * 8u);
                        dAuxL[a] = (int16_t)wii_read16(cpu, pb_va + 30u + (uint32_t)a * 8u);
                        vAuxR[a] = wii_read16(cpu, pb_va + 32u + (uint32_t)a * 8u);
                        dAuxR[a] = (int16_t)wii_read16(cpu, pb_va + 34u + (uint32_t)a * 8u);
                        vAuxS[a] = wii_read16(cpu, pb_va + 56u + (uint32_t)a * 4u);
                        dAuxS[a] = (int16_t)wii_read16(cpu, pb_va + 58u + (uint32_t)a * 4u);
                    }
                    uint16_t vS = wii_read16(cpu, pb_va + 52u);
                    int16_t  dS = (int16_t)wii_read16(cpu, pb_va + 54u);
                    uint16_t ve_vol = wii_read16(cpu, pb_va + 106u);
                    int16_t  ve_delta = (int16_t)wii_read16(cpu, pb_va + 108u);

                    uint16_t loop_flag = wii_read16(cpu, pb_va + 110u);
                    uint16_t format = wii_read16(cpu, pb_va + 112u);
                    uint32_t loop_addr = wii_read32(cpu, pb_va + 114u);
                    uint32_t end_addr  = wii_read32(cpu, pb_va + 118u);
                    uint32_t curr_addr = wii_read32(cpu, pb_va + 122u);

                    int valid_fmt = (format == 0u || format == 10u || format == 25u);
                    if (!valid_fmt || curr_addr == 0u || end_addr == 0u) {
                        wii_write16(cpu, pb_va + 16u, 0u);
                        pb_addr = next_pb;
                        continue;
                    }

                    int16_t coefs[16];
                    for (int k = 0; k < 16; ++k) {
                        coefs[k] = (int16_t)wii_read16(cpu, pb_va + 126u + (uint32_t)k * 2u);
                    }
                    uint16_t adpcm_gain = wii_read16(cpu, pb_va + 158u);
                    uint16_t pred_scale = wii_read16(cpu, pb_va + 160u);
                    int16_t yn1 = (int16_t)wii_read16(cpu, pb_va + 162u);
                    int16_t yn2 = (int16_t)wii_read16(cpu, pb_va + 164u);

                    // AXPBWii src_type (+8): 0 = 4-Tap Polyphase, 1 = Linear, 2 = None (1:1 bypass)
                    uint32_t ratio = (src_type == 2u)
                        ? 0x10000u
                        : (((uint32_t)wii_read16(cpu, pb_va + 166u) << 16) |
                           (uint32_t)wii_read16(cpu, pb_va + 168u));
                    if (ratio > 0x40000u) ratio = 0x40000u;
                    uint32_t frac = (src_type == 2u) ? 0u : (uint32_t)wii_read16(cpu, pb_va + 170u);
                    int16_t last[4];
                    for (int k = 0; k < 4; ++k) {
                        last[k] = (int16_t)wii_read16(cpu, pb_va + 172u + (uint32_t)k * 2u);
                    }
                    uint16_t lpf_on  = wii_read16(cpu, pb_va + 186u);
                    int16_t  lpf_yn1 = (int16_t)wii_read16(cpu, pb_va + 188u);
                    uint16_t lpf_a0  = wii_read16(cpu, pb_va + 190u);
                    uint16_t lpf_b0  = wii_read16(cpu, pb_va + 192u);
                    uint16_t bq_on   = wii_read16(cpu, pb_va + 194u);
                    int16_t  bq_xn1  = (int16_t)wii_read16(cpu, pb_va + 196u);
                    int16_t  bq_xn2  = (int16_t)wii_read16(cpu, pb_va + 198u);
                    int16_t  bq_yn1  = (int16_t)wii_read16(cpu, pb_va + 200u);
                    int16_t  bq_yn2  = (int16_t)wii_read16(cpu, pb_va + 202u);
                    int16_t  bq_b0   = (int16_t)wii_read16(cpu, pb_va + 204u);
                    int16_t  bq_b1   = (int16_t)wii_read16(cpu, pb_va + 206u);
                    int16_t  bq_b2   = (int16_t)wii_read16(cpu, pb_va + 208u);
                    int16_t  bq_a1   = (int16_t)wii_read16(cpu, pb_va + 210u);
                    int16_t  bq_a2   = (int16_t)wii_read16(cpu, pb_va + 212u);

                    if (active_voices == 0u) {
                        first_fmt = format;
                        first_srctype = src_type;
                        first_caddr = curr_addr;
                        first_ratio = ratio;
                        first_mctrl = mctrl;
                        first_vl = vL;
                        first_vr = vR;
                        first_ve = ve_vol;
                    }
                    ++active_voices;
                    uint32_t v_init_caddr = curr_addr;
                    uint16_t v_init_vl = vL, v_init_vr = vR, v_init_ve = ve_vol;
                    if (type == 0u) {
                        ++sfx_voices;
                    } else {
                        ++strm_voices;
                    }

                    if (src_type != 2u && ratio != 0x10000u) ++g_hw.diag_ax_src_voices;
                    if (lpf_on == 1u || bq_on == 2u) ++g_hw.diag_ax_flt_voices;
                    // Wii AXPBWii mixer_control (32-bit):
                    //   Main: 0x01=L, 0x02=R, 0x04=L/R ramp, 0x08=S, 0x10=S+S_RAMP
                    //   AuxA (bits 16..20), AuxB (bits 21..25), AuxC (bits 26..30): 5 bits per bus
                    int ramp_lr = (mctrl & 0x00000004u) != 0u;
                    int do_l    = ((mctrl & 0x00000001u) != 0u) || (ramp_lr && ((mctrl & 0x00000003u) == 0u));
                    int do_r    = ((mctrl & 0x00000002u) != 0u) || (ramp_lr && ((mctrl & 0x00000003u) == 0u));
                    int ramp_l  = do_l && ramp_lr;
                    int ramp_r  = do_r && ramp_lr;
                    int ramp_s  = (mctrl & 0x00000010u) != 0u;
                    int do_s    = ((mctrl & 0x00000008u) != 0u) || ramp_s;
                    int any_aux = (mctrl & 0x7FFF0000u) != 0u;

                    int32_t v_sfx_peak = 0;
                    int16_t dpop_l = 0, dpop_r = 0, dpop_s = 0;
                    int16_t dpop_aux_l[3] = { 0, 0, 0 };
                    int16_t dpop_aux_r[3] = { 0, 0, 0 };
                    int16_t dpop_aux_s[3] = { 0, 0, 0 };

                    int reads_stopped = 0;
                    for (int si = 0; si < 96; ++si) {
                        if (ratio > 0u) {
                            frac += ratio;
                            while (frac >= 0x10000u) {
                                frac -= 0x10000u;
                                int16_t s = 0;
                                if (!reads_stopped) {
                                    if (curr_addr > end_addr) {
                                        if (loop_flag && loop_addr != 0u) {
                                            curr_addr = loop_addr;
                                            if (format == 0u) {
                                                dsp_reload_adpcm_loop(cpu, pb_va, type, curr_addr,
                                                                      &pred_scale, &yn1, &yn2);
                                            }
                                        } else {
                                            state = 0u;
                                            reads_stopped = 1;
                                            if (loop_addr != 0u) curr_addr = loop_addr;
                                        }
                                    }
                                    if (!reads_stopped) {
                                        if (format == 10u) {
                                            uint32_t va = dsp_phys_to_va(curr_addr << 1);
                                            s = wii_translate_ptr(cpu, va, 2u) ? (int16_t)wii_read16(cpu, va) : 0;
                                            if (adpcm_gain != 0u && adpcm_gain != 0x0800u) {
                                                s = dsp_clamp_s16((int32_t)(((int64_t)s * (int64_t)adpcm_gain) >> 11));
                                            }
                                            curr_addr += 1u;
                                        } else if (format == 25u) {
                                            uint32_t va = dsp_phys_to_va(curr_addr);
                                            s = wii_translate_ptr(cpu, va, 1u) ? (int16_t)(((int32_t)(int8_t)wii_read8(cpu, va)) * 256) : 0;
                                            if (adpcm_gain != 0u && adpcm_gain != 0x0800u) {
                                                s = dsp_clamp_s16((int32_t)(((int64_t)s * (int64_t)adpcm_gain) >> 11));
                                            }
                                            curr_addr += 1u;
                                        } else if (format == 0u) {
                                            if ((curr_addr & 0x0Fu) < 2u) {
                                                uint32_t hva = dsp_phys_to_va((curr_addr & ~0x0Fu) >> 1);
                                                pred_scale = wii_translate_ptr(cpu, hva, 1u) ? (uint16_t)wii_read8(cpu, hva) : 0u;
                                                curr_addr = (curr_addr & ~0x0Fu) + 2u;
                                                if (curr_addr > end_addr) {
                                                    if (loop_flag && loop_addr != 0u) {
                                                        curr_addr = loop_addr;
                                                        dsp_reload_adpcm_loop(cpu, pb_va, type, curr_addr,
                                                                              &pred_scale, &yn1, &yn2);
                                                        if ((curr_addr & 0x0Fu) < 2u) {
                                                            uint32_t lhva = dsp_phys_to_va((curr_addr & ~0x0Fu) >> 1);
                                                            pred_scale = wii_translate_ptr(cpu, lhva, 1u) ? (uint16_t)wii_read8(cpu, lhva) : 0u;
                                                            curr_addr = (curr_addr & ~0x0Fu) + 2u;
                                                        }
                                                    } else {
                                                        state = 0u;
                                                        reads_stopped = 1;
                                                        if (loop_addr != 0u) curr_addr = loop_addr;
                                                    }
                                                }
                                            }
                                            if (!reads_stopped) {
                                                uint32_t bva = dsp_phys_to_va(curr_addr >> 1);
                                                uint8_t byte_val = wii_translate_ptr(cpu, bva, 1u) ? wii_read8(cpu, bva) : 0u;
                                                int32_t nib = ((curr_addr & 1u) == 0u) ? ((byte_val >> 4) & 0x0F) : (byte_val & 0x0F);
                                                if (nib >= 8) nib -= 16;
                                                int32_t pred_idx = (pred_scale >> 4) & 7;
                                                int64_t scale = 1LL << (pred_scale & 0x0Fu);
                                                int64_t c1 = (int64_t)coefs[pred_idx * 2];
                                                int64_t c2 = (int64_t)coefs[pred_idx * 2 + 1];
                                                int64_t val = (((int64_t)nib * scale) << 11) + 1024LL + (c1 * (int64_t)yn1) + (c2 * (int64_t)yn2);
                                                int64_t shifted = val >> 11;
                                                if (shifted > 32767LL) shifted = 32767LL;
                                                if (shifted < -32768LL) shifted = -32768LL;
                                                s = (int16_t)shifted;
                                                yn2 = yn1;
                                                yn1 = s;
                                                curr_addr += 1u;
                                            }
                                        }
                                        if (!reads_stopped && curr_addr > end_addr) {
                                            if (loop_flag && loop_addr != 0u) {
                                                curr_addr = loop_addr;
                                                if (format == 0u) {
                                                    dsp_reload_adpcm_loop(cpu, pb_va, type, curr_addr,
                                                                          &pred_scale, &yn1, &yn2);
                                                    if ((curr_addr & 0x0Fu) < 2u) {
                                                        uint32_t lhva = dsp_phys_to_va((curr_addr & ~0x0Fu) >> 1);
                                                        pred_scale = wii_translate_ptr(cpu, lhva, 1u) ? (uint16_t)wii_read8(cpu, lhva) : 0u;
                                                        curr_addr = (curr_addr & ~0x0Fu) + 2u;
                                                    }
                                                }
                                            } else {
                                                state = 0u;
                                                reads_stopped = 1;
                                                if (loop_addr != 0u) curr_addr = loop_addr;
                                            }
                                        }
                                    }
                                }
                                last[0] = last[1];
                                last[1] = last[2];
                                last[2] = last[3];
                                last[3] = s;
                            }
                        }
                        int32_t samp;
                        if (src_type == 2u) {
                            samp = (int32_t)last[3];
                        } else if (src_type == 1u) {
                            samp = (int32_t)last[2] + ((((int32_t)last[3] - (int32_t)last[2]) * (int32_t)frac) >> 16);
                        } else if (ratio == 0x10000u && frac == 0u) {
                            samp = (int32_t)last[1];
                        } else {
                            // 4-tap Catmull-Rom cubic interpolation between last[1] and last[2]
                            double t = (double)frac * (1.0 / 65536.0);
                            double y0 = (double)last[0], y1 = (double)last[1];
                            double y2 = (double)last[2], y3 = (double)last[3];
                            double a0 = -0.5 * y0 + 1.5 * y1 - 1.5 * y2 + 0.5 * y3;
                            double a1 = y0 - 2.5 * y1 + 2.0 * y2 - 0.5 * y3;
                            double a2 = -0.5 * y0 + 0.5 * y2;
                            double out = ((a0 * t + a1) * t + a2) * t + y1;
                            samp = (int32_t)dsp_clamp_s16((int32_t)lrint(out));
                        }
                        // On Wii DSP (AXVoice), PBVE volume envelope runs before LPF and Biquad filters
                        int32_t samp_ve = (int32_t)dsp_clamp_s16((int32_t)(((int64_t)samp * (int64_t)ve_vol) >> 15));
                        ve_vol = dsp_clamp_vol((int32_t)ve_vol + (int32_t)ve_delta);
                        if (lpf_on == 1u) {
                            int32_t y = (int32_t)((((int64_t)lpf_a0 * (int64_t)samp_ve) + ((int64_t)lpf_b0 * (int64_t)lpf_yn1)) >> 15);
                            lpf_yn1 = dsp_clamp_s16(y);
                            samp_ve = (int32_t)lpf_yn1;
                        }
                        if (bq_on == 2u) {
                            int64_t acc = (int64_t)bq_b0 * (int64_t)samp_ve
                                        + (int64_t)bq_b1 * (int64_t)bq_xn1
                                        + (int64_t)bq_b2 * (int64_t)bq_xn2
                                        + (int64_t)bq_a1 * (int64_t)bq_yn1
                                        + (int64_t)bq_a2 * (int64_t)bq_yn2;
                            acc <<= 2;
                            acc += (acc & 0x10000LL) ? 0x8000LL : 0x7FFFLL;
                            int16_t y = dsp_clamp_s16((int32_t)(acc >> 16));
                            bq_xn2 = bq_xn1;
                            bq_xn1 = (int16_t)samp_ve;
                            bq_yn2 = bq_yn1;
                            bq_yn1 = y;
                            samp_ve = (int32_t)y;
                        }
                        int32_t add_l = do_l ? (int32_t)dsp_clamp_s16((int32_t)(((int64_t)samp_ve * (int64_t)vL) >> 15)) : 0;
                        int32_t add_r = do_r ? (int32_t)dsp_clamp_s16((int32_t)(((int64_t)samp_ve * (int64_t)vR) >> 15)) : 0;
                        int32_t add_s = do_s ? (int32_t)dsp_clamp_s16((int32_t)(((int64_t)samp_ve * (int64_t)vS) >> 15)) : 0;
                        mix_l[si] += add_l;
                        mix_r[si] += add_r;
                        mix_s[si] += add_s;
                        dpop_l = (int16_t)add_l;
                        dpop_r = (int16_t)add_r;
                        dpop_s = (int16_t)add_s;
                        if (type == 0u) {
                            int32_t al = (add_l < 0 ? -add_l : add_l);
                            int32_t ar = (add_r < 0 ? -add_r : add_r);
                            int32_t as_ = (add_s < 0 ? -add_s : add_s);
                            if (al > v_sfx_peak) v_sfx_peak = al;
                            if (ar > v_sfx_peak) v_sfx_peak = ar;
                            if (as_ > v_sfx_peak) v_sfx_peak = as_;
                        }

                        if (any_aux) {
                            for (int a = 0; a < 3; ++a) {
                                uint32_t sh = 16u + (uint32_t)a * 5u;
                                uint32_t am = (mctrl >> sh) & 0x1Fu;
                                if (!am) continue;
                                int aux_ramp_lr = (am & 0x04u) != 0u;
                                int aux_do_l = ((am & 0x01u) != 0u) || (aux_ramp_lr && ((am & 0x03u) == 0u));
                                int aux_do_r = ((am & 0x02u) != 0u) || (aux_ramp_lr && ((am & 0x03u) == 0u));
                                int aux_ramp_s = (am & 0x10u) != 0u;
                                int aux_do_s = ((am & 0x08u) != 0u) || aux_ramp_s;
                                if (aux_do_l) {
                                    int32_t al_add = (int32_t)dsp_clamp_s16((int32_t)(((int64_t)samp_ve * (int64_t)vAuxL[a]) >> 15));
                                    aux_l[a][si] += al_add;
                                    dpop_aux_l[a] = (int16_t)al_add;
                                }
                                if (aux_do_r) {
                                    int32_t ar_add = (int32_t)dsp_clamp_s16((int32_t)(((int64_t)samp_ve * (int64_t)vAuxR[a]) >> 15));
                                    aux_r[a][si] += ar_add;
                                    dpop_aux_r[a] = (int16_t)ar_add;
                                }
                                if (aux_do_s) {
                                    int32_t as_add = (int32_t)dsp_clamp_s16((int32_t)(((int64_t)samp_ve * (int64_t)vAuxS[a]) >> 15));
                                    aux_s[a][si] += as_add;
                                    dpop_aux_s[a] = (int16_t)as_add;
                                }
                                if (aux_do_l && aux_ramp_lr) {
                                    vAuxL[a] = dsp_clamp_vol((int32_t)vAuxL[a] + (int32_t)dAuxL[a]);
                                }
                                if (aux_do_r && aux_ramp_lr) {
                                    vAuxR[a] = dsp_clamp_vol((int32_t)vAuxR[a] + (int32_t)dAuxR[a]);
                                }
                                if (aux_ramp_s) {
                                    vAuxS[a] = dsp_clamp_vol((int32_t)vAuxS[a] + (int32_t)dAuxS[a]);
                                }
                            }
                        }

                        if (ramp_l) vL = dsp_clamp_vol((int32_t)vL + (int32_t)dL);
                        if (ramp_r) vR = dsp_clamp_vol((int32_t)vR + (int32_t)dR);
                        if (ramp_s) vS = dsp_clamp_vol((int32_t)vS + (int32_t)dS);
                    }

                    if (type == 0u) {
                        if (v_sfx_peak > sfx_peak) sfx_peak = v_sfx_peak;
                        if (!sfx_has_any || v_sfx_peak > sfx_best_peak) {
                            sfx_has_any = 1;
                            sfx_best_peak = v_sfx_peak;
                            sfx_fmt = format;
                            sfx_srctype = src_type;
                            sfx_caddr = v_init_caddr;
                            sfx_end = end_addr;
                            sfx_loop = loop_flag;
                            sfx_ratio = ratio;
                            sfx_mctrl = mctrl;
                            sfx_vl = v_init_vl;
                            sfx_vr = v_init_vr;
                            sfx_ve = v_init_ve;
                            sfx_ved = ve_delta;
                            sfx_lpf = lpf_on;
                            sfx_bq = bq_on;
                        }
                    }

                    wii_write16(cpu, pb_va + 16u, state);
                    if (ramp_l) wii_write16(cpu, pb_va + 20u, vL);
                    if (ramp_r) wii_write16(cpu, pb_va + 24u, vR);
                    if (ramp_s) wii_write16(cpu, pb_va + 52u, vS);
                    if (any_aux) {
                        for (int a = 0; a < 3; ++a) {
                            uint32_t sh = 16u + (uint32_t)a * 5u;
                            uint32_t am = (mctrl >> sh) & 0x1Fu;
                            int aux_ramp_lr = (am & 0x04u) != 0u;
                            int aux_do_l = ((am & 0x01u) != 0u) || (aux_ramp_lr && ((am & 0x03u) == 0u));
                            int aux_do_r = ((am & 0x02u) != 0u) || (aux_ramp_lr && ((am & 0x03u) == 0u));
                            if (aux_do_l && aux_ramp_lr) {
                                wii_write16(cpu, pb_va + 28u + (uint32_t)a * 8u, vAuxL[a]);
                            }
                            if (aux_do_r && aux_ramp_lr) {
                                wii_write16(cpu, pb_va + 32u + (uint32_t)a * 8u, vAuxR[a]);
                            }
                            if (am & 0x10u) {
                                wii_write16(cpu, pb_va + 56u + (uint32_t)a * 4u, vAuxS[a]);
                            }
                        }
                    }
                    wii_write16(cpu, pb_va + 82u, (uint16_t)dpop_l);
                    wii_write16(cpu, pb_va + 84u, (uint16_t)dpop_aux_l[0]);
                    wii_write16(cpu, pb_va + 86u, (uint16_t)dpop_aux_l[1]);
                    wii_write16(cpu, pb_va + 88u, (uint16_t)dpop_aux_l[2]);
                    wii_write16(cpu, pb_va + 90u, (uint16_t)dpop_r);
                    wii_write16(cpu, pb_va + 92u, (uint16_t)dpop_aux_r[0]);
                    wii_write16(cpu, pb_va + 94u, (uint16_t)dpop_aux_r[1]);
                    wii_write16(cpu, pb_va + 96u, (uint16_t)dpop_aux_r[2]);
                    wii_write16(cpu, pb_va + 98u, (uint16_t)dpop_s);
                    wii_write16(cpu, pb_va + 100u, (uint16_t)dpop_aux_s[0]);
                    wii_write16(cpu, pb_va + 102u, (uint16_t)dpop_aux_s[1]);
                    wii_write16(cpu, pb_va + 104u, (uint16_t)dpop_aux_s[2]);
                    wii_write16(cpu, pb_va + 106u, ve_vol);
                    wii_write32(cpu, pb_va + 122u, curr_addr);
                    wii_write16(cpu, pb_va + 160u, pred_scale);
                    wii_write16(cpu, pb_va + 162u, (uint16_t)yn1);
                    wii_write16(cpu, pb_va + 164u, (uint16_t)yn2);
                    wii_write16(cpu, pb_va + 170u, (uint16_t)(frac & 0xFFFFu));
                    for (int k = 0; k < 4; ++k) {
                        wii_write16(cpu, pb_va + 172u + (uint32_t)k * 2u, (uint16_t)last[k]);
                    }
                    if (lpf_on == 1u) {
                        wii_write16(cpu, pb_va + 188u, (uint16_t)lpf_yn1);
                    }
                    if (bq_on == 2u) {
                        wii_write16(cpu, pb_va + 196u, (uint16_t)bq_xn1);
                        wii_write16(cpu, pb_va + 198u, (uint16_t)bq_xn2);
                        wii_write16(cpu, pb_va + 200u, (uint16_t)bq_yn1);
                        wii_write16(cpu, pb_va + 202u, (uint16_t)bq_yn2);
                    }
                } else {
                    int16_t dpop[12];
                    int has_dpop = 0;
                    for (int di = 0; di < 12; ++di) {
                        dpop[di] = (int16_t)wii_read16(cpu, pb_va + 82u + (uint32_t)di * 2u);
                        if (dpop[di] != 0) has_dpop = 1;
                    }
                    if (has_dpop) {
                        for (int si = 0; si < 96; ++si) {
                            int32_t sc = 96 - si;
                            mix_l[si]    += ((int32_t)dpop[0]  * sc) / 96;
                            aux_l[0][si] += ((int32_t)dpop[1]  * sc) / 96;
                            aux_l[1][si] += ((int32_t)dpop[2]  * sc) / 96;
                            aux_l[2][si] += ((int32_t)dpop[3]  * sc) / 96;
                            mix_r[si]    += ((int32_t)dpop[4]  * sc) / 96;
                            aux_r[0][si] += ((int32_t)dpop[5]  * sc) / 96;
                            aux_r[1][si] += ((int32_t)dpop[6]  * sc) / 96;
                            aux_r[2][si] += ((int32_t)dpop[7]  * sc) / 96;
                            mix_s[si]    += ((int32_t)dpop[8]  * sc) / 96;
                            aux_s[0][si] += ((int32_t)dpop[9]  * sc) / 96;
                            aux_s[1][si] += ((int32_t)dpop[10] * sc) / 96;
                            aux_s[2][si] += ((int32_t)dpop[11] * sc) / 96;
                        }
                        for (int di = 0; di < 12; ++di) {
                            wii_write16(cpu, pb_va + 82u + (uint32_t)di * 2u, 0u);
                        }
                    }
                }
                pb_addr = next_pb;
            }
        } else if (op == 0x0005u || op == 0x0006u || op == 0x0007u) {
            int aux_idx = (int)(op - 0x0005u);
            uint16_t avol = wii_read16(cpu, cl_va + (pc + 1u) * 2u);
            uint32_t up_addr = ((uint32_t)wii_read16(cpu, cl_va + (pc + 2u) * 2u) << 16) |
                               (uint32_t)wii_read16(cpu, cl_va + (pc + 3u) * 2u);
            uint32_t dn_addr = ((uint32_t)wii_read16(cpu, cl_va + (pc + 4u) * 2u) << 16) |
                               (uint32_t)wii_read16(cpu, cl_va + (pc + 5u) * 2u);
            pc += 6u;
            if (dn_addr != 0u && avol != 0u) {
                uint32_t dn_va = dsp_phys_to_va(dn_addr);
                if (wii_translate_ptr(cpu, dn_va, 96u * 3u * 4u)) {
                    for (int si = 0; si < 96; ++si) {
                        int32_t al = (int32_t)wii_read32(cpu, dn_va + (uint32_t)si * 4u);
                        int32_t ar = (int32_t)wii_read32(cpu, dn_va + (uint32_t)(96 + si) * 4u);
                        int32_t as = (int32_t)wii_read32(cpu, dn_va + (uint32_t)(192 + si) * 4u);
                        mix_l[si] += (int32_t)(((int64_t)al * (int64_t)avol) >> 15);
                        mix_r[si] += (int32_t)(((int64_t)ar * (int64_t)avol) >> 15);
                        mix_s[si] += (int32_t)(((int64_t)as * (int64_t)avol) >> 15);
                    }
                }
            }
            if (up_addr != 0u) {
                uint32_t up_va = dsp_phys_to_va(up_addr);
                if (wii_translate_ptr(cpu, up_va, 96u * 3u * 4u)) {
                    for (int si = 0; si < 96; ++si) {
                        wii_write32(cpu, up_va + (uint32_t)si * 4u, (uint32_t)aux_l[aux_idx][si]);
                        wii_write32(cpu, up_va + (uint32_t)(96 + si) * 4u, (uint32_t)aux_r[aux_idx][si]);
                        wii_write32(cpu, up_va + (uint32_t)(192 + si) * 4u, (uint32_t)aux_s[aux_idx][si]);
                    }
                }
            }
        } else if (op == 0x0008u || op == 0x0009u) {
            int aux_idx = (op == 0x0009u) ? 1 : 0;
            uint16_t avol = wii_read16(cpu, cl_va + (pc + 1u) * 2u);
            uint32_t addrs[6];
            for (int i = 0; i < 6; ++i) {
                addrs[i] = ((uint32_t)wii_read16(cpu, cl_va + (pc + 2u + (uint32_t)i * 2u) * 2u) << 16) |
                           (uint32_t)wii_read16(cpu, cl_va + (pc + 3u + (uint32_t)i * 2u) * 2u);
            }
            pc += 14u;
            if (avol != 0u) {
                int32_t* mix_dest[4] = { mix_l, mix_r, mix_s, aux_l[2] };
                for (int mi = 0; mi < 4; ++mi) {
                    if (addrs[2 + mi] == 0u) continue;
                    uint32_t mva = dsp_phys_to_va(addrs[2 + mi]);
                    if (wii_translate_ptr(cpu, mva, 96u * 4u)) {
                        for (int si = 0; si < 96; ++si) {
                            int32_t v = (int32_t)wii_read32(cpu, mva + (uint32_t)si * 4u);
                            mix_dest[mi][si] += (int32_t)(((int64_t)v * (int64_t)avol) >> 15);
                        }
                    }
                }
            }
            if (addrs[0] != 0u) {
                uint32_t u0_va = dsp_phys_to_va(addrs[0]);
                if (wii_translate_ptr(cpu, u0_va, 96u * 3u * 4u)) {
                    for (int si = 0; si < 96; ++si) {
                        wii_write32(cpu, u0_va + (uint32_t)si * 4u, (uint32_t)aux_l[aux_idx][si]);
                        wii_write32(cpu, u0_va + (uint32_t)(96 + si) * 4u, (uint32_t)aux_r[aux_idx][si]);
                        wii_write32(cpu, u0_va + (uint32_t)(192 + si) * 4u, (uint32_t)aux_s[aux_idx][si]);
                    }
                }
            }
            if (addrs[1] != 0u) {
                uint32_t u1_va = dsp_phys_to_va(addrs[1]);
                const int32_t* auxc_buf = aux_idx ? aux_s[2] : aux_r[2];
                if (wii_translate_ptr(cpu, u1_va, 96u * 4u)) {
                    for (int si = 0; si < 96; ++si) {
                        wii_write32(cpu, u1_va + (uint32_t)si * 4u, (uint32_t)auxc_buf[si]);
                    }
                }
            }
        } else if (op == 0x000Au) {
            pc += 5u;
        } else if (op == 0x000Bu || op == 0x000Cu) {
            uint16_t mvol = wii_read16(cpu, cl_va + (pc + 1u) * 2u);
            uint32_t sur_addr = ((uint32_t)wii_read16(cpu, cl_va + (pc + 2u) * 2u) << 16) |
                                (uint32_t)wii_read16(cpu, cl_va + (pc + 3u) * 2u);
            uint32_t out_addr = ((uint32_t)wii_read16(cpu, cl_va + (pc + 4u) * 2u) << 16) |
                                (uint32_t)wii_read16(cpu, cl_va + (pc + 5u) * 2u);
            pc += 6u;
            if (sur_addr != 0u) {
                uint32_t sur_va = dsp_phys_to_va(sur_addr);
                uint32_t sur_need = (op == 0x000Cu) ? (96u * 2u * 4u) : (96u * 4u);
                if (wii_translate_ptr(cpu, sur_va, sur_need)) {
                    for (int si = 0; si < 96; ++si) {
                        wii_write32(cpu, sur_va + (uint32_t)si * 4u, (uint32_t)mix_s[si]);
                    }
                    if (op == 0x000Cu) {
                        for (int si = 0; si < 96; ++si) {
                            wii_write32(cpu, sur_va + (uint32_t)(96 + si) * 4u, (uint32_t)aux_l[2][si]);
                        }
                    }
                }
            }
            if (out_addr != 0u) {
                uint32_t out_va = dsp_phys_to_va(out_addr);
                int16_t out_samples[16];
                int has_nz = 0;
                int32_t frame_peak = 0;
                for (int si = 0; si < 96; ++si) {
                    int32_t ml = mix_l[si];
                    int32_t mr = mix_r[si];
                    if (!has_sur_fold) {
                        ml += (mix_s[si] >> 1);
                        mr += (mix_s[si] >> 1);
                    }
                    int16_t sl = dsp_clamp_s16((int32_t)(((int64_t)ml * (int64_t)mvol) >> 15));
                    int16_t sr = dsp_clamp_s16((int32_t)(((int64_t)mr * (int64_t)mvol) >> 15));
                    if (sl != 0 || sr != 0) has_nz = 1;
                    int32_t al = sl < 0 ? -sl : sl;
                    int32_t ar = sr < 0 ? -sr : sr;
                    if (al > frame_peak) frame_peak = al;
                    if (ar > frame_peak) frame_peak = ar;
                    if (si < 8) {
                        out_samples[si * 2 + 0] = sl;
                        out_samples[si * 2 + 1] = sr;
                    }
                    wii_write16(cpu, out_va + (uint32_t)si * 4u + 0u, (uint16_t)sl);
                    wii_write16(cpu, out_va + (uint32_t)si * 4u + 2u, (uint16_t)sr);
                }
                ++g_hw.diag_ax_calls;
                g_hw.diag_ax_out_addr = out_addr;
                if ((uint64_t)active_voices > g_hw.diag_ax_voices_max) g_hw.diag_ax_voices_max = active_voices;
                if (frame_peak > g_hw.diag_ax_peak) g_hw.diag_ax_peak = frame_peak;
                g_hw.diag_ax_sfx_voices += sfx_voices;
                if (sfx_peak > g_hw.diag_ax_sfx_peak) g_hw.diag_ax_sfx_peak = sfx_peak;
                if (sfx_voices > 0u && sfx_has_any && sfx_peak <= 64) {
                    g_hw.diag_ax_sfx_snap_valid = 1u;
                    g_hw.diag_ax_sfx_fmt = sfx_fmt;
                    g_hw.diag_ax_sfx_src = sfx_srctype;
                    g_hw.diag_ax_sfx_loop = sfx_loop;
                    g_hw.diag_ax_sfx_cur = sfx_caddr;
                    g_hw.diag_ax_sfx_end = sfx_end;
                    g_hw.diag_ax_sfx_ratio = sfx_ratio;
                    g_hw.diag_ax_sfx_mctrl = sfx_mctrl;
                    g_hw.diag_ax_sfx_vl = sfx_vl;
                    g_hw.diag_ax_sfx_vr = sfx_vr;
                    g_hw.diag_ax_sfx_ve = sfx_ve;
                    g_hw.diag_ax_sfx_ved = sfx_ved;
                    g_hw.diag_ax_sfx_lpf = sfx_lpf;
                    g_hw.diag_ax_sfx_bq = sfx_bq;
                }
                static int s_ax_mix_logged = 0;
                static int s_ax_sfx_logged = 0;
                static int s_ax_sfx_silent_logged = 0;
                if (has_nz && !s_ax_mix_logged) {
                    s_ax_mix_logged = 1;
                    fprintf(stderr,
                            "[AX-MIX] voices=%u(sfx=%u strm=%u) fmt=%u src=%u cur_addr=0x%08X ratio=0x%08X mctrl=0x%08X vL=%u vR=%u ve=%u mvol=%u out=0x%08X "
                            "samples=[%d,%d, %d,%d, %d,%d, %d,%d]\n",
                            active_voices, sfx_voices, strm_voices, (unsigned)first_fmt, (unsigned)first_srctype,
                            first_caddr, first_ratio, first_mctrl, (unsigned)first_vl, (unsigned)first_vr, (unsigned)first_ve,
                            (unsigned)mvol, out_addr,
                            (int)out_samples[0], (int)out_samples[1],
                            (int)out_samples[2], (int)out_samples[3],
                            (int)out_samples[4], (int)out_samples[5],
                            (int)out_samples[6], (int)out_samples[7]);
                } else if (sfx_voices > 0u && ((sfx_peak > 64 && s_ax_sfx_logged < 4) || (sfx_peak <= 64 && s_ax_sfx_silent_logged < 2))) {
                    int log_idx = (sfx_peak > 64) ? ++s_ax_sfx_logged : ++s_ax_sfx_silent_logged;
                    fprintf(stderr,
                            "[AX-MIX] SFX %s#%d voices=%u(sfx=%u strm=%u) fmt=%u src=%u loop=%u cur=0x%08X end=0x%08X ratio=0x%08X mctrl=0x%08X vL=%u vR=%u ve=%u(d=%d) lpf=%u bq=%u sfx_pk=%d pk=%d\n",
                            (sfx_peak > 64) ? "" : "SILENT ",
                            log_idx, active_voices, sfx_voices, strm_voices, (unsigned)sfx_fmt, (unsigned)sfx_srctype,
                            (unsigned)sfx_loop, sfx_caddr, sfx_end, sfx_ratio, sfx_mctrl,
                            (unsigned)sfx_vl, (unsigned)sfx_vr, (unsigned)sfx_ve, (int)sfx_ved,
                            (unsigned)sfx_lpf, (unsigned)sfx_bq, sfx_peak, frame_peak);
                }
                if ((out_addr & 0x1FFFFFE0u) == (g_hw.ai_dma_addr & 0x1FFFFFE0u)) {
                    g_hw.ai_dma_fresh = 1u;
                }
            }
        } else if (op == 0x000Du) {
            pc += 9u;
        } else {
            g_hw.diag_ax_unk_op = op;
            static int s_ax_unk_logged = 0;
            if (s_ax_unk_logged < 4) {
                ++s_ax_unk_logged;
                fprintf(stderr, "[AX-MIX] Unknown AXCL op=0x%04X at pc=%u cl=0x%08X\n",
                        (unsigned)op, pc, cl_addr);
            }
            break;
        }
    }
}

static void dsp_handle_mail(CPUState* cpu, uint32_t mail) {
    g_hw.dsp_mail_to_dsp = mail & 0x7FFFFFFFu;
    if (mail == 0x80F3D001u) {
        g_hw.dsp_saw_init_tag = 1u;
    } else if (g_hw.dsp_saw_init_tag) {
        g_hw.dsp_saw_init_tag = 0u;
        g_hw.dsp_task_active = 1u;
        g_hw.dsp_mail_from_dsp = 0xDCD10000u; // DSP_INIT
        g_hw.dsp_csr |= 0x0080u;              // DSPINT
    } else if ((mail & 0xFFFF0000u) == 0xBABE0000u) {
        g_hw.dsp_expect_ax_cl = 1u;
    } else if (g_hw.dsp_expect_ax_cl) {
        g_hw.dsp_expect_ax_cl = 0u;
        dsp_exec_ax_cmd_list(cpu, mail);
        // Signal DSP_YIELD so __AXOutDspCallback wakes and submits the next 3ms AX frame
        g_hw.dsp_mail_from_dsp = 0xDCD10002u; // DSP_YIELD
        g_hw.dsp_csr |= 0x0080u;              // DSPINT
    } else if (mail == 0xCDD10000u || mail == 0xCDD10003u) {
        // MAIL_RESUME (0xCDD10000) / MAIL_CONTINUE (0xCDD10003): remain in AX task waiting for next 0xBABE CL
    } else if (mail == 0xCDD10001u || mail == 0xCDD10002u) {
        // MAIL_NEW_UCODE (0xCDD10001) / MAIL_RESET (0xCDD10002): exit task back to DSP IROM
        g_hw.dsp_task_active = 0u;
        g_hw.dsp_expect_ax_cl = 0u;
        g_hw.dsp_mail_from_dsp = 0x8071FEEDu;
    } else if ((mail & 0xFFFF0000u) == 0x00000000u || (uint16_t)mail == 0x8071u) {
        g_hw.dsp_mail_from_dsp = 0x8071FEEDu;
    }
}

uint16_t wii_mmio_read16(CPUState* cpu, uint32_t addr) {
    uint32_t block = 0u, off = 0u;
    decode_hollywood_mmio(addr, &block, &off);
    if (block == 0xCC000000u) { // CP
        if (off == 0x00u) return 0x000Cu; // GP idle + GP cmd idle
        if (off == 0x02u) return g_hw.cp_cr;
        if (off == 0x20u) return (uint16_t)(g_hw.cp_fifo_base & 0xFFFFu);
        if (off == 0x22u) return (uint16_t)(g_hw.cp_fifo_base >> 16);
        if (off == 0x24u) return (uint16_t)(g_hw.cp_fifo_end & 0xFFFFu);
        if (off == 0x26u) return (uint16_t)(g_hw.cp_fifo_end >> 16);
        if (off == 0x30u || off == 0x32u) return 0u; // CP_FIFO_RW_DIST = 0 (GP consumes instantly)
        if (off == 0x34u) return (uint16_t)(g_hw.cp_fifo_wp & 0xFFE0u);
        if (off == 0x36u) return (uint16_t)((g_hw.cp_fifo_wp & 0x1FFFFFE0u) >> 16);
        if (off == 0x38u) return (uint16_t)(g_hw.cp_fifo_rp & 0xFFE0u);
        if (off == 0x3Au) return (uint16_t)((g_hw.cp_fifo_rp & 0x1FFFFFE0u) >> 16);
        return 0;
    }
    if (block == 0xCC001000u) {
        if (off == 0x0Au) return g_hw.pe_sr;
        if (off == 0x0Eu) return g_hw.pe_token;
        return 0;
    }
    if (block == 0xCC002000u && (off >> 1) < 64u) {
        return g_hw.vi_regs[off >> 1];
    }
    if (block == 0xCC005000u) {
        if (off == 0x00u) return (uint16_t)(g_hw.dsp_mail_to_dsp >> 16);
        if (off == 0x02u) return (uint16_t)(g_hw.dsp_mail_to_dsp & 0xFFFFu);
        if (off == 0x04u) return (uint16_t)(g_hw.dsp_mail_from_dsp >> 16);
        if (off == 0x06u) {
            uint16_t lo = (uint16_t)(g_hw.dsp_mail_from_dsp & 0xFFFFu);
            g_hw.dsp_mail_from_dsp &= 0x7FFFFFFFu; // Clear unread mail bit after reading low half
            return lo;
        }
        if (off == 0x0Au) return (uint16_t)g_hw.dsp_csr;
        if (off == 0x30u) return g_hw.ai_dma_addr_hi_valid ? g_hw.ai_dma_addr_hi_staged : (uint16_t)(g_hw.ai_dma_addr >> 16);
        if (off == 0x32u) return (uint16_t)(g_hw.ai_dma_addr & 0xFFFFu);
        if (off == 0x36u) return g_hw.ai_dma_ctrl_len;
        if (off == 0x3Au) {
            if ((g_hw.ai_dma_ctrl_len & 0x8000u) == 0u || g_hw.ai_dma_len == 0u) return 0u;
            uint32_t hz = ((g_hw.ai_ctrl & 0x40u) != 0u) ? 32000u : 48000u;
            if (g_hw.headless || g_hw.perf_freq == 0u || g_hw.no_pace) {
                if (!cpu || g_hw.ai_dma_next_tb == 0ULL) {
                    return (uint16_t)((g_hw.ai_dma_len >> 5) & 0x7FFFu);
                }
                if (cpu->tb >= g_hw.ai_dma_next_tb) return 0u;
                uint64_t dma_tb = ((uint64_t)(g_hw.ai_dma_len / 4u) * 60750000ULL) / (uint64_t)hz;
                if (dma_tb == 0ULL) return 0u;
                uint64_t rem_tb = g_hw.ai_dma_next_tb - cpu->tb;
                if (rem_tb > dma_tb) rem_tb = dma_tb;
                uint32_t rem_bytes = (uint32_t)((rem_tb * (uint64_t)g_hw.ai_dma_len) / dma_tb);
                return (uint16_t)((rem_bytes >> 5) & 0x7FFFu);
            }
            if (g_hw.ai_dma_next_tick == 0u) {
                return (uint16_t)((g_hw.ai_dma_len >> 5) & 0x7FFFu);
            }
            uint64_t now_perf = SDL_GetPerformanceCounter();
            if (now_perf >= g_hw.ai_dma_next_tick) return 0u;
            uint64_t dma_ticks = ((uint64_t)(g_hw.ai_dma_len / 4u) * g_hw.perf_freq) / hz;
            if (dma_ticks == 0u) return 0u;
            uint64_t rem_ticks = g_hw.ai_dma_next_tick - now_perf;
            if (rem_ticks > dma_ticks) rem_ticks = dma_ticks;
            uint32_t rem_bytes = (uint32_t)((rem_ticks * (uint64_t)g_hw.ai_dma_len) / dma_ticks);
            return (uint16_t)((rem_bytes >> 5) & 0x7FFFu);
        }
    }
    uint32_t w = wii_mmio_read32(cpu, addr & ~3u);
    return (addr & 2u) ? (uint16_t)(w & 0xFFFFu) : (uint16_t)(w >> 16);
}

uint8_t wii_mmio_read8(CPUState* cpu, uint32_t addr) {
    uint32_t w = wii_mmio_read32(cpu, addr & ~3u);
    return (uint8_t)((w >> ((3u - (addr & 3u)) * 8u)) & 0xFFu);
}

void wii_mmio_write32(CPUState* cpu, uint32_t addr, uint32_t val) {
    uint32_t block = 0;
    uint32_t off = 0;
    decode_hollywood_mmio(addr, &block, &off);
    switch (block) {
        case 0xCC000000u: // CP
        case 0xCC001000u: // PE
            wii_mmio_write16(cpu, addr, (uint16_t)(val >> 16));
            wii_mmio_write16(cpu, addr + 2u, (uint16_t)(val & 0xFFFFu));
            break;
        case 0xCC002000u: // VI
            if ((off >> 1) + 1 < 64u) {
                g_hw.vi_regs[off >> 1] = (uint16_t)(val >> 16);
                g_hw.vi_regs[(off >> 1) + 1] = (uint16_t)(val & 0xFFFFu);
            }
            break;
        case 0xCC003000u: // PI
            if (off == 0x00u) g_hw.pi_intsr &= ~val;
            else if (off == 0x04u) g_hw.pi_intmr = val;
            else if (off == 0x0Cu) g_hw.pi_fifo_base = val & 0x1FFFFFE0u;
            else if (off == 0x10u) g_hw.pi_fifo_end  = val & 0x1FFFFFE0u;
            else if (off == 0x14u) {
                g_hw.pi_fifo_wp = val & 0x3FFFFFE0u;
                if ((g_hw.cp_cr & 0x10u) != 0u && g_hw.pi_fifo_base == g_hw.cp_fifo_base) {
                    g_hw.cp_fifo_wp = g_hw.pi_fifo_wp & 0x1FFFFFE0u;
                    g_hw.cp_fifo_rp = g_hw.cp_fifo_wp;
                }
                if (g_hw.cp_fifo_base != 0u && g_hw.pi_fifo_base != g_hw.cp_fifo_base && g_hw.dl_rec_count < 8u) {
                    ++g_hw.dl_rec_count;
                    fprintf(stderr, "[GX-DL] BeginDisplayList #%u base=0x%08X end=0x%08X wp=0x%08X\n",
                            g_hw.dl_rec_count, g_hw.pi_fifo_base, g_hw.pi_fifo_end, g_hw.pi_fifo_wp);
                }
            }
            break;
        case 0xCC005000u: // DSP / ARAM / AI DMA
            if (off == 0x00u) {
                dsp_handle_mail(cpu, val);
            } else if (off == 0x08u) {
                wii_mmio_write16(cpu, 0xCC00500Au, (uint16_t)(val & 0xFFFFu));
            } else if (off == 0x20u) {
                g_hw.ar_dma_mmaddr = val;
            } else if (off == 0x24u) {
                g_hw.ar_dma_araddr = val;
            } else if (off == 0x28u) {
                g_hw.ar_dma_cnt = val;
                uint32_t dir_aram_to_mem = (val & 0x80000000u) != 0;
                uint32_t dma_len = val & 0x03FFFFFFu;
                uint32_t mm_addr = g_hw.ar_dma_mmaddr & 0x1FFFFFE0u;
                uint32_t ar_addr = g_hw.ar_dma_araddr & 0x00FFFFE0u;
                if (dma_len > 0) {
                    uint8_t* mm_ptr = wii_translate_ptr(cpu, 0x80000000u | mm_addr, dma_len);
                    if (mm_ptr) {
                        if (g_hw.aram_mem && ar_addr + dma_len <= (16u * 1024u * 1024u)) {
                            if (dir_aram_to_mem) {
                                memcpy(mm_ptr, g_hw.aram_mem + ar_addr, dma_len);
                                wii_hw_invalidate_copy_cache_range(mm_addr, dma_len);
                                wii_hw_invalidate_tex_cache();
                            } else {
                                memcpy(g_hw.aram_mem + ar_addr, mm_ptr, dma_len);
                            }
                        } else if (dir_aram_to_mem) {
                            memset(mm_ptr, 0, dma_len);
                            wii_hw_invalidate_copy_cache_range(mm_addr, dma_len);
                            wii_hw_invalidate_tex_cache();
                        }
                    }
                }
                g_hw.dsp_csr = (g_hw.dsp_csr & ~0x0200u) | 0x0020u; // ARAM DMA complete -> assert ARINT (bit 5)
            } else if (off == 0x30u) {
                // Wii Hollywood AI DMA physical address spans MEM1 (0x00..0x01) and MEM2 (0x10..0x13)
                g_hw.ai_dma_addr = val & 0x1FFFFFE0u;
                g_hw.ai_dma_addr_hi_valid = 0u;
                g_hw.ai_dma_fresh = 1u;
            } else if (off == 0x34u) {
                wii_mmio_write16(cpu, 0xCC005036u, (uint16_t)(val & 0xFFFFu));
            }
            break;
        case 0xCC006000u: // DI
            if (off == 0x00u) {
                g_hw.di_sr = (g_hw.di_sr & ~(val & 0x54u)) | (val & 0x2Au);
                if (val & 0x01u) { // BRK: immediately cancel active transfer & signal BRKINT
                    g_hw.di_cr &= ~1u;
                    g_hw.di_len = 0u;
                    g_hw.di_sr |= 0x40u; // BRKINT
                }
            }
            else if (off == 0x04u) g_hw.di_cvr &= ~(val & 0x04u);
            else if (off == 0x08u) g_hw.di_cmd[0] = val;
            else if (off == 0x0Cu) g_hw.di_cmd[1] = val;
            else if (off == 0x10u) g_hw.di_cmd[2] = val;
            else if (off == 0x14u) g_hw.di_mar = val;
            else if (off == 0x18u) g_hw.di_len = val;
            else if (off == 0x1Cu) {
                g_hw.di_cr = val;
                if (val & 1u) {
                    // Complete DVD DMA cleanly using FST/files/ if read command (0xA8)
                    if ((val & 2u) && g_hw.di_mar && g_hw.di_len) {
                        uint8_t di_op = (uint8_t)(g_hw.di_cmd[0] >> 24);
                        if (di_op == 0xA8u) {
                            di_serve_disc_read(cpu, ((uint64_t)g_hw.di_cmd[1]) << 2, g_hw.di_mar, g_hw.di_len);
                        } else {
                            uint8_t* p = wii_translate_ptr(cpu, g_hw.di_mar, g_hw.di_len);
                            if (p) {
                                memset(p, 0, g_hw.di_len);
                                wii_hw_invalidate_copy_cache_range(g_hw.di_mar & 0x1FFFFFFFu, g_hw.di_len);
                                wii_hw_invalidate_tex_cache();
                            }
                        }
                    }
                    g_hw.di_len = 0;
                    g_hw.di_cr &= ~1u;
                    g_hw.di_sr |= 0x10u; // TCINT
                }
            }
            break;
        case 0xCC006400u: // SI
            if (off == 0x00u) { // SIC0OUTBUF
                g_hw.si_regs[0] = val;
                if ((val & 0x00FF0000u) == 0x00400000u && g_hw.input_cfg.input_transport != 2) {
                    hw_set_controller_rumble((val & 0x01u) != 0u);
                }
            } else if (off == 0x34u) { // SICOMCSR
                uint32_t prev_w1c = g_hw.si_regs[0x34 >> 2] & 0x88000000u; // TCINT | RDSTINT
                uint32_t kept_w1c = prev_w1c & ~(val & 0x88000000u);
                g_hw.si_regs[0x34 >> 2] = (val & ~0xA8000001u) | kept_w1c;
                if (val & 1u) { // TSTART
                    uint32_t ch = (val >> 1) & 3u;
                    uint8_t cmd_byte = (uint8_t)(g_hw.si_regs[0x80 >> 2] >> 24);
                    if (ch == 0u && g_hw.input_cfg.input_transport != 2) {
                        g_hw.si_regs[0x34 >> 2] &= ~0x20000000u; // Clear COMERR
                        g_hw.si_regs[0x38 >> 2] &= ~0x08000000u; // Clear NOREP0
                        if (cmd_byte == 0x00u || cmd_byte == 0xFFu) {
                            // Standard GameCube Controller ID: 0x09000000
                            g_hw.si_regs[0x80 >> 2] = 0x09000000u;
                            g_hw.si_regs[0x84 >> 2] = 0u;
                        } else if (cmd_byte == 0x41u || cmd_byte == 0x42u) {
                            // Get Origins / Recalibrate: return clean neutral 0x80 stick origins
                            g_hw.si_regs[0x80 >> 2] = 0x00008080u;
                            g_hw.si_regs[0x84 >> 2] = 0x80800000u;
                            g_hw.si_regs[0x88 >> 2] = 0u;
                            if (!g_hw.si_pad_active) {
                                g_hw.si_pad_active = 1u;
                                if (!g_hw.si_pad_logged) {
                                    g_hw.si_pad_logged = 1u;
                                    fprintf(stderr, "[SI] GameCube PAD[0] active\n");
                                }
                            }
                        } else if (cmd_byte == 0x40u) {
                            uint8_t si_motor = (uint8_t)(g_hw.si_regs[0x80 >> 2] & 0x01u);
                            hw_set_controller_rumble(si_motor != 0u);
                            uint32_t btns = g_hw.pad_buttons[0] & 0x1F7Fu;
                            int8_t sx = g_hw.pad_stick_x[0];
                            int8_t sy = g_hw.pad_stick_y[0];
                            int8_t cx = g_hw.pad_cstick_x[0];
                            int8_t cy = g_hw.pad_cstick_y[0];
                            uint8_t tl = g_hw.pad_trig_l[0];
                            uint8_t tr = g_hw.pad_trig_r[0];
                            g_hw.si_regs[0x80 >> 2] = ((btns & 0xFFFFu) << 16) |
                                                      ((uint32_t)(uint8_t)(128 + sx) << 8) |
                                                      (uint32_t)(uint8_t)(128 + sy);
                            g_hw.si_regs[0x84 >> 2] = ((uint32_t)(uint8_t)(128 + cx) << 24) |
                                                      ((uint32_t)(uint8_t)(128 + cy) << 16) |
                                                      ((uint32_t)tl << 8) | (uint32_t)tr;
                            if (!g_hw.si_pad_active) {
                                g_hw.si_pad_active = 1u;
                                if (!g_hw.si_pad_logged) {
                                    g_hw.si_pad_logged = 1u;
                                    fprintf(stderr, "[SI] GameCube PAD[0] active\n");
                                }
                            }
                        }
                    } else {
                        g_hw.si_regs[0x34 >> 2] |= 0x20000000u; // COMERR
                        g_hw.si_regs[0x38 >> 2] |= (0x08000000u >> (ch * 8u)); // NOREPx
                        g_hw.si_regs[0x80 >> 2] = 0u;
                        g_hw.si_regs[0x84 >> 2] = 0u;
                    }
                    g_hw.si_regs[0x34 >> 2] |= 0x80000000u; // TCINT
                }
            } else if (off == 0x38u) { // SISR
                uint32_t err_mask = 0x0F0F0F0Fu;
                g_hw.si_regs[0x38 >> 2] &= ~(val & err_mask);
                if (val & 0x80000000u) { // WR
                    g_hw.si_regs[0x38 >> 2] |= 0x20000000u; // RDST0
                }
            } else if (off < sizeof(g_hw.si_regs)) {
                g_hw.si_regs[off >> 2] = val;
            }
            break;
        case 0xCC006800u: { // EXI
            uint32_t ch = off / 0x14u;
            uint32_t reg = (off % 0x14u) >> 2;
            if (ch < 3 && reg < 5) {
                if (reg == 0) {
                    uint32_t prev_w1c = g_hw.exi_regs[ch][0] & 0x080Au;
                    uint32_t kept_w1c = prev_w1c & ~(val & 0x080Au);
                    g_hw.exi_regs[ch][0] = (val & ~0x080Au) | kept_w1c;
                } else {
                    g_hw.exi_regs[ch][reg] = val;
                    if (reg == 3 && (val & 1u)) {
                        g_hw.exi_regs[ch][3] &= ~1u; // Complete EXI DMA immediately
                        g_hw.exi_regs[ch][0] |= 0x08u; // TCINT
                    }
                }
            }
            break;
        }
        case 0xCC006C00u: // AI
            if (off == 0x00u) {
                uint32_t prev_rate = g_hw.ai_ctrl & 0x40u;
                uint32_t prev_ai = g_hw.ai_ctrl & 0x08u;
                g_hw.ai_ctrl = (val & ~0x08u) | (prev_ai & ~(val & 0x08u));
                if ((g_hw.ai_ctrl & 0x40u) != prev_rate) {
                    g_hw.ai_dma_next_tick = 0u;
                    g_hw.ai_dma_next_tb = 0ULL;
                    if (g_hw.audio_dev != 0) {
                        wii_ai_close_device();
                    }
                }
            } else if (off == 0x04u) g_hw.ai_vol = val;
            break;
        case 0xCD000000u: // Hollywood IPC / IRQs / GPIO
            if (off == 0x00u) {
                g_hw.ipc_ppcmsg = val;
            } else if (off == 0x04u) {
                // W1C Y2(0x02) and Y1(0x04), preserve mask bits IY1(0x10)/IY2(0x20)
                uint32_t cur = g_hw.ipc_ppcctrl;
                uint32_t cleared = (val & 0x06u);
                cur = (cur & ~cleared & ~0x30u) | (val & 0x30u);
                g_hw.ipc_ppcctrl = cur;
                if (val & 0x01u) {
                    handle_ios_ipc_request(cpu, g_hw.ipc_ppcmsg);
                }
                ipc_pump_replies(cpu);
            } else if (off == 0x30u) {
                g_hw.ppc_irq_flag &= ~val;
                if (((g_hw.ipc_ppcctrl & 0x04u) && (g_hw.ipc_ppcctrl & 0x10u)) ||
                    ((g_hw.ipc_ppcctrl & 0x02u) && (g_hw.ipc_ppcctrl & 0x20u))) {
                    g_hw.ppc_irq_flag |= 0x40000000u;
                }
            } else if (off == 0x34u) {
                g_hw.ppc_irq_mask = val;
            } else if (off == 0xC0u || off == 0xC8u) {
                g_hw.holly_gpio = val;
            }
            break;
        default:
            break;
    }
}

void wii_mmio_write16(CPUState* cpu, uint32_t addr, uint16_t val) {
    uint32_t block = 0u, off = 0u;
    decode_hollywood_mmio(addr, &block, &off);
    if (block == 0xCC000000u) { // CP
        if (off == 0x02u) { g_hw.cp_cr = val; gx_drain_cp_fifo(cpu); }
        else if (off == 0x20u) g_hw.cp_fifo_base = (g_hw.cp_fifo_base & 0xFFFF0000u) | (val & 0xFFE0u);
        else if (off == 0x22u) g_hw.cp_fifo_base = ((g_hw.cp_fifo_base & 0x0000FFE0u) | ((uint32_t)val << 16)) & 0x1FFFFFE0u;
        else if (off == 0x24u) g_hw.cp_fifo_end  = (g_hw.cp_fifo_end  & 0xFFFF0000u) | (val & 0xFFE0u);
        else if (off == 0x26u) g_hw.cp_fifo_end  = ((g_hw.cp_fifo_end  & 0x0000FFE0u) | ((uint32_t)val << 16)) & 0x1FFFFFE0u;
        else if (off == 0x34u) {
            g_hw.cp_fifo_wp_lo_staged = (uint16_t)(val & 0xFFE0u);
            g_hw.cp_fifo_wp_lo_valid = 1u;
            g_hw.cp_fifo_wp = (g_hw.cp_fifo_wp & 0xFFFF0000u) | (val & 0xFFE0u);
        } else if (off == 0x36u) {
            uint32_t lo = g_hw.cp_fifo_wp_lo_valid ? (uint32_t)g_hw.cp_fifo_wp_lo_staged : (g_hw.cp_fifo_wp & 0xFFE0u);
            g_hw.cp_fifo_wp = (((uint32_t)val << 16) | lo) & 0x1FFFFFE0u;
            g_hw.cp_fifo_wp_lo_valid = 0u;
            gx_drain_cp_fifo(cpu);
        } else if (off == 0x38u) {
            uint32_t new_rp = ((g_hw.cp_fifo_rp & 0xFFFF0000u) | (val & 0xFFE0u)) & 0x1FFFFFE0u;
            if (new_rp != (g_hw.cp_fifo_rp & 0x1FFFFFE0u)) g_hw.cp_fifo_rp = new_rp;
        } else if (off == 0x3Au) {
            uint32_t new_rp = (((uint32_t)val << 16) | (g_hw.cp_fifo_rp & 0xFFE0u)) & 0x1FFFFFE0u;
            if (new_rp != (g_hw.cp_fifo_rp & 0x1FFFFFE0u)) g_hw.cp_fifo_rp = new_rp;
        }
        return;
    }
    if (block == 0xCC001000u) {
        if (off == 0x0Au) {
            uint16_t kept_w1c = (g_hw.pe_sr & 0x000Cu) & ~(val & 0x000Cu);
            g_hw.pe_sr = (uint16_t)((val & 0x0003u) | kept_w1c);
        } else if (off == 0x0Eu) {
            g_hw.pe_token = val;
        }
        return;
    }
    if (block == 0xCC002000u && (off >> 1) < 64u) {
        g_hw.vi_regs[off >> 1] = val;
        return;
    }
    if (block == 0xCC005000u) {
        if (off == 0x00u) {
            g_hw.dsp_mail_to_dsp = ((uint32_t)val << 16) | (g_hw.dsp_mail_to_dsp & 0xFFFFu);
            return;
        }
        if (off == 0x02u) {
            // CPU completed writing mail -> auto-clear busy bit and handle DSP boot/task mail
            uint32_t mail = (g_hw.dsp_mail_to_dsp & 0xFFFF0000u) | val;
            dsp_handle_mail(cpu, mail);
            return;
        }
        if (off == 0x0Au) {
            if (val & 0x0001u) {
                g_hw.dsp_saw_init_tag = 0u;
                g_hw.dsp_task_active = 0u;
                g_hw.dsp_expect_ax_cl = 0u;
                g_hw.dsp_mail_from_dsp = 0x8071FEEDu;
            }
            // Bits 3 (AIDINT), 5 (ARINT), 7 (DSPINT) are write-1-to-clear on Wii DSP
            uint32_t w1c_prev = g_hw.dsp_csr & 0x00A8u;
            uint32_t w1c_kept = w1c_prev & ~((uint32_t)val & 0x00A8u);
            uint32_t next_csr = val & ~0x06A9u; // Clear reset (bit 0), DMA busy (0x0200, 0x0400), and W1C bits
            next_csr |= w1c_kept;
            if ((val & 0x0001u) == 0u && !g_hw.dsp_task_active && (val & 0x0800u) == 0u && (g_hw.dsp_csr & 0x0800u) != 0u) {
                g_hw.dsp_mail_from_dsp = 0x8071FEEDu;
            }
            g_hw.dsp_csr = next_csr;
            return;
        }
        if (off == 0x30u) {
            // Wii Hollywood AI_DMA_START_H holds address bits 16..28 (13 bits, including MEM2 bit 28)
            g_hw.ai_dma_addr_hi_staged = (uint16_t)(val & 0x1FFFu);
            g_hw.ai_dma_addr_hi_valid = 1u;
            return;
        }
        if (off == 0x32u) {
            uint32_t hi = g_hw.ai_dma_addr_hi_valid ? ((uint32_t)g_hw.ai_dma_addr_hi_staged << 16) : (g_hw.ai_dma_addr & 0xFFFF0000u);
            g_hw.ai_dma_addr = hi | (uint32_t)(val & 0xFFE0u);
            g_hw.ai_dma_addr_hi_valid = 0u;
            g_hw.ai_dma_fresh = 1u;
            return;
        }
        if (off == 0x34u) {
            return;
        }
        if (off == 0x36u) {
            uint16_t prev = g_hw.ai_dma_ctrl_len;
            g_hw.ai_dma_ctrl_len = val;
            g_hw.ai_dma_len = (uint32_t)(val & 0x7FFFu) * 32u;
            if ((val & 0x8000u) != 0u) {
                if ((prev & 0x8000u) == 0u || g_hw.ai_dma_next_tick == 0u) {
                    g_hw.ai_dma_fresh = 1u;
                    uint32_t hz = ((g_hw.ai_ctrl & 0x40u) != 0u) ? 32000u : 48000u;
                    uint64_t dma_ticks = (g_hw.ai_dma_len >= 4u && g_hw.perf_freq > 0u)
                        ? (((uint64_t)(g_hw.ai_dma_len / 4u) * g_hw.perf_freq) / hz) : 0u;
                    g_hw.ai_dma_next_tick = SDL_GetPerformanceCounter() + dma_ticks;
                    if (cpu && g_hw.ai_dma_len >= 4u) {
                        uint64_t dma_tb = ((uint64_t)(g_hw.ai_dma_len / 4u) * 60750000ULL) / (uint64_t)hz;
                        g_hw.ai_dma_next_tb = cpu->tb + dma_tb;
                    }
                }
            } else {
                g_hw.ai_dma_next_tick = 0u;
                g_hw.ai_dma_next_tb = 0ULL;
                g_hw.ai_dma_fresh = 0u;
                if ((prev & 0x8000u) != 0u) {
                    static uint32_t s_ai_stop_logs = 0u;
                    if (s_ai_stop_logs < 8u) {
                        ++s_ai_stop_logs;
                        fprintf(stderr, "[AI-TRANS #%u] AIStopDMA ctrl=0x%04X q=%u\n",
                                s_ai_stop_logs, (unsigned)val,
                                g_hw.audio_dev ? (unsigned)SDL_GetQueuedAudioSize(g_hw.audio_dev) : 0u);
                    }
                }
            }
            return;
        }
        if (off == 0x38u || off == 0x3Au) {
            return;
        }
    }
    wii_mmio_write32(cpu, addr & ~3u, val);
}

void wii_mmio_write8(CPUState* cpu, uint32_t addr, uint8_t val) {
    wii_mmio_write32(cpu, addr & ~3u, val);
}

uint64_t wii_hw_get_frame_count(void) { return g_hw.frame_count; }
uint64_t wii_hw_get_gx_draw_count(void) { return g_hw.gx_draw_calls; }
uint32_t wii_hw_get_pad_buttons(int port) {
    return (port >= 0 && port < MAX_CONTROLLERS) ? g_hw.pad_buttons[port] : 0u;
}
uint32_t wii_hw_get_wpad_buttons(int port) {
    return (port >= 0 && port < MAX_CONTROLLERS) ? g_hw.wpad_buttons[port] : 0u;
}
uint32_t wii_hw_get_classic_buttons(int port) {
    return (port >= 0 && port < MAX_CONTROLLERS) ? g_hw.classic_buttons[port] : 0u;
}
void wii_hw_get_wpad_ir(int port, float* out_x, float* out_y, int* out_valid) {
    if (port < 0 || port >= MAX_CONTROLLERS) {
        if (out_x) *out_x = 0.0f;
        if (out_y) *out_y = 0.0f;
        if (out_valid) *out_valid = 0;
        return;
    }
    if (out_x) *out_x = g_hw.wpad_ir_x[port];
    if (out_y) *out_y = g_hw.wpad_ir_y[port];
    if (out_valid) *out_valid = g_hw.wpad_ir_valid[port];
}
void wii_hw_get_analog_axes(int port, int8_t* lx, int8_t* ly, int8_t* rx, int8_t* ry, uint8_t* lt, uint8_t* rt) {
    if (port < 0 || port >= MAX_CONTROLLERS) {
        if (lx) *lx = 0;
        if (ly) *ly = 0;
        if (rx) *rx = 0;
        if (ry) *ry = 0;
        if (lt) *lt = 0;
        if (rt) *rt = 0;
        return;
    }
    if (lx) *lx = g_hw.pad_stick_x[port];
    if (ly) *ly = g_hw.pad_stick_y[port];
    if (rx) *rx = g_hw.pad_cstick_x[port];
    if (ry) *ry = g_hw.pad_cstick_y[port];
    if (lt) *lt = g_hw.pad_trig_l[port];
    if (rt) *rt = g_hw.pad_trig_r[port];
}
int wii_hw_get_controller_count(void) {
    int count = 0;
    for (int i = 0; i < MAX_CONTROLLERS; ++i) {
        if (g_hw.controllers[i] != NULL) ++count;
    }
    return count;
}

/* ============================================================================
 * QoL Subsystem: Save States (WST1), Gecko Cheat Engine & Mod Loader
 * ============================================================================ */

static void qol_set_toast(const char* msg) {
    if (!msg) return;
    snprintf(g_hw.toast_msg, sizeof(g_hw.toast_msg), "%s", msg);
    g_hw.toast_until_ms = g_hw.headless ? 0u : (SDL_GetTicks() + 2600u);
    fprintf(stderr, "[QoL] %s\n", g_hw.toast_msg);
}

static void qol_slot_path(int slot, char* out, size_t out_sz) {
    snprintf(out, out_sz, "%s/slot_%d.wst", g_hw.savestates_dir, slot);
}

typedef struct {
    char     magic[4]; // "WST1"
    uint32_t version;
    uint32_t cur_thread;
    uint8_t  was_in_idle;
    uint8_t  pad[3];
    uint64_t timestamp;
    uint64_t frame_count;
    uint32_t saved_pc;
    uint32_t fpu_snap_cnt;
    uint32_t mem1_pages;
    uint32_t mem2_pages;
    uint32_t aram_pages;
    uint32_t hw_blob_size;
} WiiSaveHeader;

typedef struct {
    uint32_t gpr[32];
    WiiFPR   fpr[32];
    uint32_t cr, lr, ctr, xer, fpscr, msr;
    uint32_t gqr[8], sr[16];
    uint32_t srr0, srr1, sprg[4], dar, dsisr, dec, sdr1;
    uint32_t hid0, hid1, hid2, hid4, wpar, dma_u, dma_l, l2cr;
    uint32_t ibat[8], dbat[8];
    uint64_t tb;
    uint32_t pc, reserve_addr;
    uint8_t  reserve_valid, dec_pending, pad[2];
} WiiCpuSaveBlob;

typedef struct {
    uint8_t  in_use;
    uint8_t  kind;
    uint32_t pos;
    uint32_t mode;
    char     path[128];
} WiiFdSaveEntry;

typedef struct {
    uint16_t vi_regs[64];
    uint16_t pe_sr, pe_token;
    uint32_t pi_intsr, pi_intmr, pi_fifo_base, pi_fifo_end, pi_fifo_wp;
    uint16_t cp_cr;
    uint32_t cp_fifo_base, cp_fifo_end, cp_fifo_wp, cp_fifo_rp;
    uint16_t cp_fifo_wp_lo_staged;
    uint8_t  cp_fifo_wp_lo_valid;
    uint32_t cp_regs[256];
    uint32_t dsp_csr, dsp_mail_to_dsp, dsp_mail_from_dsp;
    uint8_t  dsp_saw_init_tag, dsp_task_active, dsp_pending_yield;
    uint32_t ar_dma_mmaddr, ar_dma_araddr, ar_dma_cnt;
    uint32_t di_sr, di_cvr, di_cmd[3], di_mar, di_len, di_cr;
    uint32_t si_regs[64];
    uint32_t exi_regs[3][5];
    uint32_t ai_ctrl, ai_vol, ai_scnt, ai_dma_addr, ai_dma_len;
    uint16_t ai_dma_ctrl_len, ai_dma_addr_hi_staged;
    uint8_t  ai_dma_addr_hi_valid, ai_dma_fresh;
    uint32_t dsp_expect_ax_cl;
    uint32_t ipc_ppcmsg, ipc_ppcctrl, ipc_armmsg, ipc_armctrl;
    uint32_t ppc_irq_flag, ppc_irq_mask, ipc_next_fd;
    int32_t  stm_event_fd, di_fd, es_fd, fs_fd, oh1_fd;
    uint32_t holly_gpio;
    WiiIpcReply ipc_reply_q[IPC_REPLY_QUEUE_CAP];
    uint32_t ipc_reply_rd, ipc_reply_wr;
    uint8_t  bt_event_filter_mask[8];
    uint8_t  bt_wiimote_conn_sent, bt_wiimote_connected;
    uint16_t bt_wiimote_handle, bt_hid_ctrl_dcid, bt_hid_ctrl_scid, bt_hid_intr_dcid, bt_hid_intr_scid;
    uint8_t  bt_l2cap_next_id, bt_l2cap_phase, bt_report_mode;
    uint16_t bt_l2cap_defer;
    uint8_t  gx_fifo_buf[4096];
    uint32_t gx_fifo_pos;
    uint8_t  gx_prim_cmd;
    uint16_t gx_prim_cnt;
    uint32_t gx_prim_stride;
    uint8_t  gx_xf_active;
    uint16_t gx_xf_addr;
    uint32_t gx_xf_words_left, gx_xf_word_pos;
    uint8_t  gx_xf_word_buf[4];
    uint32_t bp_regs[256], bp_mask;
    uint16_t bp_su_written;
    uint8_t  bp_tex_mode1_written, bp_tex_img1_written;
    uint32_t xf_mem[4352];
    int32_t  gx_tev_creg[4][4];
    uint8_t  gx_tev_kreg[4][4];
    uint8_t  gx_tmem[1048576];
    uint8_t  gx_preload_tmem[1048576];
    uint32_t clear_rgba;
    uint64_t frame_count;
    WiiFdSaveEntry fds[64];
} WiiHwSaveBlob;

static void qol_refresh_save_slots(void) {
    for (int s = 0; s < WII_MAX_SAVE_SLOTS; ++s) {
        WiiSaveSlotInfo* info = &g_hw.save_slots[s];
        memset(info, 0, sizeof(*info));
        char path[1400];
        qol_slot_path(s + 1, path, sizeof(path));
        struct stat st;
        if (stat(path, &st) != 0 || st.st_size < (off_t)sizeof(WiiSaveHeader)) continue;
        FILE* f = fopen(path, "rb");
        if (!f) continue;
        WiiSaveHeader hdr;
        if (fread(&hdr, sizeof(hdr), 1, f) == 1 && memcmp(hdr.magic, "WST1", 4) == 0 && hdr.version == 1u) {
            info->exists = 1;
            info->timestamp = hdr.timestamp;
            info->frame_count = hdr.frame_count;
            info->saved_pc = hdr.saved_pc;
            info->size_kb = (uint32_t)((st.st_size + 1023LL) / 1024LL);
            time_t tt = (time_t)hdr.timestamp;
            struct tm* tm_v = localtime(&tt);
            if (tm_v) {
                strftime(info->date_str, sizeof(info->date_str), "%Y-%m-%d %H:%M", tm_v);
            }
        }
        fclose(f);
    }
}

static uint32_t qol_count_nonzero_pages(const uint8_t* buf, uint32_t total_sz) {
    if (!buf) return 0u;
    uint32_t pages = total_sz / 4096u;
    uint32_t cnt = 0u;
    for (uint32_t p = 0u; p < pages; ++p) {
        const uint64_t* w = (const uint64_t*)(buf + (size_t)p * 4096u);
        for (uint32_t i = 0u; i < 512u; ++i) {
            if (w[i] != 0ULL) { ++cnt; break; }
        }
    }
    return cnt;
}

static int qol_write_sparse_pages(FILE* f, const uint8_t* buf, uint32_t total_sz) {
    if (!buf) return 1;
    uint32_t pages = total_sz / 4096u;
    for (uint32_t p = 0u; p < pages; ++p) {
        const uint8_t* page = buf + (size_t)p * 4096u;
        const uint64_t* w = (const uint64_t*)page;
        int nz = 0;
        for (uint32_t i = 0u; i < 512u; ++i) {
            if (w[i] != 0ULL) { nz = 1; break; }
        }
        if (nz) {
            if (fwrite(&p, sizeof(uint32_t), 1, f) != 1) return 0;
            if (fwrite(page, 4096u, 1, f) != 1) return 0;
        }
    }
    return 1;
}

static int qol_read_sparse_pages(FILE* f, uint8_t* buf, uint32_t total_sz, uint32_t cnt) {
    if (!buf) return 0;
    memset(buf, 0, total_sz);
    uint32_t max_pages = total_sz / 4096u;
    for (uint32_t i = 0u; i < cnt; ++i) {
        uint32_t p = 0u;
        if (fread(&p, sizeof(uint32_t), 1, f) != 1) return 0;
        if (p >= max_pages) return 0;
        if (fread(buf + (size_t)p * 4096u, 4096u, 1, f) != 1) return 0;
    }
    return 1;
}

int wii_hw_consume_pending_savestate(int* out_is_load, int* out_slot) {
    if (g_hw.pending_load_slot > 0) {
        *out_is_load = 1;
        *out_slot = g_hw.pending_load_slot;
        g_hw.pending_load_slot = 0;
        return 1;
    }
    if (g_hw.pending_save_slot > 0) {
        *out_is_load = 0;
        *out_slot = g_hw.pending_save_slot;
        g_hw.pending_save_slot = 0;
        return 1;
    }
    return 0;
}

int wii_hw_save_state_file(CPUState* cpu, int slot, uint32_t cur_thread,
                           uint8_t was_in_idle, const void* fpu_snaps, uint32_t fpu_snap_cnt) {
    if (!cpu || slot < 1 || slot > WII_MAX_SAVE_SLOTS) return 0;
    nand_mkdir_p(g_hw.savestates_dir);
    char path[1400];
    qol_slot_path(slot, path, sizeof(path));
    FILE* f = fopen(path, "wb");
    if (!f) {
        qol_set_toast("SAVE FAILED");
        return 0;
    }

    WiiSaveHeader hdr;
    memset(&hdr, 0, sizeof(hdr));
    memcpy(hdr.magic, "WST1", 4);
    hdr.version = 1u;
    hdr.cur_thread = cur_thread;
    hdr.was_in_idle = was_in_idle;
    hdr.timestamp = (uint64_t)time(NULL);
    hdr.frame_count = g_hw.frame_count;
    hdr.saved_pc = cpu->pc;
    hdr.fpu_snap_cnt = fpu_snap_cnt;
    hdr.mem1_pages = qol_count_nonzero_pages(cpu->mem1, WII_MEM1_SIZE);
    hdr.mem2_pages = qol_count_nonzero_pages(cpu->mem2, WII_MEM2_SIZE);
    hdr.aram_pages = qol_count_nonzero_pages(g_hw.aram_mem, 16u * 1024u * 1024u);
    hdr.hw_blob_size = (uint32_t)sizeof(WiiHwSaveBlob);

    WiiCpuSaveBlob cb;
    memset(&cb, 0, sizeof(cb));
    memcpy(cb.gpr, cpu->gpr, sizeof(cb.gpr));
    memcpy(cb.fpr, cpu->fpr, sizeof(cb.fpr));
    cb.cr = cpu->cr; cb.lr = cpu->lr; cb.ctr = cpu->ctr; cb.xer = cpu->xer;
    cb.fpscr = cpu->fpscr; cb.msr = cpu->msr;
    memcpy(cb.gqr, cpu->gqr, sizeof(cb.gqr));
    memcpy(cb.sr, cpu->sr, sizeof(cb.sr));
    cb.srr0 = cpu->srr0; cb.srr1 = cpu->srr1;
    memcpy(cb.sprg, cpu->sprg, sizeof(cb.sprg));
    cb.dar = cpu->dar; cb.dsisr = cpu->dsisr; cb.dec = cpu->dec; cb.sdr1 = cpu->sdr1;
    cb.hid0 = cpu->hid0; cb.hid1 = cpu->hid1; cb.hid2 = cpu->hid2; cb.hid4 = cpu->hid4;
    cb.wpar = cpu->wpar; cb.dma_u = cpu->dma_u; cb.dma_l = cpu->dma_l; cb.l2cr = cpu->l2cr;
    memcpy(cb.ibat, cpu->ibat, sizeof(cb.ibat));
    memcpy(cb.dbat, cpu->dbat, sizeof(cb.dbat));
    cb.tb = cpu->tb; cb.pc = cpu->pc; cb.reserve_addr = cpu->reserve_addr;
    cb.reserve_valid = cpu->reserve_valid; cb.dec_pending = cpu->dec_pending;

    WiiHwSaveBlob* hb = (WiiHwSaveBlob*)calloc(1, sizeof(WiiHwSaveBlob));
    if (!hb) { fclose(f); return 0; }
    memcpy(hb->vi_regs, g_hw.vi_regs, sizeof(hb->vi_regs));
    hb->pe_sr = g_hw.pe_sr; hb->pe_token = g_hw.pe_token;
    hb->pi_intsr = g_hw.pi_intsr; hb->pi_intmr = g_hw.pi_intmr;
    hb->pi_fifo_base = g_hw.pi_fifo_base; hb->pi_fifo_end = g_hw.pi_fifo_end; hb->pi_fifo_wp = g_hw.pi_fifo_wp;
    hb->cp_cr = g_hw.cp_cr;
    hb->cp_fifo_base = g_hw.cp_fifo_base; hb->cp_fifo_end = g_hw.cp_fifo_end;
    hb->cp_fifo_wp = g_hw.cp_fifo_wp; hb->cp_fifo_rp = g_hw.cp_fifo_rp;
    hb->cp_fifo_wp_lo_staged = g_hw.cp_fifo_wp_lo_staged; hb->cp_fifo_wp_lo_valid = g_hw.cp_fifo_wp_lo_valid;
    memcpy(hb->cp_regs, g_hw.cp_regs, sizeof(hb->cp_regs));
    hb->dsp_csr = g_hw.dsp_csr; hb->dsp_mail_to_dsp = g_hw.dsp_mail_to_dsp; hb->dsp_mail_from_dsp = g_hw.dsp_mail_from_dsp;
    hb->dsp_saw_init_tag = g_hw.dsp_saw_init_tag; hb->dsp_task_active = g_hw.dsp_task_active; hb->dsp_pending_yield = g_hw.dsp_pending_yield;
    hb->ar_dma_mmaddr = g_hw.ar_dma_mmaddr; hb->ar_dma_araddr = g_hw.ar_dma_araddr; hb->ar_dma_cnt = g_hw.ar_dma_cnt;
    hb->di_sr = g_hw.di_sr; hb->di_cvr = g_hw.di_cvr;
    memcpy(hb->di_cmd, g_hw.di_cmd, sizeof(hb->di_cmd));
    hb->di_mar = g_hw.di_mar; hb->di_len = g_hw.di_len; hb->di_cr = g_hw.di_cr;
    memcpy(hb->si_regs, g_hw.si_regs, sizeof(hb->si_regs));
    memcpy(hb->exi_regs, g_hw.exi_regs, sizeof(hb->exi_regs));
    hb->ai_ctrl = g_hw.ai_ctrl; hb->ai_vol = g_hw.ai_vol; hb->ai_scnt = g_hw.ai_scnt;
    hb->ai_dma_addr = g_hw.ai_dma_addr; hb->ai_dma_len = g_hw.ai_dma_len;
    hb->ai_dma_ctrl_len = g_hw.ai_dma_ctrl_len;
    hb->ai_dma_addr_hi_staged = g_hw.ai_dma_addr_hi_staged;
    hb->ai_dma_addr_hi_valid = g_hw.ai_dma_addr_hi_valid;
    hb->ai_dma_fresh = g_hw.ai_dma_fresh;
    hb->dsp_expect_ax_cl = g_hw.dsp_expect_ax_cl;
    hb->ipc_ppcmsg = g_hw.ipc_ppcmsg; hb->ipc_ppcctrl = g_hw.ipc_ppcctrl;
    hb->ipc_armmsg = g_hw.ipc_armmsg; hb->ipc_armctrl = g_hw.ipc_armctrl;
    hb->ppc_irq_flag = g_hw.ppc_irq_flag; hb->ppc_irq_mask = g_hw.ppc_irq_mask; hb->ipc_next_fd = g_hw.ipc_next_fd;
    hb->stm_event_fd = g_hw.stm_event_fd; hb->di_fd = g_hw.di_fd; hb->es_fd = g_hw.es_fd; hb->fs_fd = g_hw.fs_fd; hb->oh1_fd = g_hw.oh1_fd;
    hb->holly_gpio = g_hw.holly_gpio;
    memcpy(hb->ipc_reply_q, g_hw.ipc_reply_q, sizeof(hb->ipc_reply_q));
    hb->ipc_reply_rd = g_hw.ipc_reply_rd; hb->ipc_reply_wr = g_hw.ipc_reply_wr;
    memcpy(hb->bt_event_filter_mask, g_hw.bt_event_filter_mask, sizeof(hb->bt_event_filter_mask));
    hb->bt_wiimote_conn_sent = g_hw.bt_wiimote_conn_sent; hb->bt_wiimote_connected = g_hw.bt_wiimote_connected;
    hb->bt_wiimote_handle = g_hw.bt_wiimote_handle;
    hb->bt_hid_ctrl_dcid = g_hw.bt_hid_ctrl_dcid; hb->bt_hid_ctrl_scid = g_hw.bt_hid_ctrl_scid;
    hb->bt_hid_intr_dcid = g_hw.bt_hid_intr_dcid; hb->bt_hid_intr_scid = g_hw.bt_hid_intr_scid;
    hb->bt_l2cap_next_id = g_hw.bt_l2cap_next_id; hb->bt_l2cap_phase = g_hw.bt_l2cap_phase;
    hb->bt_report_mode = g_hw.bt_report_mode; hb->bt_l2cap_defer = g_hw.bt_l2cap_defer;
    memcpy(hb->gx_fifo_buf, g_hw.gx_fifo_buf, sizeof(hb->gx_fifo_buf));
    hb->gx_fifo_pos = g_hw.gx_fifo_pos;
    hb->gx_prim_cmd = g_hw.gx_prim_cmd; hb->gx_prim_cnt = g_hw.gx_prim_cnt; hb->gx_prim_stride = g_hw.gx_prim_stride;
    hb->gx_xf_active = g_hw.gx_xf_active; hb->gx_xf_addr = g_hw.gx_xf_addr;
    hb->gx_xf_words_left = g_hw.gx_xf_words_left; hb->gx_xf_word_pos = g_hw.gx_xf_word_pos;
    memcpy(hb->gx_xf_word_buf, g_hw.gx_xf_word_buf, sizeof(hb->gx_xf_word_buf));
    memcpy(hb->bp_regs, g_hw.bp_regs, sizeof(hb->bp_regs));
    hb->bp_mask = g_hw.bp_mask; hb->bp_su_written = g_hw.bp_su_written;
    hb->bp_tex_mode1_written = g_hw.bp_tex_mode1_written; hb->bp_tex_img1_written = g_hw.bp_tex_img1_written;
    memcpy(hb->xf_mem, g_hw.xf_mem, sizeof(hb->xf_mem));
    memcpy(hb->gx_tev_creg, g_hw.gx_tev_creg, sizeof(hb->gx_tev_creg));
    memcpy(hb->gx_tev_kreg, g_hw.gx_tev_kreg, sizeof(hb->gx_tev_kreg));
    memcpy(hb->gx_tmem, g_hw.gx_tmem, sizeof(hb->gx_tmem));
    memcpy(hb->gx_preload_tmem, g_hw.gx_preload_tmem, sizeof(hb->gx_preload_tmem));
    hb->clear_rgba = g_hw.clear_rgba;
    hb->frame_count = g_hw.frame_count;
    for (int i = 0; i < 64; ++i) {
        hb->fds[i].in_use = g_hw.fd_in_use[i];
        hb->fds[i].kind = g_hw.fd_kind[i];
        hb->fds[i].pos = g_hw.fd_pos[i];
        hb->fds[i].mode = g_hw.fd_mode[i];
        snprintf(hb->fds[i].path, sizeof(hb->fds[i].path), "%s", g_hw.fd_paths[i]);
    }

    int ok = 1;
    if (fwrite(&hdr, sizeof(hdr), 1, f) != 1) ok = 0;
    if (ok && fwrite(&cb, sizeof(cb), 1, f) != 1) ok = 0;
    if (ok && fpu_snap_cnt > 0u && fwrite(fpu_snaps, sizeof(WiiFiberFpuSnap), fpu_snap_cnt, f) != fpu_snap_cnt) ok = 0;
    if (ok && cpu->l2_cache && fwrite(cpu->l2_cache, WII_L2_CACHE_SIZE, 1, f) != 1) ok = 0;
    if (ok && !qol_write_sparse_pages(f, cpu->mem1, WII_MEM1_SIZE)) ok = 0;
    if (ok && !qol_write_sparse_pages(f, cpu->mem2, WII_MEM2_SIZE)) ok = 0;
    if (ok && g_hw.aram_mem && !qol_write_sparse_pages(f, g_hw.aram_mem, 16u * 1024u * 1024u)) ok = 0;
    if (ok && fwrite(hb, sizeof(*hb), 1, f) != 1) ok = 0;
    free(hb);
    fclose(f);

    if (ok) {
        qol_refresh_save_slots();
        char tb[64];
        snprintf(tb, sizeof(tb), "SAVED STATE SLOT %d", slot);
        qol_set_toast(tb);
        fprintf(stderr, "[SaveState] Saved slot %d -> %s (pc=0x%08X frame=%llu mem1=%u mem2=%u aram=%u fpu=%u)\n",
                slot, path, cpu->pc, (unsigned long long)g_hw.frame_count,
                hdr.mem1_pages, hdr.mem2_pages, hdr.aram_pages, fpu_snap_cnt);
    } else {
        qol_set_toast("SAVE WRITE ERROR");
    }
    return ok;
}

int wii_hw_load_state_file(CPUState* cpu, int slot, uint32_t* out_cur_thread,
                           uint8_t* out_was_in_idle, void* out_fpu_snaps,
                           uint32_t max_snaps, uint32_t* out_fpu_snap_cnt) {
    if (!cpu || slot < 1 || slot > WII_MAX_SAVE_SLOTS) return 0;
    char path[1400];
    qol_slot_path(slot, path, sizeof(path));
    FILE* f = fopen(path, "rb");
    if (!f) {
        qol_set_toast("SLOT EMPTY");
        return 0;
    }

    WiiSaveHeader hdr;
    if (fread(&hdr, sizeof(hdr), 1, f) != 1 || memcmp(hdr.magic, "WST1", 4) != 0 ||
        hdr.version != 1u || hdr.hw_blob_size != (uint32_t)sizeof(WiiHwSaveBlob)) {
        fclose(f);
        qol_set_toast("INVALID SAVESTATE");
        return 0;
    }

    WiiCpuSaveBlob cb;
    if (fread(&cb, sizeof(cb), 1, f) != 1) { fclose(f); return 0; }
    uint32_t read_snaps = (hdr.fpu_snap_cnt <= max_snaps) ? hdr.fpu_snap_cnt : max_snaps;
    if (read_snaps > 0u && fread(out_fpu_snaps, sizeof(WiiFiberFpuSnap), read_snaps, f) != read_snaps) {
        fclose(f); return 0;
    }
    if (hdr.fpu_snap_cnt > read_snaps) {
        wii_fseek64(f, (uint64_t)(hdr.fpu_snap_cnt - read_snaps) * sizeof(WiiFiberFpuSnap), SEEK_CUR);
    }
    if (cpu->l2_cache && fread(cpu->l2_cache, WII_L2_CACHE_SIZE, 1, f) != 1) { fclose(f); return 0; }
    if (!qol_read_sparse_pages(f, cpu->mem1, WII_MEM1_SIZE, hdr.mem1_pages)) { fclose(f); return 0; }
    if (!qol_read_sparse_pages(f, cpu->mem2, WII_MEM2_SIZE, hdr.mem2_pages)) { fclose(f); return 0; }
    if (g_hw.aram_mem && !qol_read_sparse_pages(f, g_hw.aram_mem, 16u * 1024u * 1024u, hdr.aram_pages)) {
        fclose(f); return 0;
    }

    WiiHwSaveBlob* hb = (WiiHwSaveBlob*)calloc(1, sizeof(WiiHwSaveBlob));
    if (!hb) { fclose(f); return 0; }
    if (fread(hb, sizeof(*hb), 1, f) != 1) { free(hb); fclose(f); return 0; }
    fclose(f);

    // Restore CPU registers
    memcpy(cpu->gpr, cb.gpr, sizeof(cb.gpr));
    memcpy(cpu->fpr, cb.fpr, sizeof(cb.fpr));
    cpu->cr = cb.cr; cpu->lr = cb.lr; cpu->ctr = cb.ctr; cpu->xer = cb.xer;
    cpu->fpscr = cb.fpscr; cpu->msr = cb.msr;
    memcpy(cpu->gqr, cb.gqr, sizeof(cb.gqr));
    memcpy(cpu->sr, cb.sr, sizeof(cb.sr));
    cpu->srr0 = cb.srr0; cpu->srr1 = cb.srr1;
    memcpy(cpu->sprg, cb.sprg, sizeof(cb.sprg));
    cpu->dar = cb.dar; cpu->dsisr = cb.dsisr; cpu->dec = cb.dec; cpu->sdr1 = cb.sdr1;
    cpu->hid0 = cb.hid0; cpu->hid1 = cb.hid1; cpu->hid2 = cb.hid2; cpu->hid4 = cb.hid4;
    cpu->wpar = cb.wpar; cpu->dma_u = cb.dma_u; cpu->dma_l = cb.dma_l; cpu->l2cr = cb.l2cr;
    memcpy(cpu->ibat, cb.ibat, sizeof(cb.ibat));
    memcpy(cpu->dbat, cb.dbat, sizeof(cb.dbat));
    cpu->tb = cb.tb; cpu->pc = cb.pc; cpu->reserve_addr = cb.reserve_addr;
    cpu->reserve_valid = 0u; cpu->dec_pending = cb.dec_pending;

    // Close existing NAND file handles and reopen saved ones
    for (int i = 0; i < 64; ++i) {
        if (g_hw.fd_files[i]) { fclose(g_hw.fd_files[i]); g_hw.fd_files[i] = NULL; }
        g_hw.fd_in_use[i] = hb->fds[i].in_use;
        g_hw.fd_kind[i] = hb->fds[i].kind;
        g_hw.fd_pos[i] = hb->fds[i].pos;
        g_hw.fd_mode[i] = hb->fds[i].mode;
        snprintf(g_hw.fd_paths[i], sizeof(g_hw.fd_paths[i]), "%s", hb->fds[i].path);
        if (hb->fds[i].in_use && hb->fds[i].kind == 1u && hb->fds[i].path[0] == '/') {
            char hpath[1200];
            if (nand_map_path(hb->fds[i].path, hpath, sizeof(hpath))) {
                FILE* nf = fopen(hpath, (hb->fds[i].mode & 2u) ? "rb+" : "rb");
                if (nf) {
                    fseek(nf, (long)hb->fds[i].pos, SEEK_SET);
                    g_hw.fd_files[i] = nf;
                }
            }
        }
    }

    // Restore HW MMIO + GX memory state
    memcpy(g_hw.vi_regs, hb->vi_regs, sizeof(hb->vi_regs));
    g_hw.pe_sr = hb->pe_sr; g_hw.pe_token = hb->pe_token;
    g_hw.pi_intsr = hb->pi_intsr; g_hw.pi_intmr = hb->pi_intmr;
    g_hw.pi_fifo_base = hb->pi_fifo_base; g_hw.pi_fifo_end = hb->pi_fifo_end; g_hw.pi_fifo_wp = hb->pi_fifo_wp;
    g_hw.cp_cr = hb->cp_cr;
    g_hw.cp_fifo_base = hb->cp_fifo_base; g_hw.cp_fifo_end = hb->cp_fifo_end;
    g_hw.cp_fifo_wp = hb->cp_fifo_wp; g_hw.cp_fifo_rp = hb->cp_fifo_rp;
    g_hw.cp_fifo_wp_lo_staged = hb->cp_fifo_wp_lo_staged; g_hw.cp_fifo_wp_lo_valid = hb->cp_fifo_wp_lo_valid;
    memcpy(g_hw.cp_regs, hb->cp_regs, sizeof(hb->cp_regs));
    g_hw.dsp_csr = hb->dsp_csr; g_hw.dsp_mail_to_dsp = hb->dsp_mail_to_dsp; g_hw.dsp_mail_from_dsp = hb->dsp_mail_from_dsp;
    g_hw.dsp_saw_init_tag = hb->dsp_saw_init_tag; g_hw.dsp_task_active = hb->dsp_task_active; g_hw.dsp_pending_yield = hb->dsp_pending_yield;
    g_hw.ar_dma_mmaddr = hb->ar_dma_mmaddr; g_hw.ar_dma_araddr = hb->ar_dma_araddr; g_hw.ar_dma_cnt = hb->ar_dma_cnt;
    g_hw.di_sr = hb->di_sr; g_hw.di_cvr = hb->di_cvr;
    memcpy(g_hw.di_cmd, hb->di_cmd, sizeof(hb->di_cmd));
    g_hw.di_mar = hb->di_mar; g_hw.di_len = hb->di_len; g_hw.di_cr = hb->di_cr;
    memcpy(g_hw.si_regs, hb->si_regs, sizeof(hb->si_regs));
    memcpy(g_hw.exi_regs, hb->exi_regs, sizeof(hb->exi_regs));
    g_hw.ai_ctrl = hb->ai_ctrl; g_hw.ai_vol = hb->ai_vol; g_hw.ai_scnt = hb->ai_scnt;
    g_hw.ai_dma_addr = hb->ai_dma_addr; g_hw.ai_dma_len = hb->ai_dma_len;
    g_hw.ai_dma_ctrl_len = hb->ai_dma_ctrl_len;
    g_hw.ai_dma_addr_hi_staged = hb->ai_dma_addr_hi_staged;
    g_hw.ai_dma_addr_hi_valid = hb->ai_dma_addr_hi_valid;
    g_hw.ai_dma_fresh = hb->ai_dma_fresh;
    g_hw.dsp_expect_ax_cl = hb->dsp_expect_ax_cl;
    g_hw.ipc_ppcmsg = hb->ipc_ppcmsg; g_hw.ipc_ppcctrl = hb->ipc_ppcctrl;
    g_hw.ipc_armmsg = hb->ipc_armmsg; g_hw.ipc_armctrl = hb->ipc_armctrl;
    g_hw.ppc_irq_flag = hb->ppc_irq_flag; g_hw.ppc_irq_mask = hb->ppc_irq_mask; g_hw.ipc_next_fd = hb->ipc_next_fd;
    g_hw.stm_event_fd = hb->stm_event_fd; g_hw.di_fd = hb->di_fd; g_hw.es_fd = hb->es_fd; g_hw.fs_fd = hb->fs_fd; g_hw.oh1_fd = hb->oh1_fd;
    g_hw.holly_gpio = hb->holly_gpio;
    memcpy(g_hw.ipc_reply_q, hb->ipc_reply_q, sizeof(hb->ipc_reply_q));
    g_hw.ipc_reply_rd = hb->ipc_reply_rd; g_hw.ipc_reply_wr = hb->ipc_reply_wr;
    memcpy(g_hw.bt_event_filter_mask, hb->bt_event_filter_mask, sizeof(hb->bt_event_filter_mask));
    g_hw.bt_wiimote_conn_sent = hb->bt_wiimote_conn_sent; g_hw.bt_wiimote_connected = hb->bt_wiimote_connected;
    g_hw.bt_wiimote_handle = hb->bt_wiimote_handle;
    g_hw.bt_hid_ctrl_dcid = hb->bt_hid_ctrl_dcid; g_hw.bt_hid_ctrl_scid = hb->bt_hid_ctrl_scid;
    g_hw.bt_hid_intr_dcid = hb->bt_hid_intr_dcid; g_hw.bt_hid_intr_scid = hb->bt_hid_intr_scid;
    g_hw.bt_l2cap_next_id = hb->bt_l2cap_next_id; g_hw.bt_l2cap_phase = hb->bt_l2cap_phase;
    g_hw.bt_report_mode = hb->bt_report_mode; g_hw.bt_l2cap_defer = hb->bt_l2cap_defer;
    memcpy(g_hw.gx_fifo_buf, hb->gx_fifo_buf, sizeof(hb->gx_fifo_buf));
    g_hw.gx_fifo_pos = hb->gx_fifo_pos;
    g_hw.gx_prim_cmd = hb->gx_prim_cmd; g_hw.gx_prim_cnt = hb->gx_prim_cnt; g_hw.gx_prim_stride = hb->gx_prim_stride;
    g_hw.gx_xf_active = hb->gx_xf_active; g_hw.gx_xf_addr = hb->gx_xf_addr;
    g_hw.gx_xf_words_left = hb->gx_xf_words_left; g_hw.gx_xf_word_pos = hb->gx_xf_word_pos;
    memcpy(g_hw.gx_xf_word_buf, hb->gx_xf_word_buf, sizeof(hb->gx_xf_word_buf));
    memcpy(g_hw.bp_regs, hb->bp_regs, sizeof(hb->bp_regs));
    g_hw.bp_mask = hb->bp_mask; g_hw.bp_su_written = hb->bp_su_written;
    g_hw.bp_tex_mode1_written = hb->bp_tex_mode1_written; g_hw.bp_tex_img1_written = hb->bp_tex_img1_written;
    memcpy(g_hw.xf_mem, hb->xf_mem, sizeof(hb->xf_mem));
    memcpy(g_hw.gx_tev_creg, hb->gx_tev_creg, sizeof(hb->gx_tev_creg));
    memcpy(g_hw.gx_tev_kreg, hb->gx_tev_kreg, sizeof(hb->gx_tev_kreg));
    memcpy(g_hw.gx_tmem, hb->gx_tmem, sizeof(hb->gx_tmem));
    memcpy(g_hw.gx_preload_tmem, hb->gx_preload_tmem, sizeof(hb->gx_preload_tmem));
    g_hw.clear_rgba = hb->clear_rgba;
    g_hw.frame_count = hb->frame_count;
    free(hb);

    // Flush transient caches & resync audio/timers cleanly
    if (g_hw.dvd_cache_fp) { fclose(g_hw.dvd_cache_fp); g_hw.dvd_cache_fp = NULL; g_hw.dvd_cache_idx = -1; }
    gx_reset_draw_list(&g_hw.gx_staging);
    g_hw.gx_present_dirty = 1u;
    g_hw.gx_vtx_need = 0u;
    g_hw.gx_vtx_got = 0u;
    for (uint32_t i = 0; i < GX_COPY_CACHE_CAP; ++i) g_hw.gx_copy_cache[i].valid = 0u;
    ++g_hw.gx_tex_gen; if (g_hw.gx_tex_gen == 0u) g_hw.gx_tex_gen = 1u;
    ++g_hw.gx_tmem_gen; if (g_hw.gx_tmem_gen == 0u) g_hw.gx_tmem_gen = 1u;
    if (g_hw.audio_dev) SDL_ClearQueuedAudio(g_hw.audio_dev);
    if (!g_hw.headless && g_hw.perf_freq > 0u) {
        uint64_t now_p = SDL_GetPerformanceCounter();
        g_hw.next_frame_tick = now_p + hw_frame_period_ticks();
        g_hw.next_vi_tick = now_p + hw_frame_period_ticks();
        g_hw.tb_last_perf = now_p;
        g_hw.ai_dma_next_tick = 0u;
    }
    g_hw.next_vi_tb = cpu->tb;
    g_hw.ai_dma_next_tb = 0ULL;

    *out_cur_thread = hdr.cur_thread;
    *out_was_in_idle = hdr.was_in_idle;
    *out_fpu_snap_cnt = read_snaps;

    char tb[64];
    snprintf(tb, sizeof(tb), "LOADED STATE SLOT %d", slot);
    qol_set_toast(tb);
    fprintf(stderr, "[SaveState] Loaded slot %d <- %s (pc=0x%08X frame=%llu idle=%u fpu=%u)\n",
            slot, path, cpu->pc, (unsigned long long)g_hw.frame_count, (unsigned)hdr.was_in_idle, read_snaps);
    return 1;
}

static void qol_delete_save_slot(int slot) {
    if (slot < 1 || slot > WII_MAX_SAVE_SLOTS) return;
    char path[1400];
    qol_slot_path(slot, path, sizeof(path));
    if (wii_unlink_file(path) == 0) {
        qol_refresh_save_slots();
        char tb[64];
        snprintf(tb, sizeof(tb), "DELETED SLOT %d", slot);
        qol_set_toast(tb);
    }
}

/* ---------- Gecko Cheat Engine ---------- */

static void qol_add_cheat(const char* name, const char* desc, const uint32_t (*lines)[2],
                          uint32_t nlines, int is_turbo, int mod_idx) {
    if (g_hw.cheat_count >= WII_MAX_CHEATS) return;
    WiiCheatEntry* c = &g_hw.cheats[g_hw.cheat_count++];
    memset(c, 0, sizeof(*c));
    snprintf(c->name, sizeof(c->name), "%s", name ? name : "Cheat");
    snprintf(c->desc, sizeof(c->desc), "%s", desc ? desc : "");
    if (nlines > WII_MAX_CHEAT_LINES) nlines = WII_MAX_CHEAT_LINES;
    for (uint32_t i = 0u; i < nlines; ++i) {
        c->code[i][0] = lines[i][0];
        c->code[i][1] = lines[i][1];
    }
    c->line_count = nlines;
    c->is_turbo = (uint8_t)(is_turbo ? 1 : 0);
    c->is_mod_patch = (uint8_t)(mod_idx >= 0 ? 1 : 0);
    c->mod_idx = mod_idx;
}

static void qol_parse_gecko_file(const char* path, int mod_idx) {
    FILE* f = fopen(path, "r");
    if (!f) return;
    char line[256];
    char cur_name[64] = "";
    char cur_desc[96] = "Custom Gecko code";
    uint32_t cur_codes[WII_MAX_CHEAT_LINES][2];
    uint32_t cur_n = 0u;
    while (fgets(line, sizeof(line), f) != NULL) {
        char* s = trim_inplace(line);
        if (!*s || *s == '#') continue;
        if (*s == '$' || *s == '[') {
            if (cur_name[0] && cur_n > 0u) {
                qol_add_cheat(cur_name, cur_desc, cur_codes, cur_n, 0, mod_idx);
            }
            cur_n = 0u;
            if (*s == '$') snprintf(cur_name, sizeof(cur_name), "%s", trim_inplace(s + 1));
            else {
                char* rb = strchr(s, ']');
                if (rb) *rb = '\0';
                snprintf(cur_name, sizeof(cur_name), "%s", trim_inplace(s + 1));
            }
            snprintf(cur_desc, sizeof(cur_desc), "%s", mod_idx >= 0 ? "Mod Gecko patch" : "Custom Gecko code");
            continue;
        }
        unsigned int a = 0u, b = 0u;
        if (sscanf(s, "%8x %8x", &a, &b) == 2 && cur_name[0] && cur_n < WII_MAX_CHEAT_LINES) {
            cur_codes[cur_n][0] = a;
            cur_codes[cur_n][1] = b;
            ++cur_n;
        }
    }
    if (cur_name[0] && cur_n > 0u) {
        qol_add_cheat(cur_name, cur_desc, cur_codes, cur_n, 0, mod_idx);
    }
    fclose(f);
}

static void qol_seed_builtin_cheats(void) {
    const char* gid = g_wii_image_desc.game_id ? g_wii_image_desc.game_id : "";
    if (strncmp(gid, "RFEP", 4) == 0) {
        static const uint32_t kGold[][2] = { {0x043C34F0,0x0098967F}, {0x043C34F4,0x0098967F}, {0x043C34F8,0x0098967F} };
        static const uint32_t kBexp[][2] = { {0x043C34FC,0x49999000}, {0x043C3500,0x49999000}, {0x043C3504,0x49999000} };
        static const uint32_t kExp99[][2] = { {0x088BB6CF,0x00000063}, {0x006A03F0,0x00000000} };
        static const uint32_t kLv20[][2] = { {0x088BB6CE,0x00000014}, {0x006A03F0,0x00000000} };
        static const uint32_t kPerfLv[][2] = {
            {0x088C359A,0x00000064},{0x016500FC,0x00000000},
            {0x088C359B,0x00000064},{0x016500FC,0x00000000},
            {0x088C359C,0x64646464},{0x216500FC,0x00000000},
            {0x088C35A0,0x00000064},{0x016500FC,0x00000000},
            {0x088C35A1,0x00000064},{0x016500FC,0x00000000}
        };
        static const uint32_t kNoCap[][2] = {
            {0x08B54094,0x78646464},{0x20A1011C,0x00000000},
            {0x08B54098,0x64646464},{0x20A1011C,0x00000000},
            {0x08B54060,0x014B014B},{0x20A1011C,0x00000000},
            {0x08B54064,0x014B014B},{0x20A1011C,0x00000000},
            {0x08B54068,0x014B014B},{0x20A1011C,0x00000000},
            {0x08B5406C,0x014B014B},{0x20A1011C,0x00000000},
            {0x08B54070,0x014B014B},{0x20A1011C,0x00000000},
            {0x08B54074,0x014B014B},{0x20A1011C,0x00000000}
        };
        static const uint32_t kMaxStat[][2] = {
            {0x284A39DA,0x00000C00},
            {0x088BB6E9,0x20202020},{0x206A03F0,0x00000000},
            {0x088BB6ED,0x20202020},{0x206A03F0,0x00000000},
            {0xE0000000,0x80008000}
        };
        static const uint32_t kMoveAgain[][2] = { {0x08884E1F,0x00000000}, {0x003B03F0,0x00000000} };
        static const uint32_t kSotheItems[][2] = {
            {0x008BC360,0x00000079},{0x008BC388,0x00000079},{0x008BC3B0,0x00000079},
            {0x008BC3D8,0x00000079},{0x008BC400,0x00000079},{0x008BC428,0x00000079},{0x008BC450,0x00000079}
        };
        qol_add_cheat("MAX GOLD (9,999,999 ALL PARTS)", "Sets party gold to 9,999,999 across Parts 1-4 (RFEP01)", kGold, 3, 0, -1);
        qol_add_cheat("INFINITE BONUS EXP (ALL PARTS)", "Locks Bonus EXP at max value across Parts 1-4 (RFEP01)", kBexp, 3, 0, -1);
        qol_add_cheat("ALL CHARACTERS 99 EXP", "Every unit levels up on their next combat action", kExp99, 2, 0, -1);
        qol_add_cheat("ALL CHARACTERS LEVEL 20", "Sets all roster unit levels to 20", kLv20, 2, 0, -1);
        qol_add_cheat("ALWAYS PERFECT LEVEL-UPS", "Sets 100% stat growths for battle level-ups", kPerfLv, 10, 0, -1);
        qol_add_cheat("NO STAT CAP LIMITS (120HP/100)", "Raises max HP to 120, stats to 100, and SS weapon ranks", kNoCap, 16, 0, -1);
        qol_add_cheat("MAX STATS (BASE: HOLD A+B)", "Hold Confirm+Back in base camp to boost unit stats", kMaxStat, 6, 0, -1);
        qol_add_cheat("MOVE AGAIN (INFINITE TURNS)", "Clears unit acted flags so units can act repeatedly", kMoveAgain, 2, 0, -1);
        qol_add_cheat("SOTHE NON-BREAKING ITEMS (121)", "Sets Sothe inventory slots 1-7 quantity to 121", kSotheItems, 7, 0, -1);
    } else if (strncmp(gid, "RFEE", 4) == 0) {
        static const uint32_t kGold[][2] = { {0x043CAB50,0x000F423F}, {0x043CAB54,0x000F423F}, {0x043CAB58,0x000F423F} };
        static const uint32_t kBexp[][2] = { {0x023CAB5C,0x00006000}, {0x023CAB60,0x00006000}, {0x023CAB64,0x00006000} };
        static const uint32_t kInfWep[][2] = { {0x08B5FDC9,0x00000081}, {0x00CA0050,0x00000000} };
        static const uint32_t kPerfLv[][2] = {
            {0x088C359A,0x00000064},{0x016500FC,0x00000000},
            {0x088C359B,0x00000064},{0x016500FC,0x00000000},
            {0x088C359C,0x64646464},{0x216500FC,0x00000000},
            {0x088C35A0,0x00000064},{0x016500FC,0x00000000},
            {0x088C35A1,0x00000064},{0x016500FC,0x00000000}
        };
        qol_add_cheat("INFINITE GOLD (ALL PARTS)", "Sets party gold to 999,999 across Parts 1-4 (RFEE01)", kGold, 3, 0, -1);
        qol_add_cheat("INFINITE BONUS EXP (ALL PARTS)", "Locks Bonus EXP high across Parts 1-4 (RFEE01)", kBexp, 3, 0, -1);
        qol_add_cheat("ALL WEAPONS INFINITE USE", "Prevents weapons and staves from breaking (RFEE01)", kInfWep, 2, 0, -1);
        qol_add_cheat("ALWAYS PERFECT LEVEL-UPS", "Sets 100% stat growths for battle level-ups (RFEE01)", kPerfLv, 10, 0, -1);
    }
    qol_add_cheat("TURBO SPEED (2X FAST FORWARD)", "Skips frame pacing for fast map/enemy-phase speed", NULL, 0, 1, -1);
}

static void qol_apply_cheats(CPUState* cpu) {
    if (!cpu || !cpu->mem1) return;
    uint8_t any_turbo = 0u;
    for (int ci = 0; ci < g_hw.cheat_count; ++ci) {
        const WiiCheatEntry* ch = &g_hw.cheats[ci];
        if (!ch->enabled) continue;
        if (ch->is_mod_patch && (ch->mod_idx < 0 || ch->mod_idx >= g_hw.mod_count || !g_hw.mods[ch->mod_idx].enabled)) {
            continue;
        }
        if (ch->is_turbo) { any_turbo = 1u; continue; }
        uint32_t ba = 0x80000000u, po = 0x80000000u;
        int exec = 1;
        for (uint32_t i = 0u; i < ch->line_count; ++i) {
            uint32_t w0 = ch->code[i][0];
            uint32_t w1 = ch->code[i][1];
            uint8_t op = (uint8_t)(w0 >> 24);
            if (op == 0xE0u) {
                ba = 0x80000000u; po = 0x80000000u; exec = 1; continue;
            }
            if (op == 0xE2u) {
                exec = (w0 & 1u) ? (!exec) : 1; continue;
            }
            uint32_t use_base = (w0 & 0x10000000u) ? po : ba;
            uint32_t addr = use_base + (w0 & 0x01FFFFFFu);
            if (op == 0x20u || op == 0x22u || op == 0x24u || op == 0x26u ||
                op == 0x28u || op == 0x2Au || op == 0x2Cu || op == 0x2Eu ||
                op == 0x30u || op == 0x32u || op == 0x34u || op == 0x36u ||
                op == 0x38u || op == 0x3Au || op == 0x3Cu || op == 0x3Eu) {
                if (!exec) continue;
                uint32_t base_op = op & 0xEFu;
                int is16 = ((base_op & 0x0Fu) >= 0x08u);
                int sub = (base_op >> 1) & 3;
                uint32_t cur = is16 ? (uint32_t)wii_read16(cpu, addr & ~1u) : wii_read32(cpu, addr & ~3u);
                uint32_t cmp = w1;
                if (is16) {
                    uint32_t mask = (~(w1 >> 16)) & 0xFFFFu;
                    cur &= mask;
                    cmp = (w1 & 0xFFFFu) & mask;
                }
                if (sub == 0) exec = (cur == cmp);
                else if (sub == 1) exec = (cur != cmp);
                else if (sub == 2) exec = (cur > cmp);
                else exec = (cur < cmp);
                continue;
            }
            if (!exec) {
                if (op == 0x08u || op == 0x18u) ++i;
                else if (op == 0x06u || op == 0x16u) i += (w1 + 7u) / 8u;
                continue;
            }
            switch (op & 0xEFu) {
                case 0x00u: { // 8-bit write (+ repeat)
                    uint32_t cnt = (w1 >> 16) & 0xFFFFu;
                    uint8_t val = (uint8_t)(w1 & 0xFFu);
                    for (uint32_t k = 0u; k <= cnt && k < 4096u; ++k) wii_write8(cpu, addr + k, val);
                    break;
                }
                case 0x02u: { // 16-bit write (+ repeat)
                    uint32_t cnt = (w1 >> 16) & 0xFFFFu;
                    uint16_t val = (uint16_t)(w1 & 0xFFFFu);
                    for (uint32_t k = 0u; k <= cnt && k < 4096u; ++k) wii_write16(cpu, (addr & ~1u) + k * 2u, val);
                    break;
                }
                case 0x04u: // 32-bit write
                    wii_write32(cpu, addr & ~3u, w1);
                    break;
                case 0x06u: { // Multi-byte patch
                    uint32_t nbytes = w1;
                    uint32_t pos = 0u;
                    while (pos < nbytes && (i + 1u) < ch->line_count) {
                        ++i;
                        uint32_t d[2] = { ch->code[i][0], ch->code[i][1] };
                        for (int wi = 0; wi < 2 && pos < nbytes; ++wi) {
                            for (int bi = 3; bi >= 0 && pos < nbytes; --bi) {
                                wii_write8(cpu, addr + pos, (uint8_t)((d[wi] >> (bi * 8)) & 0xFFu));
                                ++pos;
                            }
                        }
                    }
                    break;
                }
                case 0x08u: { // Serial slider loop
                    if (i + 1u < ch->line_count) {
                        ++i;
                        uint32_t s0 = ch->code[i][0];
                        uint32_t s1 = ch->code[i][1];
                        uint32_t dtype = (s0 >> 28) & 0xFu;
                        uint32_t count = (s0 >> 16) & 0xFFFu;
                        uint32_t ainc = s0 & 0xFFFFu;
                        uint32_t val = w1;
                        uint32_t a = addr;
                        for (uint32_t k = 0u; k <= count && k < 512u; ++k) {
                            if (dtype == 0u) wii_write8(cpu, a, (uint8_t)(val & 0xFFu));
                            else if (dtype == 1u) wii_write16(cpu, a & ~1u, (uint16_t)(val & 0xFFFFu));
                            else wii_write32(cpu, a & ~3u, val);
                            a += ainc;
                            val += s1;
                        }
                    }
                    break;
                }
                case 0x42u: ba = w1; break;
                case 0x4Au: po = w1; break;
                case 0x48u: po = wii_read32(cpu, addr & ~3u); break;
                default: break;
            }
        }
    }
    g_hw.turbo_active = any_turbo;
}

static void qol_save_cheats_config(void) {
    char p[1400];
    snprintf(p, sizeof(p), "%s/cheats_config.ini", g_hw.qol_base_dir);
    FILE* f = fopen(p, "w");
    if (!f) return;
    for (int i = 0; i < g_hw.cheat_count; ++i) {
        if (!g_hw.cheats[i].is_mod_patch) {
            fprintf(f, "%s=%d\n", g_hw.cheats[i].name, g_hw.cheats[i].enabled ? 1 : 0);
        }
    }
    fclose(f);
}

static void qol_load_cheats_config(void) {
    char p[1400];
    snprintf(p, sizeof(p), "%s/cheats_config.ini", g_hw.qol_base_dir);
    FILE* f = fopen(p, "r");
    if (!f) return;
    char line[256];
    while (fgets(line, sizeof(line), f) != NULL) {
        char* eq = strchr(line, '=');
        if (!eq) continue;
        *eq = '\0';
        char* k = trim_inplace(line);
        int en = atoi(trim_inplace(eq + 1)) ? 1 : 0;
        for (int i = 0; i < g_hw.cheat_count; ++i) {
            if (strcmp(g_hw.cheats[i].name, k) == 0) {
                g_hw.cheats[i].enabled = (uint8_t)en;
                if (g_hw.cheats[i].is_turbo && en) g_hw.turbo_active = 1u;
            }
        }
    }
    fclose(f);
}

/* ---------- Mod Manager ---------- */

static void qol_save_mods_config(void) {
    char p[1400];
    snprintf(p, sizeof(p), "%s/mods_config.ini", g_hw.qol_base_dir);
    FILE* f = fopen(p, "w");
    if (!f) return;
    for (int i = 0; i < g_hw.mod_count; ++i) {
        fprintf(f, "%s=%d\n", g_hw.mods[i].folder, g_hw.mods[i].enabled ? 1 : 0);
    }
    fclose(f);
}

static void qol_load_mods_config(void) {
    char p[1400];
    snprintf(p, sizeof(p), "%s/mods_config.ini", g_hw.qol_base_dir);
    FILE* f = fopen(p, "r");
    if (!f) return;
    char line[256];
    while (fgets(line, sizeof(line), f) != NULL) {
        char* eq = strchr(line, '=');
        if (!eq) continue;
        *eq = '\0';
        char* k = trim_inplace(line);
        int en = atoi(trim_inplace(eq + 1)) ? 1 : 0;
        for (int i = 0; i < g_hw.mod_count; ++i) {
            if (strcmp(g_hw.mods[i].folder, k) == 0) g_hw.mods[i].enabled = (uint8_t)en;
        }
    }
    fclose(f);
}

static void qol_scan_mods(void) {
    g_hw.mod_count = 0;
    // Remove previous mod patches from cheat table
    int kept = 0;
    for (int i = 0; i < g_hw.cheat_count; ++i) {
        if (!g_hw.cheats[i].is_mod_patch) {
            if (kept != i) g_hw.cheats[kept] = g_hw.cheats[i];
            ++kept;
        }
    }
    g_hw.cheat_count = kept;

    WiiDirIter it;
    if (!wii_dir_open(&it, g_hw.mods_dir)) return;
    const char* name;
    while ((name = wii_dir_next(&it)) != NULL && g_hw.mod_count < WII_MAX_MODS) {
        if (name[0] == '.') continue;
        char mpath[1600];
        snprintf(mpath, sizeof(mpath), "%s/%s", g_hw.mods_dir, name);
        struct stat st;
        if (stat(mpath, &st) != 0 || !S_ISDIR(st.st_mode)) continue;
        int mi = g_hw.mod_count++;
        WiiModEntry* m = &g_hw.mods[mi];
        memset(m, 0, sizeof(*m));
        snprintf(m->folder, sizeof(m->folder), "%.95s", name);
        snprintf(m->name, sizeof(m->name), "%.63s", name);
        snprintf(m->root_path, sizeof(m->root_path), "%.1199s", mpath);
        m->enabled = 1u;

        char sub[1700];
        snprintf(sub, sizeof(sub), "%s/mod.ini", mpath);
        FILE* mf = fopen(sub, "r");
        if (mf) {
            char line[256];
            while (fgets(line, sizeof(line), mf) != NULL) {
                char* eq = strchr(line, '=');
                if (!eq) continue;
                *eq = '\0';
                char* k = trim_inplace(line);
                char* v = trim_inplace(eq + 1);
                lowercase_inplace(k);
                if (strcmp(k, "name") == 0) snprintf(m->name, sizeof(m->name), "%s", v);
                else if (strcmp(k, "author") == 0) snprintf(m->author, sizeof(m->author), "%s", v);
                else if (strcmp(k, "version") == 0) snprintf(m->version, sizeof(m->version), "%s", v);
                else if (strcmp(k, "description") == 0 || strcmp(k, "desc") == 0) snprintf(m->desc, sizeof(m->desc), "%s", v);
            }
            fclose(mf);
        }
        snprintf(sub, sizeof(sub), "%s/files", mpath);
        if (stat(sub, &st) == 0 && S_ISDIR(st.st_mode)) m->has_files = 1u;
        snprintf(sub, sizeof(sub), "%s/sys", mpath);
        if (stat(sub, &st) == 0 && S_ISDIR(st.st_mode)) m->has_sys = 1u;
        snprintf(sub, sizeof(sub), "%s/cheats.txt", mpath);
        if (stat(sub, &st) == 0 && S_ISREG(st.st_mode)) {
            int before = g_hw.cheat_count;
            qol_parse_gecko_file(sub, mi);
            if (g_hw.cheat_count > before) m->has_patches = 1u;
            for (int c = before; c < g_hw.cheat_count; ++c) g_hw.cheats[c].enabled = 1u;
        }
        snprintf(sub, sizeof(sub), "%s/patches.txt", mpath);
        if (stat(sub, &st) == 0 && S_ISREG(st.st_mode)) {
            int before = g_hw.cheat_count;
            qol_parse_gecko_file(sub, mi);
            if (g_hw.cheat_count > before) m->has_patches = 1u;
            for (int c = before; c < g_hw.cheat_count; ++c) g_hw.cheats[c].enabled = 1u;
        }
    }
    wii_dir_close(&it);
    qol_load_mods_config();
}

void qol_menu_activate(void) {
    if (g_hw.menu_tab == 0) {
        int slot = g_hw.menu_sel + 1;
        g_hw.active_save_slot = slot;
        if (g_hw.menu_sub_act == 0) {
            if (g_hw.save_slots[slot - 1].exists) {
                g_hw.pending_load_slot = slot;
                g_hw.menu_open = 0;
            } else {
                qol_set_toast("SLOT IS EMPTY");
            }
        } else if (g_hw.menu_sub_act == 1) {
            g_hw.pending_save_slot = slot;
            g_hw.menu_open = 0;
        } else {
            qol_delete_save_slot(slot);
        }
    } else if (g_hw.menu_tab == 1) {
        if (g_hw.menu_sel >= 0 && g_hw.menu_sel < g_hw.cheat_count) {
            g_hw.cheats[g_hw.menu_sel].enabled = (uint8_t)!g_hw.cheats[g_hw.menu_sel].enabled;
            if (g_hw.cheats[g_hw.menu_sel].is_turbo) g_hw.turbo_active = g_hw.cheats[g_hw.menu_sel].enabled;
            qol_save_cheats_config();
        }
    } else if (g_hw.menu_tab == 2) {
        if (g_hw.menu_sel < g_hw.mod_count) {
            g_hw.mods[g_hw.menu_sel].enabled = (uint8_t)!g_hw.mods[g_hw.menu_sel].enabled;
            if (g_hw.dvd_cache_fp) { fclose(g_hw.dvd_cache_fp); g_hw.dvd_cache_fp = NULL; g_hw.dvd_cache_idx = -1; }
            ++g_hw.gx_tex_gen; if (g_hw.gx_tex_gen == 0u) g_hw.gx_tex_gen = 1u;
            qol_save_mods_config();
            qol_set_toast(g_hw.mods[g_hw.menu_sel].enabled ? "MOD ENABLED" : "MOD DISABLED");
        } else {
            qol_scan_mods();
            if (g_hw.dvd_cache_fp) { fclose(g_hw.dvd_cache_fp); g_hw.dvd_cache_fp = NULL; g_hw.dvd_cache_idx = -1; }
            qol_set_toast("MODS RELOADED");
        }
    } else {
        switch (g_hw.menu_sel) {
            case 0: g_hw.gfx_shader_mode = (g_hw.gfx_shader_mode + 1) % 3; break;
            case 1: g_hw.gfx_ir_scale_override = (g_hw.gfx_ir_scale_override + 1) % 5; break;
            case 2: g_hw.gfx_aspect_mode = (g_hw.gfx_aspect_mode + 1) % 3; break;
            case 3: g_hw.hud_prompts_mode = (g_hw.hud_prompts_mode + 1) % 3; break;
            case 4: g_hw.input_cfg.input_transport = (g_hw.input_cfg.input_transport + 1) % 3; break;
            case 5:
                g_hw.gfx_fullscreen = !g_hw.gfx_fullscreen;
                if (g_hw.window) SDL_SetWindowFullscreen(g_hw.window, g_hw.gfx_fullscreen ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0u);
                break;
            case 6:
                g_hw.turbo_active = (uint8_t)!g_hw.turbo_active;
                for (int i = 0; i < g_hw.cheat_count; ++i) {
                    if (g_hw.cheats[i].is_turbo) g_hw.cheats[i].enabled = g_hw.turbo_active;
                }
                qol_save_cheats_config();
                break;
            default: break;
        }
    }
}

static void qol_init_all(const char* data_files_dir) {
    if (data_files_dir && *data_files_dir) {
        char tmp[1200];
        snprintf(tmp, sizeof(tmp), "%.1199s", data_files_dir);
        size_t len = strlen(tmp);
        while (len > 1u && (tmp[len - 1u] == '/' || tmp[len - 1u] == '\\')) {
            tmp[--len] = '\0';
        }
        char* s1 = strrchr(tmp, '/');
        char* s2 = strrchr(tmp, '\\');
        char* slash = (s2 && (!s1 || s2 > s1)) ? s2 : s1;
        if (slash) {
            if (slash == tmp) {
                snprintf(g_hw.qol_base_dir, sizeof(g_hw.qol_base_dir), "/");
            } else {
                *slash = '\0';
                snprintf(g_hw.qol_base_dir, sizeof(g_hw.qol_base_dir), "%.1199s", tmp);
            }
        } else {
            snprintf(g_hw.qol_base_dir, sizeof(g_hw.qol_base_dir), ".");
        }
    } else {
        snprintf(g_hw.qol_base_dir, sizeof(g_hw.qol_base_dir), ".");
    }
    snprintf(g_hw.savestates_dir, sizeof(g_hw.savestates_dir), "%.1200s/savestates", g_hw.qol_base_dir);
    snprintf(g_hw.cheats_dir, sizeof(g_hw.cheats_dir), "%.1200s/cheats", g_hw.qol_base_dir);
    snprintf(g_hw.mods_dir, sizeof(g_hw.mods_dir), "%.1200s/mods", g_hw.qol_base_dir);
    nand_mkdir_p(g_hw.savestates_dir);
    nand_mkdir_p(g_hw.cheats_dir);
    nand_mkdir_p(g_hw.mods_dir);

    // Seed README / example template files once if missing
    char tmpl[1400];
    snprintf(tmpl, sizeof(tmpl), "%s/README.txt", g_hw.mods_dir);
    struct stat st;
    if (stat(tmpl, &st) != 0) {
        FILE* f = fopen(tmpl, "w");
        if (f) {
            fprintf(f,
                "Wii Static Recompiler Mods Folder\n"
                "=================================\n"
                "Create one subfolder per mod, e.g. mods/MyMod/\n"
                "Optional contents:\n"
                "  mod.ini       - name=..., author=..., version=..., description=...\n"
                "  files/...     - Override game assets (textures, scripts, audio, maps)\n"
                "  sys/...       - Override sys/ files\n"
                "  cheats.txt    - Gecko code patches ($Patch Name + XXXXXXXX YYYYYYYY)\n"
                "Toggle mods anytime in-game with F9 (or L1+R1+Options) -> MODS tab.\n");
            fclose(f);
        }
    }
    snprintf(tmpl, sizeof(tmpl), "%s/%s_custom.txt", g_hw.cheats_dir,
             g_wii_image_desc.game_id ? g_wii_image_desc.game_id : "WII");
    if (stat(tmpl, &st) != 0) {
        FILE* f = fopen(tmpl, "w");
        if (f) {
            fprintf(f,
                "# Custom Gecko Codes (Dolphin/WiiRD format)\n"
                "# Example:\n"
                "# $My Custom Cheat\n"
                "# 043C34F0 0098967F\n");
            fclose(f);
        }
    }

    qol_refresh_save_slots();
    g_hw.cheat_count = 0;
    qol_seed_builtin_cheats();
    WiiDirIter it;
    if (wii_dir_open(&it, g_hw.cheats_dir)) {
        const char* fn;
        while ((fn = wii_dir_next(&it)) != NULL) {
            size_t fl = strlen(fn);
            if (fl > 4u && SDL_strcasecmp(fn + fl - 4u, ".txt") == 0) {
                char fp[1600];
                snprintf(fp, sizeof(fp), "%.1279s/%.255s", g_hw.cheats_dir, fn);
                qol_parse_gecko_file(fp, -1);
            }
        }
        wii_dir_close(&it);
    }
    qol_load_cheats_config();
    qol_scan_mods();
    fprintf(stderr, "[QoL] Initialized: cheats=%d mods=%d (F5 Save, F6 Slot, F7 Load, F9/L1+R1+Opt Menu)\n",
            g_hw.cheat_count, g_hw.mod_count);
}
