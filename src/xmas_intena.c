/*
    Copyright © 2026 Ruben Aparicio (@raparici)

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

/* Folds exec's Disable() / Enable() INTENA write pair, and bounds the time between two IPL polls. */

#include <stdint.h>

#if defined(EMU68_XMAS_INTENA) && !defined(__aarch64__)
#include "jit_levers.h"                     /* ipl_poll_countdown */

#define XI_INTENA   0x00DFF09Au
#define XI_DISABLE  0x4000u                 /* INTENA: SETCLR 0, bit 14 INTEN -- exec's Disable() */
#define XI_TEXT __attribute__((section(".xmas_tail_text"), noinline))
#define XI_SLOW __attribute__((section(".xmas_tail_text.1"), noinline))
#define XI_DATA __attribute__((section(".xmas_tail_data")))

extern unsigned int __real_ps_read_8(unsigned int address);
extern unsigned int __real_ps_read_16(unsigned int address);
extern unsigned int __real_ps_read_32(unsigned int address);
extern void __real_ps_write_8(unsigned int address, unsigned int data);
extern void __real_ps_write_16(unsigned int address, unsigned int data);
extern void __real_ps_write_32(unsigned int address, unsigned int data);
extern int  __real_chipset_pending_ipl(void);
extern void __real_chipset_ack_ipl(int level);
extern unsigned int __real_ps_get_ipl_zero(void);
extern void __real_ps_pulse_reset(void);
#if defined(CHIPSET_AXI)
extern void __real_seam_drain_public(void);
extern void __real_seam_flush_bridge(void);
#endif

/* 1 = a Disable() store ($4000 to INTENA) is held: the guest's INTEN is clear, Paula's is not yet */
uint32_t g_xi_held XI_DATA;
static uint32_t g_xi_polls XI_DATA;         /* IPL polls answered in this held window */
uint32_t g_xi_st XI_DATA;
static uint32_t g_xi_land_t XI_DATA;        /* PMCCNTR at the Enable() that set XI_ST_LAND */
#define XI_ST_SETTLE 1u                     /* released since the last poll: REG_IPL may still show the level from before */
#define XI_ST_CLEAR  2u                     /* a CLR of bit 14 went out: INTEN is clear at Paula too */
#define XI_ST_LAND   4u                     /* a SET of bit 14 ended that; the write may still be on its way */
#define XI_ST_MISSED 8u                     /* a poll fell in a window with the guest's INTEN clear: look again at the Enable() */
#define XI_LAND_CYC  3000u

#define XI_HOLD_POLLS   8u                  /* 8 polls = 256 unit exits at the default "JIT Poll" (32) */
#define XI_SETTLE_POLLS 8u

#define XI_RD(sz, fn, a)     fn(a)
#define XI_WR(sz, fn, a, d)  fn((a), (d))
#define XI_IPL()             __real_chipset_pending_ipl()
#define XI_RECENT(t)         (xi_now() - (t) < XI_LAND_CYC)
static inline uint32_t xi_now(void) { uint32_t c; __asm__ volatile("mrc p15, 0, %0, c9, c13, 0" : "=r"(c)); return c; }

#if defined(EMU68_BUS_BUDGET)
static int32_t g_bb_none XI_DATA;
int32_t *g_bb_budget XI_DATA = &g_bb_none;
#define xi_charge() do { int32_t *const q_ = g_bb_budget; const int32_t n_ = *q_ - 1; *q_ = n_; \
                         if (__builtin_expect(n_ <= 0, 0)) ipl_poll_countdown = 0; } while (0)
#else
#define xi_charge() ((void)0)
#endif

/* the slow paths (XI_SLOW), after the wrappers */
XI_SLOW static void xi_release_slow(void);
XI_SLOW static void xi_intena_w16(unsigned int address, unsigned int data);
XI_SLOW static int xi_poll_slow(int level);
#define xi_release() do { if (__builtin_expect(g_xi_held != 0u, 0)) xi_release_slow(); } while (0)

XI_TEXT void __wrap_ps_write_16(unsigned int address, unsigned int data)
{
    if (__builtin_expect(address == XI_INTENA, 0)) {
        xi_intena_w16(address, data);
        return;
    }
    xi_charge();                                            /* before the release: the common path stays frameless */
    xi_release();
    XI_WR(2u, __real_ps_write_16, address, data);
}
XI_TEXT void __wrap_ps_write_8(unsigned int address, unsigned int data)  { xi_charge(); xi_release(); XI_WR(1u, __real_ps_write_8, address, data); }
XI_TEXT void __wrap_ps_write_32(unsigned int address, unsigned int data) { xi_charge(); xi_release(); XI_WR(4u, __real_ps_write_32, address, data); }
XI_TEXT unsigned int __wrap_ps_read_8(unsigned int address)  { xi_charge(); xi_release(); return XI_RD(1u, __real_ps_read_8, address); }
XI_TEXT unsigned int __wrap_ps_read_16(unsigned int address) { xi_charge(); xi_release(); return XI_RD(2u, __real_ps_read_16, address); }
XI_TEXT unsigned int __wrap_ps_read_32(unsigned int address) { xi_charge(); xi_release(); return XI_RD(4u, __real_ps_read_32, address); }

