/*
    Copyright © 2026 Ruben Aparicio (@raparici)

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

/* DE25-Nano: the 68k exception vector table in fast memory, coherent with chip RAM. */

#include <stdint.h>
#include "A64.h"
#include "config.h"
#include "support.h"
#include "mmu.h"
#include "M68k.h"
#include "globals.h"

#ifndef BM25_VBRFAST_DEFAULT
#define BM25_VBRFAST_DEFAULT 0
#endif

#define BM25_VBR_M68K   0x7FFFF000u

extern struct M68KState *__m68k_state;
extern unsigned int (*ps_read_32)(unsigned int address);
extern void (*ps_write_8)(unsigned int address, unsigned int data);
uint32_t bm25_cpuram_z3_configured(void);                      /* de25_cpuram.c: the OS configured Z3 #1 */

static uint8_t vbr_page[4096] __attribute__((aligned(4096)));
static int g_on;                /* the gate, decided at boot */
static int g_armed;             /* move at the next eligible tick */
volatile uint32_t g_bm25_vbr_moved;    /* VBR points at the page: the seam's store path watches $0-$3FF and the DMA regs */
static uint32_t g_moves, g_backs, g_mirror_chip, g_mirror_fast;

/* the custom registers that decide where a DMA writes, as the CPU last wrote them */
static uint16_t r_bltcon0, r_bltcon1, r_bltcmod, r_bltdmod, r_bltsizv;
static uint32_t r_bltdpt, r_dskpt;
static uint16_t r_dsklen_last;

void bm25_vbr_init(int bootarg_fast, int bootarg_chip)
{
    g_on = BM25_VBRFAST_DEFAULT ? !bootarg_chip : bootarg_fast;
    if (!g_on) {
        kprintf("[DE25] VBR: Chip -- the vector table stays at $00000000\n");
        return;
    }
    mmu_map(mmu_virt2phys((uintptr_t)vbr_page), BM25_VBR_M68K, sizeof(vbr_page),
            MMU_ACCESS | MMU_ISHARE | MMU_ALLOW_EL0 | MMU_READ_ONLY | MMU_ATTR_CACHED, 0);
    g_armed = 1;
    kprintf("[DE25] VBR: Fast, coherent -- the table moves to $%08x once AmigaOS has configured its Zorro III RAM; "
            "chip $0-$3FF stays its twin\n", BM25_VBR_M68K);
}

static void back_to_chip(const char *why, uint32_t a)
{
    if (__m68k_state && __m68k_state->VBR == BM25_VBR_M68K)
        __m68k_state->VBR = 0;
    g_bm25_vbr_moved = 0;
    g_backs++;
    kprintf("[DE25] VBR: back to $00000000 for this boot (%s at $%06x)\n", why, a);
}

/* From the 1 ms tick (de25_irq.c), with the interrupted PC. */
void bm25_vbr_tick(uint64_t elr)
{
    if (!g_armed || !__m68k_state)
        return;
    const uint64_t base = (uint64_t)(uintptr_t)globals.m68k_jit_virt_base;
    if (!(base && elr - base < (1ULL << 36) + (1ULL << 30)))   /* only between two guest instructions */
        return;
    if (!bm25_cpuram_z3_configured())
        return;
    g_armed = 0;
    if (__m68k_state->VBR != 0) {                               /* the guest moved it itself: leave it */
        kprintf("[DE25] VBR: the guest already moved its VBR to $%08x -- left alone\n", __m68k_state->VBR);
        return;
    }
    uint32_t *dst = (uint32_t *)vbr_page;
    for (unsigned i = 0; i < 256; i++)
        dst[i] = BE32(ps_read_32(i * 4u));                      /* the guest's big-endian longwords */
    __asm__ volatile("dmb ish" ::: "memory");
    g_bm25_vbr_moved = 1;
    __m68k_state->VBR = BM25_VBR_M68K;
    g_moves++;
    kprintf("[DE25] VBR: moved to $%08x (move %u; level-3 vector $6C = $%08x)\n", BM25_VBR_M68K, g_moves,
            BE32(dst[0x6C / 4]));
}

/* whether a blit's D channel can write a byte of $0-$3FF, from the registers as the CPU wrote them */
static int blit_hits_vectors(uint32_t h, uint32_t w_words)
{
    if (!(r_bltcon0 & 0x0100u))                                 /* USED clear: the blit writes no memory */
        return 0;
    const int64_t dpt = r_bltdpt & 0x001FFFFEu;
    int64_t lo, hi;
    if (r_bltcon1 & 1u) {                                       /* line mode: D steps by a word or a row each pixel */
        const int64_t step = (int64_t)(int16_t)r_bltcmod;
        const int64_t e = (int64_t)h * ((step < 0 ? -step : step) + 2) + 2;
        lo = dpt - e; hi = dpt + e;
    } else {
        const int64_t row = 2 * (int64_t)w_words + (int64_t)(int16_t)(r_bltdmod & 0xFFFEu);
        const int64_t last = (int64_t)(h - 1) * row;
        if (r_bltcon1 & 2u) {                                   /* DESC: rows run downwards from BLTDPT */
            int64_t a = dpt - last, b = dpt;
            if (a > b) { int64_t t = a; a = b; b = t; }
            lo = a - 2 * (int64_t)w_words + 2; hi = b + 2;
        } else {
            int64_t a = dpt, b = dpt + last;
            if (a > b) { int64_t t = a; a = b; b = t; }
            lo = a; hi = b + 2 * (int64_t)w_words;
        }
    }
    return lo < 0x400 && hi > 0;
}

