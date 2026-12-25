/*
    Copyright © 2026 Ruben Aparicio (@raparici)

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

/* DE25-Nano: the 3D engine on the other A76 core. */

#include <stdint.h>
#include "bigmig_de25.h"

void kprintf(const char *fmt, ...);
uintptr_t mmu_virt2phys(uintptr_t addr);
void bm25_park(uint32_t kind, uint32_t a, uint32_t b, uint32_t c, uint32_t d);
int bm25_bootarg(const char *token);
uint64_t bm25_a3d_vcall(uint32_t (*fn)(uint32_t, uint32_t, uint32_t), uint32_t a, uint32_t b, uint32_t c);
uint64_t bm25_a3d_oncall_body(uint32_t id, uint32_t d0, uint32_t d1, uint32_t a0, uint32_t a1);
int bm25_a3d_prot_fault(uint64_t esr, uint64_t far, uint64_t elr);
extern char __bootstrap_start[], __bss_start[];
extern char bm25_cpu3_entry[], bm25_cpu3_entry_end[], bm25_cpu3_vectors[];
void bm25_cpu3_c_entry(void);

#define CPU3_MPIDR      0x300u
#define PSCI_CPU_ON     0xC4000003u         /* SMC64 */
#define PSCI_AFF_INFO   0xC4000004u
#define PSCI_CPU_OFF    0x84000002u         /* SMC32 */
#define BM25_CPU3_PARK  0xC3000000u         /* BM25_PK_ASSERT's a when cpu3 failed: | 1 dead, 2 no answer, 3 nested */

#define CPU3_DOWN       0u
#define CPU3_READY      1u
#define CPU3_DEAD       2u
#define CPU3_OFF        3u
#define K_ONCALL        1u
#define K_CALL          2u

struct cpu3_boot
{
    uint64_t sctlr;         /*  0 cpu2's SCTLR_EL1: MMU, caches, endianness, alignment as cpu2 runs them */
    uint64_t tcr;           /*  8 */
    uint64_t mair;          /* 16 */
    uint64_t ttbr0;         /* 24 */
    uint64_t ttbr1;         /* 32 */
    uint64_t vbar;          /* 40 VA: bm25_cpu3_vectors */
    uint64_t sp;            /* 48 VA: the top of g_cpu3_stack */
    uint64_t entry;         /* 56 VA: bm25_cpu3_c_entry */
    uint64_t cntvoff;       /* 64 cpu2's CNTVCT - CNTPCT: one virtual counter on both cores (the display guard's clock) */
};
static struct cpu3_boot g_cpu3_boot __attribute__((aligned(64)));
static uint64_t g_cpu3_stack[65536] __attribute__((aligned(16)));
#define CPU3_CANARY 0xC3C3C3C3DEADC0DEull

/* the mailbox: one request at a time (cpu2 waits for each -- stage B: or only for its release, below) */
static struct
{
    volatile uint32_t req;          /* bumped by cpu2: a request is posted */
    volatile uint32_t done;         /* = req, by cpu3: answered            */
    volatile uint32_t stop;         /* 1: cpu3 leaves (PSCI CPU_OFF)       */
    volatile uint32_t state;        /* CPU3_*                              */
    uint32_t kind, id, d0, d1, a0, a1;
    uint32_t (*fn)(uint32_t, uint32_t, uint32_t);
    uint64_t result;
    uint64_t esr, far, elr;         /* what killed cpu3, if anything did   */
    uint32_t oncalls, calls, holds;
    uint64_t wait_ticks;            /* cpu2's time waiting for cpu3        */
    volatile uint32_t rel;          /* = req, by cpu3: the guest may go on */
    uint32_t async_req;             /* the request posted asynchronously (0: none since the last) */
    uint32_t cur;
    uint64_t rel_result;
    uint32_t asyncs, drains, async_sync;   /* async posts; waits for one; async posts that answered before releasing */
    uint64_t busy_ticks;            /* cpu3's time running requests        */
} g_cpu3 __attribute__((aligned(64)));

