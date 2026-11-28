/*
    Copyright © 2026 Ruben Aparicio (@raparici)

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

/* OMMX2 on AArch64: the backend's interface to the board layer. */

#ifndef OMMX2_A64_H
#define OMMX2_A64_H
#include <stdint.h>

struct ommx2_stats {
    uint32_t oident, oncall, oncall_hello, oncall_other, trapped, query, saverestore, vector;
};
extern struct ommx2_stats ommx2_stats;
extern int ommx2_enabled;
extern uint32_t ommx2_features;
extern uint32_t ommx2_resident;

/* the board layer: on = decode the block (the DE25: v2 only, unless the bootarg bm25_noommx2 says so) */
void ommx2_a64_enable(int on);
/* a line for the log: what was translated and what trapped */
void ommx2_a64_report(void);

uint64_t bm25_oncall(uint32_t id, uint32_t d0, uint32_t d1, uint32_t a0, uint32_t a1);

#endif
