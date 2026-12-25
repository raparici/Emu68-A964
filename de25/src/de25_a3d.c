/*
    Copyright © 2026 Ruben Aparicio (@raparici)

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

/* DE25-Nano: the 3D engine's board glue (the shared agent3d, Warp3D and MiniGL through ONCALL). */

#include <stdint.h>
#include <stdarg.h>
#include "A64.h"
#include "config.h"
#include "support.h"
#include "mmu.h"
#include "bigmig_de25.h"
#include "../../src/de10nano/agent3d/a3d_agent.h"
#if BM25_PPC3D
#include "de25_ppc3d.h"
#include "de25_p3dlock.h"
#include "de25_ppc.h"
#define BM25_P3DA_ENGINE_SIDE 1
#include "de25_p3dring.h"                   /*   this file); its ring is de25_ppc.c's */
#endif

#define DEV_VA          0xffffffa000000000ULL

volatile uint32_t g_bm25_a3d_busy;      /* the engine runs (de25_zz9000.c's tick leaves the card alone)        */
static uint32_t bm25_a3d_async_on = 1;
uint32_t g_bm25_a3d_up;                 /* ommx2_oncall.c: route ONCALL here                                  */
static uintptr_t a3d_va;                /* the heap's VA (DEV_VA + PA); 0 = no engine                         */
static uint32_t a3d_pa;
static uint32_t bm25_a3d_be = A3D_BE_FABRIC;      /* the DE10's default: FABRIC, SOFT when no GPU answers  */

void a3d_plat_clean(const void *p, uint32_t len)
{
    if (!len)
        return;
    uintptr_t a = (uintptr_t)p & ~(uintptr_t)63, end = (uintptr_t)p + len;
    for (; a < end; a += 64)
        __asm__ volatile("dc civac, %0" :: "r"(a) : "memory");
    __asm__ volatile("dsb sy" ::: "memory");
}

#define A3D_CVA         0xffffffb000000000ULL
static uintptr_t a3d_cva;

const uint8_t *a3d_plat_cached_view(const uint8_t *p, uint32_t len)
{
    const uintptr_t a = (uintptr_t)p;
    if (!a3d_cva || !len || a < a3d_va + A3D_STAGE_BYTES || a - a3d_va >= A3D_HEAP_BYTES ||
        len > A3D_HEAP_BYTES - (a - a3d_va))
        return p;
    const uintptr_t c = a - a3d_va + a3d_cva;
    for (uintptr_t l = c & ~(uintptr_t)63; l < c + len; l += 64)
        __asm__ volatile("dc ivac, %0" :: "r"(l) : "memory");
    __asm__ volatile("dsb sy" ::: "memory");
    return (const uint8_t *)c;
}

void a3d_plat_clean_nc(const void *p, uint32_t len)
{
    uintptr_t a = (uintptr_t)p;
    if (a3d_va && a >= a3d_va + A3D_STAGE_BYTES && a - a3d_va < A3D_HEAP_BYTES && len <= A3D_HEAP_BYTES - (a - a3d_va)) {
        __asm__ volatile("dsb sy" ::: "memory");
        return;
    }
    a3d_plat_clean(p, len);
}

void a3d_plat_log(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vkprintf(fmt, ap);
    va_end(ap);
}

uint32_t a3d_plat_cycles(void)
{
    uint64_t c;
    __asm__ volatile("isb; mrs %0, cntvct_el0" : "=r"(c));
    return (uint32_t)c;
}

uint32_t a3d_plat_prof(void)
{
    return a3d_plat_cycles();
}

uint32_t a3d_plat_cycles_per_ms(void)
{
    uint64_t f;
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(f));
    return (uint32_t)(f / 1000u);
}

#define A3D_GPU_PA      0x42000000u
static volatile uint32_t *gpu_regs;

int a3d_plat_gpu_map(void)
{
    if (!gpu_regs) {
        mmu_map(A3D_GPU_PA, DEV_VA + A3D_GPU_PA, 0x1000, MMU_ACCESS | MMU_ISHARE | MMU_ATTR_DEVICE, 0);
        gpu_regs = (volatile uint32_t *)(DEV_VA + A3D_GPU_PA);
    }
    return 1;
}

