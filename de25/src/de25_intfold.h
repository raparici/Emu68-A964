/*
    Copyright © 2026 Ruben Aparicio (@raparici)

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

/* DE25-Nano: one guest INTENA word write as a pure step. */

#ifndef DE25_INTFOLD_H
#define DE25_INTFOLD_H

#include <stdint.h>

#define BM25_IB_NONE    0u      /* nothing more: the shadow alone (a write with no bit, $0000 / $8000)        */
#define BM25_IB_APPLY   1u
#define BM25_IB_SYNC    2u

struct bm25_ib_step {
    uint32_t sh;                /* g_ib_sh after the write                                                      */
    int fab;                    /* g_ib_fab after the write (written before the action, as ib_write16 always did) */
    unsigned int act;           /* BM25_IB_*                                                                    */
    unsigned int wr;            /* BM25_IB_SYNC: the word Paula gets                                            */
};

static inline struct bm25_ib_step bm25_ib_word(uint32_t sh, int fab, unsigned int d, int virt)
{
    struct bm25_ib_step s;
    const unsigned int set = d & 0x8000u;

    s.sh = set ? (sh | (d & 0x7FFFu)) : (sh & ~(uint32_t)(d & 0x7FFFu));
    s.fab = fab;
    s.act = BM25_IB_SYNC;
    s.wr = d;
    if (virt) {
        if (fab) {
            if (d & 0x3FFFu)
                s.wr = set | (d & 0x3FFFu);         /* sources: to Paula, without the master bit (it stays on there) */
            else if (d & 0x4000u)
                s.act = BM25_IB_APPLY;
            else
                s.act = BM25_IB_NONE;
            return s;
        }
        if (set && (d & 0x4000u))
            s.fab = 1;                              /* the first Enable since a reset: Paula's INTEN on, for good */
    }
    return s;
}

static inline int bm25_intfold_ok(unsigned int d, uint32_t sh, int fab, int seam_ok, int virt)
{
    if (!virt || !seam_ok || !fab)
        return 0;
    if (d != 0x4000u && d != 0xC000u)
        return 0;
    return bm25_ib_word(sh, fab, d, virt).act == BM25_IB_APPLY;
}

#endif /* DE25_INTFOLD_H */
