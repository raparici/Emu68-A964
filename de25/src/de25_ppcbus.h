/*
    Copyright © 2026 Ruben Aparicio (@raparici)

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

/* DE25-Nano: which PowerPC accesses go to the Amiga bus. */

#ifndef DE25_PPCBUS_H
#define DE25_PPCBUS_H
#include <stdint.h>

static const uint32_t bm25_ppcb_sys_rd[][2] = {
    {0xfee00c00u, 0xbc400000u}, {0xff400000u, 0xbd400000u}, {0xfee00c00u, 0xbc400400u}, {0xfee00c00u, 0xbc400c00u},
    {0xfee00c00u, 0xfc400000u}, {0xff400000u, 0xfd400000u}, {0xfee00c00u, 0xfc600800u}, {0xfee00c00u, 0xfc400400u},
    {0xfee00c00u, 0xfc400c00u}, {0x7fc00000u, 0x29400000u}, {0x7ec00000u, 0x28c00000u}, {0xffc00000u, 0x69400000u},
    {0xffc00000u, 0x68c00000u}, {0xffc00000u, 0x69c00000u}, {0xbf000000u, 0x18000000u}, {0xff000000u, 0x98000000u},
    {0x3fe00c00u, 0x38600800u}, {0x3fff7c00u, 0x085f7c00u}, {0x3fc00000u, 0x39400000u}, {0x3fe00c00u, 0x38400000u},
    {0x3fe00400u, 0x38400400u}, {0x3fa00c00u, 0x38a00800u}, {0x3f800000u, 0x39800000u}, {0x3fa00c00u, 0x38800000u},
    {0x3fa00400u, 0x38800400u},
};
static const uint32_t bm25_ppcb_sys_wr[][2] = {
    {0xffffffe0u, 0xd50b7e20u}, {0xbfe00c00u, 0xbc000000u}, {0xbfe00400u, 0xbc000400u}, {0xbfc00000u, 0xbd000000u},
    {0xbfe04c00u, 0xbc204800u}, {0x3fe00c00u, 0x38000000u}, {0x3fe00400u, 0x38000400u}, {0x3fc00000u, 0x39000000u},
    {0x3fe00c00u, 0x38200800u}, {0x3fe07c00u, 0x08007c00u}, {0x7fc00000u, 0x29000000u}, {0x7fc00000u, 0x28800000u},
    {0x7fc00000u, 0x29800000u},
};
#define BM25_PPCB_N(t)  (sizeof(t) / sizeof((t)[0]))

/* 1 = SYSHandler decodes this instruction for an abort of this direction */
static inline int bm25_ppcb_sys_decodes(uint32_t op, int write)
{
    if (write) {
        for (unsigned i = 0; i < BM25_PPCB_N(bm25_ppcb_sys_wr); i++)
            if ((op & bm25_ppcb_sys_wr[i][0]) == bm25_ppcb_sys_wr[i][1])
                return 1;
    } else {
        for (unsigned i = 0; i < BM25_PPCB_N(bm25_ppcb_sys_rd); i++)
            if ((op & bm25_ppcb_sys_rd[i][0]) == bm25_ppcb_sys_rd[i][1])
                return 1;
    }
    return 0;
}

/* the bytes a load/store instruction moves (a pair: both), 0 = not a load/store of these classes */
static inline unsigned bm25_ppcb_ls_size(uint32_t op)
{
    if ((op & 0x3f000000u) == 0x08000000u)              /* load/store exclusive: bits 29-24 = 001000 */
        return 1u << (op >> 30);
    if ((op & 0x3a000000u) == 0x28000000u) {            /* load/store pair: bits 29-27 = 101 */
        const unsigned opc = op >> 30;
        return (op & (1u << 26)) ? 2u * (4u << opc) : 2u * (4u << (opc >> 1));
    }
    if ((op & 0x3a000000u) == 0x38000000u) {            /* load/store register: bits 29-27 = 111 */
        const unsigned size = op >> 30;
        if ((op & (1u << 26)) && size == 0u && (op & (1u << 23)))
            return 16u;                                 /* Q */
        return 1u << size;
    }
    return 0u;
}

