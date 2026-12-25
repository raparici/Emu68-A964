/*
    Copyright © 2026 Ruben Aparicio (@raparici)

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

/* DE25-Nano: the cache of computed jump targets for the 68k JIT (RTS, JMP / JSR through a register). */

#ifndef DE25_ITC_H
#define DE25_ITC_H
#include <stdint.h>

#define BM25_ITC_BITS           9u
#define BM25_ITC_ENTRIES        (1u << BM25_ITC_BITS)   /* 512 x 32 bytes = 16 KB */
#define BM25_ITC_EPOCH_NONE     0x8000000000000000ULL   /* CHAIN_EPOCH_NONE's value: never reached by JIT_EPOCH */
#define BM25_ITC_PC_NONE        0xffffffffu             /* odd: never a PC the dispatcher runs a unit for */

#define BM25_ITC_OFF_ARM        0u
#define BM25_ITC_OFF_EPOCH      8u
#define BM25_ITC_OFF_PC         16u
#define BM25_ITC_SHIFT          5u

struct bm25_itc_entry
{
    uint64_t ie_ARMEntry;                   /* the unit's ARM entry (mt_ARMEntryPoint, the executable alias) */
    uint64_t ie_Epoch;                      /* JIT_EPOCH read before the lookup that found the unit */
    uint32_t ie_M68kPC;                     /* the m68k PC the unit was found for */
    uint32_t ie_Pad[3];
} __attribute__((aligned(32)));

_Static_assert(sizeof(struct bm25_itc_entry) == (1u << BM25_ITC_SHIFT), "an ITC entry is 32 bytes");
_Static_assert(__builtin_offsetof(struct bm25_itc_entry, ie_ARMEntry) == BM25_ITC_OFF_ARM, "ITC entry layout");
_Static_assert(__builtin_offsetof(struct bm25_itc_entry, ie_Epoch) == BM25_ITC_OFF_EPOCH, "ITC entry layout");
_Static_assert(__builtin_offsetof(struct bm25_itc_entry, ie_M68kPC) == BM25_ITC_OFF_PC, "ITC entry layout");

/* the entry of pc: eor w2, w18, w18, lsr #9 ; ubfx w2, w2, #1, #9 */
static inline uint32_t bm25_itc_index(uint32_t pc)
{
    return ((pc ^ (pc >> 9)) >> 1) & (BM25_ITC_ENTRIES - 1u);
}

/* every entry invalid: an epoch JIT_EPOCH never reaches, a PC never dispatched */
static inline void bm25_itc_init(struct bm25_itc_entry *t)
{
    for (uint32_t i = 0; i < BM25_ITC_ENTRIES; i++) {
        t[i].ie_ARMEntry = 0;
        t[i].ie_Epoch = BM25_ITC_EPOCH_NONE;
        t[i].ie_M68kPC = BM25_ITC_PC_NONE;
        t[i].ie_Pad[0] = t[i].ie_Pad[1] = t[i].ie_Pad[2] = 0;
    }
}

static inline void bm25_itc_fill(struct bm25_itc_entry *t, uint32_t pc, uint64_t arm_entry, uint64_t epoch)
{
    struct bm25_itc_entry *e = &t[bm25_itc_index(pc)];
    e->ie_ARMEntry = arm_entry;
    e->ie_Epoch = epoch;
    e->ie_M68kPC = pc;
}

static inline int bm25_itc_hit(const struct bm25_itc_entry *t, uint32_t pc, uint64_t x12, uint64_t jit_epoch,
                               uint64_t int64)
{
    const struct bm25_itc_entry *e = &t[bm25_itc_index(pc)];
    if (x12 == 0)
        return 0;
    return e->ie_M68kPC == pc && int64 == 0 && e->ie_Epoch == jit_epoch;
}

#ifdef _A64_H
#define BM25_ITC_PROBE_WORDS    16u
static inline unsigned bm25_itc_probe_words(uint32_t *w, uint32_t off_itc, uint32_t off_epoch, uint32_t off_int64)
{
    unsigned n = 0;
    w[n++] = cbz_64(12, 15);
    w[n++] = mov_simd_to_reg(0, CTX_POINTER);
    w[n++] = ldr64_offset(0, 1, off_itc);
    w[n++] = eor_reg(2, REG_PC, REG_PC, LSR, 9);
    w[n++] = ubfx(2, 2, 1, BM25_ITC_BITS);
    w[n++] = add64_reg(1, 1, 2, LSL, BM25_ITC_SHIFT);
    w[n++] = ldr64_offset(0, 2, off_epoch);
    w[n++] = ldr64_offset(0, 3, off_int64);
    w[n++] = ldr_offset(1, 0, BM25_ITC_OFF_PC);
    w[n++] = cmp_reg(0, REG_PC, LSL, 0);
    w[n++] = ccmp64_reg(3, 31, 0, A64_CC_EQ);
    w[n++] = ldp64(1, 0, 3, BM25_ITC_OFF_ARM);
    w[n++] = ccmp64_reg(3, 2, 0, A64_CC_EQ);
    w[n++] = b_cc(A64_CC_NE, 2);
    w[n++] = br(0);
    w[n++] = bx_lr();
    return n;
}
#endif /* _A64_H */

#endif /* DE25_ITC_H */
