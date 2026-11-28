/*
    Copyright © 2026 Ruben Aparicio (@raparici)

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

/* DE25-Nano: the MiSTer Share's doorbell, with no copy of the data. */

#include <stdint.h>
#include "bigmig_de25.h"

void kprintf(const char *fmt, ...);                        /* support.c     */
void arm_flush_cache(uintptr_t addr, uint32_t length);     /* a64 support.c: dc civac */
void arm_dcache_invalidate(uintptr_t addr, uint32_t length);   /* a64 support.c: dc ivac */

uint32_t bm25_cpuram_phys(uint32_t m68k, uint32_t len);   /* de25_cpuram.c */
int bm25_bootarg(const char *token);                       /* de25_board.c  */
void bm25_doorbell(uint32_t spi);                          /* de25_irq.c    */

/* Shared with Main's bigmig_share.cpp (BIGMIG_DE25 block): offsets in the Share window's request page. */
#define SHDB_GUEST_OFF      0x800u          /* $DD4800: the guest's doorbell                       */
#define SHDB_MBOX_OFF       0xC00u          /* the mailbox: 1 KB at the top of the request page     */
#define SHDB_HEAD_OFF       0x300u          /* in the mailbox: the head scratch, 128 bytes          */
#define SHDB_TAIL_OFF       0x380u          /* in the mailbox: the tail scratch, 64 bytes           */
#define SHDB_HEAD_MAX       128u
#define SHDB_LINE           64u             /* the A76 / A55 D-cache line (CTR_EL0.DminLine = 4)    */

#define SHDB_MAGIC          0x53484442u     /* 'SHDB': command block and mailbox                    */
#define SHDB_FW_CAP         0x46573634u
#define SHDB_READ           1u
#define SHDB_WRITE          2u
#define SHDB_BUSY           0xFFFFu
#define SHDB_ERR            6u
#define SHDB_MAX_LEN        0x00100000u     /* the handler sends 256 KB at most; 1 MB bounds a bug  */

/* mailbox words (big-endian: native here, swapped by Main) */
enum { MB_MAGIC, MB_SEQ_REQ, MB_SEQ_DONE, MB_CMD, MB_FPKEY, MB_OFFSET, MB_LEN, MB_PHYS, MB_STATUS, MB_ACTUAL,
       MB_FWCAP, MB_HEAD, MB_TAIL };

static volatile uint32_t *mb;               /* 0 = no Share window: the doorbell is open bus        */
static uint32_t pending, p_cmd, p_len, p_head, p_tail;
static uint32_t imm = SHDB_BUSY;            /* a status owed to the next poll, without Main         */
static uint32_t n_rings, n_refused, n_edges;

void bm25_sharedb_init(uintptr_t share_va)
{
    int on = !bm25_bootarg("bm25_noshzc");
    mb = (volatile uint32_t *)(share_va + SHDB_MBOX_OFF);
    mb[MB_FWCAP] = on ? SHDB_FW_CAP : 0u;
    __asm__ volatile("dsb sy" ::: "memory");
    kprintf("[DE25] Share: zero-copy doorbell at $%06x, mailbox %s (Main service %s)\n",
            (uint32_t)BM25_SHARE_M68K + SHDB_GUEST_OFF, on ? "announced 'FW64'" : "OFF (bm25_noshzc)",
            mb[MB_MAGIC] == SHDB_MAGIC ? "up" : "not up yet");
}

void bm25_sharedb_reset(void)
{
    pending = 0;
    imm = SHDB_BUSY;
}

static void refuse(volatile uint32_t *c, const char *why, uint32_t a, uint32_t b)
{
    if (++n_refused <= 16)
        kprintf("[DE25] Share doorbell: refused (%s) $%08x %u\n", why, a, b);
    if (c)
        c[6] = SHDB_ERR;
    imm = SHDB_ERR;
}

