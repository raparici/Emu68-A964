/*
    Copyright © 2026 Ruben Aparicio (@raparici)

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

/* DE25-Nano: when a buffer the RTG scan-out replaced is off screen. */

#ifndef DE25_ZZLATCH_H
#define DE25_ZZLATCH_H

#include <stdint.h>

#define ZL_OUT_MHZ_DEFAULT  50000u      /* core r9..r31: 1080p50, htotal 2640 x vtotal 1125 at 148.5 MHz             */
#define ZL_OUT_MHZ_MIN      23000u      /* the bootarg's clamp: a 24 Hz film mode ...                                 */
#define ZL_OUT_MHZ_MAX     240000u      /* ... to 240 Hz                                                             */
#define ZL_MARGIN_US         1000u      /* the hold beyond one output frame (d is microseconds)                      */
#define ZL_HIST                 8u      /* replaced buffers remembered: 8 within one hold = pushes up to ~380 a second */

struct zl {
    uint64_t frame;                     /* one output frame, in counter ticks                                        */
    uint64_t hold;                      /* frame + margin: how long a replaced buffer may still be scanned out       */
    uint32_t out_mhz;                   /* the output's rate the two are computed from, mHz                          */
    uint32_t n;                         /* pushes that replaced a buffer (the ring's next slot: n % ZL_HIST)         */
    uint32_t lost;                      /* entries overwritten while still younger than the hold (never expected)    */
    uint32_t lo[ZL_HIST], hi[ZL_HIST];  /* the replaced buffers, BOARD offsets [lo, hi); lo == hi = an empty slot    */
    uint64_t t[ZL_HIST];                /* their push times (counter)                                                */
};

/* the bootarg's value: "50", "60", "59.94" -> mHz; 0 = not a number */
static inline uint32_t zl_parse_mhz(const char *s)
{
    uint32_t ip = 0, fp = 0, fd = 0;
    if (!s || *s < '0' || *s > '9')
        return 0;
    while (*s >= '0' && *s <= '9' && ip < 100000u)
        ip = ip * 10u + (uint32_t)(*s++ - '0');
    if (*s == '.')
        for (s++; *s >= '0' && *s <= '9'; s++)
            if (fd < 3u) {
                fp = fp * 10u + (uint32_t)(*s - '0');
                fd++;
            }
    while (fd < 3u) {
        fp *= 10u;
        fd++;
    }
    return ip * 1000u + fp;
}

static inline void zl_setup(struct zl *z, uint64_t cntfrq, uint32_t out_mhz)
{
    if (!out_mhz)
        out_mhz = ZL_OUT_MHZ_DEFAULT;
    if (out_mhz < ZL_OUT_MHZ_MIN)
        out_mhz = ZL_OUT_MHZ_MIN;
    if (out_mhz > ZL_OUT_MHZ_MAX)
        out_mhz = ZL_OUT_MHZ_MAX;
    z->out_mhz = out_mhz;
    z->frame = cntfrq * 1000u / out_mhz;
    z->hold = z->frame + cntfrq * ZL_MARGIN_US / 1000000u;
}

static inline int zl_ov(uint32_t a0, uint32_t a1, uint32_t b0, uint32_t b1)
{
    return a0 < b1 && b0 < a1;
}

static inline void zl_pushed(struct zl *z, uint32_t shown_lo, uint32_t shown_hi, uint32_t repl_lo, uint32_t repl_hi,
                             uint64_t now)
{
    for (uint32_t i = 0; i < ZL_HIST; i++)
        if (zl_ov(z->lo[i], z->hi[i], shown_lo, shown_hi))
            z->hi[i] = z->lo[i];
    if (repl_hi <= repl_lo)
        return;
    const uint32_t k = z->n++ % ZL_HIST;
    if (z->hi[k] > z->lo[k] && now - z->t[k] < z->hold)
        z->lost++;
    z->lo[k] = repl_lo;
    z->hi[k] = repl_hi;
    z->t[k] = now;
}

static inline uint64_t zl_until(const struct zl *z, uint32_t lo, uint32_t hi, uint64_t now, int *older)
{
    uint64_t until = 0;
    uint32_t who = 0;
    for (uint32_t i = 0; i < ZL_HIST; i++) {
        if (z->hi[i] <= z->lo[i] || !zl_ov(z->lo[i], z->hi[i], lo, hi) || now - z->t[i] >= z->hold)
            continue;
        if (z->t[i] + z->hold > until) {
            until = z->t[i] + z->hold;
            who = i;
        }
    }
    *older = until && z->n && who != (z->n - 1u) % ZL_HIST;
    return until;
}

#endif /* DE25_ZZLATCH_H */
