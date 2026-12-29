/*
    Copyright © 2026 Ruben Aparicio (@raparici)

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

/* DE25-Nano: what runs on cpu3 with the PowerPC's registers live. */

#include <stdint.h>
#include <stdbool.h>
#include <assert.h>
#include "globals.h"
#include "de25_ppc.h"
#include "de25_ppcabort.h"
#include "de25_ppcmsg.h"
#include "de25_ppcrst.h"
#include "de25_ppcdiag.h"
#if BM25_PPC3D
#include "de25_ppc3d.h"
#include "de25_ppc3d_disp.h"
#include "de25_p3dring.h"
#endif

#ifndef BM25_PPC
#define BM25_PPC 0
#endif
#define BM25_PPCHB 0

#if BM25_PPC

void kprintf(const char *fmt, ...);
void SYSHandler(uint32_t vector, uint64_t *ctx);

#define INT_ARM     0u                      /* struct PPCState's INT bytes (a64/include/PPC.h), by address */
#define INT_DEC     4u

void __attribute__((noreturn)) bm25_ppc_off(void)
{
    __asm__ volatile("msr daifset, #0xf" ::: "memory");
#if BM25_PPC3D
    bm25_elock_drop(&g_bm25_p3d_elock, 3u);
#endif
    __asm__ volatile("msr CNTP_CTL_EL0, xzr; isb" ::: "memory");
    __atomic_store_n(&g_bm25_ppc.state, BM25_PPC_OFF, __ATOMIC_RELEASE);
    __asm__ volatile("dsb ish; sev" ::: "memory");
    register uint64_t x0 __asm__("x0") = 0x84000002u;                /* PSCI CPU_OFF (SMC32) */
    __asm__ volatile("smc #0" : "+r"(x0) :: "memory");
    for (;;)
        __asm__ volatile("wfe");
}

extern struct bm25_ppc_rst g_bm25_ppc_rst;
void __attribute__((noreturn)) bm25_ppc_restart3(uint32_t pc, uint32_t msr);       /* below */

static void __attribute__((noreturn, noinline, cold)) ppc_poll_leave(volatile uint64_t *ints)
{
    if (g_bm25_ppc.stop)
        bm25_ppc_off();
    uint32_t pc;
    __asm__ volatile("mov %w0, w18" : "=r"(pc));
    bm25_ppc_restart3(pc, *(volatile uint32_t *)((uintptr_t)ints + 16u));      /* MSR, after INT64 and JIT_EPOCH */
}

void ppc_platform_poll(volatile uint64_t *ints)
{
    struct bm25_ppc *p = &g_bm25_ppc;
    p->polls++;
    if (__builtin_expect(p->ints == 0, 0)) {
        p->ints = (volatile uint8_t *)ints;
        p->state = BM25_PPC_RUNNING;
    }
    if (p->poll_timer) {
        uint64_t c;
        __asm__ volatile("mrs %0, CNTP_CTL_EL0" : "=r"(c));
        if ((c & 7u) == 5u) {
            __asm__ volatile("msr CNTP_CTL_EL0, %0; isb" :: "r"((uint64_t)3u) : "memory");
            ((volatile uint8_t *)ints)[INT_DEC] = 1u;
            p->decs++;
        }
    }
    if (__builtin_expect(p->stop != 0 || bm25_ppc_rst_asked(&g_bm25_ppc_rst), 0))
        ppc_poll_leave(ints);
}

#include "de25_ppcbus.h"

