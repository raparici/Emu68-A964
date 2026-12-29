/*
    Copyright © 2026 Ruben Aparicio (@raparici)

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

/* DE25-Nano: the bus to the Minimig chipset in the FPGA. */

#include <stdint.h>
#include "A64.h"
#include "config.h"
#include "support.h"
#include "M68k.h"
#include "boards.h"
#include "ps_protocol.h"
#include "bigmig_de25.h"
#include "mmu.h"
#include "de25_chipmirror.h"    /* core r40+: the chip-RAM read mirror's pending table (header-only) */
#include "de25_ppcdiag.h"
#include "de25_pace.h"
#include "de25_seamlock.h"
#include "de25_intfold.h"

extern uintptr_t bm25_seam_va;
void bm25_park(uint32_t kind, uint32_t a, uint32_t b, uint32_t c, uint32_t d);
void bm25_health(uint32_t stage);
void bm25_heartbeat(void);
uint32_t bm25_launch_word(unsigned off);

/* Seam register map: axi_seam_slave.v OFF_* (window offsets). */
#define OFF_ADDR        0x00u       /* m68k word address (addr >> 1), 23-bit                     */
#define OFF_WDATA       0x04u       /* write data, m68k order                                    */
#define OFF_CTRL        0x08u       /* writing it TRIGGERS the cycle                             */
#define OFF_RESULT      0x0Cu
#define OFF_STATUS      0x10u       /* non-blocking: bit0 busy, bit1 cerr, bit3 full             */
#define OFF_OVL         0x14u
#define OFF_IPL         0x40u

#define WIN_OFF         0x0800000u
#define WIN_SIZE        0x0200000u  /* $000000-$1FFFFF                                           */
#define WIN2_OFF        0x1000000u
#define WIN2_SIZE       0x1000000u
#define WIN2(a)         (bm25_seam_va + WIN2_OFF + (a))

#define IN_24BIT(a)     ((a) < 0x1000000u)

#define CTRL_READ       0x1u
#define CTRL_WRITE      0x2u
#define CTRL_BE_LO      (0x1u << 2)
#define CTRL_BE_HI      (0x2u << 2)

#define RES_BUSY        (1u << 31)
#define RES_CERR        (1u << 30)
#define RES_DONE(r)     (((r) >> 16) & 0xFFu)

#define XACT_TIMEOUT        100000u     /* polls; the bridge's own DTACK watchdog ends first     */
#define XACT_CERR_RETRIES   3
#define TICK_EVERY          4096u       /* accesses between HEALTH / STOP checks                 */

#define SEAM_WR(off, v) wr32le(bm25_seam_va + (off), (uint32_t)(v))
#define SEAM_RD(off)    rd32le(bm25_seam_va + (off))

static uint8_t g_done_seen;
static uint8_t g_done_pushed;       /* triggers issued since                                 */
static int g_seeded;
static int g_seam_in_reset;
static int g_self_reset;
                                    /* reset_n low not seen yet by the tick; 2 = seen low     */
static uint32_t g_self_reset_age;   /* ticks spent at 1: a strobe that never shows is dropped */
static uint32_t g_tick;
static uint32_t g_dispatch;
static volatile int g_ext_reset_latched;
static int g_ipl7_held;

#ifndef BM25_INTENA_VIRT
#define BM25_INTENA_VIRT 1
#endif
static uint32_t g_ib_sh;            /* the guest's INTENA as written, 15 bits (only bit 14 is used)         */
static int g_ib_fab;
static uint8_t g_ib_lvl;            /* the last published IPL level (0-7), before the gate                   */

uint32_t bm25_count(unsigned off);
void bm25_health_word(unsigned off, uint32_t v);
void bm25_leave(uint32_t stage);
int bm25_seam_wait_alive(uint32_t ms);
extern const uint32_t bm25_ticks_per_ms;    /* de25_irq.c */

static inline void seam_mark_reset(void)
{
    g_seam_in_reset = 1;
    g_seeded = 0;
    g_ib_fab = 0;               /* intena: Paula's reset clears INTENA (paula_intcontroller.v): exact again */
    g_ib_sh = 0;
    if (!g_self_reset)
        g_ext_reset_latched = 1;
}

/* A latched external reset: leave, as bm25_reset_poll's comment explains. Never returns. */
static void seam_leave_on_reset(const char *who)
{
    bm25_count(BM25_H_EXT_RESETS);
    kprintf("[DE25] external chipset reset (reset_n low, not ours; seen by %s): leaving, Main relaunches the guest\n", who);
    bm25_leave(BM25_HS_RESET);
}

volatile int housekeeper_enabled;   /* start.c sets it before MainLoop; nothing to keep here  */
volatile unsigned char bus_lock;    /* ExecutionLoop.c's PISTORM_WRITE_BUFFER path; unused   */
uint32_t use_2slot;                 /* start.c parse_cmdline (two_slot / one_slot)            */

void bm25_stop_if_requested(void);

static void seam_tick(void)
{
    bm25_heartbeat();
    bm25_health(BM25_HS_DISPATCH(++g_dispatch));
    bm25_stop_if_requested();
    if (g_ext_reset_latched)
        seam_leave_on_reset("a seam access");
}

static inline void seam_reseed(void)
{
    g_done_seen = RES_DONE(SEAM_RD(OFF_RESULT));
    g_done_pushed = 0;
    g_seeded = 1;
}

extern uint32_t g_bm25_cpu3_up;
extern uint32_t g_bm25_seam_shared;
int bm25_on_cpu3(void);
void bm25_cpu3_poll_stop(void);
static volatile uint32_t g_seam_lock;
#define SEAM_LOCKED (1ull << 63)

#if BM25_PPC
#include "de25_ppc.h"
extern int g_bm25_ppc_mode;
void __attribute__((noreturn)) bm25_ppc_off(void);
#define SEAM_SHARED()   bm25_seam_lock_needed(g_bm25_seam_shared, g_bm25_ppc_mode)
static inline void seam_wait_stop(void)
{
    bm25_cpu3_poll_stop();
    if (g_bm25_ppc_mode && g_bm25_ppc.stop && bm25_on_cpu3())
        bm25_ppc_off();
}
#else
#define SEAM_SHARED()   bm25_seam_lock_needed(g_bm25_seam_shared, 0)
#define seam_wait_stop  bm25_cpu3_poll_stop
#endif
#define SEAM_HELD_BY_ME()   ((void)0)
#define SEAM_HELD_BY_NONE() ((void)0)

static inline uint64_t seam_lock(void)
{
    uint64_t daif = 0;
    if (__builtin_expect(SEAM_SHARED(), 0)) {
        __asm__ volatile("mrs %0, DAIF; msr daifset, #2" : "=r"(daif) :: "memory");
        while (__atomic_exchange_n(&g_seam_lock, 1u, __ATOMIC_ACQUIRE)) {
            seam_wait_stop();
            __asm__ volatile("yield");
        }
        daif |= SEAM_LOCKED;
        SEAM_HELD_BY_ME();
    }
    return daif;
}

static inline void seam_unlock(uint64_t t)
{
    if (t & SEAM_LOCKED) {
        SEAM_HELD_BY_NONE();
        __atomic_store_n(&g_seam_lock, 0u, __ATOMIC_RELEASE);
        __asm__ volatile("msr DAIF, %0" :: "r"(t & ~SEAM_LOCKED) : "memory");
    }
}

static inline int seam_tick_here(void)
{
    return !(SEAM_SHARED() && bm25_on_cpu3());
}

