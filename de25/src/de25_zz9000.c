/*
    Copyright © 2026 Ruben Aparicio (@raparici)

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

/* DE25-Nano: the ZZ9000 RTG card's registers, memory and page flips. */

#include <stdint.h>
#include "A64.h"
#include "config.h"
#include "support.h"
#include "mmu.h"
#include "boards.h"
#include "ps_protocol.h"
#include "bigmig_de25.h"
#include "../../src/de10nano/zz9000/zz_card.h"
#include "../../src/de10nano/zz9000/zz_aprime.h"
#include "de25_zzlatch.h"
#include "de25_vsphase.h"
#include "../../src/de10nano/mhi/mhi_mailbox.h"
#include "../../src/de10nano/mhi/mhi_fw.h"

int bm25_bigmig_prop(const char *name, uint32_t *a, uint32_t *b);   /* de25_board.c */
const char *bm25_bootargs(void);                                     /* de25_board.c: /chosen/bootargs */
#include "globals.h"
#if BM25_PPC3D
#include "de25_p3dlock.h"
#endif
#define m68k_jit_phys_base (globals.m68k_jit_phys_base)                     /* a64 start.c */
#define ppc_jit_phys_base (globals.ppc_jit_phys_base)

/* The blit queue's seams in zz_card.c (header-free there, as on the DE10). */
extern int  zz_blitq_pending(void);
extern void zz_blitq_drain(void);
extern void zz_blitq_tick(void);
extern void zz_blitq_run_ready(void);
extern uint32_t zz_blitq_flip_fence(uint32_t lo, uint32_t hi);  /* the display guard's queued-flip question     */
extern volatile uint32_t g_zznet_active;    /* zz_card.c: the guest has enabled the card's Ethernet interrupt */

/* The same window de25_board.c maps the contract and the seam into. */
#define DEV_VA          0xffffffa000000000ULL

#define ZZ_WINDOW       0x04000000u     /* the board's Zorro III window, 64 MB, all backed       */
#define ZZ_REG_PAGE     0x00010000u     /* trapped: the registers                                */
#define ZZ_ETH_WIN      0x00002000u

/* The rings inside BM25_ZZNET_*: the DE10's ZZNET_TX/RX_RING and ZZNET_CTRL offsets. */
#define ZZNET_TX_OFF    0x00000u
#define ZZNET_RX_OFF    (ZZNET_SLOT_SIZE * ZZNET_SLOTS)
#define ZZNET_CTRL_OFF  (2u * ZZNET_SLOT_SIZE * ZZNET_SLOTS)
_Static_assert(ZZNET_CTRL_OFF + 0x1000u == BM25_ZZNET_SIZE, "the contract's ring window is the card's ring pair");

#define ZZ_VRAM_ATTR    (MMU_ACCESS | MMU_ISHARE | MMU_ALLOW_EL0 | MMU_ATTR_CACHED)
#define ZZ_ETHWIN_ATTR  (MMU_ACCESS | MMU_ISHARE | MMU_ALLOW_EL0 | MMU_ATTR_UNCACHED)

static const uint8_t zz9000_acrom[256] = {
    [0x00] = 0x80,                  /* er_Type hi: Zorro III, no memlist     */
    [0x02] = 0x20,                  /* er_Type lo: size code 010 = 64 MB ext  */
    [0x04] = 0xF0, [0x06] = 0xB0,   /* product 0x04 (inverted 0/4)           */
    [0x08] = 0xD0, [0x0A] = 0xF0,   /* er_Flags 0x20: extended sizes         */
    [0x0C] = 0xF0, [0x0E] = 0xF0,   /* reserved                              */
    [0x10] = 0x90, [0x12] = 0x20,   /* manufacturer 0x6d6e                   */
    [0x14] = 0x90, [0x16] = 0x10,   /*   (inverted 6,d,6,e)                  */
    [0x18] = 0xF0, [0x1A] = 0xF0,   /* serial 0                              */
    [0x1C] = 0xF0, [0x1E] = 0xF0,
    [0x20] = 0xF0, [0x22] = 0xF0,
    [0x24] = 0xF0, [0x26] = 0xF0,
    [0x28] = 0xF0, [0x2A] = 0xF0,   /* no init-diag ROM                      */
    [0x2C] = 0xF0, [0x2E] = 0xF0,
    /* the rest reads as inverted-0 (0xF0), the autoconfig default */
    [0x30] = 0xF0, [0x32] = 0xF0, [0x34] = 0xF0, [0x36] = 0xF0,
    [0x38] = 0xF0, [0x3A] = 0xF0, [0x3C] = 0xF0, [0x3E] = 0xF0,
};

/* The card model (zz_card.c reads both by name). */
struct zz_card g_zz_card;
volatile uint32_t g_zz_hw_sprite = 0;

static uint32_t vram_pa;            /* the backing; 0 = board off                                 */
static uintptr_t vram_alias;
static uint32_t regbase;
static uintptr_t zznet_va;          /* the rings (DEV_VA + BM25_ZZNET_PA); 0 = no Ethernet          */