volatile uint32_t g_bm25_a3d_async;
extern volatile uint32_t g_bm25_a3d_busy;   /* de25_a3d.c: the engine runs */

uint32_t g_bm25_cpu3_up;
uint32_t g_bm25_seam_shared;
void bm25_seam_share(int on);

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

static uint32_t g_cpu3_mpidr = CPU3_MPIDR;

int bm25_on_cpu3(void)
{
    uint64_t m;
    __asm__ volatile("mrs %0, MPIDR_EL1" : "=r"(m));
    return (m & 0xFFFFu) == g_cpu3_mpidr;
}

#if BM25_PPC3D
void bm25_cpu3_qemu_core(void)
{
    if (bm25_bootarg("bm25_cpu3_qemu"))
        g_cpu3_mpidr = 0x3u;
}
#endif

static void clean_poc(uintptr_t lo, uintptr_t hi)
{
    for (uintptr_t a = lo & ~(uintptr_t)63; a < hi; a += 64)
        __asm__ volatile("dc cvac, %0" :: "r"(a) : "memory");
    __asm__ volatile("dsb sy" ::: "memory");
}

static void __attribute__((noreturn)) cpu3_off(void)
{
    __atomic_store_n(&g_cpu3.state, CPU3_OFF, __ATOMIC_RELEASE);
    __asm__ volatile("dsb ish; sev" ::: "memory");
    psci(PSCI_CPU_OFF, 0, 0, 0);
    for (;;)
        __asm__ volatile("wfe");
}

#if BM25_PPC3D
#include "de25_ppc.h"
#include "de25_p3dlock.h"
void __attribute__((noreturn)) bm25_ppc_off(void);      /* de25_ppc_poll.c: PSCI CPU_OFF from cpu3, the PPC's way out */
#endif

void bm25_cpu3_poll_stop(void)
{
    if (g_cpu3.stop && bm25_on_cpu3())
        cpu3_off();
#if BM25_PPC3D
    if (g_bm25_ppc.stop && bm25_on_cpu3())
        bm25_ppc_off();
#endif
}

void __attribute__((noreturn)) bm25_cpu3_dead_c(uint64_t esr, uint64_t far, uint64_t elr)
{
    g_cpu3.esr = esr;
    g_cpu3.far = far;
    g_cpu3.elr = elr;
    __atomic_store_n(&g_cpu3.state, CPU3_DEAD, __ATOMIC_RELEASE);
    __asm__ volatile("dsb ish; sev" ::: "memory");
    for (;;)
    {
        if (g_cpu3.stop)
            cpu3_off();
        __asm__ volatile("wfe");
    }
}

/* cpu3's synchronous exceptions: 1 = served (the instruction runs again), else dead */
uint64_t bm25_cpu3_sync_c(uint64_t esr, uint64_t far, uint64_t elr)
{
    if ((esr >> 26) == 0x25u && bm25_a3d_prot_fault(esr, far, elr))
    {
        return 1;
    }
    bm25_cpu3_dead_c(esr, far, elr);
}

void __attribute__((noreturn)) bm25_cpu3_main(void)
{
    __asm__ volatile("msr CNTKCTL_EL1, %0; isb" :: "r"((uint64_t)((15u << 4) | (1u << 2))));
    __atomic_store_n(&g_cpu3.state, CPU3_READY, __ATOMIC_RELEASE);
    __asm__ volatile("dsb ish; sev" ::: "memory");
    for (;;)
    {
        uint32_t r;
        while ((r = __atomic_load_n(&g_cpu3.req, __ATOMIC_ACQUIRE)) == g_cpu3.done)
        {
            if (g_cpu3.stop)
                cpu3_off();
            __asm__ volatile("wfe");
        }
        uint64_t res;
        g_cpu3.cur = r;
        if (g_cpu3.kind == K_ONCALL)
        {
            res = bm25_a3d_oncall_body(g_cpu3.id, g_cpu3.d0, g_cpu3.d1, g_cpu3.a0, g_cpu3.a1);
        }
        else
        {
            res = g_cpu3.fn(g_cpu3.d0, g_cpu3.d1, g_cpu3.a0);
        }
        g_cpu3.result = res;
        __atomic_store_n(&g_cpu3.done, r, __ATOMIC_RELEASE);
        __asm__ volatile("dsb ish; sev" ::: "memory");
    }
}