static void __attribute__((noreturn)) ppc_unserved(uint64_t esr, uint64_t far, uint64_t elr, const char *what)
{
    struct bm25_ppc *p = &g_bm25_ppc;
    if (!p->unserved++) {
        p->esr = esr;
        p->far = far;
        p->elr = elr;
        __atomic_store_n(&p->state, BM25_PPC_DEAD, __ATOMIC_RELEASE);
        __asm__ volatile("dsb ish; sev" ::: "memory");
        kprintf("[DE25] PPC: cpu3 took %s it does not serve (ESR %08x FAR %08x%08x ELR %08x%08x): the PPC stops here, "
                "cpu3 waits for the launcher's stop\n", what, (uint32_t)esr, (uint32_t)(far >> 32), (uint32_t)far,
                (uint32_t)(elr >> 32), (uint32_t)elr);
        bm25_ppc_fault_report(esr, far, elr);
    }
    for (;;) {
        if (p->stop)
            bm25_ppc_off();
        __asm__ volatile("wfe");
    }
}

void __attribute__((noreturn)) bm25_ppc_dead_c(uint64_t esr, uint64_t far, uint64_t elr)
{
    ppc_unserved(esr, far, elr, "an exception (SError, or from SP_EL0)");
}

static uint64_t store_value(const uint64_t *frame, unsigned rt)
{
    uint64_t v = 0;
    switch (rt) {
    case 19: __asm__ volatile("mov %0, x19" : "=r"(v)); break;
    case 20: __asm__ volatile("mov %0, x20" : "=r"(v)); break;
    case 21: __asm__ volatile("mov %0, x21" : "=r"(v)); break;
    case 22: __asm__ volatile("mov %0, x22" : "=r"(v)); break;
    case 23: __asm__ volatile("mov %0, x23" : "=r"(v)); break;
    case 24: __asm__ volatile("mov %0, x24" : "=r"(v)); break;
    case 25: __asm__ volatile("mov %0, x25" : "=r"(v)); break;
    case 26: __asm__ volatile("mov %0, x26" : "=r"(v)); break;
    case 27: __asm__ volatile("mov %0, x27" : "=r"(v)); break;
    case 28: __asm__ volatile("mov %0, x28" : "=r"(v)); break;
    case 29: __asm__ volatile("mov %0, x29" : "=r"(v)); break;
    case 30: v = frame[19]; break;
    case 31: v = 0; break;
    default: v = frame[rt]; break;
    }
    return v;
}

static struct bm25_ppc_msg g_ppc_msg;

static int ppc_msg_print(uint64_t value)
{
    uint64_t now, frq;
    uint32_t report;
    __asm__ volatile("mrs %0, CNTPCT_EL0; mrs %1, CNTFRQ_EL0" : "=r"(now), "=r"(frq));
    const int print = bm25_ppc_msg_step(&g_ppc_msg, (const char *)(uintptr_t)(uint32_t)value, now, 10u * frq, &report);
    if (report)
        kprintf("[DE25] PPC: the putmsg line above repeated %u more times\n", report);
    if (!print)
        g_bm25_ppc.msg_dup++;
    return print;
}

#if BM25_PPC3D
extern uint32_t g_bm25_a3d_up __attribute__((weak));       /* de25_a3d.c: the engine is up (absent: never) */
int bm25_cpuram_span(unsigned i, uint32_t *m68k, uint32_t *bytes, uint32_t *pa);
struct bm25_p3d_tab g_bm25_p3d_tab;
uint64_t bm25_p3d_engine_entry(uint32_t id, uint32_t d0, uint32_t d1, uint32_t a0, uint32_t a1);
void bm25_p3d_tag_call(uint32_t id, uint32_t a0, const struct bm25_p3d_span *sp, unsigned n);

static uint64_t p3d_el3_now(void *u)
{
    (void)u;
    uint64_t t;
    __asm__ volatile("isb; mrs %0, CNTPCT_EL0" : "=r"(t));
    return t;
}

static void p3d_el3_spin(void *u, int expired)
{
    (void)u;
    (void)expired;
    if (g_bm25_ppc.stop)
        bm25_ppc_off();
    __asm__ volatile("yield");
}

static uint64_t g_p3d_held_t0;              /* cpu3: when it took the lock (its longest hold, de25_ppc.c's report) */