uint32_t a3d_plat_gpu_rd(uint32_t off)
{
    return __builtin_bswap32(gpu_regs[(off & 0xFFCu) >> 2]);
}

void a3d_plat_gpu_wr(uint32_t off, uint32_t v)
{
    gpu_regs[(off & 0xFFCu) >> 2] = __builtin_bswap32(v);
    __asm__ volatile("dsb sy" ::: "memory");
}

void a3d_plat_gpu_relax(void)
{
    extern void bm25_cpu3_poll_stop(void);
    bm25_cpu3_poll_stop();
}

int bm25_a3d_prot_set(uint32_t key, uint32_t base, uint32_t lo, uint32_t bytes);
int bm25_a3d_prot_pending(uint32_t key, uint32_t on);
void bm25_a3d_prot_hold(uint32_t on);
uint32_t bm25_a3d_prot_held(void);
void bm25_a3d_prot_reset(void);
_Static_assert(A3D_MAX_CTX * A3D_PROT_SLOTS == 24u, "de25_a3d_prot.c AP_KEYS");

int a3d_plat_prot_set(uint32_t key, uint32_t base, uint32_t lo, uint32_t bytes)
{
    return bm25_a3d_prot_set(key, base, lo, bytes);
}

int a3d_plat_prot_pending(uint32_t key, uint32_t on)
{
    return bm25_a3d_prot_pending(key, on);
}

void a3d_plat_present_begin(void)
{
    extern void zz_blitq_run_ready(void);
    zz_blitq_run_ready();
}

/* the deferred flip's display guard (the DE10's zz9000_display_guard: de25_zz9000.c) */
uint32_t a3d_plat_display_guard(uint32_t lo, uint32_t hi)
{
    extern uint32_t bm25_zz9000_display_guard(uint32_t glo, uint32_t ghi);
    return bm25_zz9000_display_guard(lo, hi);
}

uint32_t bm25_a3d_fence_of_c(uint32_t lo, uint32_t hi, uint32_t unused)
{
    (void)unused;
    return a3d_fence_of(lo, hi);
}

uint32_t bm25_a3d_fence_presented_c(uint32_t fence, uint32_t a, uint32_t b)
{
    (void)a; (void)b;
    return a3d_fence_presented(fence);
}

uint32_t bm25_a3d_fence_try_c(uint32_t fence, uint32_t a, uint32_t b)
{
    (void)a; (void)b;
    return a3d_fence_try(fence);
}

uint32_t bm25_a3d_fence_wait_c(uint32_t fence, uint32_t a, uint32_t b)
{
    (void)a; (void)b;
    a3d_fence_wait(fence);
    return 1;
}

uint32_t bm25_a3d_wb_early(void)
{
    return g_bm25_a3d_up && a3d_wait_mode == A3D_WAIT_AUTO && a3d_prot_enabled;
}

#define A3D_GR_ALL (A3D_GR_READ | A3D_GR_WRITE | A3D_GR_TARGET)

static void bm25_a3d_ranges(void)
{
    extern int bm25_cpuram_span(unsigned i, uint32_t *m68k, uint32_t *bytes, uint32_t *pa);
    extern int bm25_zz9000_vram_span(uint32_t *guest, uint32_t *bytes, uint32_t *phys, uint8_t **host);
    uint32_t g, n, p;
    uint8_t *h;

    a3d_guest_reset();
    for (unsigned i = 0; i < 2; i++)
        if (bm25_cpuram_span(i, &g, &n, &p))
            a3d_guest_add(g, n, (uint8_t *)(uintptr_t)g, p, A3D_GR_ALL);
    if (bm25_zz9000_vram_span(&g, &n, &p, &h))
        a3d_guest_add(g, n, h, p, A3D_GR_ALL);
}