uint32_t bm25_zzvbl_status(void *ud);
static unsigned zz_rd_size;             /* the size of the register read in progress (bm25_zz9000_z3_read)           */
static void zz9000_latch_setup(void);
static uint32_t zz9000_vblank_read(void *ud)
{
    if (zz_rd_size == 2u) {             /* zz9000_mmio_ap: `off == 0x4C && size == 2 && is_load` */
        const int a = zz_ap_vblank();
        if (a >= 0) {
            return (uint32_t)a;
        }
    }
    return bm25_zzvbl_status(ud);
}

static void zz9000_eth_inject(void *ud)
{
    (void)ud;
    ps_write_16(0x00DFF09Cu, 0xA000u);
}

static void zz9000_eth_arm(uint32_t base)
{
    static const uint8_t defmac[6] = { 0x02, 0xB1, 0x69, 0x25, 0x00, 0x01 };   /* locally administered */
    volatile uint32_t *ctl = (volatile uint32_t *)(zznet_va + ZZNET_CTRL_OFF);

    *(volatile uint32_t *)(uintptr_t)(base + 0x2000u) = 0;      /* [size][serial]: serial 0 = empty */
    g_zz_card.eth_win    = (uint8_t *)(uintptr_t)base;
    g_zz_card.eth_ctrl   = ctl;
    g_zz_card.eth_txring = (uint8_t *)(zznet_va + ZZNET_TX_OFF);
    g_zz_card.eth_rxring = (uint8_t *)(zznet_va + ZZNET_RX_OFF);
    g_zz_card.eth_inject = zz9000_eth_inject;

    uint32_t tx_prod = ctl[ZZNET_CTRL_TX_PROD / 4], tx_cons = ctl[ZZNET_CTRL_TX_CONS / 4];
    if (tx_prod - tx_cons > ZZNET_SLOTS)
        ctl[ZZNET_CTRL_TX_PROD / 4] = tx_cons;
    g_zz_card.eth_rx_cons = ctl[ZZNET_CTRL_RX_PROD / 4];
    ctl[ZZNET_CTRL_RX_CONS / 4] = g_zz_card.eth_rx_cons;
    zz_eth_set_mac(&g_zz_card, defmac);       /* the stock driver adopts it unless ENV:ZZ9K_MAC says otherwise */
    __asm__ volatile("dmb ish" ::: "memory");
    ctl[ZZNET_CTRL_MAGIC / 4] = ZZNET_MAGIC;
    kprintf("[DE25] ZZ9000: Ethernet armed: RX window $%08x, TX window $%08x <- %08x; rings %08x "
            "(TX %u queued, Main's heartbeat %u)\n", base + 0x2000u, base + 0x8000u, vram_pa + ZZ_ETH_WIN,
            (uint32_t)BM25_ZZNET_PA, ctl[ZZNET_CTRL_TX_PROD / 4] - tx_cons, ctl[ZZNET_CTRL_MAIN_UP / 4]);
}

#define ZZ_SPR_BASE  0xB80C00u
#define ZZ_SPR_W(i)  (ZZ_SPR_BASE + (unsigned)(i) * 2u)
#define ZZ_SPR_ID    0x5350u            /* word 201: "SP" */

static int zz_spr_probe;                /* 0 = not asked yet, 1 = the core draws the pointer, 2 = it does not */
static int zz_spr_hw_on;                /* the card has handed the pointer to the overlay                    */

static void zz_sprite_hw_push(int force)
{
    struct zz_sprite *s = &g_zz_card.sprite;
    static int32_t  last_sx = 0x7fffffff, last_sy = 0x7fffffff;
    static uint32_t last_gen = 0xffffffffu;
    static int      last_ena = -1;
    if (force) { last_sx = last_sy = 0x7fffffff; last_gen = 0xffffffffu; last_ena = -1; }

    int32_t sx = (int32_t)s->x - (int32_t)s->x_off + 1;
    int32_t sy = (int32_t)s->y - (int32_t)s->y_off + 1;
    if (sx != last_sx || sy != last_sy) {
        ps_write_16(ZZ_SPR_W(198), (unsigned)(sx & 0xFFF));  /* signed 12-bit */
        ps_write_16(ZZ_SPR_W(199), (unsigned)(sy & 0xFFF));
        last_sx = sx; last_sy = sy;
    }

    /* image + colours: only when they changed (zz_card.c bumps sprite.hw_gen). */
    if (s->hw_gen != last_gen) {
        last_gen = s->hw_gen;
        for (int row = 0; row < 48; row++)
            for (int wc = 0; wc < 4; wc++) {
                unsigned w = 0;
                for (int k = 0; k < 8; k++)
                    w |= (unsigned)(s->pixels[row * 32 + wc * 8 + k] & 3u) << (k * 2);
                ps_write_16(ZZ_SPR_W(row * 4 + wc), w);      /* 8 pens / word */
            }
        for (int pen = 1; pen <= 3; pen++) {
            uint32_t col = s->colors[pen];   /* 0x00RRGGBB (zz_card.c convention) */
            unsigned wi = 192u + (unsigned)(pen - 1) * 2u;
            ps_write_16(ZZ_SPR_W(wi),     (col >> 16) & 0xFFu);
            ps_write_16(ZZ_SPR_W(wi + 1),  col & 0xFFFFu);
        }
    }

    int ena = (s->showing && s->pix_w && s->pix_h) ? 1 : 0;
    if (ena != last_ena) {
        ps_write_16(ZZ_SPR_W(200), (unsigned)ena);           /* control bit0 */
        last_ena = ena;
    }
}

