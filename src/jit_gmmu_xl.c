/*
    Copyright © 2026 Ruben Aparicio (@raparici)

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

/* The guest MMU's translator side: one record per emitted m68k instruction for precise access faults, and the instruction fetch through the guest's tables. */

#include "Emu68_ARM_emit.h"
#include <stdint.h>
#include "support.h"
#include "M68k.h"
#include "RegisterAllocator.h"
#include "config.h"
#include "guest_mmu.h"

#ifdef EMU68_GUEST_MMU

#define GMMU_XL_MAX  (EMU68_M68K_INSN_DEPTH * 2)

#define GMMU_NEG_TOSUPER 0
#define GMMU_NEG_CHECK 0

static struct {
    uint32_t magic, n;
    struct gmmu_frec r[GMMU_XL_MAX];
} xl_tab;
uint32_t *g_gmmu_xl_base;           /* the code the live table describes                      */
uint32_t  g_gmmu_xl_max;            /* bytes from there that can hold it                       */
uint32_t  g_gmmu_unit_lo = 0xFFFFFFFFu, g_gmmu_unit_hi;  /* where tables were stored: the abort scan's bounds */
static int      xl_on;
static uint32_t xl_page_ok;         /* the last page this unit found mapped (+1), 0 = none     */
static uint32_t *xl_chk;            /* this unit's space check (two spaces), 0 = none          */
static int      xl_neutral;
uint32_t g_gmmu_n1[5];              /* neutral, space-bound, cut, last bound PC, last cut page  */

int gmmu_probe(uint32_t la);        /* src/armhf/guest_mmu.c: the guest's translation exists   */
int gmmu_page_same(uint32_t la);

const struct gmmu_ftab *gmmu_xl_live(void)
{
    return (const struct gmmu_ftab *)&xl_tab;
}

void gmmu_xl_begin(uint32_t *code_base, uint32_t max_bytes)
{
    g_gmmu_xl_base = code_base;
    g_gmmu_xl_max = max_bytes;
    xl_tab.magic = GMMU_FTAB_MAGIC;
    xl_tab.n = 0;
    xl_on = g_gmmu_active != 0;
    xl_page_ok = 0;
    xl_chk = 0;
    xl_neutral = 0;
}

int gmmu_xl_insn(uint16_t *pc, uint32_t arm_off, uint32_t insn_count)
{
    if (!xl_on)
        return GMMU_XL_GO;
    if (xl_tab.n >= GMMU_XL_MAX)
        return GMMU_XL_STOP;
    uint32_t la = (uint32_t)(uintptr_t)pc;
    int newpage = xl_page_ok != (la >> 12) + 1u;
    int ok = !newpage || gmmu_probe(la);
    if (xl_chk && ok && newpage) {
        if (xl_tab.n == 0) {
            if (gmmu_page_same(la)) {
                xl_neutral = 1;
                xl_chk[2] = b_cc(ARM_CC_AL, GMMU_XL_CHECK_WORDS - 2);         /* beq -> b: the prologue in either space */
                g_gmmu_n1[0]++;
            } else { g_gmmu_n1[1]++; g_gmmu_n1[3] = la; }
        } else if (xl_neutral && !gmmu_page_same(la)) {
            g_gmmu_n1[2]++; g_gmmu_n1[4] = la;
            return GMMU_XL_STOP;
        }
    } else if (xl_chk && !ok && xl_tab.n == 0) { g_gmmu_n1[1]++; g_gmmu_n1[3] = la; }
    if (ok) {
        if (xl_page_ok != (la >> 12) + 1u) gmmu_code_mark(la);
        xl_page_ok = (la >> 12) + 1u;
    }
    else if (insn_count) {
        g_gmmu_stat.xl_stops++;
        return GMMU_XL_STOP;
    }
    struct gmmu_frec *r = &xl_tab.r[xl_tab.n++];
    r->arm_off = arm_off;
    r->pc = la;
    RA_GmmuSnap(r);
    r->flags = ok ? 0u : GMMU_FREC_IFETCH;
    return ok ? GMMU_XL_GO : GMMU_XL_IFAULT;
}

uint32_t *gmmu_xl_emit_ifetch(uint32_t *ptr, uint16_t *pc)
{
    uint32_t la = (uint32_t)(uintptr_t)pc;
    uint8_t a = RA_AllocARMRegister(&ptr);
    *ptr++ = movw_immed_u16(a, la & 0xffffu);
    *ptr++ = movt_immed_u16(a, la >> 16);
    *ptr++ = ldrh_offset(a, a, 0);
    *ptr++ = ldr_offset(REG_CTX, a, __builtin_offsetof(struct M68KState, CACR_REQ));
    *ptr++ = _orr_val(a, a, GMMU_REQ_REFETCH);
    *ptr++ = str_offset(REG_CTX, a, __builtin_offsetof(struct M68KState, CACR_REQ));
    RA_FreeARMRegister(&ptr, a);
    *ptr++ = 0;
    *ptr++ = 0;
    *ptr++ = INSN_TO_LE(0xfffffffe);
    *ptr++ = INSN_TO_LE(0xffffffff);
    return ptr;
}

uint32_t gmmu_xl_size(void)
{
    if (!xl_on || xl_tab.n == 0)
        return 0;
    return 8u + xl_tab.n * (uint32_t)sizeof(struct gmmu_frec);
}