static void bm25_a3d_sync_counters(void)
{
    extern uint32_t g_ap_faults, g_ap_idle, g_ap_shared, g_ap_self, g_ap_stale, g_ap_applies, g_ap_tlball,
        g_ap_tlbpages;
    a3d_cnt.prot_faults = g_ap_faults;
    a3d_cnt.prot_shared = g_ap_shared;
    a3d_cnt.prot_self = g_ap_self;
    a3d_cnt.prot_stale = g_ap_stale;
    a3d_cnt.prot_idle = g_ap_idle;
    a3d_cnt.mmu_applies = g_ap_applies;
    a3d_cnt.tlb_all = g_ap_tlball;
    a3d_cnt.tlb_pages = g_ap_tlbpages;
    {
        extern uint32_t g_ap_qcovers, g_ap_qfaults, g_ap_qrefused, g_ap_qdma;
        extern void zz_blitq_gate_stats(uint32_t out[6]);
        uint32_t g[6];
        a3d_cnt.q_covers = g_ap_qcovers;
        a3d_cnt.q_faults = g_ap_qfaults;
        a3d_cnt.q_dma = g_ap_qdma;
        a3d_cnt.q_refused = g_ap_qrefused;
        zz_blitq_gate_stats(g);             /* cumulative since the card's init (a mode change or a guest reset) */
        a3d_cnt.q_gated = g[0];
        a3d_cnt.q_gate_waits = g[1];
        a3d_cnt.q_gate_blocks = g[2];
        a3d_cnt.q_tmpl = g[5];
    }
}

static uint32_t g_sec_oncalls, g_sec_tail;
static uint32_t g_bm25_a3d_pub, g_act_last;

void bm25_a3d_sec_tick(uint32_t ms)
{
    const uint32_t oc = a3d_cnt.oncalls;
    if (g_bm25_a3d_pub) {
        extern void bm25_health_word(unsigned off, uint32_t v);
        const uint32_t now = ms ? ms : 1u, act = oc + a3d_cnt.fab_kicks;
        bm25_health_word(BM25_H_A3D + 16, now);         /* [4] first: a reader between the two stores sees an older [5] */
        if (act != g_act_last) {
            g_act_last = act;
            bm25_health_word(BM25_H_A3D + 20, now);     /* [5]: it worked this second */
        }
    }
    if (oc == g_sec_oncalls && !g_sec_tail)
        return;
    g_sec_tail = oc != g_sec_oncalls;       /* one more line after the engine went quiet: it closes the window */
    g_sec_oncalls = oc;
    {
        extern uint32_t bm25_zz9000_raster_follow(void);
        (void)bm25_zz9000_raster_follow();  /* the latch's hold follows the raster (the snapshot's seconds, as before) */
    }
}

uint64_t bm25_a3d_oncall_body(uint32_t id, uint32_t d0, uint32_t d1, uint32_t a0, uint32_t a1)
{
    uint32_t regs[4] = { d0, d1, a0, a1 };
    if (id == A3D_HELLO || id == A3D_CTX_CREATE || id == A3D_TARGET)
        bm25_a3d_ranges();
    if (id == A3D_STATS)
        bm25_a3d_sync_counters();
    a3d_oncall(id, regs, 0);
    if (bm25_a3d_prot_held())
        bm25_a3d_prot_hold(0);      /* a fault from firmware code released every page: protected again from here */
    {
        extern void zz_blitq_run_ready(void);
        zz_blitq_run_ready();
    }
    if (id == A3D_STATS) {
        extern void bm25_cpu3_stack_check(void);
        bm25_cpu3_stack_check();
#if BM25_PPC3D
        extern void bm25_a3d_vstack_check(void);
        bm25_a3d_vstack_check();
#endif
    }
    return ((uint64_t)regs[1] << 32) | regs[0];
}