void a3d_plat_mglc_release(uint64_t res)
{
    if (!bm25_on_cpu3() || g_cpu3.cur != g_cpu3.async_req)
        return;
#if BM25_PPC3D
    if (!g_bm25_cpu3_up)
        return;
#endif
    g_cpu3.rel_result = res;
    __atomic_store_n(&g_cpu3.rel, g_cpu3.cur, __ATOMIC_RELEASE);
    __asm__ volatile("dsb ish; sev" ::: "memory");
}

static void __attribute__((noreturn)) cpu3_failed(uint32_t why)
{
    kprintf("[DE25] cpu3 (the 3D engine) %s: state %u, ESR %08x FAR %08x%08x ELR %08x%08x -- parking\n",
            why == 1u ? "died" : why == 2u ? "did not answer for 5 s" : "asked twice at once", g_cpu3.state,
            (uint32_t)g_cpu3.esr, (uint32_t)(g_cpu3.far >> 32), (uint32_t)g_cpu3.far, (uint32_t)(g_cpu3.elr >> 32),
            (uint32_t)g_cpu3.elr);
    bm25_park(BM25_PK_ASSERT, BM25_CPU3_PARK | why, (uint32_t)g_cpu3.esr, (uint32_t)g_cpu3.far, (uint32_t)g_cpu3.elr);
    for (;;)
        __asm__ volatile("wfe");
}

static uint32_t cpu3_wait(uint32_t r, int rel)
{
    const uint64_t t0 = cnt(), limit = 5u * cntfrq();
    uint32_t released = 0;
    while ((int32_t)(__atomic_load_n(&g_cpu3.done, __ATOMIC_ACQUIRE) - r) < 0)
    {
        if (rel && (int32_t)(__atomic_load_n(&g_cpu3.rel, __ATOMIC_ACQUIRE) - r) >= 0)
        {
            released = 1;
            break;
        }
        if (g_cpu3.state == CPU3_DEAD)
            cpu3_failed(1u);
        if (cnt() - t0 > limit)
            cpu3_failed(2u);
        __asm__ volatile("yield");
    }
    return released;
}

int bm25_cpu3_drain(void)
{
    const uint32_t r = g_bm25_a3d_async;
    if (!r || bm25_on_cpu3())
        return 0;
    if ((int32_t)(__atomic_load_n(&g_cpu3.done, __ATOMIC_ACQUIRE) - r) < 0)
    {
        (void)cpu3_wait(r, 0);
    }
    g_bm25_a3d_async = 0;
    return 1;                       /* a request was in flight (the protection's fault entry retries on that) */
}

int bm25_cpu3_async_busy(void)
{
    const uint32_t r = g_bm25_a3d_async;
    if (!r)
        return 0;
    if ((int32_t)(__atomic_load_n(&g_cpu3.done, __ATOMIC_ACQUIRE) - r) >= 0)
    {
        g_bm25_a3d_async = 0;
        return 0;
    }
    return 1;
}

static uint64_t cpu3_post(void)
{
    static volatile uint32_t inflight;
    if (inflight)
        cpu3_failed(3u);
    inflight = 1;
    const uint32_t r = g_cpu3.req + 1u;
    __atomic_store_n(&g_cpu3.req, r, __ATOMIC_RELEASE);
    __asm__ volatile("dsb ish; sev" ::: "memory");
    (void)cpu3_wait(r, 0);
    inflight = 0;
    return g_cpu3.result;
}