/* one window cycle under the seam's lock */
#define WIN_STORE(type, a, v)   do { const uint64_t _t = seam_lock(); *(volatile type *)WIN2(a) = (type)(v); \
                                     seam_unlock(_t); } while (0)
#define WIN_LOAD(type, a)       ({ const uint64_t _t = seam_lock(); const type _v = *(volatile type *)WIN2(a); \
                                   seam_unlock(_t); _v; })

static uint32_t transport_xact_locked(uint32_t dir, uint32_t size, uint32_t addr, uint32_t data);

#ifndef BM25_CHIPMIRROR_DEFAULT
#define BM25_CHIPMIRROR_DEFAULT 0
#endif
#define CM_PAGE         0x401000u
#define CM_ID           (CM_PAGE + 0x00u)
#define CM_CTRL         (CM_PAGE + 0x04u)
#define CM_SBASE        (CM_PAGE + 0x08u)
#define CM_STATUS       (CM_PAGE + 0x0Cu)
#define CM_CPU_CC       (CM_PAGE + 0x10u)
#define CM_CPU_LC       (CM_PAGE + 0x14u)
#define CM_ALL_CC       (CM_PAGE + 0x18u)
#define CM_ALL_LC       (CM_PAGE + 0x1Cu)
#define CM_FENCES       (CM_PAGE + 0x20u)
#define CM_FWAIT        (CM_PAGE + 0x24u)
#define CM_FTMO         (CM_PAGE + 0x28u)
#define CM_BEATS        (CM_PAGE + 0x2Cu)
#define CM_LMAX         (CM_PAGE + 0x30u)
#define CM_FWMAX        (CM_PAGE + 0x34u)
#define CM_ID_MAGIC     0x434D0101u                 /* "CM", version 1, CAPS bit 0                             */
#define CMS_OVL         0x001u                      /* Kickstart's overlay is up                               */
#define CMS_CFG(s)      (((s) >> 1) & 3u)           /* the chip-RAM configuration: 3 = 2 MB                    */
#define CMS_WBUSY       0x008u                      /* sdram_ctrl's write buffer holds a write                 */
#define CMS_BAD         0x1E0u                      /* tap / line FIFO overflow, AXI error, fence timeout      */
#define CMS_EN          0x200u                      /* the F2H side runs                                       */
#define CM_MIR_PA       (BM25_A3D_PA + 0x03000000UL)    /* 0xB4C00000: the chipram study's NC area (2 MB aligned)  */
#define CM_ST_PA        (BM25_A3D_PA + 0x03203000UL)    /* 0xB4E03000: the status line (after U-6's three pages)   */
#define CM_SEED_OFF     0x40u
#define CM_SEED_MAGIC   0x5EED0000u
#define CM_DEV_VA       0xffffffa000000000ULL

static struct cm_state g_cm;
static volatile int g_cm_live;                      /* chip-RAM reads from the mirror                          */
static int g_cm_want;
static int g_cm_seeded;
static uint32_t g_cm_ctrl;
static uintptr_t g_cm_mva, g_cm_sva;
static uint64_t g_cm_try_t, g_cm_try_gap;

static inline void cm_leave_locked(void)
{
    if (g_cm_live) {
        g_cm_live = 0;
    }
    cm_reset(&g_cm, 0);
}

static void cm_leave(void)
{
    const uint64_t t = seam_lock();
    cm_leave_locked();
    seam_unlock(t);
}

static void cm_disable(const char *why, uint32_t st)
{
    const uint64_t t = seam_lock();
    cm_leave_locked();
    g_cm_want = 0;
    seam_unlock(t);
    kprintf("[DE25] chipmirror: OFF for this launch (%s, STATUS %03x)\n", why, st);
}

/* the table is full: retire on the status line, bounded (~0.6 ms of reads); still full = leave */
static void cm_make_room_locked(void)
{
    for (int i = 0; i < 2000 && cm_full(&g_cm); i++) {
        __asm__ volatile("dmb ld" ::: "memory");
        cm_retire(&g_cm, rd32le(g_cm_sva));
    }
    if (cm_full(&g_cm)) {
        cm_leave_locked();
    }
}

/* a chip-RAM read of n bytes (aligned, n = 1, 2, 4) from the mirror, the pending stores laid over it */
static unsigned int cm_read(unsigned int a, unsigned int n)
{
    const uint64_t t = seam_lock();
    unsigned int v;
    if (__builtin_expect(!g_cm_live, 0)) {          /* the other core left meanwhile: the window, as before   */
        v = n == 4 ? *(volatile uint32_t *)WIN2(a) : n == 2 ? *(volatile uint16_t *)WIN2(a) : *(volatile uint8_t *)WIN2(a);
        seam_unlock(t);
        return v;
    }
    int hit = cm_maybe(&g_cm, a, n);
    if (__builtin_expect(hit, 0)) {
        cm_retire(&g_cm, rd32le(g_cm_sva));         /* the status line first ...                              */
        __asm__ volatile("dmb ld" ::: "memory");    /* ... then the mirror: what it says landed is visible    */
        hit = cm_maybe(&g_cm, a, n);
    }
    const uintptr_t p = g_cm_mva + a;
    v = n == 4 ? *(volatile uint32_t *)p : n == 2 ? *(volatile uint16_t *)p : *(volatile uint8_t *)p;
    if (__builtin_expect(hit, 0))
        v = cm_apply(&g_cm, a, n, v);
    seam_unlock(t);
    return v;
}

static void cm_write(unsigned int a, unsigned int n, unsigned int v)
{
    const uint64_t t = seam_lock();
    if (n == 4)
        *(volatile uint32_t *)WIN2(a) = v;
    else if (n == 2)
        *(volatile uint16_t *)WIN2(a) = (uint16_t)v;
    else
        *(volatile uint8_t *)WIN2(a) = (uint8_t)v;
    if (g_cm_live) {
        if (cm_full(&g_cm))
            cm_make_room_locked();
        if (g_cm_live)
            cm_push(&g_cm, a, n, v);
    }
    seam_unlock(t);
}

static void cm_retire_fenced_locked(uint32_t snap)
{
    for (int i = 0; i < 2000 && g_cm.n; i++) {
        const uint32_t l = rd32le(g_cm_sva);
        __asm__ volatile("dmb ld" ::: "memory");
        cm_retire(&g_cm, l);
        if ((int32_t)(l - snap) >= 0)
            return;                                 /* every store before the fenced read is in the mirror      */
    }
    if (g_cm.n && (int32_t)(g_cm.landed - snap) < 0) {
        cm_leave_locked();
    }
}

static unsigned int cm_fenced_load(unsigned int a, unsigned int n)
{
    const uint64_t t = seam_lock();
    const uint32_t snap = g_cm.issued;
    const unsigned int v = n == 4 ? *(volatile uint32_t *)WIN2(a) : n == 2 ? *(volatile uint16_t *)WIN2(a) :
                                                                              *(volatile uint8_t *)WIN2(a);
    if (g_cm_live) {
        __asm__ volatile("dmb ld" ::: "memory");
        cm_retire_fenced_locked(snap);
    }
    seam_unlock(t);
    return v;
}

/* the other fenced read: OFF_IPL (every caller outside the transport, which holds the lock itself) */
static uint32_t ipl_rd(void)
{
    if (!g_cm_live)
        return SEAM_RD(OFF_IPL);
    const uint64_t t = seam_lock();
    const uint32_t snap = g_cm.issued;
    const uint32_t r = SEAM_RD(OFF_IPL);
    if (g_cm_live) {
        __asm__ volatile("dmb ld" ::: "memory");
        cm_retire_fenced_locked(snap);
    }
    seam_unlock(t);
    return r;
}

