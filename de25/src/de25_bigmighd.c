/*
    Copyright © 2026 Ruben Aparicio (@raparici)

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

/* DE25-Nano: the BigMig hard disk board (bigmigHD.device's doorbell). */

#include <stdint.h>
#include "A64.h"
#include "config.h"
#include "support.h"
#include "mmu.h"
#include "boards.h"
#include "bigmig_de25.h"

__attribute__((aligned(4096)))
#include "bigmighd_rom.h"

int bm25_bigmig_prop(const char *name, uint32_t *a, uint32_t *b);   /* de25_board.c */
uint32_t bm25_count(unsigned off);                                   /* de25_board.c */
void bm25_health_word(unsigned off, uint32_t v);                     /* de25_board.c */
uint32_t bm25_cpuram_phys(uint32_t m68k, uint32_t len);              /* de25_cpuram.c */
int bm25_zz9000_vram_window(uint32_t *lo, uint32_t *hi);
int bm25_zz9000_vram_dma(uint32_t guest, uint32_t len, uint32_t *phys, uintptr_t *maint, uint32_t *how);

/* The same window de25_board.c maps the contract and the seam into. */
#define DEV_VA              0xffffffa000000000ULL

#define DOORBELL_OFF        0x00100000u     /* bigmigHD.device hdf_backend.c HDF_DOORBELL_OFFSET */
#define DOORBELL_SIZE       0x00100000u
#define ROM_MAP_SIZE        ((sizeof(bigmighd_bin) + 4095u) & ~4095u)

/* hc_Command / hc_Status (bigmigHD.device src/bigmighd.h; Main support/bigmig/bigmighd.cpp) */
#define HDFCMD_IDENTIFY     0u
#define HDFCMD_READ         1u
#define HDFCMD_WRITE        2u
#define HDFERR_NOUNIT       1u
#define HDFERR_PROTOCOL     6u
#define HDFSTAT_BUSY        0xFFFFu
#define HDF_CMD_BYTES       116u            /* struct HDFCommand, CD tail included */
#define HDF_VRAM_CAP        0x424D5652u     /* 'BMVR': bigmigHD.device bigmighd.h HDF_VRAM_MAGIC (0.6.2) */

static volatile uint32_t *box;              /* the mailbox, Normal non-cacheable; 0 = board off */
static uint32_t rom_base;                   /* where AmigaOS put the board; 0 until map()      */
static uint32_t doorbell;                   /* rom_base + 1 MB; 0 keeps the hook inert          */

static uint32_t pending, p_len, p_cmd, polls;
static uintptr_t p_buf;                     /* the completion's invalidate VA: the buffer, or VRAM's firmware alias */
static uint32_t imm = HDFSTAT_BUSY;         /* a status owed to the next poll, without Main      */

static void map(struct ExpansionBoard *b)
{
    mmu_map(mmu_virt2phys((uintptr_t)bigmighd_bin), b->map_base, ROM_MAP_SIZE,
            MMU_ACCESS | MMU_ISHARE | MMU_ALLOW_EL0 | MMU_READ_ONLY | MMU_ATTR_CACHED, 0);
    rom_base = b->map_base;
    doorbell = b->map_base + DOORBELL_OFF;
    kprintf("[DE25] bigmigHD: ROM at $%08x (%u bytes), doorbell at $%08x\n",
            rom_base, (unsigned)sizeof(bigmighd_bin), doorbell);
}

static struct ExpansionBoard board = {
    bigmighd_bin,               /* the $E80000 nibbles are its first 64 bytes                 */
    sizeof(bigmighd_bin),
    0,                          /* map_base, filled in by the autoconfig responder            */
    1,                          /* is_z3                                                      */
    0,                          /* enabled by bm25_bigmighd_init() when the DTB says so       */
    map
};

/* After the fast RAM cards (.boards.z2): the Z3 RAM card keeps $40000000. */
static void * __attribute__((used, section(".boards.z3"))) _board = &board;

void bm25_bigmighd_init(void)
{
    uint32_t pa, size;

    if (!bm25_bigmig_prop("hdfbox", &pa, &size) || !size) {
        kprintf("[DE25] bigmigHD: no hdfbox in the DTB -- board off\n");
        return;
    }
    if (pa != BM25_HDFBOX_PA || size != BM25_HDFBOX_SIZE) {
        kprintf("[DE25] bigmigHD: hdfbox %08x+%x is not the contract's %08x+%x -- board off\n",
                pa, size, (uint32_t)BM25_HDFBOX_PA, (uint32_t)BM25_HDFBOX_SIZE);
        return;
    }
    mmu_map(pa, DEV_VA + pa, size, MMU_ACCESS | MMU_ISHARE | MMU_ATTR_UNCACHED, 0);
    box = (volatile uint32_t *)(DEV_VA + pa);
    board.enabled = 1;
    kprintf("[DE25] bigmigHD: board on, mailbox at %08x (service %s)\n", pa,
            box[0] == BM25_HDFBOX_MAGIC ? "up" : "not up yet");
}

void bm25_bigmighd_reset(void)
{
    if (rom_base) {
        mmu_map(rom_base, rom_base, ROM_MAP_SIZE, 0, 0);    /* de25_cpuram.c fast_unmap's idiom */
        kprintf("[DE25] reset: bigmigHD window at $%08x torn down\n", rom_base);
    }
    rom_base = 0;
    doorbell = 0;
    board.map_base = 0;
    pending = 0;
    imm = HDFSTAT_BUSY;
}