uint64_t bm25_cpu3_oncall_async(uint32_t id, uint32_t d0, uint32_t d1, uint32_t a0, uint32_t a1)
{
    bm25_cpu3_drain();
    g_cpu3.kind = K_ONCALL;
    g_cpu3.id = id;
    g_cpu3.d0 = d0;
    g_cpu3.d1 = d1;
    g_cpu3.a0 = a0;
    g_cpu3.a1 = a1;
    const uint32_t r = g_cpu3.req + 1u;
    g_cpu3.async_req = r;
    __atomic_store_n(&g_cpu3.req, r, __ATOMIC_RELEASE);
    __asm__ volatile("dsb ish; sev" ::: "memory");
    if (cpu3_wait(r, 1))
    {
        g_bm25_a3d_async = r;
        return g_cpu3.rel_result;
    }
    return g_cpu3.result;
}

uint64_t bm25_cpu3_oncall(uint32_t id, uint32_t d0, uint32_t d1, uint32_t a0, uint32_t a1)
{
    bm25_cpu3_drain();
    g_cpu3.kind = K_ONCALL;
    g_cpu3.id = id;
    g_cpu3.d0 = d0;
    g_cpu3.d1 = d1;
    g_cpu3.a0 = a0;
    g_cpu3.a1 = a1;
    return cpu3_post();
}

uint64_t bm25_a3d_rcall(uint32_t (*fn)(uint32_t, uint32_t, uint32_t), uint32_t a, uint32_t b, uint32_t c)
{
    if (bm25_on_cpu3())
        return fn(a, b, c);
#if BM25_PPC3D
    if (!g_bm25_cpu3_up) {
        P3D_HOLD();
        return bm25_a3d_vcall(fn, a, b, c);
    }
#else
    if (!g_bm25_cpu3_up)
        return bm25_a3d_vcall(fn, a, b, c);
#endif
    bm25_cpu3_drain();
    g_cpu3.kind = K_CALL;
    g_cpu3.fn = fn;
    g_cpu3.d0 = a;
    g_cpu3.d1 = b;
    g_cpu3.a0 = c;
    return cpu3_post();
}

static uint32_t cpu3_selftest(uint32_t a, uint32_t b, uint32_t c)
{
    (void)c;
    uint64_t m;
    __asm__ volatile("mrs %0, MPIDR_EL1" : "=r"(m));
    return (uint32_t)((m & 0xFFFFu) << 16) | ((a + b) & 0xFFFFu);
}