/* From the tick, after the scan-out and palette pushes (the DE10's order). */
static void zz9000_sprite_service(void)
{
    if (!g_zz_hw_sprite)
        return;
    if (!zz_spr_hw_on) {
        /* the first tick: stop compositing the pointer in VRAM, erase it there, push the overlay */
        g_zz_card.composite_sprite = 0;
        zz_sprite_refresh(&g_zz_card);
        zz_sprite_hw_push(1);
        zz_spr_hw_on = 1;
    } else {
        zz_sprite_hw_push(0);
    }
}

static void zz9000_sprite_probe(void)
{
    if (zz_spr_probe)
        return;
    unsigned id = ps_read_16(ZZ_SPR_W(201));
    zz_spr_probe = id == ZZ_SPR_ID ? 1 : 2;
    g_zz_hw_sprite = zz_spr_probe == 1;
    kprintf("[DE25] ZZ9000: pointer %s ($B80D92 = $%04x)\n",
            g_zz_hw_sprite ? "drawn by the core's HDMI overlay" : "drawn into VRAM (the core has no overlay)", id);
}

void bm25_a3d_fence(uint32_t lo, uint32_t hi);
void bm25_a3d_prot_window(uint32_t lo, uint32_t bytes);
void bm25_a3d_prot_reset(void);
int bm25_cpu3_drain(void);
int bm25_cpu3_async_busy(void);
static void zz9000_a3d_fence(void *ud, uint32_t board_off)
{
    (void)ud;
    if (regbase && board_off < ZZ_WINDOW)
        bm25_a3d_fence(regbase + board_off, regbase + board_off + 1u);
}

uint32_t bm25_a3d_fence_of(uint32_t lo, uint32_t hi);
uint32_t bm25_a3d_fence_try(uint32_t fence);
uint32_t bm25_a3d_fence_kick(uint32_t fence);
void bm25_a3d_fence_wait(uint32_t fence);
int bm25_a3d_prot_qcover(const uint32_t *lo, const uint32_t *hi, uint32_t n, uint32_t fence);
void bm25_a3d_prot_quncover(void);
void bm25_a3d_prot_qdrop(void);
uint32_t bm25_a3d_wb_early(void);
extern void (*g_bm25_qdrain)(void);
extern void (*g_bm25_ap_hold)(uint32_t guest);
static void zz9000_ap_hold(uint32_t guest);

static uint32_t zz9000_a3d_fence_of(void *ud, uint32_t board_off)
{
    (void)ud;
    if (!regbase || board_off >= ZZ_WINDOW)
        return 0;
    return bm25_a3d_fence_of(regbase + board_off, regbase + board_off + 1u);
}

static int zz9000_a3d_fence_try(void *ud, uint32_t fence)
{
    (void)ud;
    return (int)bm25_a3d_fence_try(fence);
}

static void zz9000_a3d_fence_wait(void *ud, uint32_t fence)
{
    (void)ud;
    bm25_a3d_fence_wait(fence);
}

static int zz9000_a3d_wb_early(void *ud)
{
    (void)ud;
    return (int)bm25_a3d_wb_early();
}

static int zz9000_a3d_fence_kick(void *ud, uint32_t fence)
{
    (void)ud;
    return (int)bm25_a3d_fence_kick(fence);
}

__attribute__((optimize("no-tree-vectorize", "no-tree-slp-vectorize")))
static int zz9000_a3d_cover(void *ud, const uint32_t *lo, const uint32_t *hi, unsigned n, uint32_t fence)
{
    uint32_t glo[8], ghi[8];
    (void)ud;
    if (!regbase || n == 0 || n > 8u)
        return 0;
    for (unsigned i = 0; i < n; i++) {
        if (hi[i] > ZZ_WINDOW || lo[i] >= hi[i])
            return 0;
        glo[i] = regbase + lo[i];
        ghi[i] = regbase + hi[i];
    }
    return bm25_a3d_prot_qcover(glo, ghi, n, fence);
}

static void zz9000_a3d_uncover(void *ud)
{
    (void)ud;
    bm25_a3d_prot_quncover();
}

/* a fault on covered memory (de25_a3d_prot.c ap_qfinish): every queued op, its gates cleared blocking */
static void zz9000_qdrain(void)
{
    zz_blitq_drain();
}