static inline int cm_byte_of(unsigned int x, unsigned int a, unsigned int n, unsigned int d, unsigned int *b)
{
    if (x < a || x >= a + n)
        return 0;
    *b = (d >> (8u * (n - 1u - (x - a)))) & 0xffu;
    return 1;
}
static void cm_ovl_check(unsigned int a, unsigned int n, unsigned int d)
{
    unsigned int b;
    if ((cm_byte_of(0xBFE001u, a, n, d, &b) && (b & 1u)) || (cm_byte_of(0xBFE201u, a, n, d, &b) && !(b & 1u)))
        cm_leave();
}

/* going live: STATUS checked, the mirror seeded once, the table re-based (at most once a millisecond) */
static void cm_try_live(void)
{
    uint64_t now;
    __asm__ volatile("mrs %0, CNTVCT_EL0" : "=r"(now));
    if (now - g_cm_try_t < g_cm_try_gap)
        return;
    g_cm_try_t = now;
    if (g_seam_in_reset || g_self_reset)
        return;
    const uint64_t t = seam_lock();
    uint32_t st = SEAM_RD(CM_STATUS);
    if (st & CMS_BAD) {
        seam_unlock(t);
        cm_disable("fabric error", st);
        return;
    }
    if (!(st & CMS_EN) || (st & CMS_OVL) || CMS_CFG(st) != 3u) {
        seam_unlock(t);
        return;
    }
    if (!g_cm_seeded) {
        const uint32_t dmacon = *(volatile uint16_t *)WIN2(0xDFF002u);
        if ((dmacon & 0x4000u) || ((dmacon & 0x0200u) && (dmacon & 0x0050u))) {
            seam_unlock(t);
            return;
        }
        uint64_t t0, t1;
        __asm__ volatile("mrs %0, CNTVCT_EL0" : "=r"(t0));
        for (uint32_t x = 0; x < CM_CHIP_SIZE; x += 4u)
            *(volatile uint32_t *)(g_cm_mva + x) = *(volatile uint32_t *)WIN2(x);
        __asm__ volatile("dsb sy" ::: "memory");
        *(volatile uint32_t *)(g_cm_sva + CM_SEED_OFF) = CM_SEED_MAGIC ^ g_cm_ctrl;
        __asm__ volatile("dsb sy; mrs %0, CNTVCT_EL0" : "=r"(t1) :: "memory");
        g_cm_seeded = 1;
        uint64_t frq;
        __asm__ volatile("mrs %0, CNTFRQ_EL0" : "=r"(frq));
        kprintf("[DE25] chipmirror: seeded (2 MB through the window in %u ms, DMACON %04x)\n",
                (uint32_t)((t1 - t0) * 1000u / frq), dmacon);
    }
    for (int i = 0; i < 16 && !g_cm_live; i++) {
        if (SEAM_RD(OFF_STATUS) & 0x1u)
            continue;
        if (SEAM_RD(CM_STATUS) & CMS_WBUSY)
            continue;
        const uint32_t c1 = SEAM_RD(CM_CPU_CC), l = SEAM_RD(CM_CPU_LC), c2 = SEAM_RD(CM_CPU_CC);
        if (c1 == l && c2 == l) {
            cm_reset(&g_cm, l);
            g_cm_live = 1;
            break;
        }
    }
    seam_unlock(t);
}

#define CM_STORE(type, n, a, d) do { \
        if (__builtin_expect(g_cm_live, 0)) { \
            if ((a) < CM_CHIP_SIZE) { cm_write((a), (n), (d)); return; } \
            cm_ovl_check((a), (n), (d)); \
        } \
        WIN_STORE(type, a, d); \
    } while (0)
#define CM_LOAD(type, n, a) do { \
        if (__builtin_expect(g_cm_want, 0)) { \
            if ((a) < CM_CHIP_SIZE) { \
                if (!g_cm_live) cm_try_live(); \
                if (g_cm_live) return cm_read((a), (n)); \
            } else if (g_cm_live && cm_fenced((a), (n))) \
                return cm_fenced_load((a), (n)); \
        } \
        return WIN_LOAD(type, a); \
    } while (0)

int bm25_bootarg(const char *token);
void bm25_chipmirror_init(void)
{
    if (!bm25_seam_va)
        return;
    const int on = (BM25_CHIPMIRROR_DEFAULT || bm25_bootarg("bm25_chipmirror")) && !bm25_bootarg("bm25_nochipmirror");
    const uint32_t id = SEAM_RD(CM_ID);
    if (id != CM_ID_MAGIC) {
        if (on)
            kprintf("[DE25] chipmirror: the core has no mirror (ID %08x): off\n", id);
        return;
    }
    if (!on) {
        kprintf("[DE25] chipmirror: the core has the mirror, the lever is off (bm25_chipmirror): off\n");
        return;
    }
    mmu_map(CM_MIR_PA, CM_DEV_VA + CM_MIR_PA, CM_CHIP_SIZE, MMU_ACCESS | MMU_ISHARE | MMU_ATTR_UNCACHED, 0);
    mmu_map(CM_ST_PA & ~0xFFFUL, CM_DEV_VA + (CM_ST_PA & ~0xFFFUL), 0x1000, MMU_ACCESS | MMU_ISHARE | MMU_ATTR_UNCACHED, 0);
    g_cm_mva = CM_DEV_VA + CM_MIR_PA;
    g_cm_sva = CM_DEV_VA + CM_ST_PA;
    g_cm_ctrl = ((uint32_t)CM_MIR_PA & 0xFFE00000u) | 1u;
    const uint32_t old = SEAM_RD(CM_CTRL), sb = SEAM_RD(CM_SBASE), st = SEAM_RD(CM_STATUS);
    const uint32_t mark = *(volatile uint32_t *)(g_cm_sva + CM_SEED_OFF);
    g_cm_seeded = old == g_cm_ctrl && sb == (uint32_t)CM_ST_PA && (st & CMS_EN) && !(st & CMS_BAD) &&
                  mark == (CM_SEED_MAGIC ^ g_cm_ctrl);
    if (!g_cm_seeded)
        *(volatile uint32_t *)(g_cm_sva + CM_SEED_OFF) = 0;
    if (st & CMS_BAD) {
        kprintf("[DE25] chipmirror: the fabric reports an error from before (STATUS %03x): off\n", st);
        return;
    }
    SEAM_WR(CM_SBASE, (uint32_t)CM_ST_PA);
    SEAM_WR(CM_CTRL, g_cm_ctrl);
    uint64_t frq;
    __asm__ volatile("mrs %0, CNTFRQ_EL0" : "=r"(frq));
    g_cm_try_gap = frq / 1000u;
    cm_reset(&g_cm, 0);
    g_cm_want = 1;
    kprintf("[DE25] chipmirror: ON -- 2 MB mirror at PA %08x, status line %08x, CTRL %08x (was %08x)%s\n",
            (uint32_t)CM_MIR_PA, (uint32_t)CM_ST_PA, g_cm_ctrl, old, g_cm_seeded ? ", still seeded" : "");
}

void bm25_chipmirror_sec(void)
{
    if (!g_cm_want)
        return;
    const uint32_t st = SEAM_RD(CM_STATUS);
    if (st & CMS_BAD) {
        cm_disable("fabric error", st);
        return;
    }
}

