#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "wii_runtime.h"
#include "wii_hw.h"

extern void wii_hw_invalidate_copy_cache_range(uint32_t dst_phys, uint32_t len);

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <setjmp.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <ucontext.h>
#endif

extern int wii_hw_consume_pending_savestate(int* out_is_load, int* out_slot);
extern int wii_hw_save_state_file(CPUState* cpu, int slot, uint32_t cur_thread,
                                  uint8_t was_in_idle, const void* fpu_snaps,
                                  uint32_t fpu_snap_cnt);
extern int wii_hw_load_state_file(CPUState* cpu, int slot, uint32_t* out_cur_thread,
                                  uint8_t* out_was_in_idle, void* out_fpu_snaps,
                                  uint32_t max_snaps, uint32_t* out_fpu_snap_cnt);

typedef struct {
    uint32_t thread_addr;
    uint32_t saved_dma_u;
    uint8_t  fpu_saved;
    uint8_t  pad[3];
    uint32_t saved_gqr[8];
    double   saved_fpr_ps0[32];
    double   saved_fpr_ps1[32];
} WiiFiberFpuSnap;

#define DISPATCH_CACHE_SIZE 16384u

typedef struct {
    uint32_t addr;
    RecompFuncPtr fn;
} DispatchCacheSlot;

static DispatchCacheSlot g_dispatch_cache[DISPATCH_CACHE_SIZE];

RecompFuncPtr recomp_lookup_func(uint32_t addr) {
    if (g_recomp_func_count == 0) return NULL;
    addr = wii_normalize_code_addr(addr);
    uint32_t slot = (addr >> 2) & (DISPATCH_CACHE_SIZE - 1u);
    if (g_dispatch_cache[slot].addr == addr) {
        return g_dispatch_cache[slot].fn;
    }

    size_t lo = 0;
    size_t hi = g_recomp_func_count;
    while (lo < hi) {
        size_t mid = lo + ((hi - lo) >> 1);
        uint32_t mid_addr = g_recomp_func_table[mid].addr;
        if (mid_addr == addr) {
            g_dispatch_cache[slot].addr = addr;
            g_dispatch_cache[slot].fn = g_recomp_func_table[mid].fn;
            return g_recomp_func_table[mid].fn;
        }
        if (mid_addr < addr) lo = mid + 1;
        else hi = mid;
    }
    return NULL;
}

static int g_unmapped_warn_count = 0;

void wii_trace_enter(CPUState* cpu, uint32_t fn_addr, const char* fn_name) {
    if (!cpu->trace_calls) return;
    fprintf(stderr,
            "[CALL #%llu] pc=0x%08X (%s) lr=0x%08X ctr=0x%08X r1=0x%08X r2=0x%08X r13=0x%08X\n",
            (unsigned long long)cpu->call_count, fn_addr, fn_name ? fn_name : "?",
            cpu->lr, cpu->ctr, cpu->gpr[1], cpu->gpr[2], cpu->gpr[13]);
    if (cpu->trace_limit > 0 && (int)cpu->call_count >= cpu->trace_limit) {
        cpu->trace_calls = 0;
    }
}

void recomp_dispatch_call(CPUState* cpu, uint32_t target_pc) {
    if (cpu->halted) return;
    uint32_t caller_pc = cpu->pc;
    target_pc = wii_normalize_code_addr(target_pc);
    if (target_pc == 0u) {
        static uint32_t s_null_call_warns = 0u;
        if (s_null_call_warns < 32u) {
            ++s_null_call_warns;
            fprintf(stderr,
                    "[Dispatch] Null call target 0x00000000 from caller_pc=0x%08X lr=0x%08X ctr=0x%08X r1=0x%08X r3=0x%08X r12=0x%08X r13=0x%08X\n",
                    caller_pc, cpu->lr, cpu->ctr, cpu->gpr[1], cpu->gpr[3], cpu->gpr[12], cpu->gpr[13]);
        }
        cpu->interp_fallback_count += 1;
        return;
    }
    RecompFuncPtr fn = recomp_lookup_func(target_pc);
    if (fn) {
        fn(cpu);
        return;
    }
    cpu->pc = target_pc;
    cpu->call_count += 1;
    cpu->interp_fallback_count += 1;
    if (cpu->trace_calls || g_unmapped_warn_count < 16) {
        ++g_unmapped_warn_count;
        fprintf(stderr,
                "[Dispatch] Fallback interpreter call target=0x%08X caller_pc=0x%08X lr=0x%08X ctr=0x%08X r1=0x%08X\n",
                target_pc, caller_pc, cpu->lr, cpu->ctr, cpu->gpr[1]);
    }
    wii_interpret_from(cpu, target_pc);
}

void recomp_dispatch_jump(CPUState* cpu, uint32_t target_pc) {
    if (cpu->halted) return;
    uint32_t caller_pc = cpu->pc;
    target_pc = wii_normalize_code_addr(target_pc);
    if (target_pc == 0u) {
        fprintf(stderr,
                "[Dispatch] Null jump target 0x00000000 from caller_pc=0x%08X lr=0x%08X ctr=0x%08X r1=0x%08X\n",
                caller_pc, cpu->lr, cpu->ctr, cpu->gpr[1]);
        cpu->interp_fallback_count += 1;
        return;
    }
    RecompFuncPtr fn = recomp_lookup_func(target_pc);
    if (fn) {
        fn(cpu);
        return;
    }
    cpu->pc = target_pc;
    cpu->interp_fallback_count += 1;
    if (cpu->trace_calls || g_unmapped_warn_count < 16) {
        ++g_unmapped_warn_count;
        fprintf(stderr,
                "[Dispatch] Fallback interpreter jump target=0x%08X caller_pc=0x%08X lr=0x%08X ctr=0x%08X r1=0x%08X\n",
                target_pc, caller_pc, cpu->lr, cpu->ctr, cpu->gpr[1]);
    }
    wii_interpret_from(cpu, target_pc);
}

void wii_handle_syscall(CPUState* cpu, uint32_t pc) {
    // Wii Dolphin / OS syscall convention: r3 holds service code or OS call context
    uint32_t sc_num = cpu->gpr[0];
    if (sc_num == 0xFFFFFFFFu || sc_num == 0x0000DEADu) {
        cpu->halted = 1;
        cpu->exit_code = (int)cpu->gpr[3];
        return;
    }
    // Standard PowerPC system call returns cleanly unless explicitly halting
    cpu->srr0 = pc + 4u;
    cpu->srr1 = cpu->msr;
}

void wii_handle_trap(CPUState* cpu, uint32_t pc, uint8_t to) {
    (void)to;
    fprintf(stderr, "[Runtime] Trap hit at 0x%08X (r3=0x%08X, r4=0x%08X)\n",
            pc, cpu->gpr[3], cpu->gpr[4]);
    cpu->halted = 1;
    cpu->exit_code = 1;
}

#define MAX_WII_FIBERS 128
#define WII_FIBER_STACK_SIZE (4u * 1024u * 1024u)

typedef struct {
#ifdef _WIN32
    LPVOID     win_fiber;
#else
    ucontext_t uc;
    void*      stack;
#endif
    uint32_t   thread_addr;
    uint32_t   entry_pc;
    uint8_t    used;
    uint8_t    started;
    uint8_t    fpu_saved;
    uint8_t    fpu_from_savestate;
    int        in_exception;
    int        in_idle;
    uint32_t   irq_resume_pc;
    jmp_buf    irq_jmp;
    double     saved_fpr_ps0[32];
    double     saved_fpr_ps1[32];
    uint32_t   saved_gqr[8];
    uint32_t   saved_dma_u;
} WiiFiber;

static WiiFiber  g_fibers[MAX_WII_FIBERS];
static WiiFiber* g_cur_fiber = &g_fibers[0];
static CPUState* g_fiber_cpu = NULL;
static jmp_buf   g_savestate_root_jmp;
static int       g_savestate_root_ready = 0;
static int       g_savestate_pending_load_slot = 0;
static int       g_savestate_unwind_to_root = 0;

static inline void wii_fiber_save_fpu(const CPUState* cpu, WiiFiber* f) {
    for (int i = 0; i < 32; ++i) {
        f->saved_fpr_ps0[i] = cpu->fpr[i].ps0;
        f->saved_fpr_ps1[i] = cpu->fpr[i].ps1;
    }
    for (int i = 0; i < 8; ++i) {
        f->saved_gqr[i] = cpu->gqr[i];
    }
    f->saved_dma_u = cpu->dma_u;
    f->fpu_saved = 1u;
}

static inline void wii_fiber_restore_fpu(CPUState* cpu, const WiiFiber* f) {
    if (!f->fpu_saved) return;
    for (int i = 0; i < 32; ++i) {
        cpu->fpr[i].ps0 = f->saved_fpr_ps0[i];
        cpu->fpr[i].ps1 = f->saved_fpr_ps1[i];
    }
    for (int i = 0; i < 8; ++i) {
        cpu->gqr[i] = f->saved_gqr[i];
    }
    cpu->dma_u = f->saved_dma_u;
}

static inline void wii_fiber_reset_fpu(CPUState* cpu) {
    for (int i = 0; i < 32; ++i) {
        cpu->fpr[i].ps0 = 0.0;
        cpu->fpr[i].ps1 = 0.0;
    }
    for (int i = 0; i < 8; ++i) {
        cpu->gqr[i] = 0u;
    }
}

static WiiFiber* wii_get_or_alloc_fiber(uint32_t thread_addr) {
    if (thread_addr == 0u) return NULL;
    for (int i = 0; i < MAX_WII_FIBERS; ++i) {
        if (g_fibers[i].used && g_fibers[i].thread_addr == thread_addr) {
            return &g_fibers[i];
        }
    }
    for (int i = 1; i < MAX_WII_FIBERS; ++i) {
        if (!g_fibers[i].used) {
            g_fibers[i].used = 1;
            g_fibers[i].started = 0;
            g_fibers[i].fpu_saved = 0;
            g_fibers[i].fpu_from_savestate = 0;
            g_fibers[i].thread_addr = thread_addr;
            g_fibers[i].entry_pc = 0u;
            g_fibers[i].in_exception = 0;
            g_fibers[i].in_idle = 0;
            g_fibers[i].irq_resume_pc = 0u;
            return &g_fibers[i];
        }
    }
    // Reclaim any finished/moribund fiber slot (keeping its backing stack allocated)
    for (int i = 1; i < MAX_WII_FIBERS; ++i) {
        if (!g_fibers[i].started && &g_fibers[i] != g_cur_fiber) {
            g_fibers[i].used = 1;
            g_fibers[i].started = 0;
            g_fibers[i].fpu_saved = 0;
            g_fibers[i].fpu_from_savestate = 0;
            g_fibers[i].thread_addr = thread_addr;
            g_fibers[i].entry_pc = 0u;
            g_fibers[i].in_exception = 0;
            g_fibers[i].in_idle = 0;
            g_fibers[i].irq_resume_pc = 0u;
            return &g_fibers[i];
        }
    }
    return NULL;
}

