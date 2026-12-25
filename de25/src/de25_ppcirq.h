/*
    Copyright © 2026 Ruben Aparicio (@raparici)

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

/* DE25-Nano: the PowerPC's level 2 interrupt to the 68k, gated by INTENA. */

#ifndef DE25_PPCIRQ_H
#define DE25_PPCIRQ_H

#include <stdint.h>

#define BM25_PPC_L2_INTENA  0x4008u

/* 1 = a set INTF.PPC may raise IPL 2 under this INTENA (the guest's, 15 bits as written) */
static inline int bm25_ppc_l2_open_for(uint32_t intena)
{
    return (intena & BM25_PPC_L2_INTENA) == BM25_PPC_L2_INTENA;
}

#endif /* DE25_PPCIRQ_H */
