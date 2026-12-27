#ifndef _WIN32
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#endif

#include "wii_runtime.h"
#include "wii_memory.h"
#include "wii_hw.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#ifndef S_ISREG
#define S_ISREG(m) (((m) & _S_IFMT) == _S_IFREG)
#endif
#ifndef S_ISDIR
#define S_ISDIR(m) (((m) & _S_IFMT) == _S_IFDIR)
#endif
#else
#include <unistd.h>
#endif

extern void wii_run_entry(CPUState* cpu, uint32_t entry_pc);

static int file_exists(const char* p) {
    if (!p || !*p) return 0;
    struct stat st;
    return stat(p, &st) == 0 && S_ISREG(st.st_mode);
}

static int dir_exists(const char* p) {
    if (!p || !*p) return 0;
    struct stat st;
    return stat(p, &st) == 0 && S_ISDIR(st.st_mode);
}

static void resolve_exe_dir(const char* argv0, char* dir_buf, size_t dir_sz) {
    if (!dir_buf || dir_sz == 0) return;
    char link_buf[4096];
#ifdef _WIN32
    DWORD n = GetModuleFileNameA(NULL, link_buf, (DWORD)(sizeof(link_buf) - 1));
    if (n > 0 && n < sizeof(link_buf)) {
        link_buf[n] = '\0';
        const char* s1 = strrchr(link_buf, '/');
        const char* s2 = strrchr(link_buf, '\\');
        const char* slash = (s2 && (!s1 || s2 > s1)) ? s2 : s1;
        if (slash) {
            size_t len = (size_t)(slash - link_buf);
            if (len >= dir_sz) len = dir_sz - 1;
            memcpy(dir_buf, link_buf, len);
            dir_buf[len] = '\0';
            return;
        }
    }
#else
    ssize_t n = readlink("/proc/self/exe", link_buf, sizeof(link_buf) - 1);
    if (n > 0) {
        link_buf[n] = '\0';
        const char* slash = strrchr(link_buf, '/');
        if (slash) {
            size_t len = (size_t)(slash - link_buf);
            if (len == 0) {
                snprintf(dir_buf, dir_sz, "/");
                return;
            }
            if (len >= dir_sz) len = dir_sz - 1;
            memcpy(dir_buf, link_buf, len);
            dir_buf[len] = '\0';
            return;
        }
    }
#endif
    if (argv0) {
        const char* s1 = strrchr(argv0, '/');
        const char* s2 = strrchr(argv0, '\\');
        const char* slash = (s2 && (!s1 || s2 > s1)) ? s2 : s1;
        if (slash) {
            size_t len = (size_t)(slash - argv0);
            if (len == 0) {
                snprintf(dir_buf, dir_sz, "/");
                return;
            }
            if (len >= dir_sz) len = dir_sz - 1;
            memcpy(dir_buf, argv0, len);
            dir_buf[len] = '\0';
            return;
        }
    }
    snprintf(dir_buf, dir_sz, ".");
}

static const char* resolve_standalone_file(const char* exe_dir, const char* override_path,
                                           const char* rel_name, const char* fallback_path,
                                           char* buf, size_t buf_sz) {
    if (override_path && *override_path && file_exists(override_path)) return override_path;
    if (exe_dir && *exe_dir) {
        snprintf(buf, buf_sz, "%s/%s", exe_dir, rel_name);
        if (file_exists(buf)) return buf;
    }
    if (file_exists(rel_name)) return rel_name;
    if (exe_dir && *exe_dir) {
        snprintf(buf, buf_sz, "%s/../%s", exe_dir, rel_name);
        if (file_exists(buf)) return buf;
    }
    return fallback_path;
}

static const char* resolve_standalone_dir(const char* exe_dir, const char* override_path,
                                          const char* rel_name, const char* fallback_path,
                                          char* buf, size_t buf_sz) {
    if (override_path && *override_path) return override_path;
    if (exe_dir && *exe_dir) {
        snprintf(buf, buf_sz, "%s/%s", exe_dir, rel_name);
        if (dir_exists(buf)) return buf;
    }
    if (dir_exists(rel_name)) return rel_name;
    if (exe_dir && *exe_dir) {
        snprintf(buf, buf_sz, "%s/../%s", exe_dir, rel_name);
        if (dir_exists(buf)) return buf;
    }
    return fallback_path;
}