static void map(struct ExpansionBoard *b)
{
#if BM25_PPC3D
    P3D_HOLD();
#endif
    if (!b->map_base || (b->map_base & (ZZ_REG_PAGE - 1))) {
        kprintf("[DE25] ZZ9000: base $%08x not 64 KB-aligned -- NOT mapped\n", b->map_base);
        return;
    }
    mmu_map(vram_pa + ZZ_REG_PAGE, b->map_base + ZZ_REG_PAGE, ZZ_WINDOW - ZZ_REG_PAGE, ZZ_VRAM_ATTR, 0);
    if (zznet_va)
        mmu_map(vram_pa + ZZ_ETH_WIN, b->map_base + ZZ_ETH_WIN, ZZ_REG_PAGE - ZZ_ETH_WIN, ZZ_ETHWIN_ATTR, 0);

    zz_card_init(&g_zz_card, (uint8_t *)vram_alias, ZZ_WINDOW, ZZ_WINDOW);
    zz9000_latch_setup();
    g_zz_card.vblank_read = zz9000_vblank_read;
    g_zz_card.a3d_fence = zz9000_a3d_fence;
    bm25_a3d_prot_window(b->map_base + ZZ_REG_PAGE, ZZ_WINDOW - ZZ_REG_PAGE);
    bm25_a3d_prot_qdrop();
    {
        extern int bm25_bootarg(const char *token);
        const int gate = !bm25_bootarg("bm25_a3d_nogate");
        if (gate) {
            g_zz_card.a3d_fence_of = zz9000_a3d_fence_of;
            g_zz_card.a3d_fence_try = zz9000_a3d_fence_try;
            g_zz_card.a3d_fence_wait = zz9000_a3d_fence_wait;
            g_zz_card.a3d_defer = 1;
            g_zz_card.a3d_wb_early = zz9000_a3d_wb_early;
            g_zz_card.a3d_fence_kick = zz9000_a3d_fence_kick;
            g_zz_card.a3d_cover = zz9000_a3d_cover;
            g_zz_card.a3d_uncover = zz9000_a3d_uncover;
            g_bm25_qdrain = zz9000_qdrain;
        }
        const int beam = bm25_bootarg("bm25_a3dflip_beam");
        zz_ap_set_off(beam ? 1u : 0u);
        g_bm25_ap_hold = zz9000_ap_hold;
        kprintf("[DE25] ZZ9000: A' (the faster P96 flip) %s\n", beam ? "OFF (bm25_a3dflip_beam): every vertical-blank "
                "read is the beam's" : gate ? "on: a covered triple-buffered flip's vertical-blank waits answered by a "
                "synthetic blank" : "inert (bm25_a3d_nogate: no flip is ever covered)");
    }
    if (zznet_va)
        zz9000_eth_arm(b->map_base);
    zz9000_sprite_probe();
    regbase = b->map_base;
    kprintf("[DE25] ZZ9000: board configured by AmigaOS at $%08x: registers $%08x-$%08x (trapped), "
            "VRAM $%08x-$%08x <- %08x (write-back, swept)\n", regbase, regbase,
            regbase + (zznet_va ? ZZ_ETH_WIN : ZZ_REG_PAGE) - 1,
            regbase + ZZ_REG_PAGE, regbase + ZZ_WINDOW - 1, vram_pa + ZZ_REG_PAGE);
}

static struct ExpansionBoard board = {
    zz9000_acrom,
    ZZ_WINDOW,
    0,                          /* map_base, filled in by the autoconfig responder                */
    1,                          /* is_z3                                                          */
    0,                          /* enabled by bm25_zz9000_init() when the DTB says so             */
    map
};

static void * __attribute__((used, section(".boards.z3"))) _board = &board;

static void zz9000_sweep_knob(void);

void bm25_zz9000_init(void)
{
    uint32_t pa, size;

    if (!bm25_bigmig_prop("zz9000", &pa, &size) || !size) {
        kprintf("[DE25] ZZ9000: no zz9000 in the DTB -- board off\n");
        return;
    }
    if (pa != BM25_ZZ9000_VRAM_PA || size != BM25_ZZ9000_VRAM_SIZE) {
        kprintf("[DE25] ZZ9000: zz9000 %08x+%x is not the contract's %08x+%x -- board off\n",
                pa, size, (uint32_t)BM25_ZZ9000_VRAM_PA, (uint32_t)BM25_ZZ9000_VRAM_SIZE);
        return;
    }

    uint64_t end = (uint64_t)pa + size;
    uint64_t free_end = 0;
    if (sys_memory[0].mb_Base == BM25_EMU68_MEM_PA)
        free_end = sys_memory[0].mb_Base + sys_memory[0].mb_Size;
    if (pa < BM25_A3D_PA + BM25_A3D_SIZE || end > free_end ||
        (m68k_jit_phys_base && end > (uintptr_t)m68k_jit_phys_base) ||
        (ppc_jit_phys_base && end > (uintptr_t)ppc_jit_phys_base)) {
        kprintf("[DE25] ZZ9000: VRAM %08x-%08x is not clear of Emu68's own memory (free up to %08x, "
                "m68k JIT %p, PPC JIT %p) -- board off\n", pa, (uint32_t)(end - 1), (uint32_t)free_end,
                m68k_jit_phys_base, ppc_jit_phys_base);
        return;
    }

    vram_pa = pa;
    mmu_map(pa + ZZ_REG_PAGE, DEV_VA + pa + ZZ_REG_PAGE, ZZ_WINDOW - ZZ_REG_PAGE,
            MMU_ACCESS | MMU_ISHARE | MMU_ATTR_CACHED, 0);
    vram_alias = DEV_VA + pa;
    board.enabled = 1;
    kprintf("[DE25] ZZ9000: board on (MNT $6D6E/4, 64 MB), VRAM %08x-%08x (Emu68's own memory from %08x), "
            "firmware alias %p\n", pa, (uint32_t)(end - 1), (uint32_t)free_end, (void *)(vram_alias + ZZ_REG_PAGE));
    zz9000_latch_setup();
    zz9000_sweep_knob();

    /* The card's Ethernet: the rings, non-cacheable like every page shared with Main (HDFBOX's idiom). */
    if (!bm25_bigmig_prop("zznet", &pa, &size) || !size) {
        kprintf("[DE25] ZZ9000: no zznet in the DTB -- no Ethernet\n");
        return;
    }
    if (pa != BM25_ZZNET_PA || size != BM25_ZZNET_SIZE) {
        kprintf("[DE25] ZZ9000: zznet %08x+%x is not the contract's %08x+%x -- no Ethernet\n",
                pa, size, (uint32_t)BM25_ZZNET_PA, (uint32_t)BM25_ZZNET_SIZE);
        return;
    }
    mmu_map(pa, DEV_VA + pa, size, MMU_ACCESS | MMU_ISHARE | MMU_ATTR_UNCACHED, 0);
    zznet_va = DEV_VA + pa;
    kprintf("[DE25] ZZ9000: Ethernet on, rings %08x-%08x (armed when AmigaOS configures the board)\n",
            pa, pa + size - 1);
}