static void wii_collect_fpu_snaps(CPUState* cpu, WiiFiberFpuSnap* out_snaps, uint32_t* out_cnt) {
    uint32_t n = 0u;
    if (!g_cur_fiber->in_exception || !g_cur_fiber->fpu_saved) {
        wii_fiber_save_fpu(cpu, g_cur_fiber);
    }
    for (int i = 0; i < MAX_WII_FIBERS; ++i) {
        if (!g_fibers[i].used || g_fibers[i].thread_addr == 0u || !g_fibers[i].fpu_saved) continue;
        WiiFiberFpuSnap* sn = &out_snaps[n++];
        memset(sn, 0, sizeof(*sn));
        sn->thread_addr = g_fibers[i].thread_addr;
        sn->saved_dma_u = g_fibers[i].saved_dma_u;
        sn->fpu_saved = g_fibers[i].fpu_saved;
        memcpy(sn->saved_gqr, g_fibers[i].saved_gqr, sizeof(sn->saved_gqr));
        memcpy(sn->saved_fpr_ps0, g_fibers[i].saved_fpr_ps0, sizeof(sn->saved_fpr_ps0));
        memcpy(sn->saved_fpr_ps1, g_fibers[i].saved_fpr_ps1, sizeof(sn->saved_fpr_ps1));
    }
    *out_cnt = n;
}

static void wii_check_pending_savestate(CPUState* cpu) {
    if (!cpu || g_cur_fiber->in_exception) return;
    int is_load = 0, slot = 0;
    if (!wii_hw_consume_pending_savestate(&is_load, &slot)) return;
    if (!is_load) {
        WiiFiberFpuSnap snaps[MAX_WII_FIBERS];
        uint32_t snap_cnt = 0u;
        wii_collect_fpu_snaps(cpu, snaps, &snap_cnt);
        wii_hw_save_state_file(cpu, slot, g_cur_fiber->thread_addr,
                               (uint8_t)g_cur_fiber->in_idle, snaps, snap_cnt);
        return;
    }
    if (!g_savestate_root_ready) return;
    g_savestate_pending_load_slot = slot;
    g_cur_fiber->in_idle = 0;
    if (g_cur_fiber == &g_fibers[0]) {
        longjmp(g_savestate_root_jmp, 1);
    } else {
#ifndef _WIN32
        WiiFiber* prev_f = g_cur_fiber;
#endif
        g_savestate_unwind_to_root = 1;
        g_cur_fiber = &g_fibers[0];
#ifdef _WIN32
        SwitchToFiber(g_fibers[0].win_fiber);
#else
        swapcontext(&prev_f->uc, &g_fibers[0].uc);
#endif
    }
}

static void wii_interpret_from_ex(CPUState* cpu, uint32_t start_pc, int resume_mode);

static void fiber_trampoline(void) {
    WiiFiber* self = g_cur_fiber;
    CPUState* cpu = g_fiber_cpu;
    RecompFuncPtr entry_fn = recomp_lookup_func(self->entry_pc);
    if (entry_fn != NULL) {
        entry_fn(cpu);
        if (!cpu->halted) {
            uint32_t ret_pc = wii_normalize_code_addr(cpu->lr & ~3u);
            if (ret_pc != 0u && ret_pc != self->entry_pc) {
                wii_interpret_from_ex(cpu, ret_pc, 1);
            }
        }
    } else {
        wii_interpret_from_ex(cpu, self->entry_pc, 1);
    }
    self->started = 0;
    self->fpu_saved = 0;
    if (self != &g_fibers[0]) {
        g_cur_fiber = &g_fibers[0];
        wii_fiber_restore_fpu(cpu, &g_fibers[0]);
#ifdef _WIN32
        SwitchToFiber(g_fibers[0].win_fiber);
#else
        swapcontext(&self->uc, &g_fibers[0].uc);
#endif
    }
}

#ifdef _WIN32
static VOID WINAPI fiber_trampoline_win32(LPVOID param) {
    (void)param;
    fiber_trampoline();
}
#endif

void wii_run_entry(CPUState* cpu, uint32_t entry_pc) {
#ifdef _WIN32
    LPVOID main_fib = ConvertThreadToFiber(NULL);
    if (!main_fib) main_fib = GetCurrentFiber();
    g_fibers[0].win_fiber = main_fib;
#endif
    g_fibers[0].used = 1;
    g_fibers[0].started = 1;
    g_fibers[0].fpu_saved = 0;
    g_fibers[0].fpu_from_savestate = 0;
    g_fibers[0].in_exception = 0;
    g_fibers[0].in_idle = 0;
    g_fibers[0].irq_resume_pc = 0u;
    g_cur_fiber = &g_fibers[0];
    g_fiber_cpu = cpu;
    g_savestate_pending_load_slot = 0;
    g_savestate_unwind_to_root = 0;
    g_savestate_root_ready = 1;

    if (setjmp(g_savestate_root_jmp) == 0) {
        recomp_dispatch_call(cpu, entry_pc);
        g_savestate_root_ready = 0;
        return;
    }

    // Resume loop entered after any Save State load (even from nested fibers/recompiled C)
    while (!cpu->halted) {
        int slot = g_savestate_pending_load_slot;
        g_savestate_pending_load_slot = 0;
        g_savestate_unwind_to_root = 0;
        if (slot <= 0) break;

        for (int i = 1; i < MAX_WII_FIBERS; ++i) {
#ifdef _WIN32
            if (g_fibers[i].win_fiber) {
                DeleteFiber(g_fibers[i].win_fiber);
                g_fibers[i].win_fiber = NULL;
            }
#endif
            g_fibers[i].used = 0;
            g_fibers[i].started = 0;
            g_fibers[i].fpu_saved = 0;
            g_fibers[i].fpu_from_savestate = 0;
            g_fibers[i].thread_addr = 0u;
            g_fibers[i].entry_pc = 0u;
            g_fibers[i].in_exception = 0;
            g_fibers[i].in_idle = 0;
            g_fibers[i].irq_resume_pc = 0u;
        }

        WiiFiberFpuSnap snaps[MAX_WII_FIBERS];
        uint32_t snap_cnt = 0u;
        uint32_t saved_thread = 0u;
        uint8_t was_idle = 0u;
        if (!wii_hw_load_state_file(cpu, slot, &saved_thread, &was_idle,
                                    snaps, MAX_WII_FIBERS, &snap_cnt)) {
            fprintf(stderr, "[SaveState] Failed to load slot %d\n", slot);
            break;
        }
        g_cur_fiber = &g_fibers[0];
        g_fibers[0].used = 1;
        g_fibers[0].started = 1;
        g_fibers[0].fpu_saved = 0;
        g_fibers[0].fpu_from_savestate = 0;
        g_fibers[0].thread_addr = was_idle ? 0xFFFFFFFFu : saved_thread;
        g_fibers[0].in_exception = 0;
        g_fibers[0].in_idle = 0;
        g_fibers[0].irq_resume_pc = 0u;

        int dst = 1;
        for (uint32_t i = 0u; i < snap_cnt; ++i) {
            if (!snaps[i].fpu_saved || snaps[i].thread_addr == 0u) continue;
            WiiFiber* target = NULL;
            if (!was_idle && snaps[i].thread_addr == saved_thread) {
                target = &g_fibers[0];
            } else if (dst < MAX_WII_FIBERS) {
                target = &g_fibers[dst++];
                target->used = 1;
                target->started = 0;
                target->thread_addr = snaps[i].thread_addr;
                target->fpu_from_savestate = 1;
            }
            if (target) {
                target->fpu_saved = 1;
                target->saved_dma_u = snaps[i].saved_dma_u;
                memcpy(target->saved_gqr, snaps[i].saved_gqr, sizeof(target->saved_gqr));
                memcpy(target->saved_fpr_ps0, snaps[i].saved_fpr_ps0, sizeof(target->saved_fpr_ps0));
                memcpy(target->saved_fpr_ps1, snaps[i].saved_fpr_ps1, sizeof(target->saved_fpr_ps1));
            }
        }
        if (was_idle) {
            while (!cpu->halted && g_savestate_pending_load_slot <= 0) {
                cpu->srr0 = 0u;
                cpu->srr1 = cpu->msr | 0x8000u;
                wii_handle_rfi(cpu, cpu->pc);
            }
        } else {
            wii_interpret_from_ex(cpu, cpu->pc, 1);
        }
        if (g_savestate_pending_load_slot <= 0) break;
    }
    g_savestate_root_ready = 0;
}

