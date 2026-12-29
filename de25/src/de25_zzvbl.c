/*
    Copyright © 2026 Ruben Aparicio (@raparici)

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

/* DE25-Nano: the ZZ9000's vertical blank wait, made idle. */

#include <stdint.h>
#include <stddef.h>
#include "M68k.h"
#include "de25_hdmivbl.h"

void kprintf(const char *fmt, ...);
extern unsigned int (*ps_read_16)(unsigned int address);
extern uint64_t g_bm25_irq_ticks;           /* de25_irq.c: the interrupts' own time */
uint32_t bm25_tick_count(void);
int bm25_tick_running(void);
extern const uint32_t bm25_ticks_per_ms;
int bm25_bootarg(const char *token);
int bm25_zz9000_hdmi_phase(uint32_t *since, uint32_t *frame, uint32_t *clk);

static inline uint64_t zv_cnt(void)
{
    uint64_t c;
    __asm__ volatile("isb; mrs %0, CNTVCT_EL0" : "=r"(c) :: "memory");
    return c;
}

uint32_t g_bm25_zp_total;                   /* every access, cumulative (the idle wait's "nothing in between") */
static struct hv_seen zv_hs;        /* (defined below, with its initializer) */

#define ZU_X        0x0000001000000000ull
#define ZU_SCAN     0x8000u         /* a unit's code is searched back this far at most */
static uint64_t zu_page_ok = 1;     /* the last page AT found readable (1 = none) */
static int zu_readable(uintptr_t a)
{
    const uint64_t pg = a & ~0xFFFull;
    if (pg == zu_page_ok)
        return 1;
    uint64_t par;
    __asm__ volatile("at s1e1r, %1; isb; mrs %0, PAR_EL1" : "=r"(par) : "r"((uint64_t)pg) : "memory");
    if (par & 1u)
        return 0;
    zu_page_ok = pg;
    return 1;
}
static inline int zu_is_head(uintptr_t h)
{
    const uintptr_t c = h + offsetof(struct M68KTranslationUnit, mt_HostCode);
    return *(const volatile uint64_t *)(h + offsetof(struct M68KTranslationUnit, mt_HostEntryPoint)) == (c | ZU_X);
}
static const struct M68KTranslationUnit *zu_scan(uint64_t elr)
{
    if (!(elr & ZU_X))
        return NULL;
    const uintptr_t d = elr & ~ZU_X;
    for (uintptr_t c = d & ~63ull; d - c < ZU_SCAN; c -= 64u) {
        const uintptr_t h = c - offsetof(struct M68KTranslationUnit, mt_HostCode);
        if (!zu_readable(h + offsetof(struct M68KTranslationUnit, mt_HostEntryPoint)))
            return NULL;
        if (zu_is_head(h))
            return (const struct M68KTranslationUnit *)h;
    }
    return NULL;
}
static struct { uint64_t elr; uintptr_t h; } zu_cache[4];
static uint32_t zu_next;
static const struct M68KTranslationUnit *zp_unit_of(uint64_t elr)
{
    for (uint32_t i = 0; i < 4u; i++)
        if (zu_cache[i].elr == elr && zu_cache[i].h && zu_is_head(zu_cache[i].h))
            return (const struct M68KTranslationUnit *)zu_cache[i].h;
    const struct M68KTranslationUnit *u = zu_scan(elr);
    if (u) {
        zu_cache[zu_next & 3u].elr = elr;
        zu_cache[zu_next & 3u].h = (uintptr_t)u;
        zu_next++;
    }
    return u;
}

#define ZV_POLL_US      32u         /* the beam re-read while waiting                                             */
#define ZV_TIGHT_US     20u         /* a loop's reads at most this far apart (the interrupts' own time not counted) */
#define ZV_MAX_US       2000u
#define ZV_RUN_CAP_MS   60u         /* a run waiting longer than this stops waiting (the driver's guard then rules) */
#define ZV_PPI          27u         /* the EL1 virtual timer: the wait's own wake-up (a wfi ends on it)            */
#define ZV_PPI_PRIO     0xC0u       /* below the tick's and the IPL's 0x80: any other pending interrupt shows first */

static struct {
    uint64_t elr;                   /* the last 0x4C read's JIT site */
    uintptr_t unit;                 /* ...and its translation unit (0: not found -- then the ELR alone) */
    uint64_t t_end;                 /* when it returned */
    uint64_t irq_end;               /* g_bm25_irq_ticks then */
    uint64_t run_t0;                /* when this run's first read came */
    uint32_t acc;                   /* g_bm25_zp_total during it */
    uint32_t v;                     /* the value it returned */
    uint32_t run;                   /* reads in this run: same site, same value, tight, nothing in between */
} zv;
static uint64_t zv_f, zv_poll, zv_tight, zv_max, zv_cap, zv_tick_period;
static int zv_off = -1;             /* -1 = not asked yet; 1 = bootarg bm25_vbl_poll */
static int zv_timer;                /* the virtual timer's PPI is enabled in this core's redistributor */
extern uintptr_t bm25_gicr_va;      /* de25_irq.c: this core's redistributor; 0 = no tick (and no wake-up timer) */

