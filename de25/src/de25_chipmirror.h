/*
    Copyright © 2026 Ruben Aparicio (@raparici)

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

/* DE25-Nano: the chip RAM read mirror's table of pending writes. */

#ifndef DE25_CHIPMIRROR_H
#define DE25_CHIPMIRROR_H

#include <stdint.h>

#define CM_CHIP_SIZE    0x200000u               /* 2 MB of chip RAM                                              */
#define CM_PT_N         64u                     /* pending entries (a power of two)                              */
#define CM_BLK_SHIFT    10u                     /* the quick filter's block: 1 KB                                */
#define CM_NBLK         (CM_CHIP_SIZE >> CM_BLK_SHIFT)

struct cm_pend {
    uint32_t a;                                 /* chip byte address                                             */
    uint32_t size;                              /* 1, 2 or 4                                                     */
    uint32_t v;                                 /* the value stored, m68k order (big-endian, low `size` bytes)  */
    uint32_t seq;                               /* `issued` after this store                                     */
};

struct cm_state {
    uint32_t issued;
    uint32_t landed;                            /* the last cpu_landed read                                      */
    uint32_t head, n;                           /* the ring: oldest at head                                      */
    struct cm_pend pt[CM_PT_N];
    uint8_t blk[CM_NBLK];                       /* pending entries touching each 1 KB block                      */
};

static inline uint32_t cm_commits(uint32_t a, uint32_t size)
{
    if (size <= 2u)
        return a < CM_CHIP_SIZE;
    return (uint32_t)(a < CM_CHIP_SIZE) + (uint32_t)(a + 2u < CM_CHIP_SIZE);
}

static inline void cm_blk_add(struct cm_state *s, uint32_t a, uint32_t size, int d)
{
    uint32_t b1 = (a + size - 1u) >> CM_BLK_SHIFT;
    for (uint32_t b = a >> CM_BLK_SHIFT; b <= b1 && b < CM_NBLK; b++)
        s->blk[b] = (uint8_t)(s->blk[b] + d);
}

static inline void cm_reset(struct cm_state *s, uint32_t landed)
{
    s->issued = landed;
    s->landed = landed;
    s->head = 0;
    s->n = 0;
    for (uint32_t b = 0; b < CM_NBLK; b++)
        s->blk[b] = 0;
}

static inline int cm_full(const struct cm_state *s)
{
    return s->n >= CM_PT_N;
}

static inline void cm_push(struct cm_state *s, uint32_t a, uint32_t size, uint32_t v)
{
    struct cm_pend *p = &s->pt[(s->head + s->n) & (CM_PT_N - 1u)];
    s->issued += cm_commits(a, size);
    p->a = a;
    p->size = size;
    p->v = size == 4u ? v : (v & ((1u << (8u * size)) - 1u));
    p->seq = s->issued;
    s->n++;
    cm_blk_add(s, a, size, +1);
}

static inline void cm_pop(struct cm_state *s)
{
    struct cm_pend *p = &s->pt[s->head];
    cm_blk_add(s, p->a, p->size, -1);
    s->head = (s->head + 1u) & (CM_PT_N - 1u);
    s->n--;
}

/* every entry with seq <= upto is in the mirror */
static inline void cm_retire_upto(struct cm_state *s, uint32_t upto)
{
    while (s->n && (int32_t)(upto - s->pt[s->head].seq) >= 0)
        cm_pop(s);
}

/* the fabric's cpu_landed, as the status line says */
static inline void cm_retire(struct cm_state *s, uint32_t landed)
{
    s->landed = landed;
    cm_retire_upto(s, landed);
}

/* may a read of [a, a + size) touch a pending entry? (the quick filter: no false negatives) */
static inline int cm_maybe(const struct cm_state *s, uint32_t a, uint32_t size)
{
    if (!s->n)
        return 0;
    return s->blk[(a >> CM_BLK_SHIFT) & (CM_NBLK - 1u)] || s->blk[((a + size - 1u) >> CM_BLK_SHIFT) & (CM_NBLK - 1u)];
}

static inline uint32_t cm_apply(const struct cm_state *s, uint32_t a, uint32_t size, uint32_t v)
{
    for (uint32_t k = 0; k < s->n; k++) {
        const struct cm_pend *p = &s->pt[(s->head + k) & (CM_PT_N - 1u)];
        if (p->a >= a + size || p->a + p->size <= a)
            continue;
        for (uint32_t j = 0; j < p->size; j++) {
            uint32_t x = p->a + j;
            if (x < a || x >= a + size)
                continue;
            uint32_t byte = (p->v >> (8u * (p->size - 1u - j))) & 0xffu;
            uint32_t sh = 8u * (size - 1u - (x - a));
            v = (v & ~(0xffu << sh)) | (byte << sh);
        }
    }
    return v;
}

static inline int cm_fenced(uint32_t a, uint32_t size)
{
    uint32_t e = a + size - 1u;
    return (a <= 0xDFF003u && e >= 0xDFF000u) || (a <= 0xDFF01Fu && e >= 0xDFF01Cu);
}

#endif
