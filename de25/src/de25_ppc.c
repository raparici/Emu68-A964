/*
    Copyright © 2026 Ruben Aparicio (@raparici)

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

/* DE25-Nano: upstream Emu68's PowerPC side on the second Cortex-A76 (cpu3). */

#include <stdint.h>
#include "support.h"
#include "devicetree.h"
#include "globals.h"
#include "spinlock.h"
#include "intc.h"
#include "mmu.h"
#include "boards.h"
#include "bigmig_de25.h"
#include "M68k.h"
#include "de25_ppc.h"
#include "de25_ppcrst.h"
#include "de25_ppcdiag.h"
#if BM25_PPC3D
#include "de25_ppc3d.h"
#include "de25_p3dlock.h"
#include "de25_p3dring.h"
#endif
#if BM25_PPC3D
#define PPC_SERVED_ABORTS "the debug ports (0xDEADBEEF byte, 0xBFFF04 putmsg) + the Amiga bus below 16 MB (SYSHandler, " \
    "the seam) + the 3D port 0xBFFF08 (PING + kind 1 / kind 2 into the engine under the engine lock)"
#else
#define PPC_SERVED_ABORTS "the debug ports (0xDEADBEEF byte, 0xBFFF04 putmsg) + the Amiga bus below 16 MB (SYSHandler, " \
    "the seam)"
#endif

#ifndef BM25_PPC
#define BM25_PPC 0
#endif
#define BM25_PPCHB 0                        /* DIAGNOSTIC: the PPC heartbeat (de25_ppc_poll.c) */

#if BM25_PPC

void kprintf(const char *fmt, ...);
uintptr_t mmu_virt2phys(uintptr_t addr);
int bm25_bootarg(const char *token);
const char *bm25_bootargs(void);
int bm25_bigmig_u32(const char *name, uint32_t *v);
extern char __bootstrap_start[], __bss_start[];
extern char bm25_cpu3_entry[], bm25_ppc_vectors[];
void bm25_ppc_c_entry(void);
void InitPPC(void);
void StartupPPC(void);
extern spinlock_t PPCStart;

#define PSCI_CPU_ON     0xC4000003u         /* SMC64 */
#define PSCI_AFF_INFO   0xC4000004u
#define PPC_JIT_MB      32u

/* the state cpu2 and cpu3 share (de25_ppc_poll.c uses it from cpu3's side) */
struct bm25_ppc g_bm25_ppc __attribute__((aligned(64)));
struct bm25_ppc_rst g_bm25_ppc_rst __attribute__((aligned(64)));
int g_bm25_ppc_mode;
#if BM25_PPC3D
static void p3d_lock_reset(void);
static void p3d_lock_line_arm(void);
#define BM25_P3D_LINE_S 30u                 /* ... every 30 s */
uint32_t g_bm25_p3d_async;
struct bm25_p3da_ring g_bm25_p3da __attribute__((aligned(64)));
struct bm25_p3da_st g_bm25_p3dast;
static uint8_t g_p3da_buf[BM25_P3DA_BYTES] __attribute__((aligned(64)));
static void p3da_start(void);               /* (below, with the engine lock) */
#endif

struct ppc_boot
{
    uint64_t sctlr, tcr, mair, ttbr0, ttbr1, vbar, sp, entry, cntvoff;
};
static struct ppc_boot g_ppc_boot __attribute__((aligned(64)));
static uint64_t g_ppc_stack[32768] __attribute__((aligned(16)));     /* 256 KB: InitPPC / StartupPPC / the PPC loop */
static uint32_t g_ppc_mpidr = 0x300u;

int bm25_ppc_mode(void)
{
    return g_bm25_ppc_mode;
}

uint32_t bm25_ppc_version(const void **val)
{
    of_property_t *v = dt_find_property(dt_find_node("/emu68"), "version");
    if (!g_bm25_ppc_mode || !v || v->op_length > 16u)
        return 0;
    *val = v->op_value;
    return v->op_length;
}

static int64_t psci(uint64_t fn, uint64_t a1, uint64_t a2, uint64_t a3)
{
    register uint64_t x0 __asm__("x0") = fn;
    register uint64_t x1 __asm__("x1") = a1;
    register uint64_t x2 __asm__("x2") = a2;
    register uint64_t x3 __asm__("x3") = a3;
    __asm__ volatile("smc #0" : "+r"(x0), "+r"(x1), "+r"(x2), "+r"(x3) :
                     : "x4", "x5", "x6", "x7", "x8", "x9", "x10", "x11", "x12", "x13", "x14", "x15", "x16", "x17",
                       "memory");
    return (int64_t)x0;
}

static inline uint64_t cnt(void)
{
    uint64_t c;
    __asm__ volatile("isb; mrs %0, cntvct_el0" : "=r"(c));
    return c;
}

static inline uint64_t cntfrq(void)
{
    uint64_t f;
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(f));
    return f;
}

static void clean_poc(uintptr_t lo, uintptr_t hi)
{
    for (uintptr_t a = lo & ~(uintptr_t)63; a < hi; a += 64)
        __asm__ volatile("dc cvac, %0" :: "r"(a) : "memory");
    __asm__ volatile("dsb sy" ::: "memory");
}

static void dt_u32(of_node_t *n, const char *name, uint32_t v)
{
    dt_add_property(n, name, &v, 4);        /* prepended, native big-endian = the DTB's order (de25_board.c's dt_set_u32) */
}