static uint32_t transport_xact(uint32_t dir, uint32_t size, uint32_t addr, uint32_t data)
{
    if (__builtin_expect(bm25_seam_va == 0, 0))
        bm25_park(BM25_PK_NO_SEAM, addr, size, dir == CTRL_WRITE, data);

    if (__builtin_expect(++g_tick >= TICK_EVERY, 0) && seam_tick_here()) {
        g_tick = 0;
        seam_tick();
    }
    const uint64_t t = seam_lock();
    const uint32_t r = transport_xact_locked(dir, size, addr, data);
    seam_unlock(t);
    return r;
}

static uint32_t transport_xact_locked(uint32_t dir, uint32_t size, uint32_t addr, uint32_t data)
{
    uint32_t r = 0, ctrl = dir;

    if (size == 1)
        ctrl |= (addr & 1) ? CTRL_BE_HI : CTRL_BE_LO;
    else
        ctrl |= CTRL_BE_LO | CTRL_BE_HI;

    if (__builtin_expect(g_seam_in_reset, 0)) {
        if (SEAM_RD(OFF_IPL) & 0x8u)
            g_seam_in_reset = 0;
        else
            return dir == CTRL_READ ? 0xffffu : 0;
    }

    if (__builtin_expect(!g_seeded, 0))
        seam_reseed();

    for (uint32_t guard = XACT_TIMEOUT; (SEAM_RD(OFF_STATUS) & 0x9u) && --guard; )
        ;

    for (int attempt = 0; ; attempt++)
    {
        SEAM_WR(OFF_ADDR, addr >> 1);
        if (dir == CTRL_WRITE)
            SEAM_WR(OFF_WDATA, data & 0xffffu);
        g_done_pushed++;
        SEAM_WR(OFF_CTRL, ctrl);                    /* trigger */

        uint8_t want = (uint8_t)(g_done_seen + g_done_pushed);
        uint32_t guard = XACT_TIMEOUT;
        do { r = SEAM_RD(OFF_RESULT); }
        while (((RES_DONE(r) != want) || (r & RES_BUSY)) && --guard);

        if (__builtin_expect(guard == 0, 0)) {
            bm25_park(BM25_PK_SEAM_TIMEOUT, addr, r, ctrl, SEAM_RD(OFF_STATUS));
        }
        g_done_seen = RES_DONE(r);
        g_done_pushed = 0;

        if (__builtin_expect((r & RES_CERR) != 0, 0)) {
            if (!(SEAM_RD(OFF_IPL) & 0x8u)) {
                seam_mark_reset();
                return dir == CTRL_READ ? 0xffffu : 0;
            }
            if (attempt < XACT_CERR_RETRIES)
                continue;
            bm25_count(BM25_H_SEAM_GIVEUPS);
        }
        break;
    }
    return r & 0xffffu;
}

/* ---- the ps_protocol.h contract (non-classic: function pointers) ------------------------------ */

static inline int win_ok(unsigned int a);
static inline void win_tick(void);
void bm25_ipl_poll(void);

#define TOUCHES_INT(a, n)   ((a) <= 0xDFF09Du && (a) + (n) > 0xDFF09Au)

static void ipl_apply(uint8_t level);

static void ib_sync16(unsigned int d)
{
    transport_xact(CTRL_WRITE, 2, 0xDFF09Au, d & 0xffffu);
    bm25_ipl_poll();
}

static void ib_write16(unsigned int d)
{
    const struct bm25_ib_step s = bm25_ib_word(g_ib_sh, g_ib_fab, d, BM25_INTENA_VIRT);
    g_ib_sh = s.sh;
    g_ib_fab = s.fab;
    if (s.act == BM25_IB_APPLY)
        ipl_apply(g_ib_lvl);                    /* $4000 / $C000 with the master bit ours: no bus -- the gated level */
    else if (s.act == BM25_IB_SYNC)
        ib_sync16(s.wr);                        /* Paula, and the re-poll applies the level through the gate */
}

void bm25_sys_intena_shadow(uint64_t value);
int bm25_intena_fast(uint32_t value)
{
#if BM25_INTENA_VIRT
    uint64_t daif;
    __asm__ volatile("mrs %0, DAIF; msr daifset, #2" : "=r"(daif) :: "memory");
    const int ok = bm25_intfold_ok(value, g_ib_sh, g_ib_fab, bm25_seam_va != 0 && !g_seam_in_reset, BM25_INTENA_VIRT);
    if (ok) {
        bm25_sys_intena_shadow(value);          /* SYSWriteValToAddr's first step for far == INTENA */
        const struct bm25_ib_step s = bm25_ib_word(g_ib_sh, g_ib_fab, value, BM25_INTENA_VIRT);
        g_ib_sh = s.sh;
        g_ib_fab = s.fab;
        ipl_apply(g_ib_lvl);                    /* s.act is BM25_IB_APPLY: bm25_intfold_ok checked it */
    }
    __asm__ volatile("msr DAIF, %0" :: "r"(daif) : "memory");
    return ok;
#else
    (void)value;
    return 0;
#endif
}

static void ib_write8(unsigned int a, unsigned int d)
{
    if (g_ib_fab && !(g_ib_sh & 0x4000u))
        transport_xact(CTRL_WRITE, 2, 0xDFF09Au, 0x4000u);
    g_ib_fab = 0;
    transport_xact(CTRL_WRITE, 1, a, d & 0xff);
    if (!g_seam_in_reset)
        g_ib_sh = transport_xact(CTRL_READ, 2, 0xDFF01Cu, 0) & 0x7FFFu;
    bm25_ipl_poll();
}

static inline unsigned int ib_rd_fix(unsigned int a, unsigned int n, unsigned int v)
{
    if (__builtin_expect(!g_ib_fab, 1) || 0xDFF01Cu - a >= n || g_seam_in_reset)
        return v;
    const unsigned int sh = 8u * (n - 1u - (0xDFF01Cu - a)) + 6u;
    if (!((v >> sh) & 1u)) {
        g_ib_fab = 0;
        g_ib_sh &= ~0x4000u;
        kprintf("[DE25] intena: Paula's INTEN found off under the virtual master bit (a Copper write?): exact again\n");
        return v;
    }
    return (v & ~(1u << sh)) | (((g_ib_sh >> 14) & 1u) << sh);
}

extern uintptr_t bm25_share_va;
#define SHARE_HIT(a)        ((unsigned int)(a) - (unsigned int)BM25_SHARE_M68K < 0x1000u && bm25_share_va)
int bm25_sharedb_store(uint32_t off, uint32_t d, unsigned n);    /* de25_sharedb.c */
int bm25_sharedb_load(uint32_t off, unsigned n, uint32_t *v);

extern uint32_t bm25_uaesnd_base;
uint32_t bm25_uaesnd_mmio(uint32_t off, int is_load, unsigned size, uint32_t wval);
#define UAS_HIT(a)          ((unsigned int)(a) - bm25_uaesnd_base < 0x10000u && bm25_uaesnd_base)
extern volatile uint32_t g_uaesnd_intreq_clear_hint;