uint64_t bm25_a3d_oncall_c(uint32_t id, uint32_t d0, uint32_t d1, uint32_t a0, uint32_t a1)
{
    extern uint32_t g_bm25_cpu3_up;
    extern uint64_t bm25_cpu3_oncall(uint32_t id, uint32_t d0, uint32_t d1, uint32_t a0, uint32_t a1);
    extern uint64_t bm25_cpu3_oncall_async(uint32_t id, uint32_t d0, uint32_t d1, uint32_t a0, uint32_t a1);
    extern int bm25_cpu3_drain(void);
    g_bm25_a3d_busy = 1;
#if BM25_PPC3D
    const uint32_t p3d_lock = bm25_p3d_lock();
    if (p3d_lock)
        __atomic_store_n(&g_bm25_p3da.gen, g_bm25_p3da.gen + 1u, __ATOMIC_RELEASE);
#endif
    bm25_cpu3_drain();
    uint64_t r;
    if (g_bm25_cpu3_up && bm25_a3d_async_on && id == A3D_MGLC_SUBMIT && (d0 >> 24) == 0u)
    {
        r = bm25_cpu3_oncall_async(id, d0, d1, a0, a1);
    }
    else if (g_bm25_cpu3_up)
        r = bm25_cpu3_oncall(id, d0, d1, a0, a1);
    else {
        r = bm25_a3d_oncall_body(id, d0, d1, a0, a1);
    }
#if BM25_PPC3D
    bm25_p3d_unlock(p3d_lock);
#endif
    g_bm25_a3d_busy = 0;
    return r;
}

uint64_t g_bm25_a3d_vstack[8192] __attribute__((aligned(16)));
#if BM25_PPC3D
#define A3D_VSTACK_CANARY 0xA3D5C0DEDEADC0DEull
static void bm25_a3d_vstack_arm(void)
{
    for (uint32_t i = 0; i < 16u; i++)
        g_bm25_a3d_vstack[i] = A3D_VSTACK_CANARY;
}

void bm25_a3d_vstack_check(void)
{
    uint32_t hit = 0;
    for (uint32_t i = 0; i < 16u; i++)
        hit |= g_bm25_a3d_vstack[i] != A3D_VSTACK_CANARY;
    if (hit)
        kprintf("[DE25] the 3D engine's vcall stack OVERFLOWED (its 64 KB foot at %p is written over): the BSS below it "
                "is suspect\n", (void *)g_bm25_a3d_vstack);
}
#endif
__asm__(
    "    .text\n"
    "    .balign 4\n"
    "    .globl bm25_a3d_vcall\n"
    "    .type bm25_a3d_vcall, %function\n"
    "bm25_a3d_vcall:\n"
    "    stp x29, x30, [sp, #-32]!\n"
    "    mov x29, sp\n"
    "    str x19, [sp, #16]\n"
    "    mov x19, sp\n"
    "    adrp x9, g_bm25_a3d_vstack\n"
    "    add x9, x9, :lo12:g_bm25_a3d_vstack\n"
    "    add x9, x9, #16, lsl #12\n"
    "    sub sp, x9, #288\n"
    "    stp q0, q1, [sp, #0]\n"
    "    stp q2, q3, [sp, #32]\n"
    "    stp q4, q5, [sp, #64]\n"
    "    stp q6, q7, [sp, #96]\n"
    "    stp q8, q9, [sp, #128]\n"
    "    stp q10, q11, [sp, #160]\n"
    "    stp q12, q13, [sp, #192]\n"
    "    stp q14, q15, [sp, #224]\n"
    "    str q30, [sp, #256]\n"
    "    mrs x10, fpcr\n"
    "    mrs x11, fpsr\n"
    "    stp x10, x11, [sp, #272]\n"
    "    msr fpcr, xzr\n"
    "    mov x9, x0\n"
    "    mov w0, w1\n"
    "    mov w1, w2\n"
    "    mov w2, w3\n"
    "    blr x9\n"
    "    ldp x10, x11, [sp, #272]\n"
    "    msr fpcr, x10\n"
    "    msr fpsr, x11\n"
    "    ldp q0, q1, [sp, #0]\n"
    "    ldp q2, q3, [sp, #32]\n"
    "    ldp q4, q5, [sp, #64]\n"
    "    ldp q6, q7, [sp, #96]\n"
    "    ldp q8, q9, [sp, #128]\n"
    "    ldp q10, q11, [sp, #160]\n"
    "    ldp q12, q13, [sp, #192]\n"
    "    ldp q14, q15, [sp, #224]\n"
    "    ldr q30, [sp, #256]\n"
    "    mov sp, x19\n"
    "    ldr x19, [sp, #16]\n"
    "    ldp x29, x30, [sp], #32\n"
    "    ret\n"
    "    .size bm25_a3d_vcall, . - bm25_a3d_vcall\n"
);
uint64_t bm25_a3d_vcall(uint32_t (*fn)(uint32_t, uint32_t, uint32_t), uint32_t a, uint32_t b, uint32_t c);

