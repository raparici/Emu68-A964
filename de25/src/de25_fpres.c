/*
    Copyright © 2026 Ruben Aparicio (@raparici)

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

/* DE25-Nano: the Zorro III board that delivers the FPU math resident (the FPU ROM). */

#include <stdint.h>
#include "A64.h"
#include "config.h"
#include "support.h"
#include "mmu.h"
#include "boards.h"

__attribute__((aligned(4096)))
#include "fpresident_rom.h"

#define ROM_MAP_SIZE        ((sizeof(fpresident_bin) + 4095u) & ~4095u)

static uint32_t rom_base;                   /* where AmigaOS put the board; 0 until map() */

static uint32_t rotadd_sum(const uint8_t *p, uint32_t n)
{
    uint32_t s = 0;
    for (uint32_t i = 0; i < n; i++)
        s = (s << 1) + (s >> 31) + p[i];
    return s;
}

static void map(struct ExpansionBoard *b)
{
    mmu_map(mmu_virt2phys((uintptr_t)fpresident_bin), b->map_base, ROM_MAP_SIZE,
            MMU_ACCESS | MMU_ISHARE | MMU_ALLOW_EL0 | MMU_READ_ONLY | MMU_ATTR_CACHED, 0);
    rom_base = b->map_base;
    kprintf("[DE25] FPU ROM: resident at $%08x (%u bytes)\n", rom_base, (unsigned)sizeof(fpresident_bin));
}

static struct ExpansionBoard board = {
    fpresident_bin,             /* the $E80000 nibbles are its leading bytes (Z3, 2 MB)       */
    sizeof(fpresident_bin),
    0,                          /* map_base, filled in by the autoconfig responder            */
    1,                          /* is_z3                                                      */
    0,                          /* enabled by bm25_fpres_init() when the OSD asked            */
    map
};

/* After the DevTree board (link order, de25.cmake), as on the DE10. */
static void * __attribute__((used, section(".boards.z3"))) _board = &board;

void bm25_fpres_init(int on)
{
    if (!on) {
        kprintf("[DE25] FPU ROM: off (the OSD's FPU ROM row) -- board absent\n");
        return;
    }
    uint32_t sum = rotadd_sum(fpresident_bin, sizeof(fpresident_bin));
    if (sum != FPRESIDENT_BIN_SUM) {
        kprintf("[DE25] FPU ROM: image sum %08x != built %08x -- board absent\n", sum, (uint32_t)FPRESIDENT_BIN_SUM);
        return;
    }
    board.enabled = 1;
    kprintf("[DE25] FPU ROM: board on (bigmig.fpresident 1.8, %u bytes)\n", (unsigned)sizeof(fpresident_bin));
}

/* The guest's RESET (de25_seam.c ps_send_reset): back to open bus with the rest of the chain. */
void bm25_fpres_reset(void)
{
    if (rom_base) {
        mmu_map(rom_base, rom_base, ROM_MAP_SIZE, 0, 0);
        kprintf("[DE25] reset: FPU ROM window at $%08x torn down\n", rom_base);
    }
    rom_base = 0;
    board.map_base = 0;
}