static unsigned int share_read(unsigned int a, unsigned int n)
{
    volatile uint8_t *p = (volatile uint8_t *)(bm25_share_va + (a - (unsigned int)BM25_SHARE_M68K));
    unsigned int v = 0;
    {
        uint32_t dv;
        if (__builtin_expect(bm25_sharedb_load(a - (unsigned int)BM25_SHARE_M68K, n, &dv), 0))
            return dv;
    }
    __asm__ volatile("dmb ish" ::: "memory");
    if (!(a & (n - 1)))
        v = n == 4 ? *(volatile uint32_t *)p : n == 2 ? *(volatile uint16_t *)p : *p;
    else
        for (unsigned int i = 0; i < n; i++)
            v = (v << 8) | p[i];
    __asm__ volatile("dmb ish" ::: "memory");
    return v;
}
static void share_write(unsigned int a, unsigned int d, unsigned int n)
{
    volatile uint8_t *p = (volatile uint8_t *)(bm25_share_va + (a - (unsigned int)BM25_SHARE_M68K));
    if (__builtin_expect(bm25_sharedb_store(a - (unsigned int)BM25_SHARE_M68K, d, n), 0))
        return;
    __asm__ volatile("dmb ish" ::: "memory");
    if (!(a & (n - 1))) {
        if (n == 4)
            *(volatile uint32_t *)p = d;
        else if (n == 2)
            *(volatile uint16_t *)p = (uint16_t)d;
        else
            *p = (uint8_t)d;
    } else {
        for (unsigned int i = n; i-- > 0; d >>= 8)
            p[i] = (uint8_t)d;
    }
    __asm__ volatile("dmb ish" ::: "memory");
    if (a - (unsigned int)BM25_SHARE_M68K < 4u) {
        extern void bm25_doorbell(uint32_t spi);
        bm25_doorbell(BM25_SPI_DB_SHARE);
    }
}

#define BM25_COPGUARD_MAX_US    300u
static unsigned int s_read_16(unsigned int a);
static void copper_stop_guard(unsigned int v)
{
    if ((v & 0x8000u) || !(v & 0x0280u))        /* a SET, or neither DMAEN nor COPEN cleared */
        return;
    if (g_seam_in_reset)
        return;
    uint64_t t0, now, frq;
    __asm__ volatile("mrs %0, CNTVCT_EL0; mrs %1, CNTFRQ_EL0" : "=r"(t0), "=r"(frq));
    const uint64_t lim = frq * BM25_COPGUARD_MAX_US / 1000000u;
    for (;;) {
        const unsigned int hi = s_read_16(0x00DFF004u) & 1u;    /* VPOSR bit 0 = V8 */
        const unsigned int vp = s_read_16(0x00DFF006u) >> 8;    /* VHPOSR [15:8] = V7..V0 */
        if (hi || vp >= 2u)
            break;
        __asm__ volatile("mrs %0, CNTVCT_EL0" : "=r"(now));
        if (now - t0 >= lim)
            break;
    }
}

#define BM25_BLITWAIT_MAX_US    20000u
volatile uint32_t g_bm25_blitwait_hits, g_bm25_blitwait_timeouts;
static void blit_wait(void)
{
    extern struct M68KState *__m68k_state;
    if (!__m68k_state || !(__m68k_state->JIT_CONTROL2 & JC2F_BLITWAIT) || g_seam_in_reset)
        return;
    const unsigned int mask = (1u << 14) | (1u << 9) | (1u << 6);   /* BBUSY | DMAEN | BLTEN */
    if ((s_read_16(0x00DFF002u) & mask) != mask)
        return;
    g_bm25_blitwait_hits++;
    uint64_t t0, now, frq;
    __asm__ volatile("mrs %0, CNTVCT_EL0; mrs %1, CNTFRQ_EL0" : "=r"(t0), "=r"(frq));
    const uint64_t lim = frq * BM25_BLITWAIT_MAX_US / 1000000u;
    while ((s_read_16(0x00DFF002u) & mask) == mask) {
        __asm__ volatile("mrs %0, CNTVCT_EL0" : "=r"(now));
        if (now - t0 >= lim) { g_bm25_blitwait_timeouts++; break; }
    }
}
#define BLIT_REG(a, n)  ((unsigned int)(a) < 0x00DFF076u && (unsigned int)(a) + (n) > 0x00DFF040u)
extern volatile uint32_t g_bm25_vbr_moved;
void bm25_vbr_store(uint32_t a, uint32_t n, uint64_t d);
#define VBR_WATCH(a, n, d) do { \
        if (__builtin_expect((unsigned int)(a) < 0x400u || (unsigned int)(a) - 0x00DFF01Cu < 0x50u, 0) \
            && g_bm25_vbr_moved) \
            bm25_vbr_store((a), (n), (d)); \
    } while (0)

static void s_write_8(unsigned int a, unsigned int d)
{
    VBR_WATCH(a, 1u, d);
    if (__builtin_expect(SHARE_HIT(a), 0)) {
        share_write(a, d, 1);
        return;
    }
    if (__builtin_expect(UAS_HIT(a), 0)) {
        bm25_uaesnd_mmio(a - bm25_uaesnd_base, 0, 1, d & 0xff);
        return;
    }
    if (__builtin_expect(TOUCHES_INT(a, 1), 0)) {
        if (a <= 0xDFF09Bu) {                   /* INTENA's bytes (intena) */
            ib_write8(a, d);
            return;
        }
        transport_xact(CTRL_WRITE, 1, a, d & 0xff);
        bm25_ipl_poll();
        return;
    }
    if (__builtin_expect(win_ok(a), 1)) {
        win_tick();
        CM_STORE(uint8_t, 1u, a, d);
        return;
    }
    if (!IN_24BIT(a))
        return;                                 /* open bus: the write vanishes */
    if (__builtin_expect(BLIT_REG(a, 1u), 0))
        blit_wait();                            /* upstream's BW (above) */
    transport_xact(CTRL_WRITE, 1, a, d & 0xff);
}
static void s_write_16(unsigned int a, unsigned int d)
{
    VBR_WATCH(a, 2u, d);
    if (__builtin_expect(SHARE_HIT(a), 0)) {
        share_write(a, d, 2);
        return;
    }
    if (__builtin_expect(UAS_HIT(a), 0)) {
        bm25_uaesnd_mmio(a - bm25_uaesnd_base, 0, 2, d & 0xffff);
        return;
    }
    if (__builtin_expect(a == 0xDFF09Au, 0)) {  /* INTENA: the master bit ours, the sources synchronous (intena) */
        ib_write16(d & 0xffffu);
        return;
    }
    if (__builtin_expect(a == 0xDFF09Cu, 0)) {  /* INTREQ: synchronous */
        if ((d & 0xA000u) == 0x2000u)
            g_uaesnd_intreq_clear_hint = 1;
        transport_xact(CTRL_WRITE, 2, a, d & 0xffff);
        bm25_ipl_poll();
        return;
    }
    if (__builtin_expect(a == 0xDFF096u, 0))    /* DMACON: the copper stop guard (above) */
        copper_stop_guard(d & 0xffffu);
    if (__builtin_expect(win_ok(a) && !(a & 1), 1)) {
        win_tick();
        CM_STORE(uint16_t, 2u, a, d);
        return;
    }
    if (!IN_24BIT(a))
        return;                                 /* open bus (s_write_32 lands here too) */
    if (a & 1) {            /* odd word: two byte cycles, m68k order (high byte at the low address) */
        s_write_8(a, (d >> 8) & 0xff);
        s_write_8(a + 1, d & 0xff);
        return;
    }
    if (__builtin_expect(BLIT_REG(a, 2u), 0))
        blit_wait();                            /* upstream's BW (above) */
    transport_xact(CTRL_WRITE, 2, a, d & 0xffff);
}
static void s_write_32(unsigned int a, unsigned int d)
{
    VBR_WATCH(a, 4u, d);
    if (__builtin_expect(SHARE_HIT(a), 0)) {
        share_write(a, d, 4);
        return;
    }
    if (__builtin_expect(UAS_HIT(a), 0)) {
        bm25_uaesnd_mmio(a - bm25_uaesnd_base, 0, 4, d);
        return;
    }
    if (__builtin_expect(a == 0xDFF094u, 0))    /* .L = DDFSTOP + DMACON: the copper stop guard (above); $DFF096 .L */
        copper_stop_guard(d & 0xffffu);         /* is not 4-aligned and reaches s_write_16 with DMACON's word */
    if (__builtin_expect(win_ok(a) && !(a & 3) && !TOUCHES_INT(a, 4), 1)) {
        win_tick();
        CM_STORE(uint32_t, 4u, a, d);           /* one store; the engine runs the two chip cycles */
        return;
    }
    s_write_16(a, d >> 16);
    s_write_16(a + 2, d & 0xffff);
}
static void s_write_64(unsigned int a, uint64_t d)
{
    s_write_32(a, (uint32_t)(d >> 32));
    s_write_32(a + 4, (uint32_t)d);
}
static void s_write_128(unsigned int a, uint128_t d)
{
    s_write_64(a, d.hi);
    s_write_64(a + 8, d.lo);
}