#ifndef BM25_PPC
#define BM25_PPC 0
#endif
void bm25_cpu3_start(void)
{
#if BM25_PPC
    {
        extern int bm25_ppc_mode(void);
        if (bm25_ppc_mode()) {
#if BM25_PPC3D
            bm25_cpu3_qemu_core();
            for (uint32_t i = 0; i < 16u; i++)
                g_cpu3_stack[i] = CPU3_CANARY;
            kprintf("[DE25] 3D engine: on cpu2 with the M68K -- cpu3 runs the PPC (cpu3-ppc); cpu3 = MPIDR 0x%x\n",
                    g_cpu3_mpidr);
#else
            kprintf("[DE25] 3D engine: on cpu2 with the M68K -- cpu3 runs the PPC (cpu3-ppc)\n");
#endif
            return;
        }
    }
#endif
    {
        extern uint32_t bm25_seam_a3d_cpu2(void);
        if (bm25_seam_a3d_cpu2()) {
            kprintf("[DE25] 3D engine: on cpu2 with the M68K (seam mode: a3d-cpu 2) -- cpu3 not started, no seam lock\n");
            return;
        }
    }
    if (bm25_bootarg("bm25_a3d_cpu2")) {
        kprintf("[DE25] 3D engine: on cpu2 with the M68K (bm25_a3d_cpu2) -- cpu3 not started\n");
        return;
    }
    if (bm25_bootarg("bm25_cpu3_qemu"))
        g_cpu3_mpidr = 0x3u;                /* the host tier's core 3 */
    const int64_t aff = psci(PSCI_AFF_INFO, g_cpu3_mpidr, 0, 0);
    if (aff != 1) {
        kprintf("[DE25] 3D engine: cpu3 is not free (PSCI AFFINITY_INFO %d: %s) -- the engine stays on cpu2\n",
                (int)aff, aff == 0 ? "ON -- Linux still has it, or an earlier instance left it running" :
                aff == 2 ? "ON_PENDING" : "error");
        return;
    }
    struct cpu3_boot *b = &g_cpu3_boot;
    uint64_t v, pct, vct;
    __asm__ volatile("mrs %0, SCTLR_EL1" : "=r"(v)); b->sctlr = v;
    __asm__ volatile("mrs %0, TCR_EL1" : "=r"(v)); b->tcr = v;
    __asm__ volatile("mrs %0, MAIR_EL1" : "=r"(v)); b->mair = v;
    __asm__ volatile("mrs %0, TTBR0_EL1" : "=r"(v)); b->ttbr0 = v;
    __asm__ volatile("mrs %0, TTBR1_EL1" : "=r"(v)); b->ttbr1 = v;
    __asm__ volatile("isb; mrs %0, CNTPCT_EL0; mrs %1, CNTVCT_EL0" : "=r"(pct), "=r"(vct));
    b->cntvoff = vct - pct;
    b->vbar = (uintptr_t)bm25_cpu3_vectors;
    b->sp = (uintptr_t)&g_cpu3_stack[sizeof(g_cpu3_stack) / sizeof(g_cpu3_stack[0])];
    b->entry = (uintptr_t)bm25_cpu3_c_entry;
    for (uint32_t i = 0; i < 16u; i++)
        g_cpu3_stack[i] = CPU3_CANARY;      /* the stack's foot: overwritten = it overflowed (bm25_cpu3_stats says so) */
    g_cpu3.req = g_cpu3.done = 0;
    g_cpu3.stop = 0;
    g_cpu3.state = CPU3_DOWN;
    /* the image (code a relocation copied through cpu2's caches; the entry runs uncached) and the block */
    clean_poc((uintptr_t)__bootstrap_start, (uintptr_t)__bss_start);
    clean_poc((uintptr_t)b, (uintptr_t)b + sizeof(*b));
    clean_poc((uintptr_t)&g_cpu3, (uintptr_t)&g_cpu3 + sizeof(g_cpu3));
    const uintptr_t entry_pa = mmu_virt2phys((uintptr_t)bm25_cpu3_entry);
    const uintptr_t boot_pa = mmu_virt2phys((uintptr_t)b);
    const int64_t rc = psci(PSCI_CPU_ON, g_cpu3_mpidr, entry_pa, boot_pa);
    if (rc != 0) {
        kprintf("[DE25] 3D engine: PSCI CPU_ON(cpu3, %08x%08x) = %d -- the engine stays on cpu2\n",
                (uint32_t)(entry_pa >> 32), (uint32_t)entry_pa, (int)rc);
        return;
    }
    const uint64_t t0 = cnt(), limit = cntfrq() / 5u;      /* 200 ms */
    while (__atomic_load_n(&g_cpu3.state, __ATOMIC_ACQUIRE) == CPU3_DOWN && cnt() - t0 < limit)
        __asm__ volatile("yield");
    const uint32_t st = g_cpu3.state;
    if (st != CPU3_READY) {
        kprintf("[DE25] 3D engine: cpu3 started but %s (state %u, AFFINITY_INFO %d) -- the engine stays on cpu2; "
                "cpu3 is asked to stop\n", st == CPU3_DEAD ? "died on the way" : "never said ready", st,
                (int)psci(PSCI_AFF_INFO, g_cpu3_mpidr, 0, 0));
        g_cpu3.stop = 1;
        __asm__ volatile("dsb ish; sev" ::: "memory");
        return;
    }
    const uint32_t ready_us = (uint32_t)((cnt() - t0) * 1000000u / cntfrq());
    bm25_seam_share(1);
    g_bm25_cpu3_up = 1;
    __asm__ volatile("dsb ish" ::: "memory");
    /* 1000 calls there and back before any guest's: each must come back from cpu3 with its own sum */
    const uint64_t t1 = cnt();
    uint32_t bad = 0, r = 0;
    for (uint32_t i = 0; i < 1000u; i++) {
        r = (uint32_t)bm25_a3d_rcall(cpu3_selftest, i, 7u, 0u);
        if (r != ((g_cpu3_mpidr << 16) | ((i + 7u) & 0xFFFFu)))
            bad++;
    }
    const uint32_t rt_ns = (uint32_t)((cnt() - t1) * 1000000u / cntfrq());
    if (bad) {
        kprintf("[DE25] 3D engine: cpu3's self-test FAILED (%u of 1000 calls wrong, the last answer %08x) -- the engine "
                "stays on cpu2; cpu3 is asked to stop\n", bad, r);
        g_bm25_cpu3_up = 0;
        bm25_seam_share(0);
        g_cpu3.stop = 1;
        __asm__ volatile("dsb ish; sev" ::: "memory");
        return;
    }
    g_cpu3.calls = 0;
    g_cpu3.wait_ticks = 0;
    kprintf("[DE25] 3D engine: on cpu3 (MPIDR 0x%x, entry %08x, ready in %u us, a call there and back %u ns) -- every "
            "ONCALL and engine call posted from cpu2; stage B: MiniGL's plain M2b submits answered at their release, "
            "the replay beside the 68k (bootarg bm25_a3d_sync: all waited for, stage A)\n", g_cpu3_mpidr,
            (uint32_t)entry_pa, ready_us, rt_ns);
}

