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
#include "EmuFeatures.h"
#include "OMMX.h"

#ifdef EMU68_GUEST_MMU

#define GMMU_XL_MAX  (EMU68_M68K_INSN_DEPTH * 2)

#define GMMU_LATE    __attribute__((section(".gmmu_late_text"), noinline))
#define GMMU_LATE_RO __attribute__((section(".gmmu_late_rodata")))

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
static uint32_t xl_fetch;
static uint32_t xl_sc[2];

int gmmu_probe(uint32_t la);        /* src/armhf/guest_mmu.c: the guest's translation exists   */
int gmmu_page_same(uint32_t la);
int gmmu_xl_tail(uint16_t *pc, uint32_t insn_count);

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
    xl_sc[0] = xl_sc[1] = xl_fetch = 0;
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
            }
        } else if (xl_neutral && !gmmu_page_same(la)) {
            return GMMU_XL_STOP;
        }
    }
    if (ok) {
        if (xl_page_ok != (la >> 12) + 1u) gmmu_code_mark(la);
        xl_page_ok = (la >> 12) + 1u;
    }
    else if (insn_count) {
        return GMMU_XL_STOP;
    }
    if (ok && (la & 0xFFFu) > 0x1000u - 32u) {
        int t = gmmu_xl_tail(pc, insn_count);
        if (t == GMMU_XL_STOP)
            return t;
        if (t)
            ok = 0;
    }
    if (ok && insn_count && RA_IsCCModified()) {
        uint32_t op = BE16(pc[0]), m = (op >> 3) & 7u;
        if ((op & 0xB1F8u) == 0x8108u                                               /* ABCD/SBCD -(An),-(An) */
            || ((op & 0xB138u) == 0x9108u && (op & 0xC0u) != 0xC0u)                 /* ADDX/SUBX -(An),-(An) */
            || ((op & 0xFF00u) == 0x4000u && (op & 0xC0u) != 0xC0u && m >= 2u)      /* NEGX <mem>            */
            || ((op & 0xFFC0u) == 0x4800u && m >= 2u)                               /* NBCD <mem>            */
            || (op & 0xFEC0u) == 0xE4C0u) {                                         /* ROXL/ROXR <mem>       */
            return GMMU_XL_STOP;
        }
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
    if (xl_fetch - la < 22u) la = xl_fetch;
    xl_fetch = 0;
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
    if (!asid)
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
    if ((gmmu_xl_space() != GMMU_ASID_U && !xl_neutral))
        return ptr;
    uint8_t i = RA_AllocARMRegister(&ptr), t1 = RA_AllocARMRegister(&ptr), t2 = RA_AllocARMRegister(&ptr);
    *ptr++ = mov_immed_u8(i, 0);
    ptr = emit_switch(ptr, i, t1, t2);
    RA_FreeARMRegister(&ptr, t2); RA_FreeARMRegister(&ptr, t1); RA_FreeARMRegister(&ptr, i);
    return ptr;
}