static inline int win_ok(unsigned int a)
{
    return bm25_seam_va && a < WIN2_SIZE && !g_seam_in_reset;
}
static inline void win_tick(void)
{
    if (__builtin_expect(++g_tick >= TICK_EVERY, 0) && seam_tick_here()) {
        g_tick = 0;
        seam_tick();
    }
}
static unsigned int s_read_8(unsigned int a)
{
    if (__builtin_expect(SHARE_HIT(a), 0))
        return share_read(a, 1);
    if (__builtin_expect(UAS_HIT(a), 0))
        return bm25_uaesnd_mmio(a - bm25_uaesnd_base, 1, 1, 0) & 0xff;
    if (__builtin_expect(win_ok(a), 1)) {
        win_tick();
        CM_LOAD(uint8_t, 1u, a);
    }
    if (!IN_24BIT(a))
        return 0xffu;                           /* open bus */
    return transport_xact(CTRL_READ, 1, a, 0) & 0xff;
}
static unsigned int s_read_16(unsigned int a)
{
    if (__builtin_expect(SHARE_HIT(a), 0))
        return share_read(a, 2);
    if (__builtin_expect(UAS_HIT(a), 0))
        return bm25_uaesnd_mmio(a - bm25_uaesnd_base, 1, 2, 0) & 0xffff;
    if (__builtin_expect(win_ok(a) && !(a & 1), 1)) {
        win_tick();
        CM_LOAD(uint16_t, 2u, a);
    }
    if (!IN_24BIT(a))
        return 0xffffu;                         /* open bus (s_read_32 lands here too) */
    if (a & 1) {
        unsigned int hi = s_read_8(a);
        unsigned int lo = s_read_8(a + 1);
        return (hi << 8) | lo;
    }
    return transport_xact(CTRL_READ, 2, a, 0);
}
static unsigned int s_read_32(unsigned int a)
{
    if (__builtin_expect(SHARE_HIT(a), 0))
        return share_read(a, 4);
    if (__builtin_expect(UAS_HIT(a), 0))
        return bm25_uaesnd_mmio(a - bm25_uaesnd_base, 1, 4, 0);
    if (__builtin_expect(win_ok(a) && !(a & 3), 1)) {
        win_tick();
        CM_LOAD(uint32_t, 4u, a);
    }
    return (s_read_16(a) << 16) | s_read_16(a + 2);
}
static uint64_t s_read_64(unsigned int a) { return ((uint64_t)s_read_32(a) << 32) | s_read_32(a + 4); }
static uint128_t s_read_128(unsigned int a)
{
    uint128_t v;
    v.hi = s_read_64(a);
    v.lo = s_read_64(a + 8);
    return v;
}

#if BM25_PPC
static inline unsigned int ppc_ports_fix(unsigned int a, unsigned int n, unsigned int v)
{
    if (__builtin_expect(0xDFF01Fu - a >= n, 1))   /* the access does not cover $DFF01F (unsigned: also a > it) */
        return v;
    extern struct M68KState *__m68k_state;
    const struct M68KState *m = __m68k_state;
    if (m && m->INTF.PPC)
        v |= 1u << (8u * (n - 1u - (0xDFF01Fu - a)) + 3u);   /* INTREQR bit 3, PORTS */
    return v;
}
#else
#define ppc_ports_fix(a, n, v)  (v)
#endif
#if BM25_PPC
#include "de25_ppcirq.h"
int bm25_ppc_l2_open(void)
{
    return bm25_ppc_l2_open_for(g_ib_sh);
}
#endif
#define pd_rd(a, n, v)          (v)
static unsigned int x_read_8(unsigned int a) { return pd_rd(a, 1u, ppc_ports_fix(a, 1u, ib_rd_fix(a, 1u, s_read_8(a)))); }
uint32_t bm25_bltpace_ns;
static void __attribute__((noinline)) bltpace_hold(void)
{
    uint64_t t0, now, frq;
    __asm__ volatile("mrs %0, CNTVCT_EL0; mrs %1, CNTFRQ_EL0" : "=r"(t0), "=r"(frq));
    const uint64_t lim = frq * bm25_bltpace_ns / 1000000000u;
    do {
        __asm__ volatile("yield; mrs %0, CNTVCT_EL0" : "=r"(now));
    } while (now - t0 < lim);
}
static unsigned int x_read_16(unsigned int a)
{
    const unsigned int v = pd_rd(a, 2u, ppc_ports_fix(a, 2u, ib_rd_fix(a, 2u, s_read_16(a))));
    if (__builtin_expect(bm25_bltpace_ns != 0u, 0) && a == 0x00DFF002u && (v & 0x4000u))
        bltpace_hold();
    return v;
}
static unsigned int x_read_32(unsigned int a) { return pd_rd(a, 4u, ppc_ports_fix(a, 4u, ib_rd_fix(a, 4u, s_read_32(a)))); }
#define x_read_64   s_read_64
#define x_read_128  s_read_128

#define a_read_8    x_read_8
#define a_read_16   x_read_16
#define a_read_32   x_read_32
#define a_read_64   x_read_64
#define a_read_128  x_read_128
#define a_write_8   s_write_8
#define a_write_16  s_write_16
#define a_write_32  s_write_32
#define a_write_64  s_write_64
#define a_write_128 s_write_128

unsigned int (*ps_read_8)(unsigned int address) = a_read_8;
unsigned int (*ps_read_16)(unsigned int address) = a_read_16;
unsigned int (*ps_read_32)(unsigned int address) = a_read_32;
uint64_t     (*ps_read_64)(unsigned int address) = a_read_64;
uint128_t    (*ps_read_128)(unsigned int address) = a_read_128;
void (*ps_write_8)(unsigned int address, unsigned int data) = a_write_8;
void (*ps_write_16)(unsigned int address, unsigned int data) = a_write_16;
void (*ps_write_32)(unsigned int address, unsigned int data) = a_write_32;
void (*ps_write_64)(unsigned int address, uint64_t data) = a_write_64;
void (*ps_write_128)(unsigned int address, uint128_t data) = a_write_128;
unsigned int (*ps_read_8_int)(unsigned int address) = s_read_8;
unsigned int (*ps_read_16_int)(unsigned int address) = s_read_16;
unsigned int (*ps_read_32_int)(unsigned int address) = s_read_32;
void (*ps_write_8_int)(unsigned int address, unsigned int data) = s_write_8;
void (*ps_write_16_int)(unsigned int address, unsigned int data) = s_write_16;
void (*ps_write_32_int)(unsigned int address, unsigned int data) = s_write_32;

