/*
    Copyright © 2026 Ruben Aparicio (@raparici)

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

/* DE25-Nano: the 3D engine lock at its call sites. */

#ifndef DE25_P3DLOCK_H
#define DE25_P3DLOCK_H
#include <stdint.h>

extern int g_bm25_ppc_mode;                 /* de25_ppc.c: this launch runs the PPC on cpu3 (never changes within it) */
uint32_t bm25_p3d_lock_slow(void);          /* de25_ppc.c: take it (nested if held), 1 */
void bm25_p3d_unlock_slow(void);            /* de25_ppc.c: one level back */
int bm25_p3d_tick_try(void);                /* de25_ppc.c: the tick's one attempt (never nested, never waits) */

/* a site: 1 = taken (give it back with bm25_p3d_unlock), 0 = not PPC mode (nothing taken) */
static inline uint32_t bm25_p3d_lock(void)
{
    return __builtin_expect(g_bm25_ppc_mode != 0, 0) ? bm25_p3d_lock_slow() : 0u;
}

static inline void bm25_p3d_unlock(uint32_t t)
{
    if (t)
        bm25_p3d_unlock_slow();
}

static inline void bm25_p3d_unhold(const uint32_t *t)
{
    bm25_p3d_unlock(*t);
}
#define P3D_HOLD() const uint32_t p3d_hold_ __attribute__((cleanup(bm25_p3d_unhold), unused)) = bm25_p3d_lock()

static inline int bm25_p3d_tick_lock(uint32_t *t)
{
    if (__builtin_expect(g_bm25_ppc_mode == 0, 1))
        return 1;
    if (!bm25_p3d_tick_try())
        return 0;
    *t = 1u;
    return 1;
}

#endif