static uint32_t bm25_a3d_reset_c(uint32_t a, uint32_t b, uint32_t c)
{
    (void)a; (void)b; (void)c;
    a3d_reset_all();
    return 0;
}

void bm25_a3d_guest_reset(void)
{
    if (!g_bm25_a3d_up)
        return;
    extern uint64_t bm25_a3d_rcall(uint32_t (*fn)(uint32_t, uint32_t, uint32_t), uint32_t a, uint32_t b, uint32_t c);
#if BM25_PPC3D
    g_bm25_p3da.reset = 1;
    P3D_HOLD();
    g_bm25_p3dast.dropped += bm25_p3da_discard(&g_bm25_p3da);
    g_bm25_p3da.reset = 0;
#endif
    g_bm25_a3d_busy = 1;
    (void)bm25_a3d_rcall(bm25_a3d_reset_c, 0, 0, 0);
    bm25_a3d_prot_reset();
    a3d_guest_reset();
    g_bm25_a3d_busy = 0;
}

__asm__(
    "    .text\n"
    "    .balign 4\n"
    "    .globl bm25_a3d_tramp\n"
    "    .type bm25_a3d_tramp, %function\n"
    "bm25_a3d_tramp:\n"
    "    stp x29, x30, [sp, #-448]!\n"
    "    mov x29, sp\n"
    "    stp x1, x2, [sp, #16]\n"
    "    stp x3, x4, [sp, #32]\n"
    "    stp x5, x6, [sp, #48]\n"
    "    stp x7, x8, [sp, #64]\n"
    "    stp x9, x10, [sp, #80]\n"
    "    stp x11, x12, [sp, #96]\n"
    "    stp x13, x14, [sp, #112]\n"
    "    stp x15, x16, [sp, #128]\n"
    "    stp x17, x18, [sp, #144]\n"
    "    mrs x9, fpcr\n"
    "    mrs x10, fpsr\n"
    "    stp x9, x10, [sp, #160]\n"
    "    stp q0, q1, [sp, #176]\n"
    "    stp q2, q3, [sp, #208]\n"
    "    stp q4, q5, [sp, #240]\n"
    "    stp q6, q7, [sp, #272]\n"
    "    stp q8, q9, [sp, #304]\n"
    "    stp q10, q11, [sp, #336]\n"
    "    stp q12, q13, [sp, #368]\n"
    "    stp q14, q15, [sp, #400]\n"
    "    str q30, [sp, #432]\n"
    "    msr fpcr, xzr\n"
    "    bl bm25_a3d_oncall_c\n"
    "    ldp q0, q1, [sp, #176]\n"
    "    ldp q2, q3, [sp, #208]\n"
    "    ldp q4, q5, [sp, #240]\n"
    "    ldp q6, q7, [sp, #272]\n"
    "    ldp q8, q9, [sp, #304]\n"
    "    ldp q10, q11, [sp, #336]\n"
    "    ldp q12, q13, [sp, #368]\n"
    "    ldp q14, q15, [sp, #400]\n"
    "    ldr q30, [sp, #432]\n"
    "    ldp x9, x10, [sp, #160]\n"
    "    msr fpcr, x9\n"
    "    msr fpsr, x10\n"
    "    ldp x17, x18, [sp, #144]\n"
    "    ldp x15, x16, [sp, #128]\n"
    "    ldp x13, x14, [sp, #112]\n"
    "    ldp x11, x12, [sp, #96]\n"
    "    ldp x9, x10, [sp, #80]\n"
    "    ldp x7, x8, [sp, #64]\n"
    "    ldp x5, x6, [sp, #48]\n"
    "    ldp x3, x4, [sp, #32]\n"
    "    ldp x1, x2, [sp, #16]\n"
    "    ldp x29, x30, [sp], #448\n"
    "    ret\n"
    "    .size bm25_a3d_tramp, . - bm25_a3d_tramp\n"
);