uint32_t *gmmu_xl_emit_moves(uint32_t *ptr, int dfc, int back)
{
    if (!back && xl_on && xl_tab.n)
        xl_tab.r[xl_tab.n - 1u].flags |= GMMU_FREC_MOVES;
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

GMMU_LATE int gmmu_xl_tail(uint16_t *pc, uint32_t insn_count)
{
    uint32_t la = (uint32_t)(uintptr_t)pc, left = 0x1000u - (la & 0xFFFu), nx = la + left;
    if (gmmu_probe(nx)) {
        gmmu_code_mark(nx);
        xl_sc[0] = (nx >> 12) + 1u;
        return GMMU_XL_GO;
    }
    {
        extern uint16_t *m68k_high;
        if ((uintptr_t)m68k_high > nx && (uintptr_t)m68k_high <= (uintptr_t)(pc + 16))
            m68k_high = (uint16_t *)(uintptr_t)nx;
    }
    if (left >= 22u)                                                    /* (the last 32 bytes, not the last 22) */
        return GMMU_XL_GO;
    uint16_t buf[11];
    for (uint32_t i = 0; i < 11u; i++)
        buf[i] = 2u * i < left ? pc[i] : 0xFFFFu;
    int n = M68K_GetINSNLength(buf);
    if (n < 1 || n > 11)
        n = 11;
    if (2u * (uint32_t)n <= left)
        return GMMU_XL_GO;
    if (insn_count) {
        return GMMU_XL_STOP;
    }
    xl_fetch = nx;
    return GMMU_XL_IFAULT;
}
#ifdef GMMU_ROOM
GMMU_ROOM(gmmu_room_tail, 5, section(".gmmu_late_text"))
#endif

uint8_t __real_M68K_GetSRMask(uint16_t *insn_stream);

GMMU_LATE static int sc_page(uint32_t a)
{
    uint32_t p = (a >> 12) + 1u;
    if (p == xl_page_ok || p == xl_sc[0] || p == xl_sc[1])
        return 1;
    if (!gmmu_probe(a))
        return 0;
    gmmu_code_mark(a);
    xl_sc[1] = xl_sc[0];
    xl_sc[0] = p;
    return 1;
}
/* the instruction at s can be read: its page, and the next one when it may run onto it */
static inline __attribute__((always_inline)) int sc_ok(const uint16_t *s)
{
    uint32_t a = (uint32_t)(uintptr_t)s;
    return sc_page(a) && ((a & 0xFFFu) <= 0x1000u - 22u || sc_page((a | 0xFFFu) + 1u));
}

GMMU_LATE static uint32_t sc_def(uint16_t opcode) { (void)opcode; return (SR_CCR << 16) | SR_CCR; }
static uint32_t (*const sc_check[16])(uint16_t) GMMU_LATE_RO = {
    GetSR_Line0, GetSR_Line1, GetSR_Line2, GetSR_Line3, GetSR_Line4, GetSR_Line5, GetSR_Line6, GetSR_Line7,
    GetSR_Line8, GetSR_Line9, sc_def, GetSR_LineB, GetSR_LineC, GetSR_LineD, GetSR_LineE, sc_def
};
/* M68k_SR.c SR_FlagsAt, the same tests */
static inline __attribute__((always_inline)) uint32_t sc_flags(uint16_t opcode, uint16_t *stream)
{
#ifdef EMU68_A3D
    if (opcode == OMMX_ONCALL_W1 && BE16(stream[1]) == OMMX_ONCALL_W2 && EnableOMMX && g_oncall_on)
        return (uint32_t)SR_CCR << 16;
#endif
    if ((opcode & 0xfc00) == 0xfc00 && EnableOMMX && OMMX_IsImplemented(opcode, BE16(stream[1])))
        return 0;
    return sc_check[opcode >> 12](opcode);
}

GMMU_LATE uint8_t __wrap_M68K_GetSRMask(uint16_t *insn_stream)
{
    const int on = xl_on && g_gmmu_active;
    if (!on)
        return __real_M68K_GetSRMask(insn_stream);
    if (!sc_page((uint32_t)(uintptr_t)insn_stream))       /* (its own words: the translator read them already) */
        return SR_CCR;
    uint16_t opcode = BE16(*insn_stream);
    int scan_depth = 0;
    int max_scan_depth = (int)Options.M68K_CCR_SCAN_DEPTH;
    uint8_t mask, needed = 0, tmp_sets, tmp_needs;
#if EMU68_CCR_BREAK_AT_UNIT_END
    {
        extern uint32_t insn_count;
        uint32_t remaining = Options.M68K_TRANSLATION_DEPTH - insn_count - 1u;
        if (remaining > (uint32_t)EMU68_M68K_INSN_DEPTH) remaining = 0u;
        if ((uint32_t)max_scan_depth > remaining) {
            max_scan_depth = (int)remaining;
        }
    }
#endif
    uint32_t flags = sc_flags(opcode, insn_stream);
    mask = flags & 0x1f;
    tmp_sets = flags & 0x1f;
    tmp_needs = (flags >> 16) & 0x1f;
    (void)tmp_sets; (void)tmp_needs;

    while (mask != 0 && scan_depth < max_scan_depth)
    {
        scan_depth++;
        if (M68K_IsBranch(insn_stream))
        {
            if ((opcode & 0xfe00) == 0x6000)                        /* BRA/BSR: follow */
            {
                int32_t branch_offset = (int8_t)(opcode & 0xff);
                if ((opcode & 0xff) == 0) {
                    branch_offset = (int16_t)BE16(insn_stream[1]);
                } else if ((opcode & 0xff) == 0xff) {
                    uint16_t lo16, hi16;
                    hi16 = BE16(insn_stream[1]);
                    lo16 = BE16(insn_stream[2]);
                    branch_offset = lo16 | (hi16 << 16);
                }
                insn_stream = insn_stream + 1 + (branch_offset >> 1);
            }
            else if ((opcode & 0xffbe) == 0x4eb8)                   /* JMP/JSR abs: follow */
            {
                if (opcode & 1) {
                    uint16_t lo16, hi16;
                    hi16 = BE16(insn_stream[1]);
                    lo16 = BE16(insn_stream[2]);
                    insn_stream = (uint16_t*)(uintptr_t)(lo16 | (hi16 << 16));
                } else {
                    insn_stream = (uint16_t*)(uintptr_t)((uint32_t)BE16(insn_stream[1]));
                }
            }
            else if ((opcode & 0xf000) == 0x6000)                   /* Bcc: both paths */
            {
                int32_t branch_offset = (int8_t)(opcode & 0xff);
                uint16_t *insn_stream_2 = insn_stream + 1;
                needed |= mask & (sc_check[opcode >> 12](opcode) >> 16);
                if ((opcode & 0xff) == 0) {
                    branch_offset = (int16_t)BE16(insn_stream[1]);
                    insn_stream_2++;
                } else if ((opcode & 0xff) == 0xff) {
                    uint16_t lo16, hi16;
                    hi16 = BE16(insn_stream[1]);
                    lo16 = BE16(insn_stream[2]);
                    branch_offset = lo16 | (hi16 << 16);
                    insn_stream_2+=2;
                }
                insn_stream = insn_stream + 1 + (branch_offset >> 1);

                uint8_t mask1 = mask, mask2 = mask, needed1 = needed, needed2 = needed;
                int scan_depth_tmp = scan_depth;
                while (mask1 && scan_depth < max_scan_depth)
                {
                    scan_depth++;
                    if (!sc_ok(insn_stream)) { needed1 |= mask1; break; }
                    if (M68K_IsBranch(insn_stream))
                        break;
                    opcode = BE16(*insn_stream);
                    uint32_t f1 = sc_flags(opcode, insn_stream);
                    tmp_sets = f1 & 0x1f;
                    tmp_needs = (f1 >> 16) & 0x1f;
                    if (mask1 & tmp_needs)
                        needed1 |= (mask1 & tmp_needs);
                    mask1 = mask1 & ~tmp_sets;
                    if ((mask1 & tmp_needs) == mask1)
                        break;
                    insn_stream += M68K_GetINSNLength(insn_stream);
                }
                scan_depth = scan_depth_tmp;
                while (mask2 && scan_depth < max_scan_depth)
                {
                    scan_depth++;
                    if (!sc_ok(insn_stream_2)) { needed2 |= mask2; break; }
                    if (M68K_IsBranch(insn_stream_2))
                        break;
                    opcode = BE16(*insn_stream_2);
                    uint32_t f2 = sc_flags(opcode, insn_stream_2);
                    tmp_sets = f2 & 0x1f;
                    tmp_needs = (f2 >> 16) & 0x1f;
                    if (mask2 & tmp_needs)
                        needed2 |= (mask2 & tmp_needs);
                    mask2 = mask2 & ~tmp_sets;
                    if ((mask2 & tmp_needs) == mask2)
                        break;
                    insn_stream_2 += M68K_GetINSNLength(insn_stream_2);
                }
                return mask1 | needed1 | mask2 | needed2;
            }
            else
                break;
        }
        else
        {
            insn_stream += M68K_GetINSNLength(insn_stream);
        }
        if (!sc_ok(insn_stream)) { needed |= mask; break; }
        opcode = BE16(*insn_stream);
        flags = sc_flags(opcode, insn_stream);
        tmp_sets = flags & 0x1f;
        tmp_needs = (flags >> 16) & 0x1f;
        if (mask & tmp_needs)
            needed |= (mask & tmp_needs);
        mask = mask & ~tmp_sets;
        if ((mask & tmp_needs) == mask)
            break;
    }
    return mask | needed;
}

#endif /* EMU68_GUEST_MMU */