static uint32_t g_seam_a3d_cpu = 3u;        /* the engine knob: 3 (crossed) or 2 (own core) */
static uint32_t g_seam_cap_kbps;            /* the cap knob, KB/s; 0 = off */
static struct bm25_pace g_pace;

/* de25_a3d_cpu3.c's start: 1 = the knob keeps the 3D engine on cpu2 */
uint32_t bm25_seam_a3d_cpu2(void)
{
    return g_seam_a3d_cpu == 2u;
}

void bm25_seam_share(int on)
{
    if (on) {
        g_bm25_seam_shared = 1u;
        __asm__ volatile("dsb ish" ::: "memory");
    } else {
        __asm__ volatile("dsb ish" ::: "memory");
        g_bm25_seam_shared = 0u;
    }
}

static void __attribute__((noinline)) seam_pace(unsigned int n)
{
    extern struct M68KState *__m68k_state;
    if (!bm25_seam_pace_here(bm25_on_cpu3()))
        return;
    uint64_t now;
    __asm__ volatile("isb; mrs %0, CNTVCT_EL0" : "=r"(now) :: "memory");
    const uint64_t start = bm25_pace_book(&g_pace, now, n);
    while (!bm25_pace_due(start, now)) {
        uint64_t isr;
        __asm__ volatile("mrs %0, ISR_EL1" : "=r"(isr));
        if (isr & 0x80u)
            break;                              /* an IRQ is pending at this core */
        const struct M68KState *m = __m68k_state;
        if (m) {
            uint32_t sr;
            __asm__ volatile("umov %w0, " REG_SR_ASM : "=r"(sr));   /* the guest's SR, live in v19 (RegLock.h) */
            if (bm25_pace_m68k_irq(m->INTF.ARM_err, m->INTF.ARM, m->INTF.PPC, m->INTF.IPL, sr))
                break;                          /* the guest takes an interrupt after this instruction */
        }
        __asm__ volatile("yield; isb; mrs %0, CNTVCT_EL0" : "=r"(now) :: "memory");
    }
}

static unsigned int p_read_8(unsigned int a)   { if (a < WIN_SIZE) seam_pace(1u);  return a_read_8(a); }
static unsigned int p_read_16(unsigned int a)  { if (a < WIN_SIZE) seam_pace(2u);  return a_read_16(a); }
static unsigned int p_read_32(unsigned int a)  { if (a < WIN_SIZE) seam_pace(4u);  return a_read_32(a); }
static uint64_t     p_read_64(unsigned int a)  { if (a < WIN_SIZE) seam_pace(8u);  return a_read_64(a); }
static uint128_t    p_read_128(unsigned int a) { if (a < WIN_SIZE) seam_pace(16u); return a_read_128(a); }

#define BM25_SEAM_CAP_DEFAULT   16000u

/* a decimal bootarg `token<digits>`: 1 and *v if present */
static int bootarg_dec(const char *token, uint32_t *v)
{
    extern const char *bm25_bootargs(void);
    const char *t = find_token(bm25_bootargs(), token);
    if (!t)
        return 0;
    uint32_t x = 0;
    for (const char *c = t + strlen(token); *c >= '0' && *c <= '9' && x < 100000000u; c++)
        x = x * 10u + (uint32_t)(*c - '0');
    *v = x;
    return 1;
}

static int seam_knob(const char *prop, const char *arg, uint32_t *v)
{
    extern int bm25_bigmig_u32(const char *name, uint32_t *v);
    const int p = bm25_bigmig_u32(prop, v);
    const int b = bootarg_dec(arg, v);
    return p | b;
}

#ifndef BM25_SEAM_MODE_DEFAULT
#define BM25_SEAM_MODE_DEFAULT 2u
#endif
void bm25_seam_mode_init(void)
{
    uint32_t mode = BM25_SEAM_MODE_DEFAULT, cpu, cap;
    if (seam_knob("seam-mode", "bm25_seam_mode=", &mode) && mode > 2u) {
        kprintf("[DE25] seam mode %u is not one of 0, 1, 2: M%u\n", mode, BM25_SEAM_MODE_DEFAULT);
        mode = BM25_SEAM_MODE_DEFAULT;
    }
    cpu = bm25_seam_preset_cpu(mode);               /* the preset ... */
    cap = bm25_seam_preset_cap(mode, BM25_SEAM_CAP_DEFAULT);
    (void)seam_knob("a3d-cpu", "bm25_a3d_cpu=", &cpu);
    const int cap_named = seam_knob("chip-read-cap-kbps", "bm25_chip_read_cap=", &cap);
    if (cpu != 2u && cpu != 3u) {                   /* ... each knob may override it */
        kprintf("[DE25] seam mode: a3d-cpu %u is not 2 or 3: %u\n", cpu, bm25_seam_preset_cpu(mode));
        cpu = bm25_seam_preset_cpu(mode);
    }
    if (cap && cap < BM25_PACE_KBPS_MIN)
        cap = BM25_PACE_KBPS_MIN;
    if (cap > BM25_PACE_KBPS_MAX)
        cap = BM25_PACE_KBPS_MAX;
    g_seam_a3d_cpu = cpu;
    g_seam_cap_kbps = cap;
    uint64_t frq = 0, now, tpb = 0;
    if (cap) {
        __asm__ volatile("mrs %0, CNTFRQ_EL0; isb; mrs %1, CNTVCT_EL0" : "=r"(frq), "=r"(now) :: "memory");
        tpb = bm25_pace_tpb(frq, cap);
        bm25_pace_init(&g_pace, tpb, now);
        ps_read_8 = p_read_8;
        ps_read_16 = p_read_16;
        ps_read_32 = p_read_32;
        ps_read_64 = p_read_64;
        ps_read_128 = p_read_128;
    }
    const int preset = cpu == bm25_seam_preset_cpu(mode) && cap == bm25_seam_preset_cap(mode, BM25_SEAM_CAP_DEFAULT);
#if BM25_PPC
    const int ppc = g_bm25_ppc_mode;
#else
    const int ppc = 0;
#endif
    kprintf("[DE25] seam mode M%u%s: 3D engine %s, seam lock %s; chip-read cap ",
            mode, preset ? "" : " with its knobs changed",
            ppc ? "on cpu2 (cpu3 runs the PPC)" : cpu == 3u ? "on cpu3 when free (crossed)" : "on cpu2 (own core)",
            ppc ? "on every chip cycle for the whole launch (PPC mode: the PPC reaches the seam from cpu3)"
                : cpu == 3u ? "on every chip cycle while the engine runs on cpu3"
                            : "only while cpu3 runs something that reaches the seam (nothing does: off)");
    if (cap)
        kprintf("%u KB/s (the 68k's chip-RAM reads, window and mirror, bytes-weighted: %u.%03u counter ticks a byte at "
                "CNTFRQ %u)%s\n", cap, (uint32_t)(tpb >> 16), (uint32_t)(((tpb & 0xFFFFu) * 1000u) >> 16), (uint32_t)frq,
                cap_named ? "" : " (M2's default)");
    else
        kprintf("off\n");
}

uint8_t pistorm_get_model() { return 0; }
void force_pistorm_model(uint8_t model) { (void)model; }
void ps_efinix_setup(uint8_t model) { (void)model; }
void ps_efinix_load(char *buffer, long length) { (void)buffer; (void)length; }
void ps_reset_state_machine() { }

void ps_housekeeper() { while (1) __asm__ volatile("wfe"); }