/* 1 = an FP/SIMD load/store (the V bit): SYSHandler writes a loaded value into the live v-register */
static inline int bm25_ppcb_is_simd(uint32_t op)
{
    return bm25_ppcb_ls_size(op) != 0u && (op & 0x3f000000u) != 0x08000000u && (op & (1u << 26)) != 0u;
}

/* 1 = a pair (the second register in bits 14-10) */
static inline int bm25_ppcb_is_pair(uint32_t op)
{
    return (op & 0x3a000000u) == 0x28000000u;
}

/* the immediate offset of an unsigned-offset or unscaled load/store, in bytes: 1 = *imm valid */
static inline int bm25_ppcb_a64_imm(uint32_t op, int32_t *imm)
{
    if ((op & 0x3b000000u) == 0x39000000u) {            /* LDR/STR (immediate, unsigned offset), GPR or SIMD */
        unsigned scale = op >> 30;
        if ((op & (1u << 26)) && scale == 0u && (op & (1u << 23)))
            scale = 4u;
        *imm = (int32_t)(((op >> 10) & 0xfffu) << scale);
        return 1;
    }
    if ((op & 0x3b200c00u) == 0x38000000u) {            /* LDUR/STUR (unscaled immediate) */
        *imm = ((int32_t)(op << 11)) >> 23;             /* imm9, bits 20-12, sign-extended */
        return 1;
    }
    return 0;
}

enum {
    BM25_PPCB_BUS = 0,          /* served: SYSHandler, the seam (or a debug port, de25_ppcabort.h) */
    BM25_PPCB_NOT_DABT,         /* not a data abort from the same EL */
    BM25_PPCB_NOT_XLAT,         /* not a translation fault (permission, alignment, external ...) */
    BM25_PPCB_FNV,              /* FAR not valid */
    BM25_PPCB_HIGH,             /* at or above 16 MB: the Zorro III boards are cpu2's */
    BM25_PPCB_BOARD,            /* a board model's page below 16 MB (Share, autoconfig, Z2 I/O): cpu2's */
    BM25_PPCB_INTREG,           /* a write that touches INTENA / INTREQ: cpu2's interrupt state */
    BM25_PPCB_OPCODE,           /* an instruction SYSHandler does not decode (dc zva, ...) */
    BM25_PPCB_NREASON
};

static const char *const bm25_ppcb_reason[BM25_PPCB_NREASON] = {
    "served", "not a data abort", "not a translation fault", "FAR not valid",
    "Zorro III space (cpu2's boards)", "a board page (Share / autoconfig / Z2 I/O, cpu2's)",
    "a write to INTENA/INTREQ (cpu2's interrupt state)", "an instruction SYSHandler does not decode",
};

static inline int bm25_ppcb_route(uint64_t esr, uint64_t far, uint32_t op)
{
    if ((esr >> 26) != 0x25u)
        return BM25_PPCB_NOT_DABT;
    if (esr & (1u << 10))
        return BM25_PPCB_FNV;
    if ((esr & 0x3cu) != 0x04u)                         /* DFSC 0b0001LL: translation fault, level LL */
        return BM25_PPCB_NOT_XLAT;
    if (far >= 0x01000000u)
        return BM25_PPCB_HIGH;
    const int write = (esr & (1u << 6)) != 0;
    if (far - 0x00DD4000u < 0x1000u || far - 0x00E80000u < 0x80000u)
        return BM25_PPCB_BOARD;
    if (write) {
        unsigned n = bm25_ppcb_ls_size(op);
        if (n == 0u)
            n = 16u;
        if (far <= 0x00DFF09Du && far + n > 0x00DFF09Au)
            return BM25_PPCB_INTREG;
    }
    if (!bm25_ppcb_sys_decodes(op, write))
        return BM25_PPCB_OPCODE;
    return BM25_PPCB_BUS;
}