int main(int argc, char** argv) {
    int headless = 0;
    int trace = 0;
    int trace_calls = 0;
    int trace_limit = 50;
    uint64_t max_steps = 0;
    const char* image_override = NULL;
    const char* data_override = NULL;
    const char* controls_override = NULL;

    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--headless") == 0) {
            headless = 1;
        } else if (strcmp(argv[i], "--trace") == 0) {
            trace = 1;
        } else if (strcmp(argv[i], "--trace-calls") == 0) {
            trace = 1;
            trace_calls = 1;
            if (i + 1 < argc && argv[i + 1][0] != '-') {
                trace_limit = atoi(argv[++i]);
            }
        } else if (strcmp(argv[i], "--max-steps") == 0 && i + 1 < argc) {
            max_steps = strtoull(argv[++i], NULL, 0);
        } else if (strcmp(argv[i], "--image") == 0 && i + 1 < argc) {
            image_override = argv[++i];
        } else if (strcmp(argv[i], "--data-dir") == 0 && i + 1 < argc) {
            data_override = argv[++i];
        } else if (strcmp(argv[i], "--controls") == 0 && i + 1 < argc) {
            controls_override = argv[++i];
        }
    }

    char exe_dir[1024];
    resolve_exe_dir(argc > 0 ? argv[0] : NULL, exe_dir, sizeof(exe_dir));

    char resolved_img[2048];
    const char* img_path = resolve_standalone_file(exe_dir, image_override, "game_image.bin",
                                                   g_wii_image_desc.default_image_path,
                                                   resolved_img, sizeof(resolved_img));

    char resolved_data[2048];
    const char* data_dir = resolve_standalone_dir(exe_dir, data_override, "files",
                                                  g_wii_image_desc.data_files_dir,
                                                  resolved_data, sizeof(resolved_data));

    char resolved_controls[2048];
    const char* controls_path = resolve_standalone_file(exe_dir, controls_override, "controls.ini",
                                                        NULL,
                                                        resolved_controls, sizeof(resolved_controls));

    CPUState cpu;
    if (!wii_memory_init(&cpu, img_path, data_dir)) {
        fprintf(stderr, "[Entry] Failed to initialize Wii memory.\n");
        return 1;
    }
    cpu.max_steps = max_steps;
    cpu.trace_calls = trace_calls;
    cpu.trace_limit = trace_limit;

    char win_title[256];
    snprintf(win_title, sizeof(win_title), "Wii Recompiled: %s (%s)",
             (g_wii_image_desc.game_title && *g_wii_image_desc.game_title) ? g_wii_image_desc.game_title : "Binary",
             (g_wii_image_desc.game_id && *g_wii_image_desc.game_id) ? g_wii_image_desc.game_id : "WII");

    WiiHwConfig hw_cfg;
    memset(&hw_cfg, 0, sizeof(hw_cfg));
    hw_cfg.headless = headless;
    hw_cfg.trace = trace;
    hw_cfg.width = 640;
    hw_cfg.height = 480;
    hw_cfg.window_title = win_title;
    hw_cfg.data_files_dir = data_dir;
    hw_cfg.controls_ini_path = controls_path;
    wii_hw_init(&hw_cfg);

    if (trace) {
        printf("[Entry] Game='%s' ID='%s' Entry=0x%08X Functions=%zu\n",
               g_wii_image_desc.game_title ? g_wii_image_desc.game_title : "",
               g_wii_image_desc.game_id ? g_wii_image_desc.game_id : "",
               g_wii_image_desc.entry_point,
               g_recomp_func_count);
    }

    wii_run_entry(&cpu, wii_normalize_code_addr(g_wii_image_desc.entry_point));

    if (trace) {
        printf("[Entry] Exited: exit_code=%d pc=0x%08X lr=0x%08X r1=0x%08X r3=0x%08X r4=0x%08X calls=%llu steps=%llu fallbacks=%llu\n",
               cpu.exit_code, cpu.pc, cpu.lr, cpu.gpr[1], cpu.gpr[3], cpu.gpr[4],
               (unsigned long long)cpu.call_count,
               (unsigned long long)cpu.insn_count,
               (unsigned long long)cpu.interp_fallback_count);
    }

    wii_hw_shutdown();
    wii_memory_shutdown(&cpu);
    return cpu.exit_code;
}