void bm25_ppc_bridge(void)
{
    uint32_t v;
    /* (find_token matches a token ending in '=' at the '=': the value is compared here) */
    const char *t = find_token(bm25_bootargs(), "bm25_cpu3=");
    const int arg = t && t[10] == 'p' && t[11] == 'p' && t[12] == 'c' && (t[13] == 0 || t[13] == ' ' || t[13] == '\t');
    if (!arg && !bm25_bigmig_u32("cpu3-ppc", &v))
        return;
    of_node_t *e = dt_find_node("/emu68");
    if (!e) {
        e = dt_make_node("emu68");
        dt_add_node(NULL, e);
    }
    dt_add_property(e, "enable-ppc", NULL, 0);
    dt_u32(e, "m68k-jit-size", PPC_JIT_MB);
    dt_u32(e, "ppc-jit-size", PPC_JIT_MB);
    g_bm25_ppc_mode = 1;
}

void __attribute__((noreturn)) bm25_ppc_off(void);      /* de25_ppc_poll.c */
void __attribute__((noreturn)) bm25_ppc_returned(void);

void __attribute__((noreturn)) bm25_ppc_main(void)
{
    uint64_t t;
    __asm__ volatile("msr CNTKCTL_EL1, %0; isb" :: "r"((uint64_t)((15u << 4) | (1u << 2))));
    /* the cycle counter upstream's secondary_boot() enables (StartupPPC reads PMCCNTR_EL0) */
    __asm__ volatile("mrs %0, PMCR_EL0" : "=r"(t));
    __asm__ volatile("msr PMCR_EL0, %0; isb" :: "r"(t | 5u));
    __asm__ volatile("msr PMCNTENSET_EL0, %0; isb" :: "r"((uint64_t)0x80000000u));
    InitPPC();
    if (g_bm25_ppc.stop)
        bm25_ppc_off();
    __atomic_store_n(&g_bm25_ppc.state, BM25_PPC_INIT, __ATOMIC_RELEASE);
    __asm__ volatile("dsb ish; sev" ::: "memory");
    StartupPPC();                           /* arms PPCStart, waits for upstream's release, runs the PPC for good */
    bm25_ppc_returned();
}

void __attribute__((noreturn)) bm25_ppc_returned(void)
{
    __atomic_store_n(&g_bm25_ppc.state, BM25_PPC_RETURNED, __ATOMIC_RELEASE);
    __asm__ volatile("dsb ish; sev" ::: "memory");
    for (;;) {
        if (g_bm25_ppc.stop)
            bm25_ppc_off();
        __asm__ volatile("wfe");
    }
}

void __attribute__((noreturn)) bm25_ppc_rst_jump_asm(uint64_t sp, uint32_t epoch);
__asm__(
    "    .section .text.bm25ppc, \"ax\"\n"
    "    .balign 16\n"
    "    .globl bm25_ppc_rst_jump_asm\n"
    "bm25_ppc_rst_jump_asm:\n"
    "    msr daifset, #0xf\n"
    "    mov sp, x0\n"
    "    mov x29, xzr\n"
    "    mov x30, xzr\n"
    "    msr fpcr, xzr\n"
    "    msr fpsr, xzr\n"
    "    str x1, [sp, #-16]!\n"
    "    bl bm25_ppc_rerun_ack\n"
    "    ldr x1, [sp], #16\n"
    "    mov v20.s[1], w1\n"
    "    bl StartupPPC\n"
    "    b bm25_ppc_returned\n"
    "    .previous\n");

void __attribute__((noreturn)) bm25_ppc_restart_jump(uint32_t epoch)
{
    bm25_ppc_rst_jump_asm((uintptr_t)&g_ppc_stack[sizeof(g_ppc_stack) / sizeof(g_ppc_stack[0])], epoch);
}

void bm25_ppc_rerun_ack(void);
void bm25_ppc_rerun_ack(void)
{
    extern void bm25_ppc_jit_flush(void);   /* a64 PPC_ExecutionLoop.cpp: StartupPPC starts the JIT epoch from 0 again */
    bm25_ppc_jit_flush();
    g_bm25_ppc.ints = 0;
    __atomic_store_n(&g_bm25_ppc.state, BM25_PPC_ARMED, __ATOMIC_RELEASE);
    bm25_ppc_rst_ack3(&g_bm25_ppc_rst);
    __asm__ volatile("dsb ish; sev" ::: "memory");
}