static void bm25_a3d_publish(void)
{
    extern void bm25_health_word(unsigned off, uint32_t v);
    extern uint32_t g_bm25_cpu3_up;
    const uint32_t caps = 1u | ((a3d_backend_id() & 0xFu) << 4) | (((uint32_t)(A3D_HEAP_BYTES >> 20) & 0xFFu) << 8)
                        | (((uint32_t)A3D_AGENT_VERSION & 0xFFu) << 16);
    const uint32_t mode = (a3d_wait_mode & 0xFFu) | (a3d_prot_enabled ? 0x100u : 0u);
    extern int bm25_bootarg(const char *token);
    const uint32_t de25 = (g_bm25_cpu3_up ? 1u : 0u) | (g_bm25_cpu3_up && bm25_a3d_async_on ? 2u : 0u)
                        | (a3d_pipe_on ? 4u : 0u) | (bm25_bootarg("bm25_a3dflip_beam") ? 8u : 0u);
    bm25_health_word(BM25_H_A3D + 4, caps);
    bm25_health_word(BM25_H_A3D + 8, mode);
    bm25_health_word(BM25_H_A3D + 12, de25);
    bm25_health_word(BM25_H_A3D + 16, 0);
    bm25_health_word(BM25_H_A3D + 20, 0);
    g_act_last = a3d_cnt.oncalls + a3d_cnt.fab_kicks;   /* the init's own calls are not a program's work */
    g_bm25_a3d_pub = 1;
    __asm__ volatile("dsb sy" ::: "memory");
    bm25_health_word(BM25_H_A3D, BM25_A3D_MAGIC);
    kprintf("[DE25] 3D engine status for Main (health +0x%x): caps %08x mode %08x de25 %x -- wait %s, flips %s\n",
            (uint32_t)BM25_H_A3D, caps, mode, de25, a3d_wait_mode == A3D_WAIT_EXACT ? "EXACT" : "AUTO",
            (de25 & 8u) ? "wait for the vertical blank (vsync)" : "A' (vsync off)");
}