static inline int in_doorbell(uint32_t far)
{
    return doorbell && far >= doorbell && far - doorbell < DOORBELL_SIZE;
}

int bm25_bigmighd_z3_write(uint32_t far, uint64_t value, int size)
{
    (void)size;
    if (!in_doorbell(far))
        return 0;

    uint32_t cmd_addr = (uint32_t)value;
    volatile uint32_t *c = (volatile uint32_t *)(uintptr_t)cmd_addr;

    if (pending)
        bm25_count(BM25_H_HD_ABANDONED);    /* the guest gave up on the last one: should stay 0 */
    pending = 0;
    polls = 0;
    imm = HDFSTAT_BUSY;

    if ((cmd_addr & 3) || !bm25_cpuram_phys(cmd_addr, HDF_CMD_BYTES) ||
        c[0] != BM25_HDFBOX_MAGIC || (c[1] >> 16) != 1u) {
        imm = HDFERR_PROTOCOL;
        return 1;
    }

    if (box[0] != BM25_HDFBOX_MAGIC) {
        if ((c[1] & 0xFFFFu) == HDFCMD_IDENTIFY)
            c[7] = 0;                       /* hc_UnitCount */
        c[2] = (c[2] & 0xFFFF0000u) | HDFERR_NOUNIT;
        imm = HDFERR_NOUNIT;
        return 1;
    }

    uint32_t command = c[1] & 0xFFFFu;
    uint32_t buf     = c[5];
    uint32_t xshift  = ((c[2] >> 16) >= 4u) ? 11u : 9u;
    uint32_t len     = c[4] << xshift;
    uint32_t phys    = 0;
    uintptr_t maint  = buf;

    if (command == HDFCMD_READ || command == HDFCMD_WRITE) {
        uint32_t how = 0;                   /* set by bm25_zz9000_vram_dma; not used here */
        if ((len >> xshift) == c[4]) {
            phys = bm25_cpuram_phys(buf, len);
            if (!phys)
                (void)bm25_zz9000_vram_dma(buf, len, &phys, &maint, &how);  /* sets phys only when it accepts */
        }
        if (!phys || (len >> xshift) != c[4]) {
            if (bm25_count(BM25_H_HD_REJECTS) <= 16)
                kprintf("[DE25] bigmigHD: REJECTED %s unit %u block %u count %u buffer $%08x len %u (%s)\n",
                        command == HDFCMD_READ ? "READ" : "WRITE", c[2] >> 16, c[3], c[4], buf, len,
                        (len >> xshift) != c[4] ? "length overflow" : "buffer not in fast RAM nor VRAM");
            c[2] = (c[2] & 0xFFFF0000u) | HDFERR_PROTOCOL;
            imm = HDFERR_PROTOCOL;
            return 1;
        }
        arm_flush_cache(maint, len);
    }

    bm25_count(BM25_H_HD_RINGS);
    box[3] = command;  box[4] = c[2] >> 16;     /* command, unit  */
    box[5] = c[3];     box[6] = c[4];           /* block, count   */
    box[7] = phys;
    box[8] = HDFSTAT_BUSY;  box[9] = 0;         /* status, actual */

    /* seq_req LAST: it is what makes the request visible to Main. */
    __asm__ volatile("dsb sy" ::: "memory");
    box[1] = box[1] + 1u;
    __asm__ volatile("dsb sy" ::: "memory");
    {
        extern void bm25_doorbell(uint32_t spi);
        bm25_doorbell(BM25_SPI_DB_HD);
    }

    pending = cmd_addr;
    p_buf   = maint;
    p_len   = len;
    p_cmd   = command;
    return 1;
}

int bm25_bigmighd_z3_read(uint32_t far, uint64_t *value, int size)
{
    (void)size;
    if (!in_doorbell(far))
        return 0;

    uint32_t st = HDFSTAT_BUSY;

    if (imm != HDFSTAT_BUSY) {
        st = imm;                           /* refused at submit (and in hc_Status, if readable) */
        imm = HDFSTAT_BUSY;
    } else if (pending) {
        polls++;
        if (box[2] == box[1]) {
            volatile uint32_t *c = (volatile uint32_t *)(uintptr_t)pending;

            if (p_cmd == HDFCMD_READ && p_len)
                arm_dcache_invalidate(p_buf, p_len);

            st   = box[8];
            c[6] = box[9];                              /* hc_Actual */

            if (p_cmd == HDFCMD_IDENTIFY) {
                uint32_t n = 0;
                for (int i = 0; i < 4; i++) {
                    c[8 + i]  = box[10 + i];            /* hc_UnitBlocks[] */
                    c[12 + i] = box[14 + i];            /* hc_UnitFlags[]  */
                    if (box[10 + i]) n++;
                }
                c[7] = n;                               /* hc_UnitCount    */
                for (int i = 0; i < 13; i++)
                    c[16 + i] = box[18 + i];
                uint32_t vlo, vhi;
                if (bm25_zz9000_vram_window(&vlo, &vhi)) {
                    c[3] = vlo;
                    c[4] = vhi;
                    c[5] = HDF_VRAM_CAP;
                }
            }

            /* hc_Status is the LOW half of word 2, next to hc_Unit. */
            c[2] = (c[2] & 0xFFFF0000u) | (st & 0xFFFFu);
            pending = 0;

            static uint32_t maxpolls;
            if (polls > maxpolls) {
                maxpolls = polls;
                bm25_health_word(BM25_H_HD_MAXPOLLS, maxpolls);
            }
        }
    }

    *value = st;
    return 1;
}