void bm25_ppc_start(void)
{
    if (!g_bm25_ppc_mode)
        return;
    if (!globals.ppc_enable || !globals.ppc_jit_virt_base) {
        kprintf("[DE25] PPC: asked for (cpu3-ppc), but upstream did not enable it (ppc_enable %d, PPC JIT %p) -- "
                "cpu3 not started\n", (int)globals.ppc_enable, globals.ppc_jit_virt_base);
        return;
    }
    if (bm25_bootarg("bm25_cpu3_qemu"))
        g_ppc_mpidr = 0x3u;
#if BM25_PPC3D
    {
        extern void bm25_cpu3_qemu_core(void);
        bm25_cpu3_qemu_core();
    }
#endif
    const int64_t aff = psci(PSCI_AFF_INFO, g_ppc_mpidr, 0, 0);
    if (aff != 1) {
        kprintf("[DE25] PPC: cpu3 is not free (PSCI AFFINITY_INFO %d) -- the PPC is not started\n", (int)aff);
        return;
    }
    struct ppc_boot *b = &g_ppc_boot;
    uint64_t v, pct, vct;
    __asm__ volatile("mrs %0, SCTLR_EL1" : "=r"(v)); b->sctlr = v;
    __asm__ volatile("mrs %0, TCR_EL1" : "=r"(v)); b->tcr = v;
    __asm__ volatile("mrs %0, MAIR_EL1" : "=r"(v)); b->mair = v;
    __asm__ volatile("mrs %0, TTBR0_EL1" : "=r"(v)); b->ttbr0 = v;
    __asm__ volatile("mrs %0, TTBR1_EL1" : "=r"(v)); b->ttbr1 = v;
    __asm__ volatile("isb; mrs %0, CNTPCT_EL0; mrs %1, CNTVCT_EL0" : "=r"(pct), "=r"(vct));
    b->cntvoff = vct - pct;
    b->vbar = (uintptr_t)bm25_ppc_vectors;
    b->sp = (uintptr_t)&g_ppc_stack[sizeof(g_ppc_stack) / sizeof(g_ppc_stack[0])];
    b->entry = (uintptr_t)bm25_ppc_c_entry;
    g_bm25_ppc.state = BM25_PPC_BOOTING;
    g_bm25_ppc.stop = 0;
    g_bm25_ppc.ints = 0;
    g_bm25_ppc.polls = g_bm25_ppc.decs = g_bm25_ppc.aborts = g_bm25_ppc.unserved = g_bm25_ppc.irqs = 0;
#if BM25_PPC3D
    g_bm25_ppc.p3d_calls = g_bm25_ppc.p3d_ping = g_bm25_ppc.p3d_refused = g_bm25_ppc.p3d_badblock = 0;
    g_bm25_ppc.p3d_badstore = g_bm25_ppc.p3d_max_ticks = g_bm25_ppc.p3d_first = 0;
    g_bm25_ppc.p3d_nested = g_bm25_ppc.p3d_tags = 0;
    g_bm25_ppc.p3d_engine = g_bm25_ppc.p3d_cold = g_bm25_ppc.p3d_grant_max_ticks = 0;
    g_bm25_ppc.p3d_k1_set = g_bm25_ppc.p3d_k1_engine = g_bm25_ppc.p3d_k1_notimpl = g_bm25_ppc.p3d_k1_cold = 0;
    g_bm25_ppc.p3d_k1_notowned = g_bm25_ppc.p3d_k1_ops = g_bm25_ppc.p3d_k1_relax = g_bm25_ppc.p3d_k1_rewait = 0;
    p3d_lock_reset();
    for (unsigned i = 0; i < sizeof(g_bm25_p3d_tab) / sizeof(uint32_t); i++)
        ((uint32_t *)&g_bm25_p3d_tab)[i] = 0;
    clean_poc((uintptr_t)&g_bm25_p3d_tab, (uintptr_t)&g_bm25_p3d_tab + sizeof(g_bm25_p3d_tab));
    p3da_start();
#endif
    g_bm25_ppc.poll_timer = !gic_available();
    clean_poc((uintptr_t)__bootstrap_start, (uintptr_t)__bss_start);
    clean_poc((uintptr_t)b, (uintptr_t)b + sizeof(*b));
    clean_poc((uintptr_t)&g_bm25_ppc, (uintptr_t)&g_bm25_ppc + sizeof(g_bm25_ppc));
    const uintptr_t entry_pa = mmu_virt2phys((uintptr_t)bm25_cpu3_entry);
    const uintptr_t boot_pa = mmu_virt2phys((uintptr_t)b);
    const uint64_t t0 = cnt();
    const int64_t rc = psci(PSCI_CPU_ON, g_ppc_mpidr, entry_pa, boot_pa);
    if (rc != 0) {
        g_bm25_ppc.state = BM25_PPC_DOWN;
        kprintf("[DE25] PPC: PSCI CPU_ON(cpu3, %08x%08x) = %d -- the PPC is not started\n",
                (uint32_t)(entry_pa >> 32), (uint32_t)entry_pa, (int)rc);
        return;
    }
    const uint64_t limit = cntfrq();        /* 1 s */
    while (__atomic_load_n(&g_bm25_ppc.state, __ATOMIC_ACQUIRE) == BM25_PPC_BOOTING && cnt() - t0 < limit)
        __asm__ volatile("yield");
    const uint32_t st = g_bm25_ppc.state;
    const uint32_t init_us = (uint32_t)((cnt() - t0) * 1000000u / cntfrq());
    if (st != BM25_PPC_INIT) {
        kprintf("[DE25] PPC: cpu3 started but %s (state %u, AFFINITY_INFO %d, after %u us) -- asked to stop\n",
                st == BM25_PPC_DEAD ? "died on the way" : "InitPPC() did not finish", st,
                (int)psci(PSCI_AFF_INFO, g_ppc_mpidr, 0, 0), init_us);
        g_bm25_ppc.stop = 1;
        __asm__ volatile("dsb ish; sev" ::: "memory");
        return;
    }
    if (!__atomic_load_n(&PPCStart.lock, __ATOMIC_ACQUIRE)) {
        kprintf("[DE25] PPC: PPCStart not armed after InitPPC() (upstream moved the arming again?) -- asked to stop\n");
        g_bm25_ppc.stop = 1;
        __asm__ volatile("dsb ish; sev" ::: "memory");
        return;
    }
    g_bm25_ppc.state = BM25_PPC_ARMED;
#if BM25_PPC3D
    p3d_lock_line_arm();
#endif
#if BM25_PPC3D
#define P3DA_BOOT_FMT   "; 3D async 0x%x (%s)"
#define P3DA_BOOT_ARGS  , g_bm25_p3d_async, (g_bm25_p3d_async & BM25_P3DA_MASK_DRAWARRAY) ? \
                        "DrawArray deferred, /bigmig ppc3d-async" : "off"
#else
#define P3DA_BOOT_FMT   ""
#define P3DA_BOOT_ARGS
#endif
    kprintf("[DE25] PPC: cpu3 (MPIDR 0x%x) runs Emu68's PowerPC: InitPPC in %u us, PPCStart armed; JIT pools m68k %u MB + "
            "PPC %u MB at %p; the 3D engine stays on cpu2; vectors save q0-q31; served aborts: " PPC_SERVED_ABORTS
            "; powerpc.library through the FPU ROM board" P3DA_BOOT_FMT "\n",
            g_ppc_mpidr, init_us, PPC_JIT_MB, PPC_JIT_MB, globals.ppc_jit_virt_base P3DA_BOOT_ARGS);
#undef P3DA_BOOT_FMT
#undef P3DA_BOOT_ARGS
}

