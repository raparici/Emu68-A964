/*
    Copyright © 2026 Ruben Aparicio (@raparici)

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

/* DE25-Nano: the PowerPC side's Amiga bus accesses. */

#include <stdint.h>
#include "globals.h"
#include "devicetree.h"
#include "de25_ppcbus.h"
#include "de25_ppc.h"
#include "de25_ppcdiag.h"

#ifndef BM25_PPC
#define BM25_PPC 0
#endif

#if BM25_PPC

void kprintf(const char *fmt, ...);
void SYSHandler(uint32_t vector, uint64_t *ctx);

/* cpu3's counters (read with a debugger or a ring print; nothing on cpu2 reads them) */
struct bm25_ppcbus_stat {
    uint32_t reads, writes;         /* aborts served through SYSHandler */
    uint32_t simd;                  /* ... of them FP/SIMD loads whose v-register was copied into the frame */
    uint32_t refused;               /* data aborts the route refused (then the PPC stopped) */
    int last_reason;                /* the last refusal's BM25_PPCB_* */
    uint32_t logged;                /* 1 = the first served access was printed */
};
struct bm25_ppcbus_stat g_bm25_ppcbus;

static inline uint32_t a64_insn(uint64_t elr)
{
    uint32_t op = *(const volatile uint32_t *)(uintptr_t)elr;
#ifdef __AARCH64EB__
    op = __builtin_bswap32(op);             /* A64 instructions are little-endian in memory; this image is big-endian */
#endif
    return op;
}

/* 1 = VA is mapped for a read at EL1 (AT S1E1R), so the report can read it without a nested abort */
static int readable(uint64_t va)
{
    uint64_t par, daif;
    __asm__ volatile("mrs %0, DAIF; msr daifset, #3" : "=r"(daif) :: "memory");
    __asm__ volatile("at s1e1r, %1; isb; mrs %0, PAR_EL1" : "=r"(par) : "r"(va) : "memory");
    __asm__ volatile("msr DAIF, %0" :: "r"(daif) : "memory");
    return !(par & 1u);
}

#define QSAVE(n)    case n: __asm__ volatile("str q" #n ", [%0]" :: "r"(dst) : "memory"); break
void __attribute__((noinline)) bm25_ppcbus_q_to_frame(unsigned n, uint64_t *frame);
void __attribute__((noinline)) bm25_ppcbus_q_to_frame(unsigned n, uint64_t *frame)
{
    uint8_t *dst = (uint8_t *)frame + 160u + 16u * (n & 31u);
    switch (n & 31u) {
    QSAVE(0); QSAVE(1); QSAVE(2); QSAVE(3); QSAVE(4); QSAVE(5); QSAVE(6); QSAVE(7);
    QSAVE(8); QSAVE(9); QSAVE(10); QSAVE(11); QSAVE(12); QSAVE(13); QSAVE(14); QSAVE(15);
    QSAVE(16); QSAVE(17); QSAVE(18); QSAVE(19); QSAVE(20); QSAVE(21); QSAVE(22); QSAVE(23);
    QSAVE(24); QSAVE(25); QSAVE(26); QSAVE(27); QSAVE(28); QSAVE(29); QSAVE(30); QSAVE(31);
    }
}
#undef QSAVE

int bm25_ppc_bus_serve(uint64_t esr, uint64_t far, uint64_t elr, uint64_t *frame)
{
    struct bm25_ppcbus_stat *s = &g_bm25_ppcbus;
    if ((esr >> 26) != 0x25u)
        return 0;
    const uint32_t op = a64_insn(elr);
    const int route = bm25_ppcb_route(esr, far, op);
    if (route != BM25_PPCB_BUS) {
        s->refused++;
        s->last_reason = route;
        return 0;
    }
    const int write = (esr & (1u << 6)) != 0;
    if (!s->logged) {
        uint32_t pc;
        __asm__ volatile("mov %w0, w18" : "=r"(pc));
        s->logged = 1;
        kprintf("[DE25] PPC: first Amiga bus access from cpu3 served through SYSHandler and the seam (%s FAR %08x, "
                "A64 %08x, PPC PC window from %08x)\n", write ? "write" : "read", (uint32_t)far, op, pc);
    }
    SYSHandler(0x200u, frame);              /* upstream's path; it moves ELR past the instruction */
    if (write) {
        s->writes++;
    } else {
        s->reads++;
        if (bm25_ppcb_is_simd(op)) {        /* an lfs/lfd from chip RAM: the loaded v-register(s) into the frame */
            bm25_ppcbus_q_to_frame(op & 31u, frame);
            if (bm25_ppcb_is_pair(op))
                bm25_ppcbus_q_to_frame((op >> 10) & 31u, frame);
            s->simd++;
        }
    }
    return 1;
}