/* a PPC memory access: 1 load, 2 store, 0 none; *dform = 1 with *ra / *d for a D-form one */
static inline int bm25_ppcb_ppc_mem(uint32_t w, int *dform, unsigned *ra, int32_t *d)
{
    const unsigned po = w >> 26;
    *ra = (w >> 16) & 31u;
    *d = (int16_t)(w & 0xffffu);
    *dform = 0;
    if (po >= 32u && po <= 55u) {
        *dform = 1;
        switch (po) {
        case 32: case 33: case 34: case 35: case 40: case 41: case 42: case 43: case 46:   /* lwz.. lha(u), lmw */
        case 48: case 49: case 50: case 51:
            return 1;
        default:
            return 2;
        }
    }
    if (po == 31u) {
        switch ((w >> 1) & 0x3ffu) {
        case 20: case 23: case 55: case 87: case 119: case 279: case 311: case 343: case 375: case 533: case 534:
        case 535: case 567: case 597: case 599: case 631: case 790:
            return 1;
        case 150: case 151: case 183: case 215: case 247: case 407: case 439: case 661: case 662: case 663:
        case 695: case 725: case 727: case 759: case 918: case 983: case 1014:
            return 2;
        default:
            return 0;
        }
    }
    return 0;
}

enum { BM25_PPCB_PC_NONE = 0, BM25_PPCB_PC_EXACT, BM25_PPCB_PC_IMM, BM25_PPCB_PC_FIRST };
static const char *const bm25_ppcb_pc_how[4] = { "unknown", "exact", "displacement match", "first candidate" };

#define BM25_PPCB_WINDOW    32u     /* words after x18: the JIT flushes its PC offset before it passes 120 bytes */

struct bm25_ppcb_pc {
    int how;                        /* BM25_PPCB_PC_* */
    uint32_t pc, insn;              /* valid unless how == NONE */
    unsigned cands;                 /* accesses of the abort's direction in the window */
};

static inline struct bm25_ppcb_pc bm25_ppcb_pick(const uint32_t *words, unsigned n, uint32_t pc0, uint64_t far,
                                                 int write, uint32_t a64_op)
{
    struct bm25_ppcb_pc r = { BM25_PPCB_PC_NONE, 0u, 0u, 0u };
    int32_t imm = 0;
    const int have_imm = bm25_ppcb_a64_imm(a64_op, &imm);
    int first = -1, byimm = -1, exact = -1;
    for (unsigned k = 0; k < n && k < BM25_PPCB_WINDOW; k++) {
        int dform;
        unsigned ra;
        int32_t d;
        const int dir = bm25_ppcb_ppc_mem(words[k], &dform, &ra, &d);
        if (dir != (write ? 2 : 1))
            continue;
        r.cands++;
        if (first < 0)
            first = (int)k;
        if (dform && ra == 0u && (int64_t)d == (int64_t)far && exact < 0)
            exact = (int)k;
        if (dform && ra != 0u && have_imm && d == imm && byimm < 0)
            byimm = (int)k;
    }
    const int k = exact >= 0 ? exact : byimm >= 0 ? byimm : first;
    if (k < 0)
        return r;
    r.how = exact >= 0 ? BM25_PPCB_PC_EXACT : byimm >= 0 ? BM25_PPCB_PC_IMM : BM25_PPCB_PC_FIRST;
    r.pc = pc0 + 4u * (uint32_t)k;
    r.insn = words[k];
    return r;
}

static inline int bm25_ppcb_in_jit(uint64_t elr, uint64_t ppc_jit_rw_base, uint64_t size)
{
    const uint64_t x = ppc_jit_rw_base | 0x0000001000000000ull;
    return ppc_jit_rw_base != 0u && elr - x < size;
}

int bm25_ppc_bus_serve(uint64_t esr, uint64_t far, uint64_t elr, uint64_t *frame);
void bm25_ppc_fault_report(uint64_t esr, uint64_t far, uint64_t elr);

#endif