extern struct M68KState *__m68k_state;
void bm25_ppc_stop(void);                   /* 5. below */
#define BM25_PPC_DOORBELL   0xFFEFFF80u     /* powerpc.library's STARTUP_DOORBELL: in ppc_tmp_stack, mapped by InitPPC */

struct ppc_rst_u
{
    volatile uint8_t *ints;                 /* cpu3's INT bytes, as the kicks found them (0 = never polled)     */
    int mapped;
    uint32_t db, intf, ext;                 /* what the clears found                                            */
};

static uint64_t ppc_rst_now(void *u)
{
    (void)u;
    return cnt();
}

static void ppc_rst_kick(void *u)
{
    struct ppc_rst_u *k = (struct ppc_rst_u *)u;
    volatile uint8_t *i = g_bm25_ppc.ints;
    if (i) {
        k->ints = i;
        i[0] = 1u;                          /* INT.ARM: a translated inner loop leaves its unit (as bm25_ppc_stop) */
    }
    __asm__ volatile("dsb ish; sev" ::: "memory");
}

static void ppc_rst_clear(void *u, unsigned what)
{
    struct ppc_rst_u *k = (struct ppc_rst_u *)u;
    if (what == BM25_PPC_RST_C_DOORBELL && k->mapped) {
        volatile uint32_t *d = (volatile uint32_t *)(uintptr_t)BM25_PPC_DOORBELL;
        k->db = *d;
        *d = 0;
    } else if (what == BM25_PPC_RST_C_INTF && __m68k_state) {
        k->intf = __m68k_state->INTF.PPC;
        __m68k_state->INTF.PPC = 0;
    } else if (what == BM25_PPC_RST_C_INT && k->ints) {
        k->ext = k->ints[2];
        k->ints[2] = 0;
        k->ints[0] = 0;                     /* INT.ARM: cpu2's own kicks, after them in its program order */
    }
}

static void ppc_rst_release(void *u)
{
    (void)u;
    spinlock_release(&PPCStart);            /* upstream start.c's release, again: the new kernel starts at 0xfff00100 */
}

static const char *ppc_state_name(uint32_t s)
{
    static const char *const n[] = { "DOWN", "BOOTING", "INIT", "ARMED", "RUNNING", "DEAD", "RETURNED", "OFF" };
    return s < 8u ? n[s] : "?";
}

void bm25_ppc_guest_reset(void)
{
    if (!g_bm25_ppc_mode)
        return;
    struct bm25_ppc_rst *r = &g_bm25_ppc_rst;
    const uint32_t st = g_bm25_ppc.state;
    const int plan = bm25_ppc_rst_plan(st);
    if (plan == BM25_PPC_RST_NONE)
        return;
    r->resets++;
    struct ppc_rst_u k = { 0, st != BM25_PPC_BOOTING, 0, 0, 0 };
    const struct bm25_ppc_rst_io io = { ppc_rst_now, ppc_rst_kick, ppc_rst_clear, ppc_rst_release, &k };
    uint64_t ticks = 0;
    const int ok = plan == BM25_PPC_RST_ASK &&
                   bm25_ppc_rst_ask(r, &io, cntfrq() / 1000u * BM25_PPC_RST_MS, &ticks);
    bm25_ppc_rst_finish(&io, ok);
    const uint32_t us = (uint32_t)(ticks * 1000000u / cntfrq());
    if (ok) {
        r->restarts++;
        kprintf("[DE25] PPC: guest RESET %u: cpu3 restarted the PPC kernel in %u us -- old: state %s, PC %08x, MSR "
                "%08x, polls %u; new: state %s (StartupPPC: PC fff00100, waits for the next boot message), JIT epoch "
                "%u; cleared: doorbell %08x, INTF.PPC %02x, INT.EXT %02x; engine lock %s\n", r->resets, us,
                ppc_state_name(r->old_state), r->old_pc, r->old_msr, r->old_polls, ppc_state_name(g_bm25_ppc.state),
                r->epoch, k.db, k.intf, k.ext, (r->dropped & 1u) ? "released (cpu3 held it)" : "not held");
        return;
    }
    r->stops++;
    kprintf("[DE25] PPC: guest RESET %u: cpu3 %s (state %s, polls %u, waited %u us) -- the PPC is stopped, off for "
            "the rest of this launch; cleared: doorbell %08x, INTF.PPC %02x\n", r->resets,
            plan == BM25_PPC_RST_ASK ? "did not restart the PPC kernel in time" : "cannot restart the PPC kernel",
            ppc_state_name(g_bm25_ppc.state), g_bm25_ppc.polls, us, k.db, k.intf);
    bm25_ppc_stop();
}