void bm25_cpu3_stop(void)
{
    if (g_cpu3.state == CPU3_DOWN || g_cpu3.state == CPU3_OFF)
        return;
    g_bm25_cpu3_up = 0;
    g_cpu3.stop = 1;
    __asm__ volatile("dsb ish; sev" ::: "memory");
    const uint64_t t0 = cnt(), limit = cntfrq() / 2u;       /* 500 ms */
    int64_t aff;
    while ((aff = psci(PSCI_AFF_INFO, g_cpu3_mpidr, 0, 0)) != 1 && cnt() - t0 < limit)
        __asm__ volatile("yield");
    if (aff != 1)
        kprintf("[DE25] cpu3 did not stop within 500 ms (AFFINITY_INFO %d, state %u): it stays ON -- Main cannot give "
                "it back; the next launch keeps the engine on cpu2\n", (int)aff, g_cpu3.state);
    else
        bm25_seam_share(0);
    g_bm25_a3d_async = 0;           /* (stage B: a replay in flight goes with the instance) */
}

void bm25_cpu3_stack_check(void)
{
    uint32_t hit = 0;
    for (uint32_t i = 0; i < 16u; i++)
        hit |= g_cpu3_stack[i] != CPU3_CANARY;
#if BM25_PPC3D
    extern int bm25_ppc_mode(void);
    if (hit && (g_bm25_cpu3_up || bm25_ppc_mode()))
#else
    if (hit && g_bm25_cpu3_up)
#endif
        kprintf("[DE25] cpu3's stack OVERFLOWED (its 512 KB foot is written over): the mailbox below it is suspect\n");
}

#if BM25_PPC3D
uint64_t bm25_p3d_ecall(uint64_t (*fn)(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t), uint32_t id, uint32_t d0,
                        uint32_t d1, uint32_t a0, uint32_t a1, uintptr_t stack_top);