void bm25_zz9000_reset(void)
{
#if BM25_PPC3D
    P3D_HOLD();
#endif
    bm25_cpu3_drain();
    bm25_a3d_prot_reset();
    if (regbase) {
        uint32_t from = zznet_va ? ZZ_ETH_WIN : ZZ_REG_PAGE;
        mmu_map(regbase + from, regbase + from, ZZ_WINDOW - from, 0, 0);  /* de25_cpuram.c fast_unmap's idiom */
        kprintf("[DE25] reset: ZZ9000 window at $%08x torn down\n", regbase);
    }
    regbase = 0;
    board.map_base = 0;
    g_zznet_active = 0;
    zz_spr_hw_on = 0;
    if (!g_mhi_off)
        mhi_fw_reset();
}

int bm25_zz9000_vram_span(uint32_t *guest, uint32_t *bytes, uint32_t *phys, uint8_t **host)
{
    if (!regbase || !vram_pa)
        return 0;
    *guest = regbase + ZZ_REG_PAGE;
    *bytes = ZZ_WINDOW - ZZ_REG_PAGE;
    *phys = vram_pa + ZZ_REG_PAGE;
    *host = (uint8_t *)(vram_alias + ZZ_REG_PAGE);
    return 1;
}

/* MHI's mailbox: +$1C00-$1CFF of the register page, 32-bit registers (mhi_mailbox.h). */
static inline int in_mhi(uint32_t off)
{
    return off - MHI_MBOX_OFF < MHI_MBOX_LEN;
}

extern uint32_t g_bm25_zp_total;

static inline int in_regs(uint32_t far)
{
    return regbase && far >= regbase && far - regbase < ZZ_REG_PAGE;
}

int bm25_zz9000_z3_write(uint32_t far, uint64_t value, int size)
{
    if (!in_regs(far))
        return 0;

    uint32_t off = far - regbase;
    if (in_mhi(off)) {
        if (size <= 4) {
            mhi_fw_mmio(off - MHI_MBOX_OFF, 0, (unsigned)size, (uint32_t)value);
        } else {
            mhi_fw_mmio(off - MHI_MBOX_OFF, 0, 4, (uint32_t)(value >> 32));
            mhi_fw_mmio(off + 4 - MHI_MBOX_OFF, 0, 4, (uint32_t)value);
        }
        return 1;
    }
#if BM25_PPC3D
    P3D_HOLD();
#endif
    bm25_cpu3_drain();
    if (size <= 4) {
        zz_card_mmio_write(&g_zz_card, off, (uint32_t)value, (unsigned)size);
    } else {
        zz_card_mmio_write(&g_zz_card, off, (uint32_t)(value >> 32), 4);
        zz_card_mmio_write(&g_zz_card, off + 4, (uint32_t)value, 4);
    }
    g_bm25_zp_total++;
    return 1;
}

int bm25_zz9000_z3_read(uint32_t far, uint64_t *value, int size)
{
    if (!in_regs(far))
        return 0;

    uint32_t off = far - regbase;
    if (in_mhi(off)) {
        if (size <= 4) {
            *value = mhi_fw_mmio(off - MHI_MBOX_OFF, 1, (unsigned)size, 0);
        } else {
            uint64_t hi = mhi_fw_mmio(off - MHI_MBOX_OFF, 1, 4, 0);
            *value = (hi << 32) | mhi_fw_mmio(off + 4 - MHI_MBOX_OFF, 1, 4, 0);
        }
        return 1;
    }
#if BM25_PPC3D
    P3D_HOLD();
#endif
    bm25_cpu3_drain();
    zz_rd_size = (unsigned)size;
    if (size <= 4) {
        *value = zz_card_mmio_read(&g_zz_card, off, (unsigned)size);
    } else {
        uint64_t hi = zz_card_mmio_read(&g_zz_card, off, 4);
        *value = (hi << 32) | zz_card_mmio_read(&g_zz_card, off + 4, 4);
    }
    zz_rd_size = 0;
    g_bm25_zp_total++;
    return 1;
}

