/*
    Copyright © 2026 Ruben Aparicio (@raparici)

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

/* DE25-Nano: the scan-out's state, which a page flip waits for. */

#ifndef DE25_VSPHASE_H
#define DE25_VSPHASE_H

#include <stdint.h>
#include "de25_zzlatch.h"

#define ZV_SEAM_OFF     0x00400000u     /* the readback's page in the seam window                                    */
#define ZV_ID           0x00u
#define ZV_FBX          0x04u
#define ZV_NXT          0x08u
#define ZV_LAT          0x0Cu
#define ZV_CNT          0x10u
#define ZV_SINCE        0x14u
#define ZV_FRAME        0x18u
#define ZV_FLAGS        0x1Cu
#define ZV_CLK          0x20u
#define ZV_MAGIC        0x5653u         /* "VS" */
#define ZV_CAPS_NEED    0x07u

/* the ID word: 1 = the guard may use the readback */
static inline int zv_id_ok(uint32_t id)
{
    return (id >> 16) == ZV_MAGIC && ((id >> 8) & 0xFFu) >= 1u && (id & ZV_CAPS_NEED) == ZV_CAPS_NEED;
}

/* the three bases of one decision, read in this order */
struct zv_read {
    uint32_t fbx, nxt, lat;
};

#define ZV_GO           0               /* nothing the scaler reads or will copy overlaps the write                  */
#define ZV_HOLD         1               /* it overlaps LAT or NXT: ask again after the next edge                     */
#define ZV_FLIGHT       2               /* the last push is not at the fabric yet: ask again in microseconds         */

static inline void zv_range(const struct zl *z, uint32_t off, uint32_t shown_lo, uint32_t shown_hi, uint32_t *lo,
                            uint32_t *hi)
{
    for (uint32_t i = 0; i < ZL_HIST; i++)
        if (z->hi[i] > z->lo[i] && z->lo[i] == off) {
            *lo = z->lo[i];
            *hi = z->hi[i];
            return;
        }
    *lo = off;
    *hi = off + (shown_hi - shown_lo);
}

static inline int zv_decide(const struct zl *z, uint32_t vram_pa, uint32_t vram_size, uint32_t shown_lo,
                            uint32_t shown_hi, const struct zv_read *r, uint32_t lo, uint32_t hi, uint32_t *held)
{
    const uint32_t shown_abs = vram_pa + shown_lo;
    if (r->fbx != shown_abs && r->fbx - vram_pa < vram_size)
        return ZV_FLIGHT;               /* a VRAM base, not the last push's: that push's seam writes have not landed */
    uint32_t b[2];
    b[0] = r->lat;
    b[1] = r->nxt;
    for (uint32_t i = 0; i < 2u; i++) {
        if (b[i] - vram_pa >= vram_size || b[i] == shown_abs)
            continue;                   /* not the card's VRAM (no framebuffer, Main's console), or the one on screen */
        uint32_t blo, bhi;
        zv_range(z, b[i] - vram_pa, shown_lo, shown_hi, &blo, &bhi);
        if (zl_ov(blo, bhi, lo, hi)) {
            *held = blo;
            return ZV_HOLD;
        }
    }
    return ZV_GO;
}

static inline int zv_touches_replaced(const struct zl *z, uint32_t lo, uint32_t hi)
{
    for (uint32_t i = 0; i < ZL_HIST; i++)
        if (z->hi[i] > z->lo[i] && zl_ov(z->lo[i], z->hi[i], lo, hi))
            return 1;
    return 0;
}

static inline uint32_t zv_frame_mhz(uint32_t frame, uint32_t clk)
{
    if (!clk || frame < clk / 250u || frame > clk / 20u)
        return 0;                       /* 4 .. 50 ms: anything else is a raster still settling, or no raster */
    return (uint32_t)(((uint64_t)clk * 1000u + frame / 2u) / frame);
}

static inline uint64_t zv_until_edge(uint32_t since, uint32_t frame, uint32_t clk, uint64_t cntfrq)
{
    uint64_t left = frame > since ? frame - since : 0u;
    const uint64_t min = clk / 50000u;
    if (left < min)
        left = min;
    return left * cntfrq / clk + cntfrq / 200000u;
}

#define ZV_FLIGHT_US    500u
struct zv_ops {
    uint32_t (*rd)(uint32_t off);       /* a 32-bit word of the readback                                              */
    uint64_t (*now)(void);              /* the counter                                                               */
    void (*wait_until)(uint64_t t);     /* until the counter reaches t (the firmware also honours a STOP there)      */
};
struct zv_res {
    uint32_t read;                      /* 1 = the fabric was read (the write touches a replaced buffer)             */
    uint32_t holds;                     /* 1 = it waited for LAT / NXT                                               */
    uint32_t flights;                   /* 1 = it waited for the last push to land                                   */
    uint32_t fb;                        /* 1 = the fabric said "wait" past the hold (or the push never landed): went */
    uint32_t fb_flight;                 /* 1 = it was the push that never landed                                     */
    uint32_t held;                      /* the BOARD offset of the buffer it last held for                           */
    uint64_t ticks;                     /* the time it waited                                                         */
};
static inline void zv_read3(struct zv_read *r, const struct zv_ops *o)
{
    r->fbx = o->rd(ZV_FBX);
    r->nxt = o->rd(ZV_NXT);
    r->lat = o->rd(ZV_LAT);
}
static inline void zv_guard(const struct zl *z, uint32_t vram_pa, uint32_t vram_size, uint32_t shown_lo,
                            uint32_t shown_hi, uint32_t lo, uint32_t hi, uint64_t hold, uint64_t flight_max,
                            uint64_t cntfrq, uint32_t clk, const struct zv_ops *o, struct zv_res *res)
{
    res->read = res->holds = res->flights = res->fb = res->fb_flight = res->held = 0;
    res->ticks = 0;
    if (!zv_touches_replaced(z, lo, hi))
        return;                         /* no buffer the scaler can read: no fabric read */
    res->read = 1;
    const uint64_t t0 = o->now(), fcap = t0 + flight_max;
    uint64_t cap = t0 + hold;
    for (;;) {
        struct zv_read r;
        zv_read3(&r, o);
        const int v = zv_decide(z, vram_pa, vram_size, shown_lo, shown_hi, &r, lo, hi, &res->held);
        if (v == ZV_GO)
            break;
        const uint64_t now = o->now();
        uint64_t until;
        if (v == ZV_FLIGHT) {
            if ((int64_t)(now - fcap) >= 0) {
                res->fb = res->fb_flight = 1;   /* the push never landed: go (the firmware falls back to v1) */
                break;
            }
            res->flights = 1;
            cap = now + hold;
            until = now + cntfrq / 500000u;
            if ((int64_t)(until - fcap) > 0)
                until = fcap;
        } else {
            if ((int64_t)(now - cap) >= 0) {
                res->fb = 1;            /* longer than any buffer can stay latched: go, as v1 would */
                break;
            }
            res->holds = 1;
            const uint32_t since = o->rd(ZV_SINCE);
            until = now + zv_until_edge(since, o->rd(ZV_FRAME), clk, cntfrq);
            if ((int64_t)(until - cap) > 0)
                until = cap;
        }
        o->wait_until(until);
    }
    res->ticks = o->now() - t0;
}

#endif /* DE25_VSPHASE_H */