static void submit(uint32_t cmd_addr)
{
    volatile uint32_t *c = (volatile uint32_t *)(uintptr_t)cmd_addr;

    pending = 0;
    imm = SHDB_BUSY;
    if ((cmd_addr & 3) || !bm25_cpuram_phys(cmd_addr, 32) || c[0] != SHDB_MAGIC || (c[1] >> 16) != 1u) {
        refuse(0, "not a command block", cmd_addr, 0);
        return;
    }
    if (mb[MB_MAGIC] != SHDB_MAGIC || mb[MB_FWCAP] != SHDB_FW_CAP) {
        refuse(c, "no Main service", cmd_addr, 0);
        return;
    }

    uint32_t command = c[1] & 0xFFFFu;
    uint32_t len     = c[4];
    uint32_t buf     = c[5];
    uint32_t phys    = (len && len <= SHDB_MAX_LEN) ? bm25_cpuram_phys(buf, len) : 0;
    if ((command != SHDB_READ && command != SHDB_WRITE) || !phys) {
        refuse(c, phys ? "command" : "buffer not in fast RAM", buf, len);
        return;
    }

    uint32_t head = 0, tail = 0;
    if (command == SHDB_READ) {
        uint32_t ia = (buf + SHDB_LINE - 1u) & ~(SHDB_LINE - 1u);
        uint32_t ie = (buf + len) & ~(SHDB_LINE - 1u);
        if (ia >= ie) {
            head = len;                     /* no whole line inside: < 2 lines, all through the scratch */
        } else {
            head = ia - buf;
            tail = buf + len - ie;
        }
        if (head | tail)
            n_edges++;
    }

    arm_flush_cache((uintptr_t)buf, len);

    mb[MB_CMD]    = command;
    mb[MB_FPKEY]  = c[2];
    mb[MB_OFFSET] = c[3];
    mb[MB_LEN]    = len;
    mb[MB_PHYS]   = phys + head;
    mb[MB_STATUS] = SHDB_BUSY;
    mb[MB_ACTUAL] = 0;
    mb[MB_HEAD]   = head;
    mb[MB_TAIL]   = tail;
    __asm__ volatile("dsb sy" ::: "memory");
    mb[MB_SEQ_REQ] = mb[MB_SEQ_REQ] + 1u;   /* LAST: it is what makes the request visible to Main */
    __asm__ volatile("dsb sy" ::: "memory");
    bm25_doorbell(BM25_SPI_DB_SHARE);

    n_rings++;
    pending = cmd_addr;
    p_cmd = command; p_len = len; p_head = head; p_tail = tail;
}

static uint32_t poll(void)
{
    if (imm != SHDB_BUSY) {
        uint32_t st = imm;
        imm = SHDB_BUSY;
        return st;
    }
    if (!pending)
        return SHDB_ERR;
    if (mb[MB_SEQ_DONE] != mb[MB_SEQ_REQ])
        return SHDB_BUSY;
    __asm__ volatile("dmb sy" ::: "memory");   /* the results after the seq_done that published them */

    volatile uint32_t *c = (volatile uint32_t *)(uintptr_t)pending;
    uint8_t *buf = (uint8_t *)(uintptr_t)c[5];
    uint32_t st  = mb[MB_STATUS] & 0xFFFFu;
    uint32_t act = mb[MB_ACTUAL];
    if (act > p_len)
        act = p_len;

    if (p_cmd == SHDB_READ) {
        uint32_t mid = p_len - p_head - p_tail;
        if (mid)
            arm_dcache_invalidate((uintptr_t)(buf + p_head), mid);
        if (st == 0) {
            volatile const uint8_t *h = (volatile const uint8_t *)mb + SHDB_HEAD_OFF;
            volatile const uint8_t *t = (volatile const uint8_t *)mb + SHDB_TAIL_OFF;
            uint32_t nh = act < p_head ? act : p_head;
            for (uint32_t i = 0; i < nh; i++)
                buf[i] = h[i];
            if (act > p_head + mid) {
                uint32_t nt = act - p_head - mid;
                for (uint32_t i = 0; i < nt; i++)
                    buf[p_head + mid + i] = t[i];
            }
        }
    }
    c[6] = st;
    c[7] = act;
    pending = 0;
    return st;
}

/* de25_seam.c's request-page traps: 1 = handled here (the access does not touch the DDR page). */
int bm25_sharedb_store(uint32_t off, uint32_t d, unsigned n)
{
    if (!mb || off < SHDB_GUEST_OFF)
        return 0;
    if (off == SHDB_GUEST_OFF && n == 4) {
        submit(d);
        return 1;
    }
    return off >= SHDB_MBOX_OFF;            /* the mailbox is Main's and ours: guest stores vanish */
}

int bm25_sharedb_load(uint32_t off, unsigned n, uint32_t *v)
{
    if (!mb || off != SHDB_GUEST_OFF || (n != 2 && n != 4))
        return 0;
    *v = poll();
    return 1;
}

/* For a log line: rings accepted, refusals, READs that needed the edge split. */
void bm25_sharedb_counts(uint32_t *rings, uint32_t *refused, uint32_t *edges)
{
    *rings = n_rings; *refused = n_refused; *edges = n_edges;
}