static int wii_fiber_rfi_switch(CPUState* cpu, uint32_t target) {
    if (!g_fibers[0].used) {
        g_fibers[0].used = 1;
        g_fibers[0].started = 1;
    }

    if (g_cur_fiber->in_exception && target != 0u) {
        uint32_t cur_thread = cpu->mem1 ? wii_read32(cpu, 0x800000E4u) : 0u;
        int same_or_idle_thread = (cur_thread == 0u || cur_thread == g_cur_fiber->thread_addr);
        int idle_wakeup = (g_cur_fiber->in_idle && cur_thread != 0u &&
                           cur_thread == g_cur_fiber->thread_addr &&
                           (cpu->msr & 0x8000u) != 0u);
        if (same_or_idle_thread && (target == g_cur_fiber->irq_resume_pc || idle_wakeup)) {
            g_cur_fiber->in_exception = 0;
            g_cur_fiber->irq_resume_pc = 0u;
            longjmp(g_cur_fiber->irq_jmp, 1);
        }
    }

    uint32_t next_thread = cpu->mem1 ? wii_read32(cpu, 0x800000E4u) : 0u;
    if (next_thread != 0u && target != 0u) {
        if (g_fibers[0].thread_addr == 0u && g_cur_fiber == &g_fibers[0]) {
            g_fibers[0].thread_addr = next_thread;
        }
        if (next_thread != g_cur_fiber->thread_addr) {
            WiiFiber* next_f = wii_get_or_alloc_fiber(next_thread);
            if (next_f) {
                WiiFiber* prev_f = g_cur_fiber;
                // If previous OSThread reached OS_THREAD_STATE_MORIBUND (8), allow its slot to re-start if reused
                if (prev_f != &g_fibers[0] && prev_f->thread_addr != 0u && cpu->mem1) {
                    uint16_t prev_state = wii_read16(cpu, prev_f->thread_addr + 0x2C8u);
                    if (prev_state == 8u) {
                        prev_f->started = 0;
                    }
                }
                int fresh_entry = (!next_f->started);
                if (!fresh_entry && cpu->mem1) {
                    // Detect OSCreateThread reuse of an externally cancelled (OSCancelThread) static OSThread:
                    // OSCreateThread initializes r1 = stackBase - 8 (OSThread.stackBase is at +0x304),
                    // srr0 = thread entry function, and lr = OSExitThread (!= srr0).
                    uint32_t next_lr = wii_normalize_code_addr(cpu->lr & ~3u);
                    uint32_t stack_base = wii_read32(cpu, next_thread + 0x304u);
                    uint32_t top_backchain = wii_read32(cpu, cpu->gpr[1]);
                    int at_stack_top = (stack_base != 0u && stack_base >= cpu->gpr[1] &&
                                        (stack_base - cpu->gpr[1]) <= 16u &&
                                        (top_backchain == 0xFFFFFFFFu || top_backchain == 0u));
                    if (at_stack_top && next_lr != target && recomp_lookup_func(target) != NULL) {
                        fresh_entry = 1;
                    }
                }
                g_fiber_cpu = cpu;
                cpu->reserve_valid = 0u;
                if (!prev_f->in_exception || !prev_f->fpu_saved) {
                    wii_fiber_save_fpu(cpu, prev_f);
                }
                g_cur_fiber = next_f;
                if (fresh_entry) {
                    int keep_ss_fpu = next_f->fpu_from_savestate;
                    next_f->started = 1;
                    next_f->entry_pc = target;
                    next_f->in_exception = 0;
                    next_f->in_idle = 0;
                    next_f->irq_resume_pc = 0u;
#ifdef _WIN32
                    if (next_f->win_fiber) DeleteFiber(next_f->win_fiber);
                    next_f->win_fiber = CreateFiber(WII_FIBER_STACK_SIZE, fiber_trampoline_win32, next_f);
#else
                    if (!next_f->stack) {
                        next_f->stack = malloc(WII_FIBER_STACK_SIZE);
                    }
                    if (next_f->stack) {
                        getcontext(&next_f->uc);
                        next_f->uc.uc_stack.ss_sp = next_f->stack;
                        next_f->uc.uc_stack.ss_size = WII_FIBER_STACK_SIZE;
                        next_f->uc.uc_link = &g_fibers[0].uc;
                        makecontext(&next_f->uc, fiber_trampoline, 0);
                    }
#endif
                    if (keep_ss_fpu) {
                        wii_fiber_restore_fpu(cpu, next_f);
                        next_f->fpu_from_savestate = 0;
                    } else {
                        next_f->fpu_saved = 0;
                        wii_fiber_reset_fpu(cpu);
                    }
                } else {
                    wii_fiber_restore_fpu(cpu, next_f);
                }
#ifdef _WIN32
                if (next_f->win_fiber) SwitchToFiber(next_f->win_fiber);
#else
                swapcontext(&prev_f->uc, &next_f->uc);
#endif
                if (g_savestate_unwind_to_root && prev_f == &g_fibers[0]) {
                    g_savestate_unwind_to_root = 0;
                    longjmp(g_savestate_root_jmp, 1);
                }

                if (cpu->halted) {
                    return 1;
                }
                uint32_t resumed_target = wii_normalize_code_addr(cpu->srr0 & ~3u);
                if (g_cur_fiber->in_exception && resumed_target != 0u &&
                    (resumed_target == g_cur_fiber->irq_resume_pc ||
                     (g_cur_fiber->in_idle && (cpu->msr & 0x8000u) != 0u))) {
                    g_cur_fiber->in_exception = 0;
                    g_cur_fiber->irq_resume_pc = 0u;
                    longjmp(g_cur_fiber->irq_jmp, 1);
                }
                if (g_cur_fiber->in_exception && (cpu->msr & 0x8000u) != 0u) {
                    wii_fiber_restore_fpu(cpu, g_cur_fiber);
                    g_cur_fiber->in_exception = 0;
                    g_cur_fiber->irq_resume_pc = 0u;
                }
                return 1;
            }
        }
    }

    if (g_cur_fiber->in_exception && (cpu->msr & 0x8000u) != 0u) {
        wii_fiber_restore_fpu(cpu, g_cur_fiber);
        g_cur_fiber->in_exception = 0;
        g_cur_fiber->irq_resume_pc = 0u;
    }
    return 0;
}

static void wii_deliver_exception(CPUState* cpu, uint32_t vec);

void wii_handle_rfi(CPUState* cpu, uint32_t pc) {
    cpu->msr = cpu->srr1;
    uint32_t target = wii_normalize_code_addr(cpu->srr0 & ~3u);
    if (target == 0u) {
        uint32_t cur_thread = cpu->mem1 ? wii_read32(cpu, 0x800000E4u) : 0u;
        if (g_cur_fiber->in_exception && g_cur_fiber->irq_resume_pc != 0u &&
            (cur_thread == g_cur_fiber->thread_addr)) {
            g_cur_fiber->in_exception = 0;
            g_cur_fiber->irq_resume_pc = 0u;
            longjmp(g_cur_fiber->irq_jmp, 1);
        }
        if (cur_thread != 0u) {
            uint32_t lr_target = wii_normalize_code_addr(cpu->lr & ~3u);
            if (lr_target != 0u) {
                target = lr_target;
            } else {
                return;
            }
        } else {
            // OS idle state (all threads sleeping waiting on VI / DVD / AI / Alarm IRQ):
            // keep interrupts enabled and pump hardware ticks until an interrupt wakes a runnable thread.
            g_cur_fiber->in_exception = 0;
            g_cur_fiber->in_idle = 1;
            g_cur_fiber->irq_resume_pc = 0u;
            cpu->msr |= 0x8000u;
            cpu->pc = pc;
            while (!cpu->halted) {
                uint64_t dtb = wii_hw_advance_timebase(&cpu->tb);
                if (dtb > 0ULL) {
                    uint32_t prev_dec = cpu->dec;
                    uint32_t step_dec = (dtb > 0x7FFFFFFFULL) ? 0x7FFFFFFFu : (uint32_t)dtb;
                    uint32_t next_dec = prev_dec - step_dec;
                    cpu->dec = next_dec;
                    if ((prev_dec & 0x80000000u) == 0u && ((next_dec & 0x80000000u) != 0u || step_dec >= prev_dec)) {
                        cpu->dec_pending = 1u;
                    }
                }
                wii_hw_frame_tick(cpu);
                wii_check_pending_savestate(cpu);
                if (cpu->halted) {
                    g_cur_fiber->in_idle = 0;
                    return;
                }
                if (wii_hw_irq_pending() && wii_read32(cpu, 0x80000500u) != 0u) {
                    wii_deliver_exception(cpu, 0x80000500u);
                } else if (cpu->dec_pending && wii_read32(cpu, 0x80000900u) != 0u) {
                    cpu->dec_pending = 0u;
                    wii_deliver_exception(cpu, 0x80000900u);
                }
                uint32_t woken = cpu->mem1 ? wii_read32(cpu, 0x800000E4u) : 0u;
                uint32_t woken_pc = wii_normalize_code_addr(cpu->srr0 & ~3u);
                if (woken != 0u && (woken_pc == 0u || woken_pc == pc)) {
                    woken_pc = wii_normalize_code_addr(wii_read32(cpu, woken + 0x198u) & ~3u);
                }
                if (woken != 0u && woken_pc != 0u && woken_pc != pc) {
                    target = woken_pc;
                    break;
                }
            }
            g_cur_fiber->in_idle = 0;
            if (cpu->halted || target == 0u) return;
        }
    }
    if (wii_fiber_rfi_switch(cpu, target)) {
        return;
    }
    if (target != 0u && target == wii_normalize_code_addr(cpu->lr & ~3u) && !recomp_lookup_func(target)) {
        return;
    }
    cpu->pc = pc;
    recomp_dispatch_jump(cpu, target);
}

static void wii_deliver_exception(CPUState* cpu, uint32_t vec) {
    uint32_t resume_pc = wii_normalize_code_addr(cpu->pc & ~3u);
    if (resume_pc == 0u) return;
    cpu->reserve_valid = 0u;
    wii_fiber_save_fpu(cpu, g_cur_fiber);
    cpu->srr0 = resume_pc;
    cpu->srr1 = cpu->msr;
    cpu->msr &= ~(0x8000u | 0x0030u); // Clear EE, IR, DR
    g_cur_fiber->in_exception = 1;
    g_cur_fiber->irq_resume_pc = resume_pc;
    if (setjmp(g_cur_fiber->irq_jmp) == 0) {
        wii_interpret_from(cpu, vec);
    }
    wii_fiber_restore_fpu(cpu, g_cur_fiber);
    g_cur_fiber->in_exception = 0;
    g_cur_fiber->irq_resume_pc = 0u;
}