#if BM25_PPC3D
#define BM25_P3D_PARK       0xC3D00000u
struct bm25_elock g_bm25_p3d_elock __attribute__((aligned(64)));
struct bm25_p3d_lockst g_bm25_p3d_lockst;
void bm25_stop_if_requested(void);
void bm25_park(uint32_t kind, uint32_t a, uint32_t b, uint32_t c, uint32_t d);
int bm25_on_cpu3(void);
void __attribute__((noreturn)) bm25_ppc_off(void);

static void __attribute__((noreturn)) p3d_lock_failed(uint32_t why)
{
    kprintf("[PPC3D] cpu3 %s (state %u, ESR %08x FAR %08x ELR %08x) -- parking\n",
            why == 1u ? "died holding the 3D engine lock" : "kept the 3D engine lock for 5 s", g_bm25_ppc.state,
            (uint32_t)g_bm25_ppc.esr, (uint32_t)g_bm25_ppc.far, (uint32_t)g_bm25_ppc.elr);
    bm25_park(BM25_PK_ASSERT, BM25_P3D_PARK | why, (uint32_t)g_bm25_ppc.esr, (uint32_t)g_bm25_ppc.far,
              (uint32_t)g_bm25_ppc.elr);
    for (;;)
        __asm__ volatile("wfe");
}

static uint64_t p3d_el_now(void *u)
{
    (void)u;
    return cnt();
}

static void p3d_el_spin2(void *u, int expired)
{
    (void)u;
    if (g_bm25_ppc.state == BM25_PPC_DEAD && bm25_elock_held(&g_bm25_p3d_elock, BM25_ELOCK_CPU3))
        p3d_lock_failed(1u);
    if (expired)
        p3d_lock_failed(2u);
    bm25_stop_if_requested();
    __asm__ volatile("yield");
}

static void p3d_el_spin3(void *u, int expired)
{
    (void)u;
    (void)expired;
    if (g_bm25_ppc.stop)
        bm25_ppc_off();
    __asm__ volatile("yield");
}

uint64_t bm25_a3d_vcall(uint32_t (*fn)(uint32_t, uint32_t, uint32_t), uint32_t a, uint32_t b, uint32_t c);
extern volatile uint32_t g_bm25_a3d_busy;   /* de25_a3d.c */
void bm25_a3d_vstack_check(void);           /* de25_a3d.c: vcall's stack, its foot's canary */

static void p3da_c2_run(uint32_t site)
{
    const uint32_t busy = g_bm25_a3d_busy;
    g_bm25_a3d_busy = 1;
    (void)bm25_a3d_vcall(bm25_p3da_drain2_c, ~0u, site, 0u);
    g_bm25_a3d_busy = busy;
}

static void p3da_start(void)
{
    uint32_t m = 0;
    if (!bm25_bigmig_u32("ppc3d-async", &m))
        m = 0;
    g_bm25_p3d_async = m & BM25_P3DA_MASK_KNOWN;
    struct bm25_p3da_ring *r = &g_bm25_p3da;
    r->head = r->tail = r->bh = 0;
    r->gen = r->off = r->reset = 0;
    r->arm.on = 0;
    r->buf = g_p3da_buf;
    const struct bm25_p3da_st z = { 0 };
    g_bm25_p3dast = z;
    clean_poc((uintptr_t)r, (uintptr_t)r + sizeof(*r));
    if (m & ~BM25_P3DA_MASK_KNOWN)
        kprintf("[PPC3D] async: /bigmig ppc3d-async = 0x%x -- bits 0x%x are not implemented (only bit 0, "
                "DrawArray, is), ignored\n", m, m & ~BM25_P3DA_MASK_KNOWN);
}

static void p3da_line(const char *t)
{
    if (!g_bm25_p3d_async)
        return;
    const struct bm25_p3da_st *s = &g_bm25_p3dast;
    const struct bm25_p3da_ring *r = &g_bm25_p3da;
    uint32_t run = 0, sync = 0;
    for (unsigned k = 0; k < BM25_P3DA_NS; k++)
        run += s->run[k];
    for (unsigned k = 1; k < BM25_P3DA_NR; k++)
        sync += s->sync[k];
    kprintf("[PPC3D] async %slever 0x%x enq %u run %u (c3 call %u kind2 %u notimpl %u tpriv %u prot %u full %u; c2 site "
            "%u) sync %u (notarmed %u target %u untagged %u synchron %u input %u arrays %u span %u split %u size %u full "
            "%u) derr %u lost %u stale %u dropped %u arms %u peak %u maxlen %u waiting %u lockwait %u capbad %u off %u\n",
            t, g_bm25_p3d_async, s->enq, run, s->run[BM25_P3DA_S3_CALL], s->run[BM25_P3DA_S3_KIND2],
            s->run[BM25_P3DA_S3_NOTIMPL], s->run[BM25_P3DA_S3_TPRIV], s->run[BM25_P3DA_S3_PROT],
            s->run[BM25_P3DA_S3_FULL], s->run[BM25_P3DA_S2_SITE],
            sync, s->sync[BM25_P3DA_R_NOTARMED], s->sync[BM25_P3DA_R_TARGET], s->sync[BM25_P3DA_R_UNTAGGED],
            s->sync[BM25_P3DA_R_SYNCHRON], s->sync[BM25_P3DA_R_INPUT], s->sync[BM25_P3DA_R_ARRAYS],
            s->sync[BM25_P3DA_R_SPAN], s->sync[BM25_P3DA_R_SPLIT], s->sync[BM25_P3DA_R_SIZE], s->sync[BM25_P3DA_R_FULL],
            s->derr, s->lost, s->stale, s->dropped, s->arms, s->peak_n, s->peak_len, r->head - r->tail, s->lockwait,
            s->capbad, r->off);
    bm25_a3d_vstack_check();
}