__asm__(
    "    .text\n"
    "    .balign 4\n"
    "    .globl bm25_p3d_ecall\n"
    "    .type bm25_p3d_ecall, %function\n"
    "bm25_p3d_ecall:\n"
    "    stp x29, x30, [sp, #-32]!\n"
    "    mov x29, sp\n"
    "    str x19, [sp, #16]\n"
    "    mov x19, sp\n"                          /* the caller's stack, in a register the engine preserves */
    "    mov sp, x6\n"
    "    mrs x10, fpcr\n"
    "    mrs x11, fpsr\n"
    "    stp x10, x11, [sp, #-16]!\n"
    "    msr fpcr, xzr\n"
    "    mov x9, x0\n"
    "    mov w0, w1\n"
    "    mov w1, w2\n"
    "    mov w2, w3\n"
    "    mov w3, w4\n"
    "    mov w4, w5\n"
    "    blr x9\n"
    "    ldp x10, x11, [sp], #16\n"
    "    msr fpcr, x10\n"
    "    msr fpsr, x11\n"
    "    mov sp, x19\n"
    "    ldr x19, [sp, #16]\n"
    "    ldp x29, x30, [sp], #32\n"
    "    ret\n"
    "    .size bm25_p3d_ecall, . - bm25_p3d_ecall\n"
);

/* the engine stack's top (16-aligned: the array is) */
static inline uintptr_t p3d_estack_top(void)
{
    return (uintptr_t)&g_cpu3_stack[sizeof(g_cpu3_stack) / sizeof(g_cpu3_stack[0])];
}

uint64_t bm25_p3d_engine_call(uint32_t id, uint32_t d0, uint32_t d1, uint32_t a0, uint32_t a1)
{
    return bm25_p3d_ecall(bm25_a3d_oncall_body, id, d0, d1, a0, a1, p3d_estack_top());
}

uint64_t bm25_p3d_engine_run(uint64_t (*fn)(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t), uint32_t a, uint32_t b,
                             uint32_t c, uint32_t d, uint32_t e)
{
    return bm25_p3d_ecall(fn, a, b, c, d, e, p3d_estack_top());
}

#endif /* BM25_PPC3D */