static int p3d_lock3(uint64_t *waited)
{
    uint64_t f;
    __asm__ volatile("mrs %0, CNTFRQ_EL0" : "=r"(f));
    const struct bm25_elock_wait w = { p3d_el3_now, p3d_el3_spin, 0 };
    const int got = bm25_elock_take_bounded(&g_bm25_p3d_elock, BM25_ELOCK_CPU3, &w, f / 1000u * BM25_P3D_LOCK_MS, waited);
    if (!got)
        return 0;
    g_bm25_p3d_lockst.c3_takes++;
    g_p3d_held_t0 = p3d_el3_now(0);
    return 1;
}

static void p3d_unlock3(void)
{
    const uint64_t held = p3d_el3_now(0) - g_p3d_held_t0;
    if (held > g_bm25_p3d_lockst.c3_hold_max)
        g_bm25_p3d_lockst.c3_hold_max = held;
    bm25_elock_release(&g_bm25_p3d_elock, BM25_ELOCK_CPU3);
}

int bm25_p3d_ctx_owned(uint32_t gctx, uint32_t gpriv, uint32_t handle);    /* de25_a3d.c */

static volatile uint8_t *p3d_k1_at(void *u, uint32_t g)
{
    (void)u;
    return (volatile uint8_t *)(uintptr_t)g;    /* the guest's 4 GB are mapped 1:1 on cpu3 (cpu2's tables) */
}

static uint64_t p3d_k1_engine(void *u, uint32_t id, uint32_t d0, uint32_t d1, uint32_t a0, uint32_t a1)
{
    (void)u;
    g_bm25_ppc.p3d_k1_ops++;
    return bm25_p3d_engine_entry(id, d0, d1, a0, a1);
}

uint32_t bm25_tick_count(void);             /* de25_irq.c: cpu2's 5 kHz tick count */
#define BM25_P3D_RELAX_US   1000u           /* the relax's bound for "cpu2 ran a tick" (5 ticks at 5 kHz) */

static void p3d_k1_relax(void *u)
{
    (void)u;
    uint64_t waited, f;
    p3d_unlock3();                          /* bigmigW3D's WaitTOF: the engine and the card are cpu2's for a while */
    g_bm25_ppc.p3d_k1_relax++;
    __asm__ volatile("mrs %0, CNTFRQ_EL0" : "=r"(f));
    const uint32_t tick0 = bm25_tick_count();
    const uint64_t t0 = p3d_el3_now(0), limit = f / 1000000u * BM25_P3D_RELAX_US;
    while (bm25_tick_count() == tick0 && p3d_el3_now(0) - t0 < limit)
        p3d_el3_spin(0, 0);
    while (!p3d_lock3(&waited))             /* the call is under way: it waits for the lock again (a stop leaves) */
        g_bm25_ppc.p3d_k1_rewait++;
}

extern volatile uint32_t g_bm25_p3d_in_engine;
uint64_t bm25_p3d_engine_run(uint64_t (*fn)(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t), uint32_t a, uint32_t b,
                             uint32_t c, uint32_t d, uint32_t e);   /* de25_a3d_cpu3.c */

static void p3da_drain3(uint32_t site)
{
    if (__builtin_expect(!bm25_p3da_pending(&g_bm25_p3da), 1))
        return;
    uint64_t elr, spsr;
    __asm__ volatile("mrs %0, ELR_EL1; mrs %1, SPSR_EL1" : "=r"(elr), "=r"(spsr));
    g_bm25_p3d_in_engine = 1;
    (void)bm25_p3d_engine_run(bm25_p3da_drain3_c, ~0u, site, 0, 0, 0);
    g_bm25_p3d_in_engine = 0;
    __asm__ volatile("msr ELR_EL1, %0; msr SPSR_EL1, %1" :: "r"(elr), "r"(spsr) : "memory");
}

