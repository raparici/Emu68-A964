/*
    Copyright © 2026 Ruben Aparicio (@raparici)

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

/* DE25-Nano: the 16-bit sound card and the rings it and MHI share with the Main. */

#include <stdint.h>
#include "A64.h"
#include "config.h"
#include "support.h"
#include "mmu.h"
#include "boards.h"
#include "bigmig_de25.h"
#include "amiga_memmap.h"
#include "../../src/de10nano/uaesnd/uaesnd_card.h"
#include "../../src/de10nano/uaesnd/uaesnd_ring.h"
#include "../../src/de10nano/mhi/mhi_fw.h"

int bm25_bigmig_prop(const char *name, uint32_t *a, uint32_t *b);   /* de25_board.c */

/* The card model's other entry points (header-free in the DE10's tree). */
extern volatile uint32_t g_uaesnd_active;
extern volatile uint32_t g_uaesnd_intreq_clear_hint;
void uaesnd_stage_off(void);
void uaesnd_card_playing(int on);

static const uint8_t uaesnd_acrom[256] = {
    [0x00] = 0xC0, [0x02] = 0x10,   /* er_Type: Z2, 64 KB, no memlist        */
    [0x04] = 0xF0, [0x06] = 0xD0,   /* product 0x02                          */
    [0x08] = 0xF0, [0x0A] = 0xF0,   /* er_Flags 0                            */
    [0x0C] = 0xF0, [0x0E] = 0xF0,
    [0x10] = 0xE0, [0x12] = 0x60,   /* manufacturer 0x1966 = 6502 decimal    */
    [0x14] = 0x90, [0x16] = 0x90,
    [0x18] = 0xF0, [0x1A] = 0xF0,   /* serial 0                              */
    [0x1C] = 0xF0, [0x1E] = 0xF0,
    [0x20] = 0xF0, [0x22] = 0xF0,
    [0x24] = 0xF0, [0x26] = 0xF0,
    [0x28] = 0xF0, [0x2A] = 0xF0,   /* no init-diag ROM                      */
    [0x2C] = 0xF0, [0x2E] = 0xF0,
    [0x30] = 0xF0, [0x32] = 0xF0, [0x34] = 0xF0, [0x36] = 0xF0,
    [0x38] = 0xF0, [0x3A] = 0xF0, [0x3C] = 0xF0, [0x3E] = 0xF0,
};

uint32_t bm25_uaesnd_base;

static int uas_on;          /* the board is in the chain (DTB + OSD row)                             */

static void map(struct ExpansionBoard *b)
{
    uint32_t base = b->map_base;
    if (base < 0x00E90000u || base >= 0x00F00000u) {
        kprintf("[DE25] uaesnd: REJECT base %08x (outside the Z2 I/O region)\n", base);
        return;
    }
    g_uaesnd.base = base;
    uaesnd_card_init(&g_uaesnd);
    bm25_uaesnd_base = base;
    kprintf("[DE25] uaesnd: board at $%08x (64 KB, mfg 6502 / product 2), %u streams\n",
            base, (unsigned)UAESND_STREAMS);
}

static struct ExpansionBoard board = {
    uaesnd_acrom,
    sizeof(uaesnd_acrom),
    0,
    0,          /* Zorro II                                                        */
    0,          /* enabled by bm25_uaesnd_init() when the DTB and the OSD say so    */
    map
};

/* In .boards.z2, after the fast RAM cards (de25.cmake lists this file after de25_cpuram.c). */
static void * __attribute__((used, section(".boards.z2"))) _board = &board;

uint32_t bm25_uaesnd_mmio(uint32_t off, int is_load, unsigned size, uint32_t wval)
{
    if (is_load)
        return uaesnd_card_read(&g_uaesnd, off, size);
    uaesnd_card_write(&g_uaesnd, off, wval, size);
    return 0;
}

void bm25_uaesnd_tick(void)
{
    static uint32_t uas_poll;

    if (!uas_on)
        return;
    if (__builtin_expect(g_uaesnd_active != 0u, 0))
        uaesnd_tick();
    else if ((++uas_poll & 0x3FFu) == 0u) {
        if (*(volatile uint32_t *)(UAESND_CTRL_DDR + UAESND_CTRL_MODE))
            g_uaesnd_active = 1u;
    }
}

void bm25_uaesnd_reset(void)
{
    if (!uas_on)
        return;
    uaesnd_stage_off();
    uaesnd_card_init(&g_uaesnd);
    uaesnd_card_playing(0);
    g_uaesnd_intreq_clear_hint = 0;
    if (bm25_uaesnd_base)
        kprintf("[DE25] reset: uaesnd window at $%08x torn down\n", bm25_uaesnd_base);
    bm25_uaesnd_base = 0;
    g_uaesnd.base = 0;
    board.map_base = 0;
}

void bm25_uaesnd_init(int on)
{
    uint32_t pa, size;

    if (!bm25_bigmig_prop("uaesnd", &pa, &size) || !size) {
        kprintf("[DE25] uaesnd: no uaesnd in the DTB -- no bigmigAHI, no MHI\n");
        g_mhi_off = 1;
        return;
    }
    if (pa != BM25_UAESND_PA || size != BM25_UAESND_SIZE) {
        kprintf("[DE25] uaesnd: uaesnd %08x+%x is not the contract's %08x+%x -- no bigmigAHI, no MHI\n",
                pa, size, (uint32_t)BM25_UAESND_PA, (uint32_t)BM25_UAESND_SIZE);
        g_mhi_off = 1;
        return;
    }
    if (!on) {
        /* ABSENT, as on the DE10: no board, no ring (the pump keeps its 200 ms idle), MHI's mailbox reads 0. */
        kprintf("[DE25] uaesnd: BigMig AHI/MHI OFF -- the card and MHI are absent\n");
        g_mhi_off = 1;
        return;
    }

    mmu_map(pa, BM25_DEV_VA + pa, size, MMU_ACCESS | MMU_ISHARE | MMU_ATTR_UNCACHED, 0);
    uaesnd_ring_arm();          /* the DE10's boot-time arm: magic last */
    board.enabled = 1;
    uas_on = 1;
    kprintf("[DE25] uaesnd: board on (mfg 6502 / product 2), ring %08x, ctrl %08x, armed\n",
            pa, pa + UAESND_RING_BYTES);

    if (!bm25_bigmig_prop("mhi", &pa, &size) || !size ||
        pa != BM25_MHI_PA || size != BM25_MHI_SIZE) {
        kprintf("[DE25] uaesnd: no (valid) mhi in the DTB -- MHI absent\n");
        g_mhi_off = 1;
        return;
    }
    mmu_map(pa, BM25_DEV_VA + pa, size, MMU_ACCESS | MMU_ISHARE | MMU_ATTR_UNCACHED, 0);
    kprintf("[DE25] uaesnd: MHI's rings %08x-%08x (its mailbox: the ZZ9000 register page +$1C00)\n",
            pa, pa + size - 1);
}