__asm__(
    "    .section .text.bm25cpu3, \"ax\"\n"
    "    .balign 64\n"
    "    .globl bm25_cpu3_entry\n"
    "bm25_cpu3_entry:\n"
    "    mov x20, x0\n"
    "    mrs x9, CurrentEL\n"
    "    and x9, x9, #0xc\n"
    "    cmp x9, #8\n"
    "    b.ne 9f\n"
    "    mrs x10, SCTLR_EL2\n"
    "    orr x10, x10, #(1 << 25)\n"            /* EE: EL2's data big-endian before the first load */
    "    msr SCTLR_EL2, x10\n"
    "    isb\n"
    "    mrs x10, MDCR_EL2\n"
    "    orr x10, x10, #0x80\n"
    "    msr MDCR_EL2, x10\n"
    "    mov x10, #3\n"                          /* EL1 reads the physical counter and timer */
    "    msr CNTHCTL_EL2, x10\n"
    "    ldr x10, [x20, #64]\n"
    "    msr CNTVOFF_EL2, x10\n"
    "    mov x10, #0x80000000\n"                 /* EL1 is AArch64 */
    "    msr HCR_EL2, x10\n"
    "    mrs x10, CPTR_EL2\n"                    /* no FP/SIMD trap to EL2: TFP clear, the RES1 bits kept */
    "    bic x10, x10, #(1 << 10)\n"
    "    msr CPTR_EL2, x10\n"
    "    mov x10, #0x00300000\n"                 /* FP/SIMD at EL1 */
    "    msr CPACR_EL1, x10\n"
    "    ldr x10, [x20, #16]\n"
    "    msr MAIR_EL1, x10\n"
    "    ldr x10, [x20, #8]\n"
    "    msr TCR_EL1, x10\n"
    "    ldr x10, [x20, #24]\n"
    "    msr TTBR0_EL1, x10\n"
    "    ldr x10, [x20, #32]\n"
    "    msr TTBR1_EL1, x10\n"
    "    ldr x10, [x20, #40]\n"
    "    msr VBAR_EL1, x10\n"
    "    ldr x10, [x20, #48]\n"
    "    msr SP_EL1, x10\n"
    "    tlbi alle1\n"
    "    dsb nsh\n"
    "    ic iallu\n"
    "    dsb nsh\n"
    "    isb\n"
    "    ldr x10, [x20, #0]\n"
    "    msr SCTLR_EL1, x10\n"
    "    ldr x10, [x20, #56]\n"
    "    msr ELR_EL2, x10\n"
    "    mov x10, #0x3c5\n"                      /* EL1h, DAIF masked */
    "    msr SPSR_EL2, x10\n"
    "    isb\n"
    "    eret\n"
    "9:  wfe\n"
    "    b 9b\n"
    "    .globl bm25_cpu3_entry_end\n"
    "bm25_cpu3_entry_end:\n"
    "\n"
    "    .balign 16\n"
    "    .globl bm25_cpu3_c_entry\n"
    "bm25_cpu3_c_entry:\n"                       /* EL1, MMU on, SP = the stack's top */
    "    msr fpcr, xzr\n"                        /* the engine's rounding: to nearest, no flush, no traps */
    "    msr fpsr, xzr\n"
    "    mov x29, xzr\n"
    "    mov x30, xzr\n"
    "    b bm25_cpu3_main\n"
    "\n"
    "    .balign 2048\n"
    "    .globl bm25_cpu3_vectors\n"
    "bm25_cpu3_vectors:\n"
    "    .balign 128\n    b 1f\n"                 /* current EL, SP_EL0: never used */
    "    .balign 128\n    b 1f\n"
    "    .balign 128\n    b 1f\n"
    "    .balign 128\n    b 1f\n"
    "    .balign 128\n    b 2f\n"                 /* current EL, SP_ELx: synchronous */
    "    .balign 128\n    b 1f\n"                 /* IRQ, FIQ, SError: masked -- never */
    "    .balign 128\n    b 1f\n"
    "    .balign 128\n    b 1f\n"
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
    "    b bm25_cpu3_dead_c\n"
    "2:  sub sp, sp, #256\n"
    "    stp x0, x1, [sp, #0]\n"
    "    stp x2, x3, [sp, #16]\n"
    "    stp x4, x5, [sp, #32]\n"
    "    stp x6, x7, [sp, #48]\n"
    "    stp x8, x9, [sp, #64]\n"
    "    stp x10, x11, [sp, #80]\n"
    "    stp x12, x13, [sp, #96]\n"
    "    stp x14, x15, [sp, #112]\n"
    "    stp x16, x17, [sp, #128]\n"
    "    stp x18, x19, [sp, #144]\n"
    "    stp x29, x30, [sp, #160]\n"
    "    mrs x0, SPSR_EL1\n"
    "    mrs x1, ELR_EL1\n"
    "    stp x0, x1, [sp, #176]\n"
    "    mrs x0, ESR_EL1\n"
    "    mrs x1, FAR_EL1\n"
    "    mrs x2, ELR_EL1\n"
    "    bl bm25_cpu3_sync_c\n"                  /* returns only when served */
    "    ldp x0, x1, [sp, #176]\n"
    "    msr SPSR_EL1, x0\n"
    "    msr ELR_EL1, x1\n"
    "    ldp x0, x1, [sp, #0]\n"
    "    ldp x2, x3, [sp, #16]\n"
    "    ldp x4, x5, [sp, #32]\n"
    "    ldp x6, x7, [sp, #48]\n"
    "    ldp x8, x9, [sp, #64]\n"
    "    ldp x10, x11, [sp, #80]\n"
    "    ldp x12, x13, [sp, #96]\n"
    "    ldp x14, x15, [sp, #112]\n"
    "    ldp x16, x17, [sp, #128]\n"
    "    ldp x18, x19, [sp, #144]\n"
    "    ldp x29, x30, [sp, #160]\n"
    "    add sp, sp, #256\n"
    "    eret\n"
    "    .previous\n"
);
