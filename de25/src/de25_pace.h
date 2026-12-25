/*
    Copyright © 2026 Ruben Aparicio (@raparici)

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

/* DE25-Nano: the chip RAM read cap's arithmetic. */

#ifndef DE25_PACE_H
#define DE25_PACE_H
#include <stdint.h>

#define BM25_PACE_AHEAD_BYTES   64u
#define BM25_PACE_KBPS_MIN      1000u       /* 1 MB/s: below this the guest would crawl -- clamped */
#define BM25_PACE_KBPS_MAX      1000000u    /* 1 GB/s: far above any seam rate -- clamped */

struct bm25_pace
{
    uint64_t tat;                           /* Q16 counter ticks: the next read's earliest start */
    uint64_t tpb;                           /* Q16 counter ticks a byte; 0 = no cap */
    uint64_t ahead;
};

static inline uint64_t bm25_pace_tpb(uint64_t cntfrq, uint32_t kbps)
{
    if (kbps < BM25_PACE_KBPS_MIN)
        kbps = BM25_PACE_KBPS_MIN;
    if (kbps > BM25_PACE_KBPS_MAX)
        kbps = BM25_PACE_KBPS_MAX;
    return (cntfrq << 16) / ((uint64_t)kbps * 1000u);
}

static inline void bm25_pace_init(struct bm25_pace *p, uint64_t tpb, uint64_t now)
{
    p->tpb = tpb;
    p->ahead = tpb * BM25_PACE_AHEAD_BYTES;
    p->tat = now << 16;
}

static inline uint64_t bm25_pace_book(struct bm25_pace *p, uint64_t now, unsigned n)
{
    const uint64_t nq = now << 16;
    const int64_t d = (int64_t)(p->tat - nq);
    const uint64_t start = d <= 0 ? nq : (d > (int64_t)p->ahead ? nq + p->ahead : p->tat);
    p->tat = start + (uint64_t)n * p->tpb;
    return start;
}

static inline int bm25_pace_due(uint64_t start, uint64_t now)
{
    return (int64_t)((now << 16) - start) >= 0;
}

static inline int bm25_pace_m68k_irq(uint8_t arm_err, uint8_t arm, uint8_t ppc, uint8_t ipl, uint32_t sr)
{
    if (arm_err)
        return 1;
    unsigned level = arm ? 6u : ppc ? 2u : 0u;
    if (ipl > level)
        level = ipl;
    return level == 7u || level > ((sr >> 8) & 7u);
}

#endif
