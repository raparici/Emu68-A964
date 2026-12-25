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

#ifndef BM25_PPC
#define BM25_PPC 0                          /* the PPC */
#endif
#ifndef BM25_PPC68K_QUIET
#define BM25_PPC68K_QUIET 1
#endif
#if BM25_PPC
#include "HunkLoader.h"
#include "tlsf.h"
#include "../../a64/src/boards/powerpc.library.h"
int bm25_ppc_mode(void);
#define FP_LIB_OFF      0x1000u
#define FP_COMP_SIZE    0x8000u
_Static_assert(FP_COMP_SIZE % 4096u == 0u, "the composed copy is mapped in 4 KB pages");
static uint8_t fp_comp[FP_COMP_SIZE] __attribute__((aligned(4096)));
static int fp_ppc;                          /* 1: PPC mode, serve the composed copy   */
static int fp_math;                         /* 1: the OSD asked for the math patching */
static uint32_t fp_stub_off, fp_patch_off;

static void be16(uint8_t *p, uint32_t v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }

static int fp_compose(void)
{
    static const uint8_t site[8] = { 0x49, 0xE8, 0x01, 0x18, 0x23, 0x4C, 0x00, 0x16 }; /* lea $118(a0),a4; move.l a4,22(a1) */
    const uint32_t n = (uint32_t)sizeof(fpresident_bin);
    uint32_t at = 0;
    for (uint32_t i = 0x80u; i + 8u <= 0x140u && !at; i += 2u) {
        uint32_t k = 0;
        while (k < 8u && fpresident_bin[i + k] == site[k]) k++;
        if (k == 8u) at = i;
    }
    if (!at) {
        kprintf("[DE25] FPU ROM: PPC chain REFUSED -- DiagPoint's `lea ResInit(a0),a4; move.l a4,22(a1)` not found "
                "at $80-$140 of fpresident_bin: powerpc.library NOT added (the FPU ROM serves itself unchanged)\n");
        return 0;
    }
    for (uint32_t i = 0; i < n; i++)
        fp_comp[i] = fpresident_bin[i];
    fp_stub_off = (n + 3u) & ~3u;
    fp_patch_off = at + 2u;
    const uint32_t resinit = 0x118u;
    uint8_t *p = fp_comp + fp_stub_off;
    be16(p + 0, 0x2F0E);                                            /* move.l a6,-(sp)          */
    if (fp_math) {
        be16(p + 2, 0x6100);                                        /* bsr.w ResInit            */
        be16(p + 4, (resinit - (fp_stub_off + 4u)) & 0xFFFFu);
    } else {
        be16(p + 2, 0x7001); be16(p + 4, 0x4E71);                   /* moveq #1,d0; nop         */
    }
    be16(p + 6, 0x2F00);                                            /* move.l d0,-(sp)          */
    be16(p + 8, 0x2C78); be16(p + 10, 0x0004);                      /* movea.l 4.w,a6           */
    be16(p + 12, 0x43FA); be16(p + 14, 0);                          /* lea PPCTAG(pc),a1 (map)  */
    be16(p + 16, 0x7200);                                           /* moveq #0,d1              */
    be16(p + 18, 0x4EAE); be16(p + 20, 0xFF9A);                     /* jsr -102(a6) InitResident */
    be16(p + 22, 0x201F);
    be16(p + 24, 0x2C5F);
    be16(p + 26, 0x4E75);                                           /* rts                      */
    be16(fp_comp + fp_patch_off, fp_stub_off);                     /* rt_Init -> the stub      */
    return 1;
}