static const uint8_t zz_fmt_of[4] = {
    3,                  /* CLUT: 8bpp palette, bytes are bytes             */
    4 + 16 + 32,        /* 16bpp 565 big-endian: swap lanes + BGR          */
    6 + 16,             /* 32bpp BGRA byte order: BGR flag, no swap        */
    4 + 8 + 16 + 32,    /* 15bpp 1555 big-endian                           */
};

static struct zl zz_latch;
static uint32_t zz_shown_lo, zz_shown_hi;
static uint64_t zz_shown_t;
static uint64_t zz9000_cnt(void)
{
    uint64_t c;
    __asm__ volatile("isb; mrs %0, cntvct_el0" : "=r"(c));
    return c;
}
#define ZZ_NO_SIMD __attribute__((optimize("no-tree-vectorize", "no-tree-slp-vectorize", "no-tree-loop-distribute-patterns")))
static uint32_t zv_on, zv_clk, zv_id, zv_out_arg;
static volatile uint64_t zv_off_until;
extern uintptr_t bm25_seam_va;          /* de25_board.c: the seam window (0 = no seam: qemu, a launch without the core) */
ZZ_NO_SIMD static uint32_t zv_rd(uint32_t off)
{
    return rd32le(bm25_seam_va + ZV_SEAM_OFF + off);
}
ZZ_NO_SIMD static void zz9000_latch_setup(void)
{
    extern uint32_t bm25_seam_size;
    uint64_t f;
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(f));
    for (uint32_t i = 0; i < ZL_HIST; i++)
        zz_latch.hi[i] = zz_latch.lo[i];
    zv_on = 0;
    zv_id = 0;
    if (bm25_seam_va && bm25_seam_size >= ZV_SEAM_OFF + 0x1000u) {
        zv_id = zv_rd(ZV_ID);
        zv_clk = zv_rd(ZV_CLK);
        zv_on = zv_id_ok(zv_id) && zv_clk >= 1000000u;
    }
    const char *a = find_token(bm25_bootargs(), "bm25_out_hz=");
    uint32_t mhz = a ? zl_parse_mhz(a + 12) : 0u;
    zv_out_arg = mhz != 0u;
    const uint32_t fab = zv_on ? zv_frame_mhz(zv_rd(ZV_FRAME), zv_clk) : 0u;
    if (!mhz)
        mhz = fab;
    zl_setup(&zz_latch, f, mhz);
    kprintf("[DE25] ZZ9000: scan-out latch: output %u.%03u Hz%s, one frame %u us, a replaced buffer held %u us after "
            "its push (the last %u)\n", zz_latch.out_mhz / 1000u, zz_latch.out_mhz % 1000u,
            zv_out_arg ? " (bootarg bm25_out_hz)" : fab ? " (the core's raster, read back)" : " (the core's 1080p50 raster)",
            (uint32_t)(zz_latch.frame * 1000000u / f), (uint32_t)(zz_latch.hold * 1000000u / f), ZL_HIST);
    kprintf("[DE25] ZZ9000: scan-out readback: ID %08x -- %s\n", zv_id,
            zv_on ? "core r36+, the display guard holds only the buffer the scaler latched or will latch (v2)"
                  : "none (an older core): the display guard holds every replaced buffer for the latch's hold (v1)");
}

/* the scan-out the card shows is about to be pushed: what it replaces, and when */
ZZ_NO_SIMD static void zz9000_shown_now(void)
{
    const struct zz_scanout *so = &g_zz_card.scanout;
    const uint32_t lo = so->fb_off, hi = so->fb_off + so->pitch_bytes * so->height;
    if (lo != zz_shown_lo || hi != zz_shown_hi) {
        const uint64_t now = zz9000_cnt();
        if (!zz_latch.frame)
            zz9000_latch_setup();           /* (bm25_zz9000_init does it; a board on without it never pushes) */
        zl_pushed(&zz_latch, lo, hi, zz_shown_lo, zz_shown_hi, now);
        zz_shown_lo = lo;
        zz_shown_hi = hi;
        zz_shown_t = now;
    }
}

static void zz9000_push_scanout(void)
{
    struct zz_scanout *so = &g_zz_card.scanout;
    zz9000_shown_now();
    so->dirty = 0;
    uint32_t base = vram_pa + so->fb_off;
    uint32_t fmt  = zz_fmt_of[so->colormode & 3];
    ps_write_16(0xB80100u, base >> 16);
    ps_write_16(0xB80102u, base & 0xffffu);
    ps_write_16(0xB80104u, fmt);
    ps_write_16(0xB80108u, so->width);
    ps_write_16(0xB8010Au, so->height);
    ps_write_16(0xB8010Cu, so->pitch_bytes & 0x3FFFu);
    ps_write_16(0xB80106u, so->enabled ? 1u : 0u);
}