/* from a call that holds no lock: the lock (waited for as long as it takes), the drain, the lock back */
static void p3da_drain3_take(uint32_t site)
{
    if (__builtin_expect(!bm25_p3da_pending(&g_bm25_p3da), 1))
        return;
    uint64_t waited;
    while (!p3d_lock3(&waited))
        g_bm25_p3dast.lockwait++;
    p3da_drain3(site);
    p3d_unlock3();
}

static uint32_t p3da_enqueue(const uint32_t *a, const struct bm25_p3d_dx *dx, uint32_t *r0)
{
    struct bm25_p3da_ring *r = &g_bm25_p3da;
    struct bm25_p3da_st *s = &g_bm25_p3dast;
    uint32_t priv = 0;
    if (!bm25_p3d_k1_ctx(dx, a[0], &priv))
        return BM25_P3DA_R_NOTARMED;        /* (never: the class ENGINE checked it) */
    const uint32_t h = bm25_p3d_ld(p3d_k1_at(0, priv), A3D_P_HANDLE), slot = (h & 0xFFu) - 1u;
    const uint32_t tagged = slot < BM25_P3D_NCTX ? g_bm25_p3d_tab.ctx[slot].handle : 0u;
    struct bm25_p3da_plan pl;
    struct bm25_p3da_arr ar;
    uint32_t off = 0;
    const uint32_t gen = __atomic_load_n(&r->gen, __ATOMIC_ACQUIRE);
    const uint32_t why = bm25_p3da_check(r, dx, a, priv, h, tagged, gen, &pl, &ar, &off);
    if (why != BM25_P3DA_GO)
        return why;
    struct bm25_p3da_cap cap = { r, &pl, &ar, dx, off, a[0], priv, h, gen, 0, 0 };
    struct bm25_p3d_dx dc = *dx;
    dc.op = bm25_p3da_capture;
    dc.u = &cap;
    if (bm25_p3d_k1(BM25_P3DA_IDX, a, &dc, 1, 1, r0) != BM25_P3D_K1_ENGINE || !cap.done || cap.bad) {
        s->capbad++;
        return BM25_P3DA_R_NOTARMED;
    }
    bm25_p3da_publish(r);
    (void)bm25_p3d_tag(g_bm25_p3d_tab.ctx, h);
    s->enq++;
    const uint32_t q = r->head - __atomic_load_n(&r->tail, __ATOMIC_RELAXED);
    if (q > s->peak_n)
        s->peak_n = q;
    if (pl.len > s->peak_len)
        s->peak_len = pl.len;
    return BM25_P3DA_GO;
}