void wii_tick(CPUState* cpu) {
    if (cpu->insn_count == 0ULL) {
        g_cur_fiber = &g_fibers[0];
        g_fibers[0].used = 1;
        g_fibers[0].started = 1;
        g_fibers[0].fpu_saved = 0;
        g_fibers[0].thread_addr = 0u;
        g_fibers[0].in_exception = 0;
        g_fibers[0].in_idle = 0;
        g_fibers[0].irq_resume_pc = 0u;
        for (int i = 1; i < MAX_WII_FIBERS; ++i) {
            g_fibers[i].used = 0;
            g_fibers[i].started = 0;
            g_fibers[i].fpu_saved = 0;
            g_fibers[i].thread_addr = 0u;
            g_fibers[i].in_exception = 0;
            g_fibers[i].in_idle = 0;
            g_fibers[i].irq_resume_pc = 0u;
        }
    }
    cpu->insn_count += 1ULL;
    if (cpu->max_steps > 0 && cpu->insn_count >= cpu->max_steps) {
        cpu->halted = 1;
        return;
    }

    if ((cpu->insn_count & 0xFFu) == 0ULL) {
        uint64_t dtb = wii_hw_advance_timebase(&cpu->tb);
        if (dtb > 0ULL) {
            uint32_t prev_dec = cpu->dec;
            uint32_t step_dec = (dtb > 0x7FFFFFFFULL) ? 0x7FFFFFFFu : (uint32_t)dtb;
            uint32_t next_dec = prev_dec - step_dec;
            cpu->dec = next_dec;
            if ((prev_dec & 0x80000000u) == 0u && ((next_dec & 0x80000000u) != 0u || step_dec >= prev_dec)) {
                cpu->dec_pending = 1u;
            }
        }
    }

    if (__builtin_expect(g_fibers[0].thread_addr == 0u && g_cur_fiber == &g_fibers[0] &&
                         !g_cur_fiber->in_exception && cpu->mem1 != NULL, 0)) {
        uint32_t cur_t = wii_read32(cpu, 0x800000E4u);
        if (cur_t != 0u) {
            g_fibers[0].thread_addr = cur_t;
        }
    }

    if ((cpu->insn_count & 0x3FFFu) == 0ULL) {
        wii_hw_frame_tick(cpu);
        wii_check_pending_savestate(cpu);
        if (cpu->halted) return;
    }

    if (((cpu->insn_count & 0xFu) == 0ULL) && !g_cur_fiber->in_exception && (cpu->msr & 0x8000u) != 0u) {
        if (wii_hw_irq_pending() && wii_read32(cpu, 0x80000500u) != 0u) {
            wii_deliver_exception(cpu, 0x80000500u);
        } else if (cpu->dec_pending && wii_read32(cpu, 0x80000900u) != 0u) {
            cpu->dec_pending = 0u;
            wii_deliver_exception(cpu, 0x80000900u);
        }
    }
}

static inline int32_t sext16(uint32_t v) {
    return (int32_t)(int16_t)(v & 0xFFFFu);
}

static inline int32_t sext26(uint32_t v) {
    uint32_t u = v & 0x03FFFFFCu;
    return (int32_t)(u << 6) >> 6;
}