void *gmmu_xl_store(void *dst, void *unit)
{
    uint32_t bytes = gmmu_xl_size();
    if (!bytes)
        return (void *)0;
    const uint32_t *s = (const uint32_t *)&xl_tab;
    uint32_t *d = (uint32_t *)dst;
    for (uint32_t i = 0; i < bytes / 4u; i++)
        d[i] = s[i];
    /* the abort handler's backward scan for a unit header never leaves [lo, hi): all of it is the JIT pool */
    if ((uint32_t)(uintptr_t)unit < g_gmmu_unit_lo) g_gmmu_unit_lo = (uint32_t)(uintptr_t)unit;
    if ((uint32_t)(uintptr_t)dst + bytes > g_gmmu_unit_hi) g_gmmu_unit_hi = (uint32_t)(uintptr_t)dst + bytes;
    return dst;
}

#define MCR_CTXIDR(rt) INSN_TO_LE(0xEE0D0F30u | ((uint32_t)(rt) << 12))   /* mcr p15, 0, rt, c13, c0, 1 */
#define MCR_TTBR0(rt)  INSN_TO_LE(0xEE020F10u | ((uint32_t)(rt) << 12))   /* mcr p15, 0, rt, c2, c0, 0  */
#define ISB_SY         INSN_TO_LE(0xF57FF06Fu)

uint32_t *gmmu_xl_emit_check(uint32_t *ptr)
{
    uint32_t asid = gmmu_xl_space();
    if (!asid || GMMU_NEG_CHECK)
        return ptr;
    xl_chk = ptr;
    *ptr++ = INSN_TO_LE(GMMU_XL_CHECK0);                                       /* mrc p15,0,ip,c13,c0,1     */
    *ptr++ = INSN_TO_LE(0xE35C0000u | asid);                                   /* cmp ip, #asid             */
    *ptr++ = b_cc(ARM_CC_EQ, GMMU_XL_CHECK_WORDS - 2);                         /* beq the prologue          */
    *ptr++ = ldr_offset(REG_CTX, 12, __builtin_offsetof(struct M68KState, CACR_REQ));
    *ptr++ = _orr_val(12, 12, GMMU_REQ_SPACE);
    *ptr++ = str_offset(REG_CTX, 12, __builtin_offsetof(struct M68KState, CACR_REQ));
    *ptr++ = bx_lr();                                                          /* not run: PC unchanged     */
    return ptr;
}

static uint32_t *emit_switch(uint32_t *ptr, uint8_t i, uint8_t t1, uint8_t t2)
{
    uint32_t a = (uint32_t)(uintptr_t)&g_gmmu_sw[0];
    *ptr++ = movw_immed_u16(t1, a & 0xffffu);
    *ptr++ = movt_immed_u16(t1, a >> 16);
    *ptr++ = add_reg(t1, t1, i, LSL, 3);
    *ptr++ = ldr_offset(t1, t2, 0);                  /* ttbr */
    *ptr++ = ldr_offset(t1, t1, 4);                  /* asid */
    *ptr++ = mov_immed_u8(i, 0);
    *ptr++ = MCR_CTXIDR(i);                          /* the reserved ASID between the two writes */
    *ptr++ = ISB_SY;
    *ptr++ = MCR_TTBR0(t2);
    *ptr++ = ISB_SY;
    *ptr++ = MCR_CTXIDR(t1);
    *ptr++ = ISB_SY;
    return ptr;
}

uint32_t *gmmu_xl_emit_to_super(uint32_t *ptr)
{
    if ((gmmu_xl_space() != GMMU_ASID_U && !xl_neutral) || GMMU_NEG_TOSUPER)
        return ptr;
    uint8_t i = RA_AllocARMRegister(&ptr), t1 = RA_AllocARMRegister(&ptr), t2 = RA_AllocARMRegister(&ptr);
    *ptr++ = mov_immed_u8(i, 0);
    ptr = emit_switch(ptr, i, t1, t2);
    RA_FreeARMRegister(&ptr, t2); RA_FreeARMRegister(&ptr, t1); RA_FreeARMRegister(&ptr, i);
    return ptr;
}

uint32_t *gmmu_xl_emit_moves(uint32_t *ptr, int dfc, int back)
{
    if (gmmu_xl_space() != GMMU_ASID_S && !xl_neutral)   /* (privileged: a neutral unit reaches it only in S) */
        return ptr;
    uint8_t i = RA_AllocARMRegister(&ptr), t1 = RA_AllocARMRegister(&ptr), t2 = RA_AllocARMRegister(&ptr);
    if (back)
        *ptr++ = mov_immed_u8(i, 0);
    else {
        *ptr++ = ldrb_offset(REG_CTX, i, dfc ? __builtin_offsetof(struct M68KState, DFC) : __builtin_offsetof(struct M68KState, SFC));
        *ptr++ = ubfx(i, i, 2, 1);                   /* FC2: 1 = supervisor */
        *ptr++ = INSN_TO_LE(0xE2200001u | ((uint32_t)i << 16) | ((uint32_t)i << 12));   /* eor i, i, #1: index 0 supervisor, 1 user */
    }
    ptr = emit_switch(ptr, i, t1, t2);
    RA_FreeARMRegister(&ptr, t2); RA_FreeARMRegister(&ptr, t1); RA_FreeARMRegister(&ptr, i);
    return ptr;
}

#endif /* EMU68_GUEST_MMU */