uint32_t bm25_p3d_lock_slow(void)
{
    const uint32_t me = bm25_on_cpu3() ? BM25_ELOCK_CPU3 : BM25_ELOCK_CPU2;
    struct bm25_p3d_lockst *s = &g_bm25_p3d_lockst;
    if (me == BM25_ELOCK_CPU3) {
        if (!bm25_elock_held(&g_bm25_p3d_elock, me))
            s->c3_site_bad++;
        const struct bm25_elock_wait w = { p3d_el_now, p3d_el_spin3, 0 };
        (void)bm25_elock_take(&g_bm25_p3d_elock, me, &w, ~0ull);
        return 1u;
    }
    const int fresh = !bm25_elock_held(&g_bm25_p3d_elock, me);
    const struct bm25_elock_wait w = { p3d_el_now, p3d_el_spin2, 0 };
    const uint64_t waited = bm25_elock_take(&g_bm25_p3d_elock, me, &w, 5u * cntfrq());
    if (fresh) {
        s->c2_takes++;
        if (waited) {
            s->c2_waits++;
            if (waited > s->c2_wait_max)
                s->c2_wait_max = waited;
        }
        if (__builtin_expect(bm25_p3da_pending(&g_bm25_p3da), 0) && !g_bm25_p3da.reset)
            p3da_c2_run(BM25_P3DA_S2_SITE);
    }
    return 1u;
}

void bm25_p3d_unlock_slow(void)
{
    bm25_elock_release(&g_bm25_p3d_elock, bm25_on_cpu3() ? BM25_ELOCK_CPU3 : BM25_ELOCK_CPU2);
}

/* the tick (de25_zz9000.c): one attempt, never nested, never a wait */
int bm25_p3d_tick_try(void)
{
    if (bm25_elock_try(&g_bm25_p3d_elock, BM25_ELOCK_CPU2, 0))
        return 1;
    g_bm25_p3d_lockst.tick_aside++;
    return 0;
}

/* per PPC start (and the self-test's): the lock free, its counters zero (cpu3 is not running) */
static void p3d_lock_reset(void)
{
    g_bm25_p3d_elock.owner = BM25_ELOCK_FREE;
    for (unsigned i = 0; i < 4u; i++)
        g_bm25_p3d_elock.depth[i] = 0;
    const struct bm25_p3d_lockst z = { 0 };
    g_bm25_p3d_lockst = z;
    const struct bm25_p3d_protst zp = { 0 };
    g_bm25_p3d_protst = zp;
    extern uint32_t g_ap_c3_touch, g_ap_c3_done, g_ap_c3_fw, g_ap_retry2, g_ap_retry3;     /* de25_a3d_prot.c */
    g_ap_c3_touch = g_ap_c3_done = g_ap_c3_fw = g_ap_retry2 = g_ap_retry3 = 0;
}

void bm25_p3d_engine_entered(void)
{
    if (g_bm25_ppc_mode && !bm25_elock_held(&g_bm25_p3d_elock, bm25_on_cpu3() ? BM25_ELOCK_CPU3 : BM25_ELOCK_CPU2))
        g_bm25_p3d_lockst.unheld++;
}

static void p3d_lock_line(const char *t)
{
    const struct bm25_p3d_lockst *k = &g_bm25_p3d_lockst;
    kprintf("[PPC3D] lock %scpu3 takes %u hold_max_us %u cpu2 takes %u waited %u wait_max_us %u tick_aside %u "
            "order_bad %u unheld %u c3_site %u owner %u\n", t, k->c3_takes,
            (uint32_t)(k->c3_hold_max * 1000000u / cntfrq()), k->c2_takes, k->c2_waits,
            (uint32_t)(k->c2_wait_max * 1000000u / cntfrq()), k->tick_aside, k->order_bad, k->unheld,
            k->c3_site_bad, g_bm25_p3d_elock.owner);
}

static void p3d_prot_line(const char *t)
{
    extern uint32_t g_ap_c3_touch, g_ap_c3_done, g_ap_c3_fw, g_ap_retry2, g_ap_retry3;
    const struct bm25_p3d_protst *s = &g_bm25_p3d_protst;
    kprintf("[PPC3D] prot %sc3 faults %u served %u touch %u done %u retry %u fw %u notours %u waited %u wait_max_us %u "
            "timeouts %u nested %u c2 retry %u\n", t, s->c3_faults, s->c3_served, g_ap_c3_touch, g_ap_c3_done,
            g_ap_retry3, g_ap_c3_fw, s->c3_notours, s->c3_waited, (uint32_t)(s->c3_wait_max * 1000000u / cntfrq()),
            s->c3_timeouts, s->c3_nested, g_ap_retry2);
}

static uint64_t g_p3d_line_t0;          /* CNTVCT when PPCStart was armed; 0 = no PPC this launch */
static uint32_t g_p3d_line_next;        /* the next line's t, seconds */

static void p3d_lock_line_arm(void)
{
    g_p3d_line_next = BM25_P3D_LINE_S;
    g_p3d_line_t0 = cnt() | 1u;
}