ZZ_NO_SIMD static uint64_t zv_now(void)
{
    return zz9000_cnt();
}
ZZ_NO_SIMD static void zv_wait_until(uint64_t t)
{
    extern void bm25_cpu3_poll_stop(void);
    while ((int64_t)(zz9000_cnt() - t) < 0) {
        bm25_cpu3_poll_stop();
        __asm__ volatile("yield");
    }
}
static const struct zv_ops zv_ops = { zv_rd, zv_now, zv_wait_until };
ZZ_NO_SIMD static uint32_t zz9000_guard_v2(uint32_t lo, uint32_t hi)
{
    uint64_t f;
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(f));
    struct zv_res r;
    zv_guard(&zz_latch, vram_pa, ZZ_WINDOW, zz_shown_lo, zz_shown_hi, lo, hi, zz_latch.hold, f / 1000000u * ZV_FLIGHT_US,
             f, zv_clk, &zv_ops, &r);
    if (r.fb)
        zv_off_until = zz9000_cnt() + f;    /* the fabric did not follow: v1 from this decision on, for a second */
    return r.fb;
}

ZZ_NO_SIMD uint32_t bm25_zz9000_display_guard(uint32_t glo, uint32_t ghi)
{
    if (!regbase || glo < regbase + ZZ_REG_PAGE || ghi <= glo || ghi - regbase > ZZ_WINDOW)
        return 0;                           /* not the card's VRAM: nothing it shows */
    const uint32_t lo = glo - regbase, hi = ghi - regbase;
    const uint32_t f = zz_blitq_flip_fence(lo, hi);
    if (f)
        return f;
    if (g_zz_card.scanout.dirty)
        zz9000_push_scanout();
    if (zv_on && (int64_t)(zz9000_cnt() - zv_off_until) >= 0 && !zz9000_guard_v2(lo, hi))
        return 0;
    const uint64_t t0 = zz9000_cnt();
    int older;
    const uint64_t until = zl_until(&zz_latch, lo, hi, t0, &older);
    if (until) {
        extern void bm25_cpu3_poll_stop(void);
        (void)older;
        while ((int64_t)(zz9000_cnt() - until) < 0) {
            bm25_cpu3_poll_stop();
            __asm__ volatile("yield");
        }
    }
    return 0;
}

uint32_t zz_ap_plat_guard(uint32_t lo, uint32_t hi)
{
    return regbase ? bm25_zz9000_display_guard(regbase + lo, regbase + hi) : 0;
}

void zz_ap_plat_finish(uint32_t fence)
{
    bm25_a3d_fence_wait(fence);
    if (g_bm25_qdrain)
        g_bm25_qdrain();
}

uint32_t zz_ap_plat_ticks(void)
{
    return (uint32_t)zz9000_cnt();
}

/* de25_a3d_prot.c's fault entry: a guest CPU access to a protected page, served -- its guest address */
static void zz9000_ap_hold(uint32_t guest)
{
    if (regbase && guest - regbase < ZZ_WINDOW)
        (void)zz_ap_hold(guest - regbase);
}

int bm25_zz9000_vram_window(uint32_t *lo, uint32_t *hi)
{
    if (!regbase || !vram_pa)
        return 0;
    *lo = regbase + ZZ_REG_PAGE;
    *hi = regbase + ZZ_WINDOW;
    return 1;
}

uint32_t bm25_a3d_fence_dma(uint32_t lo, uint32_t hi);
int bm25_zz9000_vram_dma(uint32_t guest, uint32_t len, uint32_t *phys, uintptr_t *maint, uint32_t *how)
{
    uint32_t lo, hi, did = 0;
    if (!bm25_zz9000_vram_window(&lo, &hi) || guest < lo || guest >= hi || len > hi - guest)
        return 0;
#if BM25_PPC3D
    P3D_HOLD();
#endif
    if (len) {
        did = bm25_a3d_fence_dma(guest, guest + len);
        if (zz_blitq_pending()) {
            zz_blitq_drain();
            did |= 4u;
        }
        uint32_t c0[4], c1[4];
        const uint32_t last = (guest + len - 1u) & ~0xFFFu;
        zz_ap_counts(c0);
        for (uint32_t p = guest & ~0xFFFu;; p += 0x1000u) {
            zz9000_ap_hold(p < guest ? guest : p);
            if (p == last)
                break;
        }
        zz_ap_counts(c1);
        if (c1[2] != c0[2])
            did |= 8u;
    }
    *maint = vram_alias + (guest - regbase);
    *phys = vram_pa + (guest - regbase);
    *how = did;
    return 1;
}