void bm25_a3d_init(void)
{
    extern int bm25_bigmig_prop(const char *name, uint32_t *a, uint32_t *b);
    extern int bm25_bootarg(const char *token);
    uint32_t pa, size;

#if BM25_PPC3D
    bm25_a3d_vstack_arm();
#endif
    if (bm25_bootarg("bm25_noa3d")) {
        kprintf("[DE25] 3D engine: left down (bm25_noa3d)\n");
        return;
    }
    if (!bm25_bigmig_prop("a3d", &pa, &size) || !size) {
        kprintf("[DE25] 3D engine: no a3d in the DTB -- down (Warp3D / MiniGL take their 68k paths)\n");
        return;
    }
    if (pa != BM25_A3D_PA || size != BM25_A3D_SIZE) {
        kprintf("[DE25] 3D engine: a3d %08x+%x is not the contract's %08x+%x -- down\n",
                pa, size, (uint32_t)BM25_A3D_PA, (uint32_t)BM25_A3D_SIZE);
        return;
    }
    if (size < A3D_HEAP_BYTES) {
        kprintf("[DE25] 3D engine: the region (%u MB) is smaller than the heap (%u MB) -- down\n",
                size >> 20, (uint32_t)(A3D_HEAP_BYTES >> 20));
        return;
    }
    if (bm25_bootarg("bm25_a3d_soft"))
        bm25_a3d_be = A3D_BE_SOFT;
    else if (bm25_bootarg("bm25_a3d_null"))
        bm25_a3d_be = A3D_BE_NULL;

    /* the DE10's attributes: staging write-back (core #1 only), the list areas and the pool non-cacheable */
    a3d_pa = pa;
    a3d_va = DEV_VA + pa;
    mmu_map(pa, a3d_va, A3D_STAGE_BYTES, MMU_ACCESS | MMU_ISHARE | MMU_ATTR_CACHED, 0);
    mmu_map(pa + A3D_STAGE_BYTES, a3d_va + A3D_STAGE_BYTES, A3D_HEAP_BYTES - A3D_STAGE_BYTES,
            MMU_ACCESS | MMU_ISHARE | MMU_ATTR_UNCACHED, 0);
    mmu_map(pa + A3D_STAGE_BYTES, A3D_CVA + pa + A3D_STAGE_BYTES, A3D_HEAP_BYTES - A3D_STAGE_BYTES,
            MMU_ACCESS | MMU_ISHARE | MMU_ATTR_CACHED, 0);
    a3d_cva = A3D_CVA + pa;
    if (!a3d_heap_init((uint8_t *)a3d_va, pa, A3D_HEAP_BYTES)) {
        kprintf("[DE25] 3D engine: heap init FAILED (%08x at %p) -- down\n", pa, (void *)a3d_va);
        a3d_va = 0;
        return;
    }
    a3d_guest_reset();
#if BM25_PPC3D
    extern int bm25_ppc_mode(void);
    const int ppc_lazy = bm25_ppc_mode() && !bm25_bootarg("bm25_a3d_exact");
    a3d_wait_mode = bm25_p3d_wait_exact(bm25_ppc_mode(), bm25_bootarg("bm25_a3d_exact")) ? A3D_WAIT_EXACT
                                                                                         : A3D_WAIT_AUTO;
#else
    a3d_wait_mode = bm25_bootarg("bm25_a3d_exact") ? A3D_WAIT_EXACT : A3D_WAIT_AUTO;
#endif
    bm25_a3d_async_on = !bm25_bootarg("bm25_a3d_sync");
    a3d_pipe_on = !bm25_bootarg("bm25_a3d_nopipe");
    a3d_pipe_direct = bm25_bootarg("bm25_a3d_nopipe16") ? 0u
                    : bm25_bootarg("bm25_a3d_pipe16all") ? 2u : 1u;
    a3d_fab_c32_off = bm25_bootarg("bm25_a3d_noc32");
    a3d_fab_zskip_off = bm25_bootarg("bm25_a3d_nozskip");
    if (!a3d_init(bm25_a3d_be)) {
        kprintf("[DE25] 3D engine: agent init FAILED -- down\n");
        a3d_va = 0;
        return;
    }
    g_bm25_a3d_up = 1;
    const uint32_t be = a3d_backend_id();
    kprintf("[DE25] 3D engine up: the DE10's agent3d v%u, backend %s%s, heap %u MB at %08x (VA %p), wait %s, frame "
            "pipeline %s, direct targets %s, 32-bit targets %s\n",
            (uint32_t)A3D_AGENT_VERSION, be == A3D_BE_FABRIC ? "FABRIC" : (be == A3D_BE_SOFT ? "SOFT" : "NULL"),
            (a3d_cnt.backend & 0x100u) ? " (FABRIC asked: no GPU answered at 0x42000000)" : "",
            (uint32_t)(A3D_HEAP_BYTES >> 20), pa, (void *)a3d_va,
#if BM25_PPC3D
            ppc_lazy ? "AUTO (lazy, page protection; PPC mode: cpu3 serves the PPC's faults)" :
#endif
            a3d_wait_mode == A3D_WAIT_AUTO ? "AUTO (lazy, page protection)" :
            "EXACT (bm25_a3d_exact)",
            a3d_pipe_on ? "ON" : "off",
            !a3d_pipe_on || !a3d_pipe_direct ? "in place (the guard)"
                : (a3d_pipe_direct == 1u ? "pipelined when GPU-bound" : "pipelined always"),
            (be == A3D_BE_FABRIC && a3d_fab_c32()) ? "IN PLACE (the GPU's C32)"
            : a3d_fab_c32_off ? "private + present (bm25_a3d_noc32)" : "private + present (no C32 in the GPU)");
    {
        extern void bm25_cpu3_start(void);
        bm25_cpu3_start();
    }
    bm25_a3d_publish();
}