/* a kind 1 call: the status, r0 in *r0 */
static uint32_t p3d_k1_call(const volatile uint8_t *b, unsigned i, const struct bm25_p3d_span *sp, unsigned n, int up,
                            uint32_t *r0)
{
    struct bm25_ppc *p = &g_bm25_ppc;
    uint32_t a[7];
    for (unsigned k = 0; k < 7u; k++)
        a[k] = bm25_p3d_ld(b, BM25_P3D_O_R3 + 4u + 4u * k);           /* r4..r10 */
    const struct bm25_p3d_dx dx = {
        .sp = sp, .nsp = n, .at = p3d_k1_at, .op = p3d_k1_engine, .relax = p3d_k1_relax, .u = 0,
        .agent_version = 4u,
    };
    int cls = bm25_p3d_k1(i, a, &dx, 0, 0, r0);
    uint32_t p3da_site = BM25_P3DA_S3_CALL;
    if (i == BM25_P3DA_IDX && cls == BM25_P3D_K1_ENGINE && up && (g_bm25_p3d_async & BM25_P3DA_MASK_DRAWARRAY) &&
        !g_bm25_p3da.off) {
        const uint32_t why = p3da_enqueue(a, &dx, r0);
        if (why == BM25_P3DA_GO)
            return BM25_P3D_S_OK;
        g_bm25_p3dast.sync[why]++;
        if (why == BM25_P3DA_R_FULL)
            p3da_site = BM25_P3DA_S3_FULL;
    }
    if (cls == BM25_P3D_K1_SET) {
        if (bm25_p3da_drains_before(i))
            p3da_drain3_take(BM25_P3DA_S3_TPRIV);   /*  */
        cls = bm25_p3d_k1(i, a, &dx, 1, 0, r0);
        if (cls == BM25_P3D_K1_SET) {
            p->p3d_k1_set++;
            return BM25_P3D_S_OK;
        }
    } else if (cls == BM25_P3D_K1_ENGINE && up) {
        uint64_t waited;
        const int got = p3d_lock3(&waited);
        if (waited > p->p3d_grant_max_ticks)
            p->p3d_grant_max_ticks = (uint32_t)waited;
        if (!got) {
            p->p3d_k1_cold++;
            bm25_p3da_disarm(&g_bm25_p3da.arm);
            return BM25_P3D_S_COLD;         /* the lock not free in time: B's stub forwards this call through Run68K */
        }
        p3da_drain3(p3da_site);             /*  */
        const uint32_t ctx = a[0];
        uint32_t priv = 0, h = 0;
        if (bm25_p3d_k1_ctx(&dx, ctx, &priv))
            h = bm25_p3d_ld(p3d_k1_at(0, priv), A3D_P_HANDLE);
        if (h && bm25_p3d_ctx_owned(ctx, priv, h)) {
            cls = bm25_p3d_k1(i, a, &dx, 1, 1, r0);
            if (bm25_p3d_tag(g_bm25_p3d_tab.ctx, h) == 1) {
                p->p3d_tags++;
                kprintf("[PPC3D] context %08x (slot %u, handle %08x) is PPC-driven from here (first port call: lvo -%u "
                        "%s)\n", ctx, (h & 0xFFu) - 1u, h, BM25_P3D_LVO_MIN + 6u * i, bm25_p3d_lvo_name(i));
            }
        } else {
            cls = BM25_P3D_K1_NOTIMPL;
            p->p3d_k1_notowned++;
        }
        /*  */
        if (i == BM25_P3DA_IDX && cls == BM25_P3D_K1_ENGINE && *r0 == (uint32_t)W3D_SUCCESS && g_bm25_p3d_async) {
            uint32_t tw[BM25_P3DA_TW];
            bm25_p3da_tw_read(&dx, priv, tw);
            bm25_p3da_arm(&g_bm25_p3da.arm, ctx, priv, h, __atomic_load_n(&g_bm25_p3da.gen, __ATOMIC_ACQUIRE), tw);
            g_bm25_p3dast.arms++;
        } else {
            bm25_p3da_disarm(&g_bm25_p3da.arm);
        }
        p3d_unlock3();
        if (cls == BM25_P3D_K1_ENGINE) {
            p->p3d_k1_engine++;
            return BM25_P3D_S_OK;
        }
    }
    /*  */
    p3da_drain3_take(BM25_P3DA_S3_NOTIMPL);
    bm25_p3da_disarm(&g_bm25_p3da.arm);
    p->p3d_k1_notimpl++;
    return BM25_P3D_S_NOTIMPL;
}