void bm25_p3d_sec_tick(void)
{
    if (!g_p3d_line_t0)
        return;
    const uint32_t st = g_bm25_ppc.state;
    if (st < BM25_PPC_ARMED || st == BM25_PPC_OFF)
        return;
    const uint32_t s = (uint32_t)((cnt() - g_p3d_line_t0) / cntfrq());
    if (s < g_p3d_line_next)
        return;
    g_p3d_line_next = s - s % BM25_P3D_LINE_S + BM25_P3D_LINE_S;
    char t[16], *p = t + sizeof(t);
    *--p = 0;
    *--p = ' ';
    uint32_t v = s;
    do {
        *--p = (char)('0' + v % 10u);
        v /= 10u;
    } while (v);
    *--p = '=';
    *--p = 't';
    p3d_lock_line(p);
    p3d_prot_line(p);
    p3da_line(p);
}

static void p3d_report(void)
{
    const struct bm25_ppc *p = &g_bm25_ppc;
    const uint32_t max_us = (uint32_t)((uint64_t)p->p3d_max_ticks * 1000000u / cntfrq());
    kprintf("[PPC3D] calls %u ping %u refused %u badblock %u badstore %u max_us %u\n", p->p3d_calls, p->p3d_ping,
            p->p3d_refused, p->p3d_badblock, p->p3d_badstore, max_us);
    {
        kprintf("[PPC3D] engine %u cold %u lock_wait_max_us %u nested %u tags %u\n", p->p3d_engine,
                p->p3d_cold, (uint32_t)((uint64_t)p->p3d_grant_max_ticks * 1000000u / cntfrq()), p->p3d_nested,
                p->p3d_tags);
    }
    {
        p3d_lock_line("");                  /* the stop's line: no t= (its format is unchanged) */
        p3d_prot_line("");
        p3da_line("");
    }
    kprintf("[PPC3D] kind1 set %u engine %u notimpl %u cold %u notowned %u ops %u relax %u rewait %u\n", p->p3d_k1_set,
            p->p3d_k1_engine, p->p3d_k1_notimpl, p->p3d_k1_cold, p->p3d_k1_notowned, p->p3d_k1_ops, p->p3d_k1_relax,
            p->p3d_k1_rewait);
    for (unsigned i = 0; i < BM25_P3D_NLVO; i++)
        if (g_bm25_p3d_tab.lvo_calls[i])
            kprintf("[PPC3DLVO] lvo -%u %s calls %u refused %u\n", BM25_P3D_LVO_MIN + 6u * i, bm25_p3d_lvo_name(i),
                    g_bm25_p3d_tab.lvo_calls[i], g_bm25_p3d_tab.lvo_refused[i]);
    for (unsigned i = 0; i < BM25_P3D_NID; i++)
        if (g_bm25_p3d_tab.id_calls[i])
            kprintf("[PPC3DID] id 0x%04x calls %u refused %u\n", BM25_P3D_ID_MIN + i, g_bm25_p3d_tab.id_calls[i],
                    g_bm25_p3d_tab.id_refused[i]);
    for (unsigned i = 0; i < BM25_P3D_NCTX; i++)
        if (g_bm25_p3d_tab.ctx[i].handle)
            kprintf("[PPC3DCTX] slot %u handle %08x calls %u\n", i, g_bm25_p3d_tab.ctx[i].handle,
                    g_bm25_p3d_tab.ctx[i].calls);
}
#endif

void bm25_ppc_stop(void)
{
    const uint32_t st = g_bm25_ppc.state;
    if (st == BM25_PPC_DOWN || st == BM25_PPC_OFF)
        return;
    g_bm25_ppc.stop = 1;
    __asm__ volatile("dsb ish" ::: "memory");
    const uint64_t t0 = cnt(), limit = cntfrq() / 2u;       /* 500 ms */
    int64_t aff;
    do {
        if (g_bm25_ppc.ints)
            g_bm25_ppc.ints[0] = 1u;        /* INT.ARM: every translated inner loop tests INT64 and leaves its unit */
        if (PPCStart.lock)
            spinlock_release(&PPCStart);    /* a PPC still waiting for the 68k's start: let it reach the poll */
        __asm__ volatile("dsb ish; sev" ::: "memory");
    } while ((aff = psci(PSCI_AFF_INFO, g_ppc_mpidr, 0, 0)) != 1 && cnt() - t0 < limit);
    const uint32_t us = (uint32_t)((cnt() - t0) * 1000000u / cntfrq());
    if (aff != 1)
        kprintf("[DE25] PPC: cpu3 did not stop within 500 ms (AFFINITY_INFO %d, state %u, polls %u): it stays ON -- Main "
                "cannot give it back\n", (int)aff, g_bm25_ppc.state, g_bm25_ppc.polls);
    else
        kprintf("[DE25] PPC: cpu3 stopped (AFFINITY_INFO OFF after %u us; state %u, polls %u, decrementer posts %u, "
                "debug-port aborts %u, IRQs %u, unserved %u)\n", us, g_bm25_ppc.state, g_bm25_ppc.polls,
                g_bm25_ppc.decs, g_bm25_ppc.aborts, g_bm25_ppc.irqs, g_bm25_ppc.unserved);
#if BM25_PPC3D
    p3d_report();
#endif
}

