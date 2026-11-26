/*
    Copyright © 2026 Ruben Aparicio (@raparici)

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

/* Core #1's park handshake: the Main changes the CPU clock while core #1 waits with no bridge access (Linux 6.x gates the bridge clock during the step). */

#include <stdint.h>
#include "support.h"
#include "amiga_memmap.h"
#include "jit_levers.h"

#if defined(__arm__) && !defined(__aarch64__) && !defined(__APPLE__)
#define HQ_TEXT __attribute__((section(".hostq_tail_text"), noinline))
#define HQ_DATA __attribute__((section(".hostq_tail_data")))
#else
#define HQ_TEXT __attribute__((noinline))
#define HQ_DATA
#endif

#if defined(DE10NANO) && defined(CHIPSET_AXI)
#define HQ_DE10 1
void seam_drain_public(void);               /* src/pistorm/chipset_backend_axi.c */
void hostq_clock_refresh(void);             /* src/de10nano/start_de10nano.c: cpu_clock_refresh() */
#ifdef EMU68_A3D
uint32_t a3d_backend_id(void);              /* src/de10nano/agent3d (a3d_agent.h) */
uint32_t a3d_plat_gpu_rd(uint32_t off);
#define HQ_A3D_BE_FABRIC  2u                /* a3d_abi.h A3D_BE_FABRIC */
#define HQ_FAB_STATUS     0x010u            /* a3d_be_fabric.c FAB_STATUS: read-only */
#endif
#define HQ_SEAM_STATUS    (0xC0000000u + 0x10u)   /* chipset_backend_axi.c AXI_SEAM_BASE + OFF_STATUS: the non-blocking alias */
#else
#define HQ_DE10 0
#endif

#define HQ_W(off) ((volatile uint32_t *)(LAUNCH_HEALTH_MIRROR_VA + (off)))

static uint32_t s_gen HQ_DATA;              /* the last generation acted on */
static uint32_t s_parks HQ_DATA, s_cancels HQ_DATA, s_timeouts HQ_DATA;

static inline uint32_t hq_ccnt(void)
{
    uint32_t c;
    __asm__ volatile("mrc p15, 0, %0, c9, c13, 0" : "=r"(c));      /* PMCCNTR */
    return c;
}

static HQ_TEXT uint32_t hq_host_word(uint32_t off)  /* a word the Main wrote (LE), from DDR: its line invalidated first */
{
    volatile uint32_t *p = HQ_W(off);
    arm_flush_cache((uintptr_t)p, 4);
    return __builtin_bswap32(*p);
}

static HQ_TEXT void hq_done(uint32_t gen, uint32_t us)
{
    HQ_W(HOSTQ_LEN_OFFSET)[0] = us;
    HQ_W(HOSTQ_PARKS_OFFSET)[0] = s_parks;
    HQ_W(HOSTQ_CANCELS_OFFSET)[0] = s_cancels;
    HQ_W(HOSTQ_TIMEOUTS_OFFSET)[0] = s_timeouts;
    __asm__ volatile("dsb" ::: "memory");
    HQ_W(HOSTQ_DONE_OFFSET)[0] = (HOSTQ_DONE_MAGIC << 16) | gen;     /* last: the Main waits for it */
    arm_flush_cache(LAUNCH_HEALTH_MIRROR_VA + HOSTQ_ACK_OFFSET, 32);
}

HQ_TEXT void hostq_tick(void)
{
    const uint32_t req = hq_host_word(HOSTQ_REQ_OFFSET);
    const uint32_t gen = req & 0xFFFFu;
    if ((req >> 16) != HOSTQ_REQ_MAGIC || gen == 0u || gen == s_gen)
        return;
    s_gen = gen;
    const uint32_t rel = (HOSTQ_REL_MAGIC << 16) | gen;
    if (hq_host_word(HOSTQ_REL_OFFSET) == rel) {     /* 2. the Main gave up before this tick came round */
        s_cancels++;
        hq_done(gen, 0u);
        return;
    }
    /* 3. nothing of ours left on the bridge */
#if HQ_DE10
    seam_drain_public();
    (void)rd32le(HQ_SEAM_STATUS);
#ifdef EMU68_A3D
    if (a3d_backend_id() == HQ_A3D_BE_FABRIC)
        (void)a3d_plat_gpu_rd(HQ_FAB_STATUS);
#endif
#endif
    __asm__ volatile("dsb sy" ::: "memory");
    /* 4. */
    HQ_W(HOSTQ_ACK_OFFSET)[0] = (HOSTQ_ACK_MAGIC << 16) | gen;
    arm_flush_cache(LAUNCH_HEALTH_MIRROR_VA + HOSTQ_ACK_OFFSET, 4);
    uint32_t per_us = g_cntfrq_hz / 1000000u;
    if (per_us == 0u) per_us = 1u;
    uint32_t delay = per_us * 20u;
    const uint32_t bound = (2u * g_cntfrq_hz < g_cpu_hz) ? 1464844u : 93750000u;
    uint32_t acc = 0u, rem = 0u, spins = 0u, t = hq_ccnt();
    int released = 0;
    for (;;) {
        uint32_t t1;
        do { t1 = hq_ccnt(); } while (t1 - t < delay);
        const uint32_t d = (t1 - t) + rem;
        t = t1;
        acc += d >> 6;
        rem = d & 63u;
        if (hq_host_word(HOSTQ_REL_OFFSET) == rel) { released = 1; break; }
        if (acc >= bound) break;
        spins++;
    }
    /* 6. */
    const uint32_t us = (acc / per_us) * 64u + ((acc % per_us) * 64u) / per_us;
    s_parks++;
    if (!released) s_timeouts++;
#if HQ_DE10
    hostq_clock_refresh();
#endif
    ipl_poll_countdown = 0;
    hq_done(gen, us);
}