static void p3d_call(uint64_t value)
{
    struct bm25_ppc *p = &g_bm25_ppc;
    uint64_t t0, t1;
    __asm__ volatile("isb; mrs %0, CNTPCT_EL0" : "=r"(t0));
    const uint32_t blk = (uint32_t)value;
    struct bm25_p3d_span sp[2];
    for (unsigned i = 0; i < 2u; i++) {
        uint32_t m = 0, n = 0, pa = 0;
        if (!bm25_cpuram_span(i, &m, &n, &pa))
            m = n = 0;
        sp[i].base = m;
        sp[i].bytes = n;
    }
    p->p3d_calls++;
    uint32_t st = BM25_P3D_S_NONE, kind = 0, code = 0;
    if (!bm25_p3d_block_ok(blk, sp, 2u)) {
        p->p3d_badblock++;
    } else {
        const int up = &g_bm25_a3d_up != 0 && g_bm25_a3d_up != 0;
        const struct bm25_p3d_env e = {
            .engine_up = up,
            .stopping = p->stop != 0,
            .caps = bm25_p3d_caps(up, BM25_P3D_FEATURES, 1u /* A3D_ABI_VERSION */, 4u /* A3D_AGENT_VERSION */),
            .kind2 = 1,
        };
        volatile uint8_t *b = (volatile uint8_t *)(uintptr_t)blk;
        st = bm25_p3d_serve_x(b, &e, &kind, &code);
        if (st == BM25_P3D_D_LVO) {
            uint32_t r0 = 0;
            st = p3d_k1_call(b, (unsigned)bm25_p3d_index(kind, code), sp, 2u, up, &r0);
            bm25_p3d_finish(b, st, r0, 0);
        } else if (st == BM25_P3D_D_ENGINE) {
            const struct bm25_p3d_k2 a = bm25_p3d_k2_args(b);
            uint64_t waited, r = 0;
            bm25_p3da_disarm(&g_bm25_p3da.arm);
            if (p3d_lock3(&waited)) {
                p3da_drain3(BM25_P3DA_S3_KIND2);    /*  */
                r = bm25_p3d_engine_entry(code, a.d0, a.d1, a.a0, a.a1);
                bm25_p3d_tag_call(code, a.a0, sp, 2u);
                p3d_unlock3();
                st = BM25_P3D_S_OK;
                p->p3d_engine++;
            } else {
                st = BM25_P3D_S_COLD;       /* the lock not free in time: B's stub forwards this call through Run68K */
                p->p3d_cold++;
            }
            if (waited > p->p3d_grant_max_ticks)
                p->p3d_grant_max_ticks = (uint32_t)waited;
            bm25_p3d_finish(b, st, (uint32_t)r, (uint32_t)(r >> 32));
        }
        if (st != BM25_P3D_S_OK)
            p->p3d_refused++;
        else if (kind == BM25_P3D_K_PORT)
            p->p3d_ping++;
        const int i = bm25_p3d_index(kind, code);
        if (i >= 0 && kind == BM25_P3D_K_LVO) {
            g_bm25_p3d_tab.lvo_calls[i]++;
            if (st != BM25_P3D_S_OK)
                g_bm25_p3d_tab.lvo_refused[i]++;
        } else if (i >= 0 && kind == BM25_P3D_K_ID) {
            g_bm25_p3d_tab.id_calls[i]++;
            if (st != BM25_P3D_S_OK)
                g_bm25_p3d_tab.id_refused[i]++;
        }
    }
    __asm__ volatile("isb; mrs %0, CNTPCT_EL0" : "=r"(t1));
    if (t1 - t0 > p->p3d_max_ticks)
        p->p3d_max_ticks = (uint32_t)(t1 - t0);
    if (!p->p3d_first) {
        p->p3d_first = 1;
        kprintf("[PPC3D] first call: kind %u code %u block %08x status %08x\n", kind, code, blk, st);
    }
}

uint64_t bm25_p3d_engine_call(uint32_t id, uint32_t d0, uint32_t d1, uint32_t a0, uint32_t a1);
int bm25_a3d_prot_fault(uint64_t esr, uint64_t far, uint64_t elr);
volatile uint32_t g_bm25_p3d_in_engine;     /* (the nested entry asks) */

uint64_t bm25_p3d_engine_entry(uint32_t id, uint32_t d0, uint32_t d1, uint32_t a0, uint32_t a1)
{
    uint64_t elr, spsr;
    __asm__ volatile("mrs %0, ELR_EL1; mrs %1, SPSR_EL1" : "=r"(elr), "=r"(spsr));
    g_bm25_p3d_in_engine = 1;
    const uint64_t r = bm25_p3d_engine_call(id, d0, d1, a0, a1);
    g_bm25_p3d_in_engine = 0;
    __asm__ volatile("msr ELR_EL1, %0; msr SPSR_EL1, %1" :: "r"(elr), "r"(spsr) : "memory");
    return r;
}