/* Upstream's soft reset (dadf0a0) calls this from MainLoop when INTF.RESET is set, which PiStorm's housekeeper does on
   the Amiga's /RST. Nothing sets it on this board: the guest's RESET instruction comes through ps_send_reset(). */
void ps_handle_kbreset(struct M68KState *ctx)
{
    ctx->INTF.RESET = 0;
    kprintf("[DE25] ps_handle_kbreset: INTF.RESET set, but nothing on this board sets it; cleared\n");
}

unsigned int ps_get_ipl_zero()
{
    if (!bm25_seam_va)
        return 1;
    uint32_t r = ipl_rd();
    for (int guard = 8; guard > 0; guard--) {   /* two equal reads: a torn IPL is not a level */
        uint32_t r2 = ipl_rd();
        if (r2 == r)
            break;
        r = r2;
    }
    if (!(r & 0x8u))
        seam_mark_reset();
    else
        g_seam_in_reset = 0;
    return g_seam_in_reset || (r & 7u) == 7u ||
           (g_ib_fab && !(g_ib_sh & 0x4000u) && (r & 7u) != 0u);   /* intena: levels 1-6 gated, 7 never */
}

static void ipl_apply(uint8_t level)
{
    extern struct M68KState *__m68k_state;
    g_ib_lvl = level;                           /* intena: the published level, before the gate */
    if (level < 7u) {
        g_ipl7_held = 0;
        if (g_ib_fab && !(g_ib_sh & 0x4000u))
            level = 0;                          /* intena: the guest's INTEN is off (Paula's is ours, on) */
        if (__m68k_state->INTF.IPL != level)
            __m68k_state->INTF.IPL = level;
        return;
    }
    if (__m68k_state->INTF.IPL)
        __m68k_state->INTF.IPL = 0;
    if (g_ipl7_held)
        return;                                 /* the same 7, already delivered */
    g_ipl7_held = 1;
    bm25_count(BM25_H_INT7);
    __m68k_state->INTF.ARM_err = 1;             /* taken once, at the loop's next look */
    (void)ps_read_16(0x00FFFFFEu);              /* the cart's int7_ack cycle */
}

void bm25_ipl_poll(void)
{
    extern struct M68KState *__m68k_state;
    if (!bm25_seam_va || g_seam_in_reset || !__m68k_state)
        return;
    uint32_t r = ipl_rd();
    uint32_t r2 = ipl_rd();
    if ((r & 7u) != (r2 & 7u))
        return;                                 /* torn: not a level */
    if (!(r2 & 0x8u)) {
        seam_mark_reset();
        return;
    }
    ipl_apply((uint8_t)(~r2 & 7u));
}

void bm25_tick_poll(void)
{
    extern struct M68KState *__m68k_state;
    if (!bm25_seam_va)
        return;
    if (g_ext_reset_latched)
        seam_leave_on_reset("a seam access");
    uint32_t r = ipl_rd();
    if (r & 0x8u) {
        if (g_self_reset == 2 || (g_self_reset == 1 && ++g_self_reset_age > 16u * bm25_ticks_per_ms)) {
            g_self_reset = 0;
            g_self_reset_age = 0;
        }
        if (g_seam_in_reset || !__m68k_state)
            return;
        uint32_t r2 = ipl_rd();
        if ((r & 0xFu) != (r2 & 0xFu))
            return;                             /* torn, or reset_n just fell: next tick */
        ipl_apply((uint8_t)(~r2 & 7u));
        return;
    }
    if (g_self_reset) {
        g_self_reset = 2;
        seam_mark_reset();
        return;
    }
    seam_leave_on_reset("the tick");
}

void bm25_ipl_irq(void)
{
    extern struct M68KState *__m68k_state;
    if (!bm25_seam_va)
        return;
    bm25_count(BM25_H_IPL_IRQS);
    uint32_t r = ipl_rd();              /* clears the fabric's change latch */
    if (g_ext_reset_latched)
        seam_leave_on_reset("the IPL interrupt");
    if (!(r & 0x8u)) {
        if (g_self_reset) {
            g_self_reset = 2;
            seam_mark_reset();
            return;
        }
        seam_leave_on_reset("the IPL interrupt");
    }
    if (g_seam_in_reset || !__m68k_state)
        return;
    uint32_t r2 = ipl_rd();
    if ((r & 0xFu) != (r2 & 0xFu))
        return;                                 /* torn: the next edge (or the tick) settles it */
    ipl_apply((uint8_t)(~r2 & 7u));
}

int bm25_seam_wait_alive(uint32_t ms)
{
    if (!bm25_seam_va)
        return 1;
    uint64_t frq, t0, t;
    __asm__ volatile("mrs %0, CNTFRQ_EL0; mrs %1, CNTPCT_EL0" : "=r"(frq), "=r"(t0));
    do {
        if (SEAM_RD(OFF_IPL) & 0x8u)
            return 1;
        __asm__ volatile("isb; mrs %0, CNTPCT_EL0" : "=r"(t));
    } while (t - t0 < frq / 1000u * ms);
    return 0;
}

extern struct ExpansionBoard **board;
extern int board_idx;
extern struct ExpansionBoard *__boards_start;
extern uint32_t overlay;

void ps_send_reset()
{
    kprintf("[DE25] RESET instruction: pulsing the chipset reset\n");
    cm_leave();             /* chipmirror: the overlay comes back with the reset; the next attempt re-checks it */
    if (bm25_seam_va) {
        g_self_reset_age = 0;   /* the tick must not take this pulse for an external reset  */
        g_self_reset = 1;       /* (age first: the tick may run between these two stores)   */
        for (uint32_t guard = XACT_TIMEOUT; (SEAM_RD(OFF_STATUS) & 0x1u) && --guard; )
            ;
        SEAM_WR(OFF_OVL, 0x2u);
        for (int guard = 256; guard > 0 && (SEAM_RD(OFF_IPL) & 0x8u); guard--)
            ;
        seam_mark_reset();
        if (bm25_seam_wait_alive(20)) {
            g_seam_in_reset = 0;
            g_self_reset = 0;
            g_self_reset_age = 0;
        }
    }
    {
#if BM25_PPC
        extern void bm25_ppc_guest_reset(void);
        bm25_ppc_guest_reset();
#endif
        extern void bm25_a3d_guest_reset(void);
        bm25_a3d_guest_reset();
        extern void bm25_cpuram_reset(void);
        bm25_cpuram_reset();
        extern void bm25_bigmighd_reset(void);
        bm25_bigmighd_reset();
        extern void bm25_sharedb_reset(void);
        bm25_sharedb_reset();
        extern void bm25_dtree_reset(void);
        bm25_dtree_reset();
        extern void bm25_fpres_reset(void);
        bm25_fpres_reset();
        extern void bm25_vbr_reset(void);
        bm25_vbr_reset();
        extern void bm25_zz9000_reset(void);
        bm25_zz9000_reset();
#ifdef BM25_OMMX2
        extern void ommx2_a64_report(void);
        extern void ommx2_a64_reset(void);
        ommx2_a64_report();
        ommx2_a64_reset();
#endif
        extern void bm25_uaesnd_reset(void);
        bm25_uaesnd_reset();
    }
    overlay = 1;
    board = &__boards_start;
    board_idx = 0;
}

void ps_pulse_reset() { ps_send_reset(); }

void ps_setup_protocol()
{
    overlay = 1;
    board = &__boards_start;
    board_idx = 0;
}
void ps_memtest(unsigned int test_size) { (void)test_size; }
void ps_buptest(unsigned int test_size, unsigned int maxiter) { (void)test_size; (void)maxiter; }
