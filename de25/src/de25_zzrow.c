/*
    Copyright © 2026 Ruben Aparicio (@raparici)

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

/* DE25-Nano: the ZZ9000 card model's row copies and destination cleans. */

#include <stdint.h>

#ifndef ZR_LINE_OP
#define ZR_LINE_OP(a)   __asm__ volatile("dc civac, %0" :: "r"(a) : "memory")
#define ZR_DSB()        __asm__ volatile("dsb sy" ::: "memory")
#endif
uint64_t bm25_zz_clean_rows(uintptr_t first, uint32_t pitch, uint32_t row_b, uint32_t h, uintptr_t limit)
{
    uint64_t lines = 0;
    ZR_DSB();
    for (uint32_t r = 0; r < h; r++) {
        const uintptr_t a0 = first + (uintptr_t)r * pitch;
        if (a0 >= limit)
            break;
        uintptr_t e = a0 + row_b;
        if (e > limit)
            e = limit;
        for (uintptr_t a = a0 & ~(uintptr_t)63; a < e; a += 64) {
            ZR_LINE_OP(a);
            lines++;
        }
    }
    ZR_DSB();
    return lines * 64u;
}
