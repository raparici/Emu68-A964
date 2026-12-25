/*
    Copyright © 2026 Ruben Aparicio (@raparici)

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

/* DE25-Nano: repeated PowerPC messages collapsed. */

#ifndef DE25_PPCMSG_H
#define DE25_PPCMSG_H
#include <stdint.h>

#define BM25_PPC_MSG_MAX 160u

struct bm25_ppc_msg
{
    char last[BM25_PPC_MSG_MAX];    /* the last printed line, NUL-terminated; last_len 0 = nothing to compare */
    uint32_t last_len;
    uint32_t rep;                   /* repeats not reported yet */
    uint64_t since;                 /* when the count was last reported (or the line printed) */
};

static inline int bm25_ppc_msg_step(struct bm25_ppc_msg *m, const char *s, uint64_t now, uint64_t period,
                                    uint32_t *report)
{
    uint32_t n = 0;
    while (n < BM25_PPC_MSG_MAX && s[n])
        n++;
    const int fits = n < BM25_PPC_MSG_MAX;
    int same = fits && m->last_len != 0 && n == m->last_len;
    for (uint32_t i = 0; same && i < n; i++)
        same = (m->last[i] == s[i]);
    *report = 0;
    if (same) {
        m->rep++;
        if (now - m->since >= period) {
            *report = m->rep;
            m->rep = 0;
            m->since = now;
        }
        return 0;
    }
    *report = m->rep;
    m->rep = 0;
    m->since = now;
    m->last_len = fits ? n : 0u;
    for (uint32_t i = 0; fits && i <= n; i++)
        m->last[i] = s[i];
    return 1;
}

#endif