void bm25_ppc_fault_report(uint64_t esr, uint64_t far, uint64_t elr)
{
    uint32_t x18;
    __asm__ volatile("mov %w0, w18" : "=r"(x18));               /* fixed in this unit: the PPC's PC register */
    const uint64_t jit_size = (uint64_t)dt_get_property_value_u32(dt_find_node("/emu68"), "ppc-jit-size", 0, 0) << 20;
    const int in_jit = bm25_ppcb_in_jit(elr, (uint64_t)(uintptr_t)globals.ppc_jit_virt_base, jit_size);
    const int dabt = (esr >> 26) == 0x25u;
    const int elr_ok = readable(elr);
    const uint32_t op = elr_ok ? a64_insn(elr) : 0u;
    const char *why = !dabt ? "not a data abort" : elr_ok ? bm25_ppcb_reason[bm25_ppcb_route(esr, far, op)]
                                                          : "the faulting instruction is not readable";
    if (!in_jit || !elr_ok) {
        kprintf("[DE25] PPC: fault not served (%s); ELR is Emu68's own code, not translated PPC: the PPC instruction "
                "is unknown (the PPC's PC register x18 = %08x)\n", why, x18);
        const volatile uint8_t *ints = g_bm25_ppc.ints;
        if (!ints) {
            kprintf("[DE25] PPC: fault context: n/a (the PPC loop never polled)\n");
            return;
        }
#define PPCS32(o)   (*(const volatile uint32_t *)(const volatile void *)(ints + (o)))
        kprintf("[DE25] PPC: fault context (PPCState as last saved): PC %08x SRR0 %08x SRR1 %08x LR %08x CTR %08x "
                "MSR %08x BASE %08x\n", PPCS32(BM25_PPCS_PC), PPCS32(BM25_PPCS_SRR0), PPCS32(BM25_PPCS_SRR1),
                PPCS32(BM25_PPCS_LR), PPCS32(BM25_PPCS_CTR), PPCS32(BM25_PPCS_MSR), PPCS32(BM25_PPCS_BASEREG));
#undef PPCS32
        return;
    }
    uint32_t words[BM25_PPCB_WINDOW];
    unsigned n = 0;
    if (!(x18 & 3u))
        for (; n < BM25_PPCB_WINDOW; n++) {
            const uint64_t va = (uint64_t)x18 + 4u * n;
            if (((va & 0xfffu) == 0u || n == 0u) && !readable(va))
                break;
            words[n] = *(const volatile uint32_t *)(uintptr_t)va;   /* big-endian image: the PPC word as is */
        }
    const struct bm25_ppcb_pc p = bm25_ppcb_pick(words, n, x18, far, dabt && (esr & (1u << 6)), op);
    if (p.how == BM25_PPCB_PC_NONE)
        kprintf("[DE25] PPC: fault not served (%s); A64 %08x; PPC PC unknown, PPC insn unknown (no %s in the %u words "
                "from x18 = %08x)\n", why, op, (esr & (1u << 6)) ? "store" : "load", n, x18);
    else
        kprintf("[DE25] PPC: fault not served (%s); A64 %08x; PPC PC %08x insn %08x (%s, %u candidate(s) in the %u "
                "words from x18 = %08x)\n", why, op, p.pc, p.insn, bm25_ppcb_pc_how[p.how], p.cands, n, x18);
}

#endif /* BM25_PPC */