// Fallback PowerPC 32-bit interpreter for unresolved indirect jumps, dynamic code, & savestate resume
static void wii_interpret_from_ex(CPUState* cpu, uint32_t start_pc, int resume_mode) {
    uint32_t pc = wii_normalize_code_addr(start_pc);
    uint32_t entry_lr = resume_mode ? 0u : wii_normalize_code_addr(cpu->lr & ~3u);
    uint32_t local_steps = 0;

    while (!cpu->halted && pc != 0u && (resume_mode || local_steps < 2000000u)) {
        uint32_t raw = wii_read32(cpu, pc);
        if (raw == 0u) {
            if (local_steps == 0u && entry_lr != 0u) {
                return;
            }
            cpu->halted = 1;
            break;
        }
        cpu->pc = pc;
        wii_tick(cpu);
        if (cpu->halted) break;
        ++local_steps;

        uint32_t op = (raw >> 26) & 0x3Fu;
        uint32_t rd = (raw >> 21) & 0x1Fu;
        uint32_t ra = (raw >> 16) & 0x1Fu;
        uint32_t rb = (raw >> 11) & 0x1Fu;
        uint32_t uimm = raw & 0xFFFFu;
        int32_t simm = sext16(raw);
        uint32_t rc = raw & 1u;
        uint32_t next_pc = pc + 4u;

        switch (op) {
            case 4: { // Broadway Paired Singles
                uint32_t frc = (raw >> 6) & 0x1Fu;
                uint32_t xo5 = (raw >> 1) & 0x1Fu;
                uint32_t xo6 = (raw >> 1) & 0x3Fu;
                uint32_t xo10 = (raw >> 1) & 0x3FFu;
                double a0 = cpu->fpr[ra].ps0, a1 = cpu->fpr[ra].ps1;
                double b0 = cpu->fpr[rb].ps0, b1 = cpu->fpr[rb].ps1;
                double c0 = cpu->fpr[frc].ps0, c1 = cpu->fpr[frc].ps1;
                int update_cr1 = 0;
                if (xo6 == 6u || xo6 == 38u) { // psq_lx / psq_lux
                    uint32_t ea = (ra ? cpu->gpr[ra] : 0u) + cpu->gpr[rb];
                    ppc_psq_load(cpu, ea, (int)rd, (int)((raw >> 10) & 1u), (int)((raw >> 7) & 7u));
                    if (xo6 == 38u) cpu->gpr[ra] = ea;
                } else if (xo6 == 7u || xo6 == 39u) { // psq_stx / psq_stux
                    uint32_t ea = (ra ? cpu->gpr[ra] : 0u) + cpu->gpr[rb];
                    ppc_psq_store(cpu, ea, (int)rd, (int)((raw >> 10) & 1u), (int)((raw >> 7) & 7u));
                    if (xo6 == 39u) cpu->gpr[ra] = ea;
                } else if (xo10 == 0u || xo10 == 32u) { // ps_cmpu0 / ps_cmpo0
                    ppc_cmp_f64(cpu, (int)((rd >> 2) & 7u), a0, b0);
                } else if (xo10 == 64u || xo10 == 96u) { // ps_cmpu1 / ps_cmpo1
                    ppc_cmp_f64(cpu, (int)((rd >> 2) & 7u), a1, b1);
                } else if (xo10 == 40u) { // ps_neg
                    cpu->fpr[rd].ps0 = -b0; cpu->fpr[rd].ps1 = -b1; update_cr1 = 1;
                } else if (xo10 == 72u) { // ps_mr
                    cpu->fpr[rd].ps0 = b0; cpu->fpr[rd].ps1 = b1; update_cr1 = 1;
                } else if (xo10 == 136u) { // ps_nabs
                    cpu->fpr[rd].ps0 = -fabs(b0); cpu->fpr[rd].ps1 = -fabs(b1); update_cr1 = 1;
                } else if (xo10 == 264u) { // ps_abs
                    cpu->fpr[rd].ps0 = fabs(b0); cpu->fpr[rd].ps1 = fabs(b1); update_cr1 = 1;
                } else if (xo10 == 528u) { // ps_merge00
                    cpu->fpr[rd].ps0 = a0; cpu->fpr[rd].ps1 = b0; update_cr1 = 1;
                } else if (xo10 == 560u) { // ps_merge01
                    cpu->fpr[rd].ps0 = a0; cpu->fpr[rd].ps1 = b1; update_cr1 = 1;
                } else if (xo10 == 592u) { // ps_merge10
                    cpu->fpr[rd].ps0 = a1; cpu->fpr[rd].ps1 = b0; update_cr1 = 1;
                } else if (xo10 == 624u) { // ps_merge11
                    cpu->fpr[rd].ps0 = a1; cpu->fpr[rd].ps1 = b1; update_cr1 = 1;
                } else if (xo10 == 1014u) { // dcbz_l
                    wii_dcbz(cpu, (ra ? cpu->gpr[ra] : 0u) + cpu->gpr[rb]);
                } else {
                    switch (xo5) {
                        case 10u: cpu->fpr[rd].ps0 = (double)(float)(a0 + b1); cpu->fpr[rd].ps1 = c1; update_cr1 = 1; break; // ps_sum0
                        case 11u: cpu->fpr[rd].ps0 = c0; cpu->fpr[rd].ps1 = (double)(float)(a0 + b1); update_cr1 = 1; break; // ps_sum1
                        case 12u: cpu->fpr[rd].ps0 = (double)(float)(a0 * c0); cpu->fpr[rd].ps1 = (double)(float)(a1 * c0); update_cr1 = 1; break; // ps_muls0
                        case 13u: cpu->fpr[rd].ps0 = (double)(float)(a0 * c1); cpu->fpr[rd].ps1 = (double)(float)(a1 * c1); update_cr1 = 1; break; // ps_muls1
                        case 14u: cpu->fpr[rd].ps0 = (double)(float)(a0 * c0 + b0); cpu->fpr[rd].ps1 = (double)(float)(a1 * c0 + b1); update_cr1 = 1; break; // ps_madds0
                        case 15u: cpu->fpr[rd].ps0 = (double)(float)(a0 * c1 + b0); cpu->fpr[rd].ps1 = (double)(float)(a1 * c1 + b1); update_cr1 = 1; break; // ps_madds1
                        case 18u: cpu->fpr[rd].ps0 = (double)(float)(a0 / b0); cpu->fpr[rd].ps1 = (double)(float)(a1 / b1); update_cr1 = 1; break; // ps_div
                        case 20u: cpu->fpr[rd].ps0 = (double)(float)(a0 - b0); cpu->fpr[rd].ps1 = (double)(float)(a1 - b1); update_cr1 = 1; break; // ps_sub
                        case 21u: cpu->fpr[rd].ps0 = (double)(float)(a0 + b0); cpu->fpr[rd].ps1 = (double)(float)(a1 + b1); update_cr1 = 1; break; // ps_add
                        case 23u: cpu->fpr[rd].ps0 = (a0 >= 0.0) ? c0 : b0; cpu->fpr[rd].ps1 = (a1 >= 0.0) ? c1 : b1; update_cr1 = 1; break; // ps_sel
                        case 24u: cpu->fpr[rd].ps0 = (double)(float)(1.0 / b0); cpu->fpr[rd].ps1 = (double)(float)(1.0 / b1); update_cr1 = 1; break; // ps_res
                        case 25u: cpu->fpr[rd].ps0 = (double)(float)(a0 * c0); cpu->fpr[rd].ps1 = (double)(float)(a1 * c1); update_cr1 = 1; break; // ps_mul
                        case 26u: cpu->fpr[rd].ps0 = (double)(float)(b0 >= 0.0 ? (1.0 / sqrt(b0)) : NAN); cpu->fpr[rd].ps1 = (double)(float)(b1 >= 0.0 ? (1.0 / sqrt(b1)) : NAN); update_cr1 = 1; break; // ps_rsqrte
                        case 28u: cpu->fpr[rd].ps0 = (double)(float)(a0 * c0 - b0); cpu->fpr[rd].ps1 = (double)(float)(a1 * c1 - b1); update_cr1 = 1; break; // ps_msub
                        case 29u: cpu->fpr[rd].ps0 = (double)(float)(a0 * c0 + b0); cpu->fpr[rd].ps1 = (double)(float)(a1 * c1 + b1); update_cr1 = 1; break; // ps_madd
                        case 30u: cpu->fpr[rd].ps0 = (double)(float)(-(a0 * c0 - b0)); cpu->fpr[rd].ps1 = (double)(float)(-(a1 * c1 - b1)); update_cr1 = 1; break; // ps_nmsub
                        case 31u: cpu->fpr[rd].ps0 = (double)(float)(-(a0 * c0 + b0)); cpu->fpr[rd].ps1 = (double)(float)(-(a1 * c1 + b1)); update_cr1 = 1; break; // ps_nmadd
                        default: break;
                    }
                }
                if (rc && update_cr1) ppc_set_cr_field(cpu, 1, (cpu->fpscr >> 28) & 0xFu);
                break;
            }
            case 7: // mulli
                cpu->gpr[rd] = (uint32_t)((int32_t)cpu->gpr[ra] * simm);
                break;
            case 8: { // subfic
                uint32_t a = cpu->gpr[ra];
                uint32_t b = (uint32_t)simm;
                uint64_t diff = (uint64_t)(~a) + (uint64_t)b + 1ULL;
                cpu->gpr[rd] = (uint32_t)diff;
                ppc_xer_set_ca(cpu, (diff >> 32) != 0);
                break;
            }
            case 10: // cmpli
                ppc_cmp_u32(cpu, (int)((rd >> 2) & 7u), cpu->gpr[ra], uimm);
                break;
            case 11: // cmpi
                ppc_cmp_s32(cpu, (int)((rd >> 2) & 7u), (int32_t)cpu->gpr[ra], simm);
                break;
            case 12: // addic
            case 13: { // addic.
                uint64_t sum = (uint64_t)cpu->gpr[ra] + (uint64_t)(uint32_t)simm;
                cpu->gpr[rd] = (uint32_t)sum;
                ppc_xer_set_ca(cpu, (sum >> 32) != 0);
                if (op == 13) ppc_set_cr0(cpu, cpu->gpr[rd]);
                break;
            }
            case 14: // addi
                cpu->gpr[rd] = (ra == 0 ? 0u : cpu->gpr[ra]) + (uint32_t)simm;
                break;
            case 15: // addis
                cpu->gpr[rd] = (ra == 0 ? 0u : cpu->gpr[ra]) + ((uint32_t)simm << 16);
                break;
            case 16: { // bc
                uint8_t bo = (uint8_t)rd;
                uint8_t bi = (uint8_t)ra;
                int aa = (raw & 2u) != 0;
                int lk = (raw & 1u) != 0;
                uint32_t target = wii_normalize_code_addr(
                                      aa ? (uint32_t)sext16(raw & 0xFFFCu)
                                         : (uint32_t)((int32_t)pc + sext16(raw & 0xFFFCu)));
                if (ppc_cond_ok(cpu, bo, bi)) {
                    if (lk) {
                        cpu->lr = next_pc;
                        recomp_dispatch_call(cpu, target);
                    } else {
                        RecompFuncPtr fn = recomp_lookup_func(target);
                        if (fn) {
                            fn(cpu);
                            if (cpu->halted || !resume_mode) return;
                            next_pc = wii_normalize_code_addr(cpu->lr & ~3u);
                            if (next_pc == 0u) return;
                            break;
                        }
                        next_pc = target;
                    }
                }
                break;
            }
            case 17: // sc
                wii_handle_syscall(cpu, pc);
                break;
            case 18: { // b
                int aa = (raw & 2u) != 0;
                int lk = (raw & 1u) != 0;
                uint32_t target = wii_normalize_code_addr(
                                      aa ? (uint32_t)sext26(raw)
                                         : (uint32_t)((int32_t)pc + sext26(raw)));
                if (lk) {
                    cpu->lr = next_pc;
                    recomp_dispatch_call(cpu, target);
                } else {
                    if (target == entry_lr) return;
                    RecompFuncPtr fn = recomp_lookup_func(target);
                    if (fn) {
                        fn(cpu);
                        if (cpu->halted || !resume_mode) return;
                        next_pc = wii_normalize_code_addr(cpu->lr & ~3u);
                        if (next_pc == 0u) return;
                        break;
                    }
                    next_pc = target;
                }
                break;
            }
            case 19: {
                uint32_t xo = (raw >> 1) & 0x3FFu;
                if (xo == 16) { // bclr
                    uint8_t bo = (uint8_t)rd;
                    uint8_t bi = (uint8_t)ra;
                    int lk = (raw & 1u) != 0;
                    uint32_t target = wii_normalize_code_addr(cpu->lr & ~3u);
                    if (ppc_cond_ok(cpu, bo, bi)) {
                        if (lk) {
                            cpu->lr = next_pc;
                            recomp_dispatch_call(cpu, target);
                        } else {
                            if (target == entry_lr || target == 0u) return;
                            RecompFuncPtr fn = recomp_lookup_func(target);
                            if (fn) {
                                fn(cpu);
                                if (cpu->halted || !resume_mode) return;
                                next_pc = wii_normalize_code_addr(cpu->lr & ~3u);
                                if (next_pc == 0u) return;
                                break;
                            }
                            next_pc = target;
                        }
                    }
                } else if (xo == 50) { // rfi
                    cpu->msr = cpu->srr1;
                    uint32_t target = wii_normalize_code_addr(cpu->srr0 & ~3u);
                    if (target == 0u && resume_mode) {
                        wii_handle_rfi(cpu, pc);
                        if (cpu->halted) return;
                        next_pc = wii_normalize_code_addr(cpu->srr0 & ~3u);
                        if (next_pc == 0u) next_pc = wii_normalize_code_addr(cpu->lr & ~3u);
                        if (next_pc == 0u) return;
                        break;
                    }
                    if (wii_fiber_rfi_switch(cpu, target)) {
                        if (!resume_mode || cpu->halted) return;
                        next_pc = wii_normalize_code_addr(cpu->srr0 & ~3u);
                        if (next_pc == 0u) next_pc = wii_normalize_code_addr(cpu->lr & ~3u);
                        if (next_pc == 0u) return;
                        break;
                    }
                    if (target == entry_lr || target == 0u) return;
                    RecompFuncPtr fn = recomp_lookup_func(target);
                    if (fn) {
                        fn(cpu);
                        if (cpu->halted || !resume_mode) return;
                        next_pc = wii_normalize_code_addr(cpu->lr & ~3u);
                        if (next_pc == 0u) return;
                        break;
                    }
                    next_pc = target;
                } else if (xo == 0) { // mcrf
                    uint32_t dst_f = (rd >> 2) & 7u;
                    uint32_t src_f = (ra >> 2) & 7u;
                    ppc_set_cr_field(cpu, (int)dst_f, ppc_get_cr_field(cpu, (int)src_f));
                } else if (xo == 33 || xo == 129 || xo == 193 || xo == 225 ||
                           xo == 257 || xo == 289 || xo == 417 || xo == 449) {
                    uint32_t ba = (cpu->cr >> (31u - ra)) & 1u;
                    uint32_t bb = (cpu->cr >> (31u - rb)) & 1u;
                    uint32_t res = 0u;
                    if (xo == 33)       res = ~(ba | bb) & 1u; // crnor
                    else if (xo == 129) res = (ba & ~bb) & 1u; // crandc
                    else if (xo == 193) res = (ba ^ bb) & 1u;  // crxor
                    else if (xo == 225) res = ~(ba & bb) & 1u; // crnand
                    else if (xo == 257) res = (ba & bb) & 1u;  // crand
                    else if (xo == 289) res = ~(ba ^ bb) & 1u; // creqv
                    else if (xo == 417) res = (ba | ~bb) & 1u; // crorc
                    else                res = (ba | bb) & 1u;  // cror
                    uint32_t mask = 1u << (31u - rd);
                    cpu->cr = (cpu->cr & ~mask) | (res ? mask : 0u);
                } else if (xo == 150) { // isync
                } else if (xo == 528) { // bcctr
                    uint8_t bo = (uint8_t)rd;
                    uint8_t bi = (uint8_t)ra;
                    int lk = (raw & 1u) != 0;
                    uint32_t target = wii_normalize_code_addr(cpu->ctr & ~3u);
                    if (ppc_cond_ok(cpu, bo, bi)) {
                        if (lk) {
                            cpu->lr = next_pc;
                            recomp_dispatch_call(cpu, target);
                        } else {
                            if (target == entry_lr || target == 0u) return;
                            RecompFuncPtr fn = recomp_lookup_func(target);
                            if (fn) {
                                fn(cpu);
                                if (cpu->halted || !resume_mode) return;
                                next_pc = wii_normalize_code_addr(cpu->lr & ~3u);
                                if (next_pc == 0u) return;
                                break;
                            }
                            next_pc = target;
                        }
                    }
                }
                break;
            }
            case 20: { // rlwimi
                uint32_t sh = rb;
                uint32_t mb = (raw >> 6) & 0x1Fu;
                uint32_t me = (raw >> 1) & 0x1Fu;
                uint32_t rot = ppc_rotl32(cpu->gpr[rd], sh);
                uint32_t m = ppc_mask32(mb, me);
                cpu->gpr[ra] = (rot & m) | (cpu->gpr[ra] & ~m);
                if (rc) ppc_set_cr0(cpu, cpu->gpr[ra]);
                break;
            }
            case 21: { // rlwinm
                uint32_t sh = rb;
                uint32_t mb = (raw >> 6) & 0x1Fu;
                uint32_t me = (raw >> 1) & 0x1Fu;
                cpu->gpr[ra] = ppc_rotl32(cpu->gpr[rd], sh) & ppc_mask32(mb, me);
                if (rc) ppc_set_cr0(cpu, cpu->gpr[ra]);
                break;
            }
            case 23: { // rlwnm
                uint32_t mb = (raw >> 6) & 0x1Fu;
                uint32_t me = (raw >> 1) & 0x1Fu;
                cpu->gpr[ra] = ppc_rotl32(cpu->gpr[rd], cpu->gpr[rb] & 31u) & ppc_mask32(mb, me);
                if (rc) ppc_set_cr0(cpu, cpu->gpr[ra]);
                break;
            }
            case 24: cpu->gpr[ra] = cpu->gpr[rd] | uimm; break;
            case 25: cpu->gpr[ra] = cpu->gpr[rd] | (uimm << 16); break;
            case 26: cpu->gpr[ra] = cpu->gpr[rd] ^ uimm; break;
            case 27: cpu->gpr[ra] = cpu->gpr[rd] ^ (uimm << 16); break;
            case 28:
                cpu->gpr[ra] = cpu->gpr[rd] & uimm;
                ppc_set_cr0(cpu, cpu->gpr[ra]);
                break;
            case 29:
                cpu->gpr[ra] = cpu->gpr[rd] & (uimm << 16);
                ppc_set_cr0(cpu, cpu->gpr[ra]);
                break;
            case 31: {
                uint32_t xo10 = (raw >> 1) & 0x3FFu;
                uint32_t xo9 = xo10 & 0x1FFu;
                if (xo10 == 0) ppc_cmp_s32(cpu, (int)((rd >> 2) & 7u), (int32_t)cpu->gpr[ra], (int32_t)cpu->gpr[rb]);
                else if (xo10 == 32) ppc_cmp_u32(cpu, (int)((rd >> 2) & 7u), cpu->gpr[ra], cpu->gpr[rb]);
                else if (xo9 == 266) { cpu->gpr[rd] = cpu->gpr[ra] + cpu->gpr[rb]; if (rc) ppc_set_cr0(cpu, cpu->gpr[rd]); }
                else if (xo9 == 10)  { uint64_t s = (uint64_t)cpu->gpr[ra] + (uint64_t)cpu->gpr[rb]; cpu->gpr[rd] = (uint32_t)s; ppc_xer_set_ca(cpu, (s >> 32) != 0); if (rc) ppc_set_cr0(cpu, cpu->gpr[rd]); }
                else if (xo9 == 138) { uint64_t s = (uint64_t)cpu->gpr[ra] + (uint64_t)cpu->gpr[rb] + ppc_xer_ca(cpu); cpu->gpr[rd] = (uint32_t)s; ppc_xer_set_ca(cpu, (s >> 32) != 0); if (rc) ppc_set_cr0(cpu, cpu->gpr[rd]); }
                else if (xo9 == 202) { uint64_t s = (uint64_t)cpu->gpr[ra] + ppc_xer_ca(cpu); cpu->gpr[rd] = (uint32_t)s; ppc_xer_set_ca(cpu, (s >> 32) != 0); if (rc) ppc_set_cr0(cpu, cpu->gpr[rd]); }
                else if (xo9 == 234) { uint64_t s = (uint64_t)cpu->gpr[ra] + ppc_xer_ca(cpu) + 0xFFFFFFFFULL; cpu->gpr[rd] = (uint32_t)s; ppc_xer_set_ca(cpu, (s >> 32) != 0); if (rc) ppc_set_cr0(cpu, cpu->gpr[rd]); }
                else if (xo9 == 8)   { uint64_t s = (uint64_t)(~cpu->gpr[ra]) + (uint64_t)cpu->gpr[rb] + 1ULL; cpu->gpr[rd] = (uint32_t)s; ppc_xer_set_ca(cpu, (s >> 32) != 0); if (rc) ppc_set_cr0(cpu, cpu->gpr[rd]); }
                else if (xo9 == 136) { uint64_t s = (uint64_t)(~cpu->gpr[ra]) + (uint64_t)cpu->gpr[rb] + ppc_xer_ca(cpu); cpu->gpr[rd] = (uint32_t)s; ppc_xer_set_ca(cpu, (s >> 32) != 0); if (rc) ppc_set_cr0(cpu, cpu->gpr[rd]); }
                else if (xo9 == 200) { uint64_t s = (uint64_t)(~cpu->gpr[ra]) + ppc_xer_ca(cpu); cpu->gpr[rd] = (uint32_t)s; ppc_xer_set_ca(cpu, (s >> 32) != 0); if (rc) ppc_set_cr0(cpu, cpu->gpr[rd]); }
                else if (xo9 == 232) { uint64_t s = (uint64_t)(~cpu->gpr[ra]) + ppc_xer_ca(cpu) + 0xFFFFFFFFULL; cpu->gpr[rd] = (uint32_t)s; ppc_xer_set_ca(cpu, (s >> 32) != 0); if (rc) ppc_set_cr0(cpu, cpu->gpr[rd]); }
                else if (xo9 == 40)  { cpu->gpr[rd] = cpu->gpr[rb] - cpu->gpr[ra]; if (rc) ppc_set_cr0(cpu, cpu->gpr[rd]); }
                else if (xo9 == 104) { cpu->gpr[rd] = (uint32_t)(-(int32_t)cpu->gpr[ra]); if (rc) ppc_set_cr0(cpu, cpu->gpr[rd]); }
                else if (xo9 == 235) { cpu->gpr[rd] = (uint32_t)((int32_t)cpu->gpr[ra] * (int32_t)cpu->gpr[rb]); if (rc) ppc_set_cr0(cpu, cpu->gpr[rd]); }
                else if (xo9 == 75)  { cpu->gpr[rd] = (uint32_t)ppc_mulhw((int32_t)cpu->gpr[ra], (int32_t)cpu->gpr[rb]); if (rc) ppc_set_cr0(cpu, cpu->gpr[rd]); }
                else if (xo9 == 11)  { cpu->gpr[rd] = ppc_mulhwu(cpu->gpr[ra], cpu->gpr[rb]); if (rc) ppc_set_cr0(cpu, cpu->gpr[rd]); }
                else if (xo9 == 491) { cpu->gpr[rd] = ppc_divw(cpu, (int32_t)cpu->gpr[ra], (int32_t)cpu->gpr[rb], (int)((raw >> 10) & 1u), (int)rc); }
                else if (xo9 == 459) { cpu->gpr[rd] = ppc_divwu(cpu, cpu->gpr[ra], cpu->gpr[rb], (int)((raw >> 10) & 1u), (int)rc); }
                else if (xo10 == 26) { cpu->gpr[ra] = ppc_cntlzw(cpu->gpr[rd]); if (rc) ppc_set_cr0(cpu, cpu->gpr[ra]); }
                else if (xo10 == 28) { cpu->gpr[ra] = cpu->gpr[rd] & cpu->gpr[rb]; if (rc) ppc_set_cr0(cpu, cpu->gpr[ra]); }
                else if (xo10 == 60) { cpu->gpr[ra] = cpu->gpr[rd] & ~cpu->gpr[rb]; if (rc) ppc_set_cr0(cpu, cpu->gpr[ra]); }
                else if (xo10 == 444){ cpu->gpr[ra] = cpu->gpr[rd] | cpu->gpr[rb]; if (rc) ppc_set_cr0(cpu, cpu->gpr[ra]); }
                else if (xo10 == 412){ cpu->gpr[ra] = cpu->gpr[rd] | ~cpu->gpr[rb]; if (rc) ppc_set_cr0(cpu, cpu->gpr[ra]); }
                else if (xo10 == 124){ cpu->gpr[ra] = ~(cpu->gpr[rd] | cpu->gpr[rb]); if (rc) ppc_set_cr0(cpu, cpu->gpr[ra]); }
                else if (xo10 == 476){ cpu->gpr[ra] = ~(cpu->gpr[rd] & cpu->gpr[rb]); if (rc) ppc_set_cr0(cpu, cpu->gpr[ra]); }
                else if (xo10 == 284){ cpu->gpr[ra] = ~(cpu->gpr[rd] ^ cpu->gpr[rb]); if (rc) ppc_set_cr0(cpu, cpu->gpr[ra]); }
                else if (xo10 == 316){ cpu->gpr[ra] = cpu->gpr[rd] ^ cpu->gpr[rb]; if (rc) ppc_set_cr0(cpu, cpu->gpr[ra]); }
                else if (xo10 == 24) { uint32_t sh = cpu->gpr[rb] & 0x3Fu; cpu->gpr[ra] = (sh < 32u) ? (cpu->gpr[rd] << sh) : 0u; if (rc) ppc_set_cr0(cpu, cpu->gpr[ra]); }
                else if (xo10 == 536){ uint32_t sh = cpu->gpr[rb] & 0x3Fu; cpu->gpr[ra] = (sh < 32u) ? (cpu->gpr[rd] >> sh) : 0u; if (rc) ppc_set_cr0(cpu, cpu->gpr[ra]); }
                else if (xo10 == 792){ cpu->gpr[ra] = ppc_sraw(cpu, (int32_t)cpu->gpr[rd], cpu->gpr[rb] & 0x3Fu); if (rc) ppc_set_cr0(cpu, cpu->gpr[ra]); }
                else if (xo10 == 824){ cpu->gpr[ra] = ppc_sraw(cpu, (int32_t)cpu->gpr[rd], rb); if (rc) ppc_set_cr0(cpu, cpu->gpr[ra]); }
                else if (xo10 == 20) { uint32_t ea = (ra ? cpu->gpr[ra] : 0u) + cpu->gpr[rb]; cpu->gpr[rd] = wii_read32(cpu, ea); cpu->reserve_addr = ea; cpu->reserve_valid = 1u; }
                else if (xo10 == 150){ uint32_t ea = (ra ? cpu->gpr[ra] : 0u) + cpu->gpr[rb]; uint32_t c = (cpu->xer & 0x80000000u) ? 1u : 0u; if (cpu->reserve_valid && cpu->reserve_addr == ea) { wii_write32(cpu, ea, cpu->gpr[rd]); c |= 2u; } cpu->reserve_valid = 0u; ppc_set_cr_field(cpu, 0, c); }
                else if (xo10 == 922){ cpu->gpr[ra] = (uint32_t)(int32_t)(int16_t)(cpu->gpr[rd] & 0xFFFFu); if (rc) ppc_set_cr0(cpu, cpu->gpr[ra]); }
                else if (xo10 == 954){ cpu->gpr[ra] = (uint32_t)(int32_t)(int8_t)(cpu->gpr[rd] & 0xFFu); if (rc) ppc_set_cr0(cpu, cpu->gpr[ra]); }
                else if (xo10 == 83) { cpu->gpr[rd] = cpu->msr; }
                else if (xo10 == 146){ cpu->msr = cpu->gpr[rd]; }
                else if (xo10 == 19) { cpu->gpr[rd] = cpu->cr; }
                else if (xo10 == 144){
                    uint32_t crm = (raw >> 12) & 0xFFu;
                    uint32_t mask = 0u;
                    for (int f = 0; f < 8; ++f) {
                        if (crm & (1u << (7 - f))) mask |= (0xFu << (28 - 4 * f));
                    }
                    cpu->cr = (cpu->cr & ~mask) | (cpu->gpr[rd] & mask);
                }
                else if (xo10 == 339){ uint16_t spr = (uint16_t)((rb << 5) | ra); cpu->gpr[rd] = ppc_read_spr(cpu, spr); }
                else if (xo10 == 467){ uint16_t spr = (uint16_t)((rb << 5) | ra); ppc_write_spr(cpu, spr, cpu->gpr[rd]); }
                else if (xo10 == 371){ uint16_t tbr = (uint16_t)((rb << 5) | ra); cpu->gpr[rd] = (tbr == 269) ? (uint32_t)(cpu->tb >> 32) : (uint32_t)(cpu->tb & 0xFFFFFFFFu); }
                else if (xo10 == 23) { uint32_t ea = (ra ? cpu->gpr[ra] : 0u) + cpu->gpr[rb]; cpu->gpr[rd] = wii_read32(cpu, ea); }
                else if (xo10 == 151){ uint32_t ea = (ra ? cpu->gpr[ra] : 0u) + cpu->gpr[rb]; wii_write32(cpu, ea, cpu->gpr[rd]); }
                else if (xo10 == 87) { uint32_t ea = (ra ? cpu->gpr[ra] : 0u) + cpu->gpr[rb]; cpu->gpr[rd] = wii_read8(cpu, ea); }
                else if (xo10 == 215){ uint32_t ea = (ra ? cpu->gpr[ra] : 0u) + cpu->gpr[rb]; wii_write8(cpu, ea, (uint8_t)cpu->gpr[rd]); }
                else if (xo10 == 279){ uint32_t ea = (ra ? cpu->gpr[ra] : 0u) + cpu->gpr[rb]; cpu->gpr[rd] = wii_read16(cpu, ea); }
                else if (xo10 == 343){ uint32_t ea = (ra ? cpu->gpr[ra] : 0u) + cpu->gpr[rb]; cpu->gpr[rd] = (uint32_t)(int32_t)(int16_t)wii_read16(cpu, ea); }
                else if (xo10 == 407){ uint32_t ea = (ra ? cpu->gpr[ra] : 0u) + cpu->gpr[rb]; wii_write16(cpu, ea, (uint16_t)cpu->gpr[rd]); }
                else if (xo10 == 55) { uint32_t ea = cpu->gpr[ra] + cpu->gpr[rb]; cpu->gpr[rd] = wii_read32(cpu, ea); cpu->gpr[ra] = ea; } // lwzux
                else if (xo10 == 119){ uint32_t ea = cpu->gpr[ra] + cpu->gpr[rb]; cpu->gpr[rd] = wii_read8(cpu, ea); cpu->gpr[ra] = ea; } // lbzux
                else if (xo10 == 183){ uint32_t ea = cpu->gpr[ra] + cpu->gpr[rb]; wii_write32(cpu, ea, cpu->gpr[rd]); cpu->gpr[ra] = ea; } // stwux
                else if (xo10 == 247){ uint32_t ea = cpu->gpr[ra] + cpu->gpr[rb]; wii_write8(cpu, ea, (uint8_t)cpu->gpr[rd]); cpu->gpr[ra] = ea; } // stbux
                else if (xo10 == 311){ uint32_t ea = cpu->gpr[ra] + cpu->gpr[rb]; cpu->gpr[rd] = wii_read16(cpu, ea); cpu->gpr[ra] = ea; } // lhzux
                else if (xo10 == 375){ uint32_t ea = cpu->gpr[ra] + cpu->gpr[rb]; cpu->gpr[rd] = (uint32_t)(int32_t)(int16_t)wii_read16(cpu, ea); cpu->gpr[ra] = ea; } // lhaux
                else if (xo10 == 439){ uint32_t ea = cpu->gpr[ra] + cpu->gpr[rb]; wii_write16(cpu, ea, (uint16_t)cpu->gpr[rd]); cpu->gpr[ra] = ea; } // sthux
                else if (xo10 == 534){ uint32_t ea = (ra ? cpu->gpr[ra] : 0u) + cpu->gpr[rb]; cpu->gpr[rd] = ppc_bswap32(wii_read32(cpu, ea)); } // lwbrx
                else if (xo10 == 662){ uint32_t ea = (ra ? cpu->gpr[ra] : 0u) + cpu->gpr[rb]; wii_write32(cpu, ea, ppc_bswap32(cpu->gpr[rd])); } // stwbrx
                else if (xo10 == 790){ uint32_t ea = (ra ? cpu->gpr[ra] : 0u) + cpu->gpr[rb]; uint16_t v = wii_read16(cpu, ea); cpu->gpr[rd] = (uint32_t)(((v & 0xFFu) << 8) | ((v >> 8) & 0xFFu)); } // lhbrx
                else if (xo10 == 918){ uint32_t ea = (ra ? cpu->gpr[ra] : 0u) + cpu->gpr[rb]; uint16_t v = (uint16_t)cpu->gpr[rd]; wii_write16(cpu, ea, (uint16_t)(((v & 0xFFu) << 8) | ((v >> 8) & 0xFFu))); } // sthbrx
                else if (xo10 == 535){ uint32_t ea = (ra ? cpu->gpr[ra] : 0u) + cpu->gpr[rb]; cpu->fpr[rd].ps0 = cpu->fpr[rd].ps1 = ppc_load_f32(cpu, ea); } // lfsx
                else if (xo10 == 567){ uint32_t ea = cpu->gpr[ra] + cpu->gpr[rb]; cpu->fpr[rd].ps0 = cpu->fpr[rd].ps1 = ppc_load_f32(cpu, ea); cpu->gpr[ra] = ea; } // lfsux
                else if (xo10 == 599){ uint32_t ea = (ra ? cpu->gpr[ra] : 0u) + cpu->gpr[rb]; cpu->fpr[rd].ps0 = ppc_load_f64(cpu, ea); } // lfdx
                else if (xo10 == 631){ uint32_t ea = cpu->gpr[ra] + cpu->gpr[rb]; cpu->fpr[rd].ps0 = ppc_load_f64(cpu, ea); cpu->gpr[ra] = ea; } // lfdux
                else if (xo10 == 663){ uint32_t ea = (ra ? cpu->gpr[ra] : 0u) + cpu->gpr[rb]; ppc_store_f32(cpu, ea, cpu->fpr[rd].ps0); } // stfsx
                else if (xo10 == 695){ uint32_t ea = cpu->gpr[ra] + cpu->gpr[rb]; ppc_store_f32(cpu, ea, cpu->fpr[rd].ps0); cpu->gpr[ra] = ea; } // stfsux
                else if (xo10 == 727){ uint32_t ea = (ra ? cpu->gpr[ra] : 0u) + cpu->gpr[rb]; ppc_store_f64(cpu, ea, cpu->fpr[rd].ps0); } // stfdx
                else if (xo10 == 759){ uint32_t ea = cpu->gpr[ra] + cpu->gpr[rb]; ppc_store_f64(cpu, ea, cpu->fpr[rd].ps0); cpu->gpr[ra] = ea; } // stfdux
                else if (xo10 == 983){ uint32_t ea = (ra ? cpu->gpr[ra] : 0u) + cpu->gpr[rb]; wii_write32(cpu, ea, (uint32_t)ppc_f64_to_u64(cpu->fpr[rd].ps0)); } // stfiwx
                else if (xo10 == 246 || xo10 == 278 || xo10 == 598 || xo10 == 854 || xo10 == 982) {
                    // dcbtst / dcbt / sync / eieio / icbi
                }
                else if (xo10 == 1014){ uint32_t ea = (ra ? cpu->gpr[ra] : 0u) + cpu->gpr[rb]; wii_dcbz(cpu, ea); }
                else if (xo10 == 86 || xo10 == 470 || xo10 == 54) {
                    uint32_t ea = ((ra ? cpu->gpr[ra] : 0u) + cpu->gpr[rb]) & ~31u;
                    wii_hw_invalidate_copy_cache_range(ea & 0x1FFFFFFFu, 32u);
                    wii_hw_invalidate_tex_cache();
                } // dcbf / dcbi / dcbst
                break;
            }
            case 32: cpu->gpr[rd] = wii_read32(cpu, (ra ? cpu->gpr[ra] : 0u) + (uint32_t)simm); break;
            case 33: { uint32_t ea = cpu->gpr[ra] + (uint32_t)simm; cpu->gpr[rd] = wii_read32(cpu, ea); cpu->gpr[ra] = ea; break; }
            case 34: cpu->gpr[rd] = wii_read8(cpu, (ra ? cpu->gpr[ra] : 0u) + (uint32_t)simm); break;
            case 35: { uint32_t ea = cpu->gpr[ra] + (uint32_t)simm; cpu->gpr[rd] = wii_read8(cpu, ea); cpu->gpr[ra] = ea; break; }
            case 36: wii_write32(cpu, (ra ? cpu->gpr[ra] : 0u) + (uint32_t)simm, cpu->gpr[rd]); break;
            case 37: { uint32_t ea = cpu->gpr[ra] + (uint32_t)simm; wii_write32(cpu, ea, cpu->gpr[rd]); cpu->gpr[ra] = ea; break; }
            case 38: wii_write8(cpu, (ra ? cpu->gpr[ra] : 0u) + (uint32_t)simm, (uint8_t)cpu->gpr[rd]); break;
            case 39: { uint32_t ea = cpu->gpr[ra] + (uint32_t)simm; wii_write8(cpu, ea, (uint8_t)cpu->gpr[rd]); cpu->gpr[ra] = ea; break; }
            case 40: cpu->gpr[rd] = wii_read16(cpu, (ra ? cpu->gpr[ra] : 0u) + (uint32_t)simm); break;
            case 41: { uint32_t ea = cpu->gpr[ra] + (uint32_t)simm; cpu->gpr[rd] = wii_read16(cpu, ea); cpu->gpr[ra] = ea; break; }
            case 42: cpu->gpr[rd] = (uint32_t)(int32_t)(int16_t)wii_read16(cpu, (ra ? cpu->gpr[ra] : 0u) + (uint32_t)simm); break;
            case 43: { uint32_t ea = cpu->gpr[ra] + (uint32_t)simm; cpu->gpr[rd] = (uint32_t)(int32_t)(int16_t)wii_read16(cpu, ea); cpu->gpr[ra] = ea; break; }
            case 44: wii_write16(cpu, (ra ? cpu->gpr[ra] : 0u) + (uint32_t)simm, (uint16_t)cpu->gpr[rd]); break;
            case 45: { uint32_t ea = cpu->gpr[ra] + (uint32_t)simm; wii_write16(cpu, ea, (uint16_t)cpu->gpr[rd]); cpu->gpr[ra] = ea; break; }
            case 46: { // lmw
                uint32_t ea = (ra ? cpu->gpr[ra] : 0u) + (uint32_t)simm;
                for (uint32_t r = rd; r < 32u; ++r) {
                    cpu->gpr[r] = wii_read32(cpu, ea);
                    ea += 4u;
                }
                break;
            }
            case 47: { // stmw
                uint32_t ea = (ra ? cpu->gpr[ra] : 0u) + (uint32_t)simm;
                for (uint32_t r = rd; r < 32u; ++r) {
                    wii_write32(cpu, ea, cpu->gpr[r]);
                    ea += 4u;
                }
                break;
            }
            case 48: cpu->fpr[rd].ps0 = cpu->fpr[rd].ps1 = ppc_load_f32(cpu, (ra ? cpu->gpr[ra] : 0u) + (uint32_t)simm); break;
            case 49: { uint32_t ea = cpu->gpr[ra] + (uint32_t)simm; cpu->fpr[rd].ps0 = cpu->fpr[rd].ps1 = ppc_load_f32(cpu, ea); cpu->gpr[ra] = ea; break; }
            case 50: cpu->fpr[rd].ps0 = ppc_load_f64(cpu, (ra ? cpu->gpr[ra] : 0u) + (uint32_t)simm); break;
            case 51: { uint32_t ea = cpu->gpr[ra] + (uint32_t)simm; cpu->fpr[rd].ps0 = ppc_load_f64(cpu, ea); cpu->gpr[ra] = ea; break; }
            case 52: ppc_store_f32(cpu, (ra ? cpu->gpr[ra] : 0u) + (uint32_t)simm, cpu->fpr[rd].ps0); break;
            case 53: { uint32_t ea = cpu->gpr[ra] + (uint32_t)simm; ppc_store_f32(cpu, ea, cpu->fpr[rd].ps0); cpu->gpr[ra] = ea; break; }
            case 54: ppc_store_f64(cpu, (ra ? cpu->gpr[ra] : 0u) + (uint32_t)simm, cpu->fpr[rd].ps0); break;
            case 55: { uint32_t ea = cpu->gpr[ra] + (uint32_t)simm; ppc_store_f64(cpu, ea, cpu->fpr[rd].ps0); cpu->gpr[ra] = ea; break; }
            case 56: { // psq_l
                int32_t d12 = ((int32_t)(raw & 0xFFFu) << 20) >> 20;
                uint32_t ea = (ra ? cpu->gpr[ra] : 0u) + (uint32_t)d12;
                ppc_psq_load(cpu, ea, (int)rd, (int)((raw >> 15) & 1u), (int)((raw >> 12) & 7u));
                break;
            }
            case 57: { // psq_lu
                int32_t d12 = ((int32_t)(raw & 0xFFFu) << 20) >> 20;
                uint32_t ea = cpu->gpr[ra] + (uint32_t)d12;
                ppc_psq_load(cpu, ea, (int)rd, (int)((raw >> 15) & 1u), (int)((raw >> 12) & 7u));
                cpu->gpr[ra] = ea;
                break;
            }
            case 59: { // single-precision FP
                uint32_t frc = (raw >> 6) & 0x1Fu;
                uint32_t xo5 = (raw >> 1) & 0x1Fu;
                double a = cpu->fpr[ra].ps0;
                double b = cpu->fpr[rb].ps0;
                double c = cpu->fpr[frc].ps0;
                double res = 0.0;
                int wrote = 1;
                switch (xo5) {
                    case 18u: res = a / b; break;             // fdivs
                    case 20u: res = a - b; break;             // fsubs
                    case 21u: res = a + b; break;             // fadds
                    case 22u: res = sqrt(b); break;           // fsqrts
                    case 24u: res = 1.0 / b; break;           // fres
                    case 25u: res = a * c; break;             // fmuls
                    case 28u: res = a * c - b; break;         // fmsubs
                    case 29u: res = a * c + b; break;         // fmadds
                    case 30u: res = -(a * c - b); break;      // fnmsubs
                    case 31u: res = -(a * c + b); break;      // fnmadds
                    default: wrote = 0; break;
                }
                if (wrote) {
                    double sres = (double)(float)res;
                    cpu->fpr[rd].ps0 = sres;
                    cpu->fpr[rd].ps1 = sres;
                    if (rc) ppc_set_cr_field(cpu, 1, (cpu->fpscr >> 28) & 0xFu);
                }
                break;
            }
            case 60: { // psq_st
                int32_t d12 = ((int32_t)(raw & 0xFFFu) << 20) >> 20;
                uint32_t ea = (ra ? cpu->gpr[ra] : 0u) + (uint32_t)d12;
                ppc_psq_store(cpu, ea, (int)rd, (int)((raw >> 15) & 1u), (int)((raw >> 12) & 7u));
                break;
            }
            case 61: { // psq_stu
                int32_t d12 = ((int32_t)(raw & 0xFFFu) << 20) >> 20;
                uint32_t ea = cpu->gpr[ra] + (uint32_t)d12;
                ppc_psq_store(cpu, ea, (int)rd, (int)((raw >> 15) & 1u), (int)((raw >> 12) & 7u));
                cpu->gpr[ra] = ea;
                break;
            }
            case 63: { // double-precision FP
                uint32_t frc = (raw >> 6) & 0x1Fu;
                uint32_t xo5 = (raw >> 1) & 0x1Fu;
                uint32_t xo10 = (raw >> 1) & 0x3FFu;
                double a = cpu->fpr[ra].ps0;
                double b = cpu->fpr[rb].ps0;
                double c = cpu->fpr[frc].ps0;
                int update_cr1 = 0;
                if (xo10 == 0u || xo10 == 32u) { // fcmpu / fcmpo
                    ppc_cmp_f64(cpu, (int)((rd >> 2) & 7u), a, b);
                } else if (xo10 == 12u) { // frsp
                    double sres = (double)(float)b;
                    cpu->fpr[rd].ps0 = sres;
                    cpu->fpr[rd].ps1 = sres;
                    update_cr1 = 1;
                } else if (xo10 == 14u) { // fctiw
                    cpu->fpr[rd].ps0 = ppc_u64_to_f64(ppc_fctiw(b));
                    update_cr1 = 1;
                } else if (xo10 == 15u) { // fctiwz
                    cpu->fpr[rd].ps0 = ppc_u64_to_f64(ppc_fctiwz(b));
                    update_cr1 = 1;
                } else if (xo10 == 38u) { // mtfsb1
                    cpu->fpscr |= (1u << (31u - rd));
                    update_cr1 = 1;
                } else if (xo10 == 40u) { // fneg
                    cpu->fpr[rd].ps0 = -b;
                    update_cr1 = 1;
                } else if (xo10 == 64u) { // mcrfs
                    uint32_t src_f = (ra >> 2) & 7u;
                    uint32_t dst_f = (rd >> 2) & 7u;
                    uint32_t nib = (cpu->fpscr >> (28u - 4u * src_f)) & 0xFu;
                    ppc_set_cr_field(cpu, (int)dst_f, nib);
                } else if (xo10 == 70u) { // mtfsb0
                    cpu->fpscr &= ~(1u << (31u - rd));
                    update_cr1 = 1;
                } else if (xo10 == 72u) { // fmr
                    cpu->fpr[rd].ps0 = b;
                    update_cr1 = 1;
                } else if (xo10 == 134u) { // mtfsfi
                    uint32_t crf = (rd >> 2) & 7u;
                    uint32_t imm = (raw >> 12) & 0xFu;
                    uint32_t sh = (7u - crf) * 4u;
                    cpu->fpscr = (cpu->fpscr & ~(0xFu << sh)) | (imm << sh);
                    update_cr1 = 1;
                } else if (xo10 == 136u) { // fnabs
                    cpu->fpr[rd].ps0 = -fabs(b);
                    update_cr1 = 1;
                } else if (xo10 == 264u) { // fabs
                    cpu->fpr[rd].ps0 = fabs(b);
                    update_cr1 = 1;
                } else if (xo10 == 583u) { // mffs
                    cpu->fpr[rd].ps0 = ppc_u64_to_f64((uint64_t)cpu->fpscr);
                    update_cr1 = 1;
                } else if (xo10 == 711u) { // mtfsf
                    uint32_t fm = (raw >> 17) & 0xFFu;
                    uint32_t val = (uint32_t)ppc_f64_to_u64(b);
                    uint32_t mask = 0u;
                    for (int f = 0; f < 8; ++f) {
                        if (fm & (1u << (7 - f))) mask |= (0xFu << (28 - 4 * f));
                    }
                    cpu->fpscr = (cpu->fpscr & ~mask) | (val & mask);
                    update_cr1 = 1;
                } else {
                    switch (xo5) {
                        case 18u: cpu->fpr[rd].ps0 = a / b; update_cr1 = 1; break;           // fdiv
                        case 20u: cpu->fpr[rd].ps0 = a - b; update_cr1 = 1; break;           // fsub
                        case 21u: cpu->fpr[rd].ps0 = a + b; update_cr1 = 1; break;           // fadd
                        case 22u: cpu->fpr[rd].ps0 = sqrt(b); update_cr1 = 1; break;         // fsqrt
                        case 23u: cpu->fpr[rd].ps0 = (a >= 0.0) ? c : b; update_cr1 = 1; break; // fsel
                        case 25u: cpu->fpr[rd].ps0 = a * c; update_cr1 = 1; break;           // fmul
                        case 26u: cpu->fpr[rd].ps0 = (b >= 0.0) ? (1.0 / sqrt(b)) : NAN; update_cr1 = 1; break; // frsqrte
                        case 28u: cpu->fpr[rd].ps0 = a * c - b; update_cr1 = 1; break;       // fmsub
                        case 29u: cpu->fpr[rd].ps0 = a * c + b; update_cr1 = 1; break;       // fmadd
                        case 30u: cpu->fpr[rd].ps0 = -(a * c - b); update_cr1 = 1; break;    // fnmsub
                        case 31u: cpu->fpr[rd].ps0 = -(a * c + b); update_cr1 = 1; break;    // fnmadd
                        default: break;
                    }
                }
                if (rc && update_cr1) ppc_set_cr_field(cpu, 1, (cpu->fpscr >> 28) & 0xFu);
                break;
            }
            default: {
                static uint32_t s_unhandled_op_logs = 0u;
                if (s_unhandled_op_logs < 16u) {
                    ++s_unhandled_op_logs;
                    fprintf(stderr, "[DIAG-HLE] Unhandled interp opcode op=%u raw=0x%08X pc=0x%08X\n",
                            op, raw, pc);
                }
                break;
            }
        }

        pc = next_pc;
    }
}

void wii_interpret_from(CPUState* cpu, uint32_t start_pc) {
    wii_interpret_from_ex(cpu, start_pc, 0);
}
