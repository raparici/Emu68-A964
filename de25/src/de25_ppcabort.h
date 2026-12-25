/*
    Copyright © 2026 Ruben Aparicio (@raparici)

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

/* DE25-Nano: which data aborts of the PowerPC side cpu3 serves. */

#ifndef DE25_PPCABORT_H
#define DE25_PPCABORT_H
#include <stdint.h>

/* the byte count of an integer store SYSHandler decodes (1, 2, 4, 8), else 0 */
static inline unsigned bm25_ppc_store_size(uint32_t op)
{
    if ((op & 0x3fe00c00u) == 0x38000000u ||
        (op & 0x3fe00400u) == 0x38000400u ||        /* STR immediate, post-/pre-index   */
        (op & 0x3fc00000u) == 0x39000000u ||        /* STR unsigned offset              */
        (op & 0x3fe00c00u) == 0x38200800u)          /* STR register offset              */
        return 1u << (op >> 30);
    return 0u;
}

static inline int bm25_ppc_debug_store(uint64_t esr, uint64_t far, uint32_t op, uint32_t debug_port, uint32_t putmsg_port)
{
    if ((esr >> 26) != 0x25u || !(esr & (1u << 6)))
        return 0;
    const unsigned size = bm25_ppc_store_size(op);
    if (far == (uint64_t)debug_port)
        return size == 1u;
    if (far == (uint64_t)putmsg_port)
        return size == 4u || size == 1u;
    return 0;
}

#endif
