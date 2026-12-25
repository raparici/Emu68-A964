/*
    Copyright © 2026 Ruben Aparicio (@raparici)

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

/* DE25-Nano: when a chip cycle takes the lock between the two cores. */

#ifndef DE25_SEAMLOCK_H
#define DE25_SEAMLOCK_H
#include <stdint.h>

static inline int bm25_seam_lock_needed(uint32_t engine_shared, int ppc_mode)
{
    return engine_shared != 0u || ppc_mode != 0;
}

static inline uint32_t bm25_seam_preset_cpu(uint32_t mode)
{
    return mode == 0u ? 3u : 2u;
}
static inline uint32_t bm25_seam_preset_cap(uint32_t mode, uint32_t cap_default)
{
    return mode == 2u ? cap_default : 0u;
}

/* 1: this core's chip-RAM reads are paced by the cap (cpu2's, the 68k's, only) */
static inline int bm25_seam_pace_here(int on_cpu3)
{
    return !on_cpu3;
}

#endif