ZZ_NO_SIMD uint32_t bm25_zz9000_raster_follow(void)
{
    if (!zv_on)
        return 0;
    const uint32_t fr = zv_rd(ZV_FRAME);
    const uint32_t us = (uint32_t)((uint64_t)fr * 1000000u / zv_clk);
    const uint32_t mhz = zv_frame_mhz(fr, zv_clk);
    if (mhz && !zv_out_arg && (mhz > zz_latch.out_mhz + zz_latch.out_mhz / 200u ||
                               mhz + zz_latch.out_mhz / 200u < zz_latch.out_mhz)) {
        uint64_t f;
        __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(f));
        zl_setup(&zz_latch, f, mhz);        /* the raster moved by more than 0.5 %: the hold follows it */
    }
    return us;
}

ZZ_NO_SIMD int bm25_zz9000_hdmi_phase(uint32_t *since, uint32_t *frame, uint32_t *clk)
{
    if (!zv_on)
        return 0;
    *frame = zv_rd(ZV_FRAME);
    *since = zv_rd(ZV_SINCE);
    *clk = zv_clk;
    return 1;
}

#define ZZ_SWEEP_LINES  672u
static uint32_t sweep_pos;              /* board offset of the next slice, inside the scanned surface */
static uint32_t sweep_lines = ZZ_SWEEP_LINES;

static void zz9000_sweep_knob(void)
{
    extern int bm25_bigmig_u32(const char *name, uint32_t *v);
    uint32_t n;
    if (bm25_bigmig_u32("zz-sweep-lines", &n)) {
        sweep_lines = n > 65536u ? 65536u : n;
        kprintf("[DE25] ZZ9000: VRAM sweep %u lines a tick (/bigmig zz-sweep-lines; default %u)%s\n", sweep_lines,
                ZZ_SWEEP_LINES, sweep_lines ? "" : " -- OFF: CPU drawing reaches the screen only through card ops");
    }
}

static void zz9000_sweep(void)
{
    const struct zz_scanout *so = &g_zz_card.scanout;
    if (!so->enabled || !so->pitch_bytes || !so->height)
        return;
    uint64_t lo = so->fb_off, hi = lo + (uint64_t)so->pitch_bytes * so->height;
    if (lo < ZZ_REG_PAGE)
        lo = ZZ_REG_PAGE;
    if (hi > ZZ_WINDOW)
        hi = ZZ_WINDOW;
    if (hi <= lo)
        return;
    if (sweep_pos < lo || sweep_pos >= hi)
        sweep_pos = (uint32_t)lo;
    if (!sweep_lines)
        return;
    uint64_t end = (uint64_t)(sweep_pos & ~63u) + (uint64_t)sweep_lines * 64u;
    if (end > hi)
        end = hi;
    for (uintptr_t a = vram_alias + (sweep_pos & ~63u); a < vram_alias + end; a += 64)
        __asm__ volatile("dc cvac, %0" :: "r"(a) : "memory");
    __asm__ volatile("dsb sy" ::: "memory");
    sweep_pos = (uint32_t)end;
}

void bm25_zz9000_tick(void)
{
    if (!regbase)
        return;

    if (g_zznet_active) {
        zz_eth_pump(&g_zz_card);
        static uint32_t tx_prod_seen;
        uint32_t tx_prod = zznet_va ? ((volatile uint32_t *)(zznet_va + ZZNET_CTRL_OFF))[ZZNET_CTRL_TX_PROD / 4]
                                    : tx_prod_seen;
        if (tx_prod != tx_prod_seen) {
            extern void bm25_doorbell(uint32_t spi);
            tx_prod_seen = tx_prod;
            bm25_doorbell(BM25_SPI_DB_ZZNET);
        }
    }
    mhi_fw_tick();

    extern volatile uint32_t g_bm25_a3d_busy;
#if BM25_PPC3D
    uint32_t p3d_tick = 0;
    if (g_bm25_a3d_busy || bm25_cpu3_async_busy() || !bm25_p3d_tick_lock(&p3d_tick)) {
#else
    if (g_bm25_a3d_busy || bm25_cpu3_async_busy()) {
#endif
        extern uint32_t g_bm25_cpu3_up;
#if BM25_PPC3D
        if (zz_spr_hw_on && (g_bm25_cpu3_up || g_bm25_ppc_mode))
#else
        if (zz_spr_hw_on && g_bm25_cpu3_up)
#endif
            zz_sprite_hw_push(0);
        return;
    }

    struct zz_scanout *so = &g_zz_card.scanout;
    if ((so->dirty || g_zz_card.palette.dirty) && zz_blitq_pending())
        zz_blitq_run_ready();
    if (so->dirty)
        zz9000_push_scanout();
    if (g_zz_card.palette.dirty) {
        g_zz_card.palette.dirty = 0;
        for (unsigned i = 0; i < 256; i++) {
            uint8_t *rgb = g_zz_card.palette.rgb[i];
            ps_write_16(0xB80400u + i * 4, rgb[0]);              /* 00 RR */
            ps_write_16(0xB80402u + i * 4,
                        ((uint32_t)rgb[1] << 8) | rgb[2]);       /* GG BB */
        }
    }
    zz9000_sprite_service();
    zz_blitq_tick();
    zz9000_sweep();
#if BM25_PPC3D
    bm25_p3d_unlock(p3d_tick);
#endif
}