struct bm25_p3d_protst g_bm25_p3d_protst;
uint64_t bm25_a3d_prot_fault_ppc(uint32_t esr, uint32_t far, uint32_t elr_lo, uint32_t elr_hi, uint32_t unused);
void bm25_a3d_prot_win(uint32_t *lo, uint32_t *hi);
uint64_t bm25_p3d_engine_run(uint64_t (*fn)(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t), uint32_t a, uint32_t b,
                             uint32_t c, uint32_t d, uint32_t e);

static int p3d_prot3(uint64_t esr, uint64_t far, uint64_t elr)
{
    uint32_t lo, hi;
    bm25_a3d_prot_win(&lo, &hi);
    if (g_bm25_p3d_in_engine || !bm25_p3d_prot3_candidate(esr, far, lo, hi))
        return 0;
    struct bm25_p3d_protst *s = &g_bm25_p3d_protst;
    s->c3_faults++;
    uint64_t f, waited;
    __asm__ volatile("mrs %0, CNTFRQ_EL0" : "=r"(f));
    const struct bm25_elock_wait w = { p3d_el3_now, p3d_el3_spin, 0 };
    if (bm25_p3d_prot3_take(&g_bm25_p3d_elock, &w, f / 1000u * BM25_P3D_LOCK_MS, &waited, &s->c3_timeouts) == 2)
        s->c3_nested++;
    else
        p3da_drain3(BM25_P3DA_S3_PROT);
    if (waited) {
        s->c3_waited++;
        if (waited > s->c3_wait_max)
            s->c3_wait_max = waited;
    }
    uint64_t sv_elr, sv_spsr;
    __asm__ volatile("mrs %0, ELR_EL1; mrs %1, SPSR_EL1" : "=r"(sv_elr), "=r"(sv_spsr));
    g_bm25_p3d_in_engine = 1;
    const uint64_t r = bm25_p3d_engine_run(bm25_a3d_prot_fault_ppc, (uint32_t)esr, (uint32_t)far, (uint32_t)elr,
                                           (uint32_t)(elr >> 32), 0);
    g_bm25_p3d_in_engine = 0;
    __asm__ volatile("msr ELR_EL1, %0; msr SPSR_EL1, %1" :: "r"(sv_elr), "r"(sv_spsr) : "memory");
    bm25_elock_release(&g_bm25_p3d_elock, BM25_ELOCK_CPU3);
    if (r)
        s->c3_served++;
    else
        s->c3_notours++;
    return r != 0;
}

static const volatile uint8_t *p3d_at(uint32_t g)
{
    return (const volatile uint8_t *)(uintptr_t)g;      /* the guest's 4 GB are mapped 1:1 on cpu3 (cpu2's tables) */
}

void bm25_p3d_tag_call(uint32_t id, uint32_t a0, const struct bm25_p3d_span *sp, unsigned n)
{
    if (id == 0x0300u || id == 0x030Du)     /* a3d_abi.h A3D_HELLO, A3D_STATS: no context */
        return;
    const uint32_t h = bm25_p3d_ctx_handle(a0, sp, n, p3d_at);
    if (bm25_p3d_tag(g_bm25_p3d_tab.ctx, h) == 1) {
        g_bm25_ppc.p3d_tags++;
        kprintf("[PPC3D] context %08x (slot %u, handle %08x) is PPC-driven from here (first port call: id 0x%04x)\n",
                a0, (h & 0xFFu) - 1u, h, id);
    }
}
#endif

