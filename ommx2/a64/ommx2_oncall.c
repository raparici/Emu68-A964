/*
    Copyright © 2026 Ruben Aparicio (@raparici)

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

/* OMMX2 on AArch64: ONCALL's C side. */

#include <stdint.h>
#include "support.h"
#include "ommx2_a64.h"
#include "a3d_abi.h"

#define OMMX2_W3D_NODRIVER   ((uint32_t)-4)     /* a3d_w3d.h W3D_NODRIVER, repeated so this file needs no W3D header */

extern uint32_t g_bm25_a3d_up __attribute__((weak));
uint64_t bm25_a3d_tramp(uint32_t id, uint32_t d0, uint32_t d1, uint32_t a0, uint32_t a1) __attribute__((weak));

uint64_t bm25_oncall(uint32_t id, uint32_t d0, uint32_t d1, uint32_t a0, uint32_t a1)
{
    if (&g_bm25_a3d_up && g_bm25_a3d_up && bm25_a3d_tramp)
    {
        if (id == A3D_HELLO)
            ommx2_stats.oncall_hello++;
        else
            ommx2_stats.oncall_other++;
        return bm25_a3d_tramp(id, d0, d1, a0, a1);
    }
    (void)d1; (void)a0; (void)a1;
    if (id == A3D_HELLO)
    {
        if (ommx2_stats.oncall_hello++ == 0)
            kprintf("[OMMX2] ONCALL HELLO from the guest (stub ABI version %u): no backend -- d0 = 0, the guest takes its 68k path\n", d0);
        return 0u;
    }
    ommx2_stats.oncall_other++;
    return (uint64_t)OMMX2_W3D_NODRIVER;
}