XI_TEXT int __wrap_chipset_pending_ipl(void)
{
    const int level = XI_IPL();
    if (__builtin_expect((g_xi_held | g_xi_st) != 0u, 0))
        return xi_poll_slow(level);
    return level;
}
XI_TEXT unsigned int __wrap_ps_get_ipl_zero(void)
{
    const unsigned int z = __real_ps_get_ipl_zero();
    if (__builtin_expect(g_xi_held != 0u, 0) && !z && XI_IPL() < 7)
        return 1u;
    return z;
}
XI_TEXT void __wrap_chipset_ack_ipl(int level) { xi_release(); __real_chipset_ack_ipl(level); }
XI_TEXT void __wrap_ps_pulse_reset(void)       { xi_release(); __real_ps_pulse_reset(); }

#if defined(CHIPSET_AXI)
/* hostq's park: nothing may be held across it (the drain is "no bridge access in flight") */
XI_TEXT void __wrap_seam_drain_public(void) { xi_release(); __real_seam_drain_public(); }
XI_TEXT void __wrap_seam_flush_bridge(void)
{
    if (g_xi_held) { g_xi_held = 0u; }
    g_xi_st = 0u;
    __real_seam_flush_bridge();
}
#endif

XI_SLOW static void xi_release_slow(void)
{
    g_xi_held = 0u;
    g_xi_st = (g_xi_st & XI_ST_MISSED) | XI_ST_SETTLE | XI_ST_CLEAR;
    XI_WR(2u, __real_ps_write_16, XI_INTENA, XI_DISABLE);
}

XI_SLOW static int xi_poll_slow(int level)
{
    if (g_xi_held) {
        if (level >= 7) return level;                       /* the cartridge's NMI: chipset_ack_ipl releases */
        g_xi_st |= XI_ST_MISSED;
        if (++g_xi_polls >= XI_HOLD_POLLS) {
            xi_release_slow();
#if defined(CHIPSET_AXI)
            __real_seam_drain_public();                     /* landed before the next poll, whatever the guest does */
#endif
        }
        return 0;
    }
    const uint32_t st = g_xi_st;
    g_xi_st = (st & XI_ST_CLEAR) ? (XI_ST_CLEAR | XI_ST_MISSED) : 0u;
    if ((st & XI_ST_SETTLE) && level > 0 && level < 7) {
        for (unsigned int n = XI_SETTLE_POLLS; n != 0u && level > 0 && level < 7; n--)
            level = XI_IPL();
    }
    if ((st & XI_ST_LAND) && level == 0 && XI_RECENT(g_xi_land_t)) {
#if defined(CHIPSET_AXI)
        __real_seam_drain_public();                         /* the $C000 has reached Paula */
#endif
        for (unsigned int n = XI_SETTLE_POLLS; n != 0u && level == 0; n--)
            level = XI_IPL();
    }
    return level;
}

XI_SLOW static void xi_enabled(void)
{
    const uint32_t st = g_xi_st;
    if (st & XI_ST_MISSED) {
        ipl_poll_countdown = 0;
#if defined(EMU68_BUS_BUDGET)
        *g_bb_budget = 0;
#endif
    }
    if (st & XI_ST_CLEAR) {
        g_xi_land_t = xi_now();
        g_xi_st = XI_ST_LAND;
    } else {
        g_xi_st = st & XI_ST_LAND;                          /* a folded pair: an earlier Enable() may still be on its way */
    }
}

/* a 16-bit write to INTENA: hold, fold or release-and-send */
XI_SLOW static void xi_intena_w16(unsigned int address, unsigned int data)
{
    const unsigned int v = data & 0xFFFFu;
    if (v == XI_DISABLE) {
        if (!g_xi_held) g_xi_polls = 0u;                    /* a nested Disable() does not restart the bound */
        g_xi_held = 1u;
        return;
    }
    if (g_xi_held && (v & 0xC000u) == 0xC000u) {
        g_xi_held = 0u;
        XI_WR(2u, __real_ps_write_16, address, data);
        xi_enabled();
        return;
    }
    xi_release();
    XI_WR(2u, __real_ps_write_16, address, data);
    if ((v & 0xC000u) == 0xC000u) xi_enabled();             /* INTEN set again: whatever level REG_IPL shows is wanted */
    else if (v & XI_DISABLE) g_xi_st |= XI_ST_CLEAR;        /* $4020, $7FFF: INTEN cleared, not held */
}

#endif /* EMU68_XMAS_INTENA && !__aarch64__ */