__asm__(
    "    .section .text.bm25ppc, \"ax\"\n"
    "    .balign 16\n"
    "    .globl bm25_ppc_c_entry\n"
    "bm25_ppc_c_entry:\n"
    "    msr fpcr, xzr\n"
    "    msr fpsr, xzr\n"
    "    mov x29, xzr\n"
    "    mov x30, xzr\n"
    "    b bm25_ppc_main\n"
    "\n"
    "    .balign 2048\n"
    "    .globl bm25_ppc_vectors\n"
    "bm25_ppc_vectors:\n"
    "    .balign 128\n    b 1f\n"                 /* current EL, SP_EL0: never used */
    "    .balign 128\n    b 1f\n"
    "    .balign 128\n    b 1f\n"
    "    .balign 128\n    b 1f\n"
    "    .balign 128\n    b 2f\n"                 /* current EL, SP_ELx: synchronous */
    "    .balign 128\n    b 3f\n"                 /* IRQ */
    "    .balign 128\n    b 3f\n"                 /* FIQ */
    "    .balign 128\n    b 1f\n"                 /* SError */
    "    .balign 128\n    b 1f\n"                 /* lower EL: there is none */
    "    .balign 128\n    b 1f\n"
    "    .balign 128\n    b 1f\n"
    "    .balign 128\n    b 1f\n"
    "    .balign 128\n    b 1f\n"
    "    .balign 128\n    b 1f\n"
    "    .balign 128\n    b 1f\n"
    "    .balign 128\n    b 1f\n"
    "    .balign 128\n"
    "1:  mrs x0, ESR_EL1\n"
    "    mrs x1, FAR_EL1\n"
    "    mrs x2, ELR_EL1\n"
    "    b bm25_ppc_dead_c\n"
    "2:  sub sp, sp, #672\n"
    "    stp x0, x1, [sp, #0]\n"
    "    stp x2, x3, [sp, #16]\n"
    "    stp x4, x5, [sp, #32]\n"
    "    stp x6, x7, [sp, #48]\n"
    "    stp x8, x9, [sp, #64]\n"
    "    stp x10, x11, [sp, #80]\n"
    "    stp x12, x13, [sp, #96]\n"
    "    stp x14, x15, [sp, #112]\n"
    "    stp x16, x17, [sp, #128]\n"
    "    stp x18, x30, [sp, #144]\n"
    "    add x0, sp, #160\n"
    "    stp q0, q1, [x0, #0]\n"
    "    stp q2, q3, [x0, #32]\n"
    "    stp q4, q5, [x0, #64]\n"
    "    stp q6, q7, [x0, #96]\n"
    "    stp q8, q9, [x0, #128]\n"
    "    stp q10, q11, [x0, #160]\n"
    "    stp q12, q13, [x0, #192]\n"
    "    stp q14, q15, [x0, #224]\n"
    "    stp q16, q17, [x0, #256]\n"
    "    stp q18, q19, [x0, #288]\n"
    "    stp q20, q21, [x0, #320]\n"
    "    stp q22, q23, [x0, #352]\n"
    "    stp q24, q25, [x0, #384]\n"
    "    stp q26, q27, [x0, #416]\n"
    "    stp q28, q29, [x0, #448]\n"
    "    stp q30, q31, [x0, #480]\n"
    "    mrs x0, ESR_EL1\n"
    "    mrs x1, FAR_EL1\n"
    "    mov x2, sp\n"
    "    bl bm25_ppc_sync_c\n"                   /* returns only when served (de25_ppc_poll.c) */
    "    add x0, sp, #160\n"
    "    ldp q0, q1, [x0, #0]\n"
    "    ldp q2, q3, [x0, #32]\n"
    "    ldp q4, q5, [x0, #64]\n"
    "    ldp q6, q7, [x0, #96]\n"
    "    ldp q8, q9, [x0, #128]\n"
    "    ldp q10, q11, [x0, #160]\n"
    "    ldp q12, q13, [x0, #192]\n"
    "    ldp q14, q15, [x0, #224]\n"
    "    ldp q16, q17, [x0, #256]\n"
    "    ldp q18, q19, [x0, #288]\n"
    "    ldp q20, q21, [x0, #320]\n"
    "    ldp q22, q23, [x0, #352]\n"
    "    ldp q24, q25, [x0, #384]\n"
    "    ldp q26, q27, [x0, #416]\n"
    "    ldp q28, q29, [x0, #448]\n"
    "    ldp q30, q31, [x0, #480]\n"
    "    ldp x2, x3, [sp, #16]\n"
    "    ldp x4, x5, [sp, #32]\n"
    "    ldp x6, x7, [sp, #48]\n"
    "    ldp x8, x9, [sp, #64]\n"
    "    ldp x10, x11, [sp, #80]\n"
    "    ldp x12, x13, [sp, #96]\n"
    "    ldp x14, x15, [sp, #112]\n"
    "    ldp x16, x17, [sp, #128]\n"
    "    ldp x18, x30, [sp, #144]\n"
    "    ldp x0, x1, [sp, #0]\n"
    "    add sp, sp, #672\n"
    "    eret\n"
    "3:  stp x0, x1, [sp, #-16]!\n"
    "    mrs x0, SPSR_EL1\n"
    "    orr x0, x0, #0xc0\n"
    "    msr SPSR_EL1, x0\n"
    "    adrp x1, g_bm25_ppc\n"
    "    add x1, x1, :lo12:g_bm25_ppc\n"
    "    ldr w0, [x1, #" BM25_PPC_IRQS_OFF_S "]\n"
    "    add w0, w0, #1\n"
    "    str w0, [x1, #" BM25_PPC_IRQS_OFF_S "]\n"
    "    ldp x0, x1, [sp], #16\n"
    "    eret\n"
    "    .previous\n"
);

#else /* !BM25_PPC: the gate off -- no PPC mode in this image */

int bm25_ppc_mode(void)
{
    return 0;
}

#endif /* BM25_PPC */