#if BM25_PPC3D
#include "de25_ppc3d_disp.h"
int bm25_p3d_ctx_owned(uint32_t gctx, uint32_t gpriv, uint32_t handle)
{
    const uint32_t slot = (handle & 0xFFu) - 1u;
    if (!handle || slot >= A3D_MAX_CTX)
        return 0;
    const a3d_ctx *c = &a3d_ctxs[slot];
    return bm25_p3d_owner_match(c->used, c->gen, c->gctx, c->gpriv, gctx, gpriv, handle);
}

static volatile uint8_t *p3da_at(void *u, uint32_t g)
{
    (void)u;
    return (volatile uint8_t *)(uintptr_t)g;    /* the guest's Fast RAM, 1:1 on both cores (the engine's ranges too) */
}

static int32_t p3da_run(void *u, const struct bm25_p3da_ent *e, int *lost)
{
    (void)u;
    return bm25_p3da_eng_draw(e, bm25_a3d_oncall_body, lost);
}

static uint64_t p3da_now(void *u)
{
    (void)u;
    uint64_t t;
    __asm__ volatile("isb; mrs %0, CNTVCT_EL0" : "=r"(t));
    return t;
}

static uint32_t p3da_drain(uint32_t max, uint32_t site, uint32_t budget_us)
{
    struct bm25_p3da_ring *r = &g_bm25_p3da;
    struct bm25_p3da_st *s = &g_bm25_p3dast;
    if (!bm25_p3da_pending(r) || r->reset)
        return 0;
    a3d_grange saved[A3D_GR_MAX];
    uint32_t n = 0;
    if (!bm25_p3da_eng_open(r, saved, &n)) {
        const uint32_t k = bm25_p3da_discard(r);
        s->dropped += k;
        if (!r->off) {
            r->off = 1;
            kprintf("[PPC3D] async: the shadow range %08x+%x cannot join the engine's guest ranges (%u there): %u "
                    "deferred DrawArrays DROPPED, the lever OFF for the rest of this launch\n", BM25_P3DA_KEY,
                    BM25_P3DA_BYTES, n, k);
        }
        return 0;
    }
    uint64_t f;
    __asm__ volatile("mrs %0, CNTFRQ_EL0" : "=r"(f));
    const struct bm25_p3da_ops o = { p3da_at, p3da_run, p3da_now, 0 };
    struct bm25_p3da_res res = { 0 };
    const uint32_t k = bm25_p3da_drain(r, max, budget_us ? f / 1000000u * budget_us : 0u, &o, &res);
    bm25_p3da_eng_close(saved, n);
    s->run[site < BM25_P3DA_NS ? site : BM25_P3DA_S2_SITE] += k;
    s->derr += res.failed;
    s->lost += res.lost;
    s->stale += res.stale;
    if ((res.failed || res.lost || res.stale) && !r->off) {
        r->off = 1;
        kprintf("[PPC3D] async: a deferred DrawArray %s (context %08x, d0 %d; %u failed, %u lost, %u stale in this "
                "drain) -- the PPC was answered W3D_SUCCESS: the lever is OFF for the rest of this launch\n",
                res.failed ? "FAILED" : res.lost ? "found its context gone" : "raced a 68k ONCALL (stale generation)",
                res.err_ctx, (int)res.err, res.failed, res.lost, res.stale);
    }
    return k;
}

uint32_t bm25_p3da_drain2_c(uint32_t max, uint32_t site, uint32_t budget_us)
{
    return p3da_drain(max, site, budget_us);
}

uint64_t bm25_p3da_drain3_c(uint32_t max, uint32_t site, uint32_t budget_us, uint32_t unused1, uint32_t unused2)
{
    (void)unused1;
    (void)unused2;
    return p3da_drain(max, site, budget_us);
}
#endif