void bm25_vbr_store(uint32_t a, uint32_t n, uint64_t d)
{
    if (!__m68k_state || __m68k_state->VBR != BM25_VBR_M68K) { /* the guest set its own VBR since */
        g_bm25_vbr_moved = 0;
        return;
    }
    if (a < 0x400u) {
        for (uint32_t i = 0; i < n; i++)
            if (a + i < 0x400u)
                vbr_page[a + i] = (uint8_t)(d >> (8u * (n - 1u - i)));
        __asm__ volatile("dmb ish" ::: "memory");
        g_mirror_fast++;
        return;
    }
    if (n == 1u)                                                /* a byte store to a DMA register: no DMA starts */
        return;
    /* 3. the DMA registers, word by word (a longword store is two words, high word at the lower address) */
    for (uint32_t i = 0; i < n; i += 2) {
        const uint32_t r = (a + i) & 0x1FEu;
        const uint16_t v = (uint16_t)(d >> (8u * (n - 2u - i)));
        switch (r) {
        case 0x020: r_dskpt = (r_dskpt & 0xFFFFu) | ((uint32_t)v << 16); break;
        case 0x022: r_dskpt = (r_dskpt & 0xFFFF0000u) | v; break;
        case 0x024:                                             /* DSKLEN: DMAEN, WRITE (bit 14 = memory -> disk) */
            if ((v & 0x8000u) && !(v & 0x4000u)) {              /* (tested at both writes of the start sequence) */
                const uint32_t lo = r_dskpt & 0x001FFFFEu, len = 2u * (v & 0x3FFFu);
                if (lo < 0x400u && len)
                    back_to_chip("a disk read", lo);
            }
            r_dsklen_last = v;
            break;
        case 0x040: r_bltcon0 = v; break;
        case 0x042: r_bltcon1 = v; break;
        case 0x054: r_bltdpt = (r_bltdpt & 0xFFFFu) | ((uint32_t)v << 16); break;
        case 0x056: r_bltdpt = (r_bltdpt & 0xFFFF0000u) | v; break;
        case 0x058: {
            const uint32_t h = v >> 6, w = v & 63u;
            if (blit_hits_vectors(h ? h : 1024u, w ? w : 64u))
                back_to_chip("a blit", r_bltdpt);
            break;
        }
        case 0x05C: r_bltsizv = v; break;
        case 0x05E: {
            const uint32_t h = r_bltsizv & 0x7FFFu, w = v & 0x7FFu;
            if (blit_hits_vectors(h ? h : 32768u, w ? w : 2048u))
                back_to_chip("a blit", r_bltdpt);
            break;
        }
        case 0x060: r_bltcmod = v; break;
        case 0x066: r_bltdmod = v; break;
        default: break;
        }
    }
}

int bm25_vbr_z3_write(uint32_t far, uint64_t value, int size)
{
    if (!g_on || far - BM25_VBR_M68K >= 0x1000u)
        return 0;
    const uint32_t off = far - BM25_VBR_M68K;
    if (size > 8 || off + (uint32_t)size > 0x1000u)
        return 0;                                               /* (no vector store is wider: upstream's answer) */
    for (int i = 0; i < size; i++) {
        const uint8_t b = (uint8_t)(value >> (8 * (size - 1 - i)));
        vbr_page[off + i] = b;
        if (off + i < 0x400u)
            ps_write_8(off + i, b);
    }
    __asm__ volatile("dmb ish" ::: "memory");
    g_mirror_chip++;
    return 1;
}

/* The guest's RESET (de25_seam.c): the next Kickstart starts from VBR 0, and the move is armed again. */
void bm25_vbr_reset(void)
{
    if (!g_on)
        return;
    if (__m68k_state && __m68k_state->VBR == BM25_VBR_M68K)
        __m68k_state->VBR = 0;
    g_bm25_vbr_moved = 0;
    g_armed = 1;
    r_bltcon0 = 0;
    r_dsklen_last = 0;
    kprintf("[DE25] VBR: reset -- %u move(s), %u back to chip, %u vector stores mirrored to chip, %u to the fast twin\n",
            g_moves, g_backs, g_mirror_chip, g_mirror_fast);
}