static uint32_t zv_beam(void)
{
    const unsigned vpos = ((ps_read_16(0x00DFF004u) & 7u) << 8) | (ps_read_16(0x00DFF006u) >> 8);
    return vpos < 26u;
}

#define ZV_HV_MIN_US    2u          /* the shortest sleep to a predicted change (a prediction a raster switch made early) */
static int zv_hdmi;                 /* 1 = the HDMI first (set by zv_init) */
static uint64_t zv_hvmin;
static struct hv_seen zv_hs = { 0u, 0u, -1, 0u, 0u, 0u, 0u, 0u, 0u, 0u };  /* the last HDMI reading (de25_hdmivbl.h hv_read) */
static int zv_cut;
static uint32_t zv_read(uint64_t *nx, int cut)
{
    if (zv_hdmi) {
        uint32_t since, frame, clk, n;
        if (bm25_zz9000_hdmi_phase(&since, &frame, &clk)) {
            uint64_t gap = 2u * zv_tick_period;
            if (cut && zv_frame_mhz(frame, clk)) {
                const uint64_t g = (uint64_t)hv_cut_gap(frame) * zv_f / clk;
                if (g > gap)
                    gap = g;
            }
            const int s = hv_read(&zv_hs, since, frame, clk, zv_cnt(), gap, &n);
            if (s >= 0) {
                uint64_t t = (uint64_t)n * zv_f / clk + zv_f / 1000000u;
                *nx = t < zv_hvmin ? zv_hvmin : t;
                return (uint32_t)s;
            }
        }
    }
    *nx = 0;
    return zv_beam();
}

static void zv_init(void)
{
    __asm__ volatile("mrs %0, CNTFRQ_EL0" : "=r"(zv_f));
    zv_poll = zv_f / 1000000u * ZV_POLL_US;
    zv_tight = zv_f / 1000000u * ZV_TIGHT_US;
    zv_max = zv_f / 1000000u * ZV_MAX_US;
    zv_cap = zv_f / 1000u * ZV_RUN_CAP_MS;
    zv_tick_period = zv_f / (1000u * bm25_ticks_per_ms);
    zv_hvmin = zv_f / 1000000u * ZV_HV_MIN_US;
    zv_hdmi = bm25_bootarg("bm25_vbl_beam") ? 0 : 1;
    {
        uint32_t since = 0, frame = 0, clk = 0;
        const int rb = bm25_zz9000_hdmi_phase(&since, &frame, &clk);
        const uint32_t mhz = rb ? zv_frame_mhz(frame, clk) : 0u;
        kprintf("[DE25] ZZ9000: vertical-blank source: %s (readback %s, the raster %u.%03u Hz)\n",
                !zv_hdmi ? "the chipset's beam (bootarg bm25_vbl_beam)"
                : rb ? "the HDMI scan-out's VS: from 9 lines before its latch edge to 1 line after it"
                     : "the chipset's beam (no scan-out readback: a core older than r36)",
                rb ? "yes" : "no", mhz / 1000u, mhz % 1000u);
    }
    /* no tick, no wait: a wfi with no interrupt to end it would never return */
    zv_off = bm25_bootarg("bm25_vbl_poll") || !bm25_gicr_va || !bm25_tick_running() ? 1 : 0;
    __asm__ volatile("msr CNTV_CTL_EL0, %0; isb" :: "r"(0ull) : "memory");
    if (!zv_off && bm25_gicr_va) {
        volatile uint32_t *pr = (volatile uint32_t *)(bm25_gicr_va + 0x10000u + 0x400u + (ZV_PPI & ~3u));
        uint32_t w = __builtin_bswap32(*pr);
        w = (w & ~(0xFFu << ((ZV_PPI & 3u) * 8u))) | (ZV_PPI_PRIO << ((ZV_PPI & 3u) * 8u));
        *pr = __builtin_bswap32(w);
        volatile uint32_t *grp = (volatile uint32_t *)(bm25_gicr_va + 0x10000u + 0x080u);
        *grp = __builtin_bswap32(__builtin_bswap32(*grp) | (1u << ZV_PPI));
        *(volatile uint32_t *)(bm25_gicr_va + 0x10000u + 0x100u) = __builtin_bswap32(1u << ZV_PPI);
        __asm__ volatile("dsb sy" ::: "memory");
        zv_timer = 1;
    }
    kprintf("[DE25] ZZ9000: vertical-blank status %s (beam re-read every %u us inside a wait, tight %u us; wake-up %s)\n",
            zv_off ? "polled as before (bm25_vbl_poll, or no tick)" : "waits idle inside a polling loop's reads",
            ZV_POLL_US, ZV_TIGHT_US, zv_timer ? "the virtual timer, PPI 27" : "the tick only");
}