void bm25_ppc_sync_c(uint64_t esr, uint64_t far, uint64_t *frame)
{
    uint64_t elr;
    __asm__ volatile("mrs %0, ELR_EL1" : "=r"(elr));
#if BM25_PPC3D
    if (g_bm25_p3d_in_engine && (esr >> 26) == 0x25u && bm25_a3d_prot_fault(esr, far, elr)) {
        g_bm25_ppc.p3d_nested++;
        return;                             /* served: the engine's access runs again (ELR / SPSR are the nested ones) */
    }
    if ((esr >> 26) == 0x25u && (esr & (1u << 6)) &&
        far - (uint64_t)BM25_P3D_PORT < (uint64_t)BM25_P3D_WINDOW) {
        uint32_t op = *(const volatile uint32_t *)(uintptr_t)elr;
#ifdef __AARCH64EB__
        op = __builtin_bswap32(op);
#endif
        if (bm25_p3d_store_class(esr, far, bm25_ppc_store_size(op)) == BM25_P3D_ST_CALL)
            p3d_call(store_value(frame, op & 31u));
        else
            g_bm25_ppc.p3d_badstore++;
        __asm__ volatile("msr ELR_EL1, %0" :: "r"(elr + 4u));
        return;
    }
#endif
    if ((esr >> 26) == 0x25u && (esr & (1u << 6)) &&
        (far == (uint64_t)globals.debug_port_addr || far == (uint64_t)globals.putmsg_port_addr)) {
        uint32_t op = *(const volatile uint32_t *)(uintptr_t)elr;
#ifdef __AARCH64EB__
        op = __builtin_bswap32(op);         /* A64 instructions are little-endian in memory; this image is big-endian */
#endif
        if (bm25_ppc_debug_store(esr, far, op, globals.debug_port_addr, globals.putmsg_port_addr)) {
            g_bm25_ppc.aborts++;
            if (far == (uint64_t)globals.putmsg_port_addr && bm25_ppc_store_size(op) == 4u &&
                !ppc_msg_print(store_value(frame, op & 31u))) {
                __asm__ volatile("msr ELR_EL1, %0" :: "r"(elr + 4u));     /* served: the store is done, unprinted */
                return;
            }
            SYSHandler(0x200u, frame);
            return;
        }
    }
#if BM25_PPC3D
    if (p3d_prot3(esr, far, elr))
        return;
#endif
    if (bm25_ppc_bus_serve(esr, far, elr, frame))
        return;
    ppc_unserved(esr, far, elr, "a synchronous exception");
}

void __attribute__((noreturn)) bm25_ppc_restart_jump(uint32_t epoch);              /* de25_ppc.c */

static void rst_drop(void *u)
{
    struct bm25_ppc_rst *r = (struct bm25_ppc_rst *)u;
    r->dropped = 0;
#if BM25_PPC3D
    if (bm25_elock_held(&g_bm25_p3d_elock, BM25_ELOCK_CPU3))
        r->dropped |= 1u;
    bm25_elock_drop(&g_bm25_p3d_elock, BM25_ELOCK_CPU3);
    if (g_bm25_p3d_in_engine)
        r->dropped |= 2u;
    g_bm25_p3d_in_engine = 0;
#endif
}

static void rst_quiet(void *u)
{
    (void)u;
    __asm__ volatile("msr CNTP_CTL_EL0, xzr; isb; clrex" ::: "memory");
}

void __attribute__((noreturn)) bm25_ppc_restart3(uint32_t pc, uint32_t msr)
{
    __asm__ volatile("msr daifset, #0xf" ::: "memory");
    struct bm25_ppc_rst *r = &g_bm25_ppc_rst;
    const struct bm25_ppc_rst_leave lv = { rst_drop, rst_quiet, r };
    bm25_ppc_rst_leave3(r, &lv);
    uint32_t e;
    __asm__ volatile("mov %w0, v20.s[1]" : "=r"(e));
    r->old_state = g_bm25_ppc.state;
    r->old_pc = pc;
    r->old_msr = msr;
    r->old_polls = g_bm25_ppc.polls;
    r->epoch = e + 1u;
    bm25_ppc_restart_jump(e + 1u);
}

#endif /* BM25_PPC */
