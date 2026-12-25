/*
    Copyright © 2026 Ruben Aparicio (@raparici)

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

/* DE25-Nano: the CPU's fast RAM boards. */

#include <stdint.h>
#include "A64.h"
#include "config.h"
#include "support.h"
#include "mmu.h"
#include "boards.h"
#include "bigmig_de25.h"

int bm25_bigmig_prop(const char *name, uint32_t *a, uint32_t *b);   /* de25_board.c */
#include "globals.h"
#define m68k_jit_phys_base (globals.m68k_jit_phys_base)                     /* a64 start.c: where the pool begins */

static uint32_t z3_pa, z3_size;
static uint32_t z3_premap;      /* the pre-map's m68k base while it stands; 0 once torn down */
static uint32_t z3b_pa, z3b_size;

/* Upstream's z2ram board attributes, verbatim: cached, inner-shareable, EL0 allowed. */
#define FAST_ATTR   (MMU_ACCESS | MMU_ISHARE | MMU_ALLOW_EL0 | MMU_ATTR_CACHED)

static void fast_map(uint32_t pa, uint32_t m68k, uint32_t size)
{
    mmu_map(pa, m68k, size, FAST_ATTR, 0);
}

static void fast_unmap(uint32_t m68k, uint32_t size)
{
    mmu_map(m68k, m68k, size, 0, 0);
}

static uint16_t z3_rom[32] = {
    0xa000,   /* reg0  $E80000 er_Type: Zorro-III, add mem, no ROM (literal 0xA)          */
    0x4000,   /* reg1  $E80002 256 MB extended size (literal 0x4; 0x3 = 128 MB)           */
    0xe000,   /* reg2  $E80004 ProductID hi -> inv 0x1  (product 0x10)                    */
    0xf000,   /* reg3  $E80006 (default 0xF) -> inv 0x0 (product lo)                      */
    0x0000,   /* reg4  $E80008 mem card, not silenceable, extended size -> inv 0xF        */
    0xf000,   /* reg5  $E8000A logical size == physical -> inv 0x0                        */
    0xf000, 0xf000,                                   /* reg6/7 default -> 0x0            */
    0xe000,   /* reg8  $E80010 Manufacturer 0x139C -> inv 0x1                             */
    0xc000,   /* reg9  $E80012                     -> inv 0x3                             */
    0x6000,   /* regA  $E80014                     -> inv 0x9                             */
    0x3000,   /* regB  $E80016                     -> inv 0xC                             */
    0xf000, 0xf000, 0xf000, 0xf000,                   /* regC..F default                 */
    0xf000, 0xf000, 0xf000,                           /* reg10..12 default               */
    0xe000,   /* reg13 $E80026 serial = 1 (RTL {11,~mc1,mc1}=1110 for 256MB) -> inv 0x1   */
    0xf000, 0xf000, 0xf000, 0xf000,                   /* reg14..17 default               */
    0xf000, 0xf000, 0xf000, 0xf000,                   /* reg18..1B default               */
};

static uint16_t z3b_rom[32] = {
    0xa000,   /* reg0  $E80000 er_Type: Zorro-III, add mem, no ROM (literal 0xA)          */
    0x2000,
    0xe000,   /* reg2  $E80004 ProductID hi -> inv 0x1  (product 0x10)                    */
    0xf000,   /* reg3  $E80006 (default 0xF) -> inv 0x0 (product lo)                      */
    0x0000,   /* reg4  $E80008 mem card, not silenceable, extended size -> inv 0xF        */
    0xf000,   /* reg5  $E8000A logical size == physical -> inv 0x0                        */
    0xf000, 0xf000,                                   /* reg6/7 default -> 0x0            */
    0xe000,   /* reg8  $E80010 Manufacturer 0x139C -> inv 0x1                             */
    0xc000,   /* reg9  $E80012                     -> inv 0x3                             */
    0x6000,   /* regA  $E80014                     -> inv 0x9                             */
    0x3000,   /* regB  $E80016                     -> inv 0xC                             */
    0xf000, 0xf000, 0xf000, 0xf000,                   /* regC..F default                 */
    0xf000, 0xf000, 0xf000,                           /* reg10..12 default               */
    0xd000,   /* reg13 $E80026 serial = 2 (RTL {11,~mc1,mc1}=1101 for 128MB) -> inv 0x2   */
    0xf000, 0xf000, 0xf000, 0xf000,                   /* reg14..17 default               */
    0xf000, 0xf000, 0xf000, 0xf000,                   /* reg18..1B default               */
};