static int fp_load_lib(uint32_t base)
{
    const uint32_t sz = GetHunkFileSize(powerpc_library);
    if (!sz || FP_LIB_OFF + sz > FP_COMP_SIZE) {
        kprintf("[DE25] FPU ROM: powerpc.library does not fit (%u bytes): NOT added\n", sz);
        return 0;
    }
    for (uint32_t i = FP_LIB_OFF; i < FP_COMP_SIZE; i++)
        fp_comp[i] = 0;
    LoadHunkFile(powerpc_library, fp_comp + FP_LIB_OFF, (void *)(uintptr_t)(base + FP_LIB_OFF));
    uint32_t tag = 0;
    for (uint32_t i = FP_LIB_OFF; i + 6u <= FP_COMP_SIZE && !tag; i += 2u) {
        const uint32_t self = ((uint32_t)fp_comp[i + 2] << 24) | ((uint32_t)fp_comp[i + 3] << 16)
                            | ((uint32_t)fp_comp[i + 4] << 8) | fp_comp[i + 5];
        if (fp_comp[i] == 0x4Au && fp_comp[i + 1] == 0xFCu && self == base + i)
            tag = i;
    }
    if (!tag) {
        kprintf("[DE25] FPU ROM: powerpc.library loaded but its RomTag not found: NOT added\n");
        return 0;
    }
    if (tag - (fp_stub_off + 14u) > 0x7FFFu) {
        kprintf("[DE25] FPU ROM: powerpc.library's RomTag at +$%x is out of the stub's lea range: NOT added\n", tag);
        return 0;
    }
#if BM25_PPC68K_QUIET
    {
        static const uint8_t kp[18] = { 0xDE, 0xFC, 0xFE, 0xFC, 0x48, 0xE7, 0x00, 0x32, 0x2C, 0x78,     /* adda.w #-260,a7; movem.l a2-a3/a6,-(a7) */
                                        0x00, 0x04, 0x42, 0xAF, 0x00, 0x0C, 0x45, 0xFA };            /* movea.l 4.w,a6; clr.l 12(a7); lea d16(pc),a2 */
        uint32_t at = 0, hits = 0;
        for (uint32_t i = FP_LIB_OFF; i + sizeof(kp) <= FP_COMP_SIZE; i += 2u) {
            uint32_t k = 0;
            while (k < sizeof(kp) && fp_comp[i + k] == kp[k]) k++;
            if (k == sizeof(kp)) { at = i; hits++; }
        }
        if (hits == 1u) {
            be16(fp_comp + at, 0x4E75u);                            /* rts */
            kprintf("[DE25] FPU ROM: powerpc.library's kprintf off at $%08x (BM25_PPC68K_QUIET)\n", base + at);
        } else {
            kprintf("[DE25] FPU ROM: powerpc.library's kprintf NOT patched: its first 18 bytes found %u times\n", hits);
        }
    }
#endif
    be16(fp_comp + fp_stub_off + 14, (tag - (fp_stub_off + 14u)) & 0xFFFFu);
    kprintf("[DE25] FPU ROM: + powerpc.library (upstream's, %u bytes) at $%08x, RomTag $%08x, chained from "
            "fpresident's rt_Init (stub $%08x, math patching %s)\n", sz, base + FP_LIB_OFF, base + tag,
            base + fp_stub_off, fp_math ? "on" : "OFF: the FPU ROM row is off");
    return 1;
}
#endif /* BM25_PPC */

static uint32_t rotadd_sum(const uint8_t *p, uint32_t n)
{
    uint32_t s = 0;
    for (uint32_t i = 0; i < n; i++)
        s = (s << 1) + (s >> 31) + p[i];
    return s;
}

static void map(struct ExpansionBoard *b)
{
#if BM25_PPC
    if (fp_ppc) {
        if (fp_load_lib(b->map_base)) {
            for (uint32_t a = 0; a < FP_COMP_SIZE; a += 64u)
                __asm__ volatile("dc cvac, %0" :: "r"((uintptr_t)fp_comp + a) : "memory");
            __asm__ volatile("dsb sy" ::: "memory");
            mmu_map(mmu_virt2phys((uintptr_t)fp_comp), b->map_base, FP_COMP_SIZE,
                    MMU_ACCESS | MMU_ISHARE | MMU_ALLOW_EL0 | MMU_READ_ONLY | MMU_ATTR_CACHED, 0);
            rom_base = b->map_base;
            kprintf("[DE25] FPU ROM: resident at $%08x (composed for PPC mode, %u bytes mapped)\n", rom_base,
                    (unsigned)FP_COMP_SIZE);
            return;
        }
        if (!fp_math) {                     /* PPC mode only: no library, and the OSD did not ask for the board */
            kprintf("[DE25] FPU ROM: PPC mode without powerpc.library: board left empty (open bus)\n");
            return;
        }
    }
#endif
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
#if BM25_PPC
    if (bm25_ppc_mode()) {
        fp_math = on;
        if (rotadd_sum(fpresident_bin, sizeof(fpresident_bin)) == FPRESIDENT_BIN_SUM && fp_compose()) {
            fp_ppc = 1;
            board.enabled = 1;
            kprintf("[DE25] FPU ROM: board on for PPC mode (bigmig.fpresident 1.8 + powerpc.library; math patching %s)\n",
                    on ? "on" : "OFF");
            return;
        }
    }
#endif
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
#if BM25_PPC
        mmu_map(rom_base, rom_base, fp_ppc ? FP_COMP_SIZE : ROM_MAP_SIZE, 0, 0);
#else
        mmu_map(rom_base, rom_base, ROM_MAP_SIZE, 0, 0);
#endif
        kprintf("[DE25] reset: FPU ROM window at $%08x torn down\n", rom_base);
    }
    rom_base = 0;
    board.map_base = 0;
}