#if BM25_PPC
int bm25_ppc_l2_open(void);
#endif
static inline int zv_guest_irq(void)
{
    extern struct M68KState *__m68k_state;
    const struct M68KState *c = __m68k_state;
    if (!c || !c->INT64)
        return 0;
    if (c->INTF.ARM_err)
        return 1;                       /* level 7: always taken */
    unsigned lvl = c->INTF.IPL;
    if (c->INTF.ARM && lvl < 6u)
        lvl = 6u;                       /* ProcessIRQ's own order (ExecutionLoop.c) */
    else if (c->INTF.PPC && lvl < 2u
#if BM25_PPC
             && bm25_ppc_l2_open()
#endif
            )
        lvl = 2u;
    uint32_t sr;
    __asm__ volatile("umov %w0, " REG_SR_ASM : "=r"(sr));
    return lvl == 7u || lvl > ((sr >> 8) & 7u);
}

static uint32_t zv_wait(uint32_t v, uint64_t nx)
{
    const uint64_t t0 = zv_cnt();
    uint64_t next = t0 + (nx ? nx : zv_poll);
    for (;;) {
        uint64_t hp, isr;
        __asm__ volatile("mrs %0, S3_0_C12_C12_2" : "=r"(hp));     /* ICC_HPPIR1_EL1 */
        __asm__ volatile("mrs %0, ISR_EL1" : "=r"(isr));
        hp &= 0xFFFFFFu;
        if ((hp < 1020u && hp != ZV_PPI) || (isr & 0x100u) || zv_guest_irq()) {   /* or a guest interrupt request */
            zv_cut = 1;                     /* vsyncfix: the loop's next read may have lost the window to a handler */
            break;
        }
        const uint64_t now = zv_cnt();
        if (now - t0 >= zv_max) {
            break;
        }
        if (now >= next) {
            const uint32_t v2 = zv_read(&nx, 0);
            if (v2 != v) {
                v = v2;
                break;
            }
            next = zv_cnt() + (nx ? nx : zv_poll);
            continue;
        }
        if (zv_timer)
            __asm__ volatile("msr CNTV_CVAL_EL0, %0; msr CNTV_CTL_EL0, %1; isb" :: "r"(next), "r"(1ull) : "memory");
        __asm__ volatile("dsb sy; wfi" ::: "memory");
        if (zv_timer)
            __asm__ volatile("msr CNTV_CTL_EL0, %0; isb" :: "r"(0ull) : "memory");   /* its line drops: not taken */
    }
    return v;
}

/* the card model's vblank_read (zz_card.c, register 0x4C), from de25_zz9000.c's trap */
uint32_t bm25_zzvbl_status(void *ud)
{
    (void)ud;
    if (__builtin_expect(zv_off < 0, 0))
        zv_init();
    uint64_t elr;
    __asm__ volatile("mrs %0, ELR_EL1" : "=r"(elr));
    const uintptr_t unit = (uintptr_t)zp_unit_of(elr);
    uint64_t nx;
    /* vsyncfix: the read after a wait an interrupt cut, from the same loop (its unit, or the ELR) */
    const int cut = zv_cut && (unit ? unit == zv.unit : elr == zv.elr);
    zv_cut = 0;
    uint32_t v = zv_read(&nx, cut);
    const uint64_t now = zv_cnt();
    const uint64_t irq_dt = g_bm25_irq_ticks - zv.irq_end;
    const uint64_t gap = now - zv.t_end;
    const int tight = gap < zv_tight + irq_dt;
    const int same = unit ? unit == zv.unit : elr == zv.elr;     /* the same loop: its unit (unrolled copies), or the ELR */
    if (same && v == zv.v && tight && g_bm25_zp_total == zv.acc + 1u) {
        zv.run++;
    } else {
        zv.run = 1;
        zv.run_t0 = now;
    }
    if (zv.run >= 3u && !zv_off && now - zv.run_t0 < zv_cap && !zv_guest_irq()) {
        const uint32_t v2 = zv_wait(v, nx);
        if (v2 != v) {
            v = v2;
            zv.run = 1;
            zv.run_t0 = zv_cnt();
        }
    }
    zv.elr = elr;
    zv.unit = unit;
    zv.v = v;
    zv.acc = g_bm25_zp_total;
    zv.t_end = zv_cnt();
    zv.irq_end = g_bm25_irq_ticks;
    return v;
}