static void z3_map(struct ExpansionBoard *b)
{
    if (b->map_base & 0x000FFFFFu) {
        kprintf("[DE25] Z3 fast RAM: base $%08x not 1 MB-aligned -- NOT mapped\n", b->map_base);
        return;
    }
    if (z3_premap && b->map_base != z3_premap) {
        /* The OS put it elsewhere: the pre-map must go, or the RAM would answer at two addresses. */
        fast_unmap(z3_premap, z3_size);
        z3_premap = 0;
    }
    fast_map(z3_pa, b->map_base, z3_size);
    kprintf("[DE25] Z3 fast RAM (%u MB) configured by AmigaOS at $%08x <- %08x%s\n",
            z3_size >> 20, b->map_base, z3_pa, b->map_base == z3_premap ? " (the pre-map)" : "");
}

static void z3b_map(struct ExpansionBoard *b)
{
    if (b->map_base & 0x000FFFFFu) {
        kprintf("[DE25] Z3 #2 fast RAM: base $%08x not 1 MB-aligned -- NOT mapped\n", b->map_base);
        return;
    }
    fast_map(z3b_pa, b->map_base, z3b_size);
    kprintf("[DE25] Z3 #2 fast RAM (%u MB) configured by AmigaOS at $%08x <- %08x\n",
            z3b_size >> 20, b->map_base, z3b_pa);
}

static struct ExpansionBoard z3_board  = { z3_rom,  256u << 20, 0, /*is_z3*/ 1, /*enabled*/ 0, z3_map };
static struct ExpansionBoard z3b_board = { z3b_rom, BM25_FAST_Z3B_SIZE, 0, /*is_z3*/ 1, /*enabled*/ 0, z3b_map };

static struct ExpansionBoard *_cards[2] __attribute__((used, section(".boards.z2"))) = { &z3_board, &z3b_board };

