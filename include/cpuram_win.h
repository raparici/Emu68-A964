/*
    Copyright © 2026 Ruben Aparicio (@raparici)

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

/* The m68k Fast RAM windows and the physical DDR behind them. */

#ifndef CPURAM_WIN_H
#define CPURAM_WIN_H

#include <stdint.h>
#include "amiga_memmap.h"

static inline __attribute__((always_inline)) uint32_t cpuram_win_phys(uint32_t buf, uint32_t len, uint32_t z3_base, uint32_t low)
{
    const uint64_t end = (uint64_t)buf + len;
    uint32_t z3_bytes = Z3FAST_SIZE_MB << 20;
    if (z3_base && buf >= z3_base && end <= (uint64_t)z3_base + z3_bytes)
        return Z3FAST_DDR_BASE + (buf - z3_base);
    if (buf >= 0x00200000u && end <= 0x00A00000u)
        return FASTRAM_DDR_BASE + (buf - 0x00200000u);
#ifdef EMU68_CPURAM_LOW
    if (low && buf >= CPURAM_LOW_M68K && end <= (uint64_t)CPURAM_LOW_M68K + (CPURAM_LOW_MB << 20))
        return (CPURAM_LOW_DDR) + (buf - CPURAM_LOW_M68K);
#else
    (void)low;
#endif
    return 0;
}

static inline __attribute__((always_inline)) int cpuram_wrap24(uint32_t dfar, uint32_t low)
{
    if (dfar < 0x01000000u || dfar >= 0x28000000u) return 0;
    if (dfar - RTGVRAM_M68K_BASE < (RTGVRAM_SIZE_MB << 20)) return 0;
#ifdef EMU68_CPURAM_LOW
    if (low && dfar >= CPURAM_LOW_M68K + (CPURAM_LOW_MB << 20)) return 0;
#else
    (void)low;
#endif
    return 1;
}

static inline __attribute__((always_inline)) int cpuram_low_touch(uint32_t dfar, uint32_t fs, uint32_t pending)
{
    return pending && (fs == 0x05u || fs == 0x07u) && dfar - pending < 0x00100000u;
}

#endif /* CPURAM_WIN_H */
