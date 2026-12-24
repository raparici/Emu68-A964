/*
    Copyright © 2026 Ruben Aparicio (@raparici)

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

/* The Zorro III board that adds the CPU-local Fast RAM at $08000000 to the memory list. */

#ifdef EMU68_CPURAM_LOW

#include <stdint.h>
#include <boards.h>
#include <support.h>
#include "amiga_memmap.h"

__attribute__((aligned(4)))
#include "./cpuram_low/cpuram_low_rom.h"

extern uint32_t mmu_table[4096];
extern void arm_flush_cache(uintptr_t addr, uint32_t length);
extern uint32_t g_cpuram_z3_base, g_cpuram_low_ready, g_cpuram_low_pending;
extern void cpuram_bmap_publish(void);

const uint32_t g_cpuram_low_bin_sum = CPURAM_LOW_BIN_SUM;
uint32_t g_cpuram_low_rom_base = 0;

static uint32_t rotadd_sum(const uint8_t *p, uint32_t n)
{
    uint32_t s = 0;
    for (uint32_t i = 0; i < n; i++)
        s = (s << 1) + (s >> 31) + p[i];
    return s;
}

static void cprl_tlb(void)
{
    asm volatile("dsb" ::: "memory");
    asm volatile("mcr p15,0,%0,c8,c7,0" :: "r"(0u) : "memory");   /* TLBIALL */
    asm volatile("mcr p15,0,%0,c7,c5,6" :: "r"(0u) : "memory");   /* BPIALL  */
    asm volatile("dsb; isb" ::: "memory");
}

static void map(struct ExpansionBoard *board)
{
    uint32_t base = board->map_base;
    if (base & 0x000FFFFFu) {                       /* section mapping needs 1 MB (bigmigHD's rule: map nothing) */
        kprintf("[CPRL] map_base $%08x not 1MB-aligned -- board NOT mapped\n", base);
        return;
    }

    /* 1. stage the ROM, verify against the build-time sum, seal the identity alias read-only */
    uint8_t *dst = (uint8_t *)CPURAM_LOW_ROM_DDR_BASE;
    mmu_table[CPURAM_LOW_ROM_DDR_BASE >> 20] = CPURAM_LOW_ROM_DDR_BASE | MMU_DEVICE;
    arm_flush_cache((uintptr_t)&mmu_table[CPURAM_LOW_ROM_DDR_BASE >> 20], 4);
    cprl_tlb();
    for (uint32_t i = 0; i < sizeof(cpuram_low_bin); i++)
        dst[i] = cpuram_low_bin[i];
    uint32_t sum = rotadd_sum(dst, sizeof(cpuram_low_bin));
    if (sum != g_cpuram_low_bin_sum) {
        mmu_table[CPURAM_LOW_ROM_DDR_BASE >> 20] = 0;
        arm_flush_cache((uintptr_t)&mmu_table[CPURAM_LOW_ROM_DDR_BASE >> 20], 4);
        cprl_tlb();
        kprintf("[CPRL] staged image sum %08x != built %08x -- board NOT mapped\n", sum, (uint32_t)g_cpuram_low_bin_sum);
        return;
    }
    arm_flush_cache((uintptr_t)dst, sizeof(cpuram_low_bin));

    {
        volatile uint32_t *r = (volatile uint32_t *)(CPURAM_LOW_ROM_DDR_BASE + CPURAM_LOW_RDY_OFF);
        r[1] = CPURAM_LOW_M68K;
        r[2] = CPURAM_LOW_MB << 20;
        r[3] = g_cpuram_z3_base;
        r[0] = 0x4350524Cu;                         /* 'CPRL' */
        arm_flush_cache((uintptr_t)r, 16);
    }
    mmu_table[CPURAM_LOW_ROM_DDR_BASE >> 20] = CPURAM_LOW_ROM_DDR_BASE | MMU_DEVICE | 0x8000u;
    arm_flush_cache((uintptr_t)&mmu_table[CPURAM_LOW_ROM_DDR_BASE >> 20], 4);

    mmu_table[base >> 20]       = 0;
    mmu_table[(base >> 20) + 1] = 0;
    arm_flush_cache((uintptr_t)&mmu_table[base >> 20], 8);
    cprl_tlb();
    g_cpuram_low_pending = base;
    kprintf("[CPRL] ROM staged for $%08x; CPU RAM deferred to the first touch (Z3 RAM at $%08x)\n", base, g_cpuram_z3_base);
}

void cpuram_low_board_touch(void)
{
    uint32_t base = g_cpuram_low_pending;
    if (!base) return;
    g_cpuram_low_pending = 0;

    /* 4. the region */
    for (uint32_t i = 0; i < CPURAM_LOW_MB; i++)
        mmu_table[(CPURAM_LOW_M68K >> 20) + i] = (CPURAM_LOW_DDR + (i << 20)) | MMU_FASTRAM;
    arm_flush_cache((uintptr_t)&mmu_table[CPURAM_LOW_M68K >> 20], CPURAM_LOW_MB * 4u);
    cprl_tlb();

    /* 5. the board window: MB0 the ROM (read-only; the ready block is in it), MB1 absent */
    mmu_table[base >> 20]       = CPURAM_LOW_ROM_DDR_BASE | MMU_CACHED_RO;
    mmu_table[(base >> 20) + 1] = 0;
    arm_flush_cache((uintptr_t)&mmu_table[base >> 20], 8);
    cprl_tlb();

    g_cpuram_low_rom_base = base;
    g_cpuram_low_ready = 1;
    cpuram_bmap_publish();
    kprintf("[CPRL] ROM at $%08x; CPU RAM $%08x-$%08x -> phys %08x (Z3 RAM at $%08x)\n", base, CPURAM_LOW_M68K,
            CPURAM_LOW_M68K + (CPURAM_LOW_MB << 20) - 1u, CPURAM_LOW_DDR, g_cpuram_z3_base);
}

static struct ExpansionBoard board = {
    cpuram_low_bin,             /* rom_file: the $E80000 nibbles are its leading bytes */
    sizeof(cpuram_low_bin),
    0,                          /* map_base, filled in by the autoconfig responder */
    1,                          /* is_z3 */
    1,                          /* enabled: the flag is the switch (no OSD row) */
    map
};

static void * __attribute__((used, section(".boards.zl"))) _board = &board;

void cpuram_low_board_unmap(void)
{
    uint32_t was = g_cpuram_low_ready;
    g_cpuram_low_ready = 0;
    if (!g_cpuram_low_rom_base)
        g_cpuram_low_rom_base = g_cpuram_low_pending;
    g_cpuram_low_pending = 0;
    if (was) {
        for (uint32_t i = 0; i < CPURAM_LOW_MB; i++)
            mmu_table[(CPURAM_LOW_M68K >> 20) + i] = 0;
        arm_flush_cache((uintptr_t)&mmu_table[CPURAM_LOW_M68K >> 20], CPURAM_LOW_MB * 4u);
    }
    if (g_cpuram_low_rom_base) {
        mmu_table[g_cpuram_low_rom_base >> 20]       = 0;
        mmu_table[(g_cpuram_low_rom_base >> 20) + 1] = 0;
        arm_flush_cache((uintptr_t)&mmu_table[g_cpuram_low_rom_base >> 20], 8);
    }
    cprl_tlb();
    if (was || g_cpuram_low_rom_base)
        kprintf("[CPRL] reset: UNMAPPED the CPU RAM and the board window at $%08x\n", g_cpuram_low_rom_base);
    g_cpuram_low_rom_base = 0;
}

#endif /* EMU68_CPURAM_LOW */