void bm25_cpuram_init(void)
{
    uint32_t pa, size;

    if (sys_memory[0].mb_Base == BM25_EMU68_MEM_PA && sys_memory[0].mb_Size) {
        fast_unmap((uint32_t)sys_memory[0].mb_Base, (uint32_t)sys_memory[0].mb_Size);
        kprintf("[DE25] upstream's 1:1 alias of system memory unmapped from the m68k space: $%08x-$%08x\n",
                (uint32_t)sys_memory[0].mb_Base,
                (uint32_t)(sys_memory[0].mb_Base + sys_memory[0].mb_Size - 1));
    }

    if (bm25_bigmig_prop("fast-z3", &pa, &size) && size) {
        if (pa != BM25_FAST_Z3_PA || size != BM25_FAST_Z3_SIZE) {
            kprintf("[DE25] fast-z3 %08x+%x is not the contract's %08x+%x -- card disabled\n",
                    pa, size, (uint32_t)BM25_FAST_Z3_PA, (uint32_t)BM25_FAST_Z3_SIZE);
        } else if ((uintptr_t)pa + size > (uintptr_t)m68k_jit_phys_base) {
            kprintf("[DE25] fast-z3 %08x+%x reaches into the JIT pool at %p -- card disabled\n",
                    pa, size, m68k_jit_phys_base);
        } else {
            z3_pa = pa;
            z3_size = size;
            z3_board.enabled = 1;
            fast_map(z3_pa, BM25_FAST_Z3_M68K, z3_size);
            z3_premap = BM25_FAST_Z3_M68K;
            kprintf("[DE25] Z3 fast RAM: %u MB pre-mapped at $%08x <- %08x (JIT pool at %p)\n",
                    z3_size >> 20, z3_premap, z3_pa, m68k_jit_phys_base);
        }
    }

    if (bm25_bigmig_prop("fast-z3b", &pa, &size) && size) {
        if (pa != BM25_FAST_Z3B_PA || size != BM25_FAST_Z3B_SIZE) {
            kprintf("[DE25] fast-z3b %08x+%x is not the contract's %08x+%x -- card disabled\n",
                    pa, size, (uint32_t)BM25_FAST_Z3B_PA, (uint32_t)BM25_FAST_Z3B_SIZE);
        } else if ((uintptr_t)pa + size > (uintptr_t)m68k_jit_phys_base) {
            kprintf("[DE25] fast-z3b %08x+%x reaches into the JIT pool at %p -- card disabled\n",
                    pa, size, m68k_jit_phys_base);
        } else if (!z3_board.enabled) {
            kprintf("[DE25] fast-z3b without fast-z3 -- card disabled\n");
        } else {
            z3b_pa = pa;
            z3b_size = size;
            z3b_board.enabled = 1;
            kprintf("[DE25] Z3 #2 fast RAM: %u MB <- %08x, open bus until AmigaOS assigns its base\n",
                    z3b_size >> 20, z3b_pa);
        }
    }
}

void bm25_cpuram_reset(void)
{
    if (z3b_board.map_base) {
        fast_unmap(z3b_board.map_base, z3b_size);
        kprintf("[DE25] reset: Z3 #2 fast RAM window at $%08x torn down\n", z3b_board.map_base);
        z3b_board.map_base = 0;
    }
    if (z3_board.map_base) {
        if (z3_board.map_base != z3_premap) {
            fast_unmap(z3_board.map_base, z3_size);
            kprintf("[DE25] reset: Z3 fast RAM window at $%08x torn down\n", z3_board.map_base);
        }
        z3_board.map_base = 0;
    }
    if (z3_board.enabled && !z3_premap) {
        fast_map(z3_pa, BM25_FAST_Z3_M68K, z3_size);
        z3_premap = BM25_FAST_Z3_M68K;
        kprintf("[DE25] reset: Z3 fast RAM pre-mapped again at $%08x\n", z3_premap);
    }
}

uint32_t bm25_cpuram_z3_configured(void)
{
    return z3_board.map_base;
}

uint32_t bm25_cpuram_phys(uint32_t m68k, uint32_t len)
{
    uint64_t end = (uint64_t)m68k + len;
    uint32_t z3 = z3_board.map_base ? z3_board.map_base : z3_premap;

    if (z3_pa && z3 && m68k >= z3 && end <= (uint64_t)z3 + z3_size)
        return z3_pa + (m68k - z3);
    if (z3b_pa && z3b_board.map_base && m68k >= z3b_board.map_base &&
        end <= (uint64_t)z3b_board.map_base + z3b_size)
        return z3b_pa + (m68k - z3b_board.map_base);
    return 0;
}

int bm25_cpuram_span(unsigned i, uint32_t *m68k, uint32_t *bytes, uint32_t *pa)
{
    if (i == 0) {
        uint32_t z3 = z3_board.map_base ? z3_board.map_base : z3_premap;
        if (!z3_pa || !z3)
            return 0;
        *m68k = z3; *bytes = z3_size; *pa = z3_pa;
        return 1;
    }
    if (i == 1 && z3b_pa && z3b_board.map_base) {
        *m68k = z3b_board.map_base; *bytes = z3b_size; *pa = z3b_pa;
        return 1;
    }
    return 0;
}
