/*
    Copyright © 2026 Ruben Aparicio (@raparici)

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

/* OMMX2 on AArch64: the vector op emitter. */

#include <stdint.h>
#include "support.h"
#include "M68k.h"
#include "RegisterAllocator.h"
#include "A64.h"
#include "cache.h"
#include "OMMX2.h"
#include "ommx2_emit.h"
#include "bm25_a64simd.h"

const uint8_t ommx2_vhost[16] = { 16, 17, 18, 22, 23, 24, 25, 26, 27, 28, 29, 31,
                                  OMMX2_NO_HOST, OMMX2_NO_HOST, OMMX2_NO_HOST, OMMX2_NO_HOST };
uint8_t ommx2_vfile[16][16] __attribute__((aligned(16)));
uint32_t ommx2_touched;

static uint16_t rd_code(const uint16_t *p)
{
    return cache_read_16(ICACHE, (uint32_t)(uintptr_t)p);
}

static uint8_t vscratch(struct TranslatorContext *ctx)
{
    uint8_t r = RA_AllocFPURegister(ctx);
    if (r == 0xff)
    {
        kprintf("[OMMX2] out of scratch vector registers at %08x\n", (uint32_t)(uintptr_t)ctx->tc_M68kCodePtr);
        r = 7;
    }
    return r;
}

static void vfree(struct TranslatorContext *ctx, uint8_t r)
{
    if (r >= 2 && r < 8)
        RA_FreeFPURegister(ctx, r);
}

static uint8_t block_addr(struct TranslatorContext *ctx)
{
    union { uint16_t u16[4]; uint64_t u64; } u;
    uint8_t x = RA_AllocARMRegister(ctx);
    u.u64 = (uintptr_t)ommx2_vfile;
    EMIT(ctx,
        mov64_immed_u16(x, u.u16[3], 0),
        movk64_immed_u16(x, u.u16[2], 1),
        movk64_immed_u16(x, u.u16[1], 2),
        movk64_immed_u16(x, u.u16[0], 3)
    );
    return x;
}

static uint8_t read_v(struct TranslatorContext *ctx, uint8_t n, uint8_t *scratch)
{
    *scratch = 0xff;
    if (ommx2_vhost[n] != OMMX2_NO_HOST)
        return ommx2_vhost[n];
    uint8_t s = vscratch(ctx);
    uint8_t x = block_addr(ctx);
    EMIT(ctx, a64s_ldr_q(s, x, (uint16_t)(16u * n)));
    RA_FreeARMRegister(ctx, x);
    *scratch = s;
    return s;
}

/* V_n <- the host register src (nothing to do when src is V_n's own resident) */
static void write_v(struct TranslatorContext *ctx, uint8_t n, uint8_t src)
{
    if (ommx2_vhost[n] != OMMX2_NO_HOST)
    {
        if (src != ommx2_vhost[n])
            EMIT(ctx, a64s_mov(1, ommx2_vhost[n], src));
        return;
    }
    uint8_t x = block_addr(ctx);
    EMIT(ctx, a64s_str_q(src, x, (uint16_t)(16u * n)));
    RA_FreeARMRegister(ctx, x);
}

static uint8_t dest_v(struct TranslatorContext *ctx, uint8_t n, int reads_d, uint8_t *scratch)
{
    *scratch = 0xff;
    if (ommx2_vhost[n] != OMMX2_NO_HOST)
        return ommx2_vhost[n];
    if (reads_d)
        return read_v(ctx, n, scratch);
    *scratch = vscratch(ctx);
    return *scratch;
}

/* a copy of value in a scratch register (for the ops whose host instruction destroys an operand) */
static uint8_t copy_v(struct TranslatorContext *ctx, uint8_t value)
{
    uint8_t s = vscratch(ctx);
    EMIT(ctx, a64s_mov(1, s, value));
    return s;
}

static int unit_checked;

void ommx2_unit_begin(void)
{
    unit_checked = 0;
}

static void bank_check(struct TranslatorContext *ctx)
{
    if (unit_checked)
        return;
    unit_checked = 1;
    union { uint16_t u16[4]; uint64_t u64; } u;
    uint8_t x = RA_AllocARMRegister(ctx);
    uint8_t t = RA_AllocARMRegister(ctx);
    u.u64 = (uintptr_t)&ommx2_bank_ctl;
    EMIT(ctx,
        mov64_immed_u16(x, u.u16[3], 0),
        movk64_immed_u16(x, u.u16[2], 1),
        movk64_immed_u16(x, u.u16[1], 2),
        movk64_immed_u16(x, u.u16[0], 3),
        ldr_offset(x, t, 4)
    );
    uint32_t *to_call = ctx->tc_CodePtr;
    EMIT(ctx, cbz(t, 0));                       /* patched: ExecBase not seen yet -> the call */
    EMIT(ctx,
        ldr_offset(t, t, 0x114),
        ldr_offset(x, x, 0),
        eor_reg(t, t, x, LSL, 0)
    );
    uint32_t *to_done = ctx->tc_CodePtr;
    EMIT(ctx, cbz(t, 0));                       /* patched: the running task owns the file -> done */
    *to_call = cbz(t, (uint32_t)(ctx->tc_CodePtr - to_call));

    uint32_t mask = RA_GetTempAllocMask() | REG_PROTECT | 0x3Fu;
    u.u64 = (uintptr_t)ommx2_bank_switch;
    EMIT_SaveRegFrame(ctx, mask);
    EMIT(ctx,
        mov_immed_u16(1, 4, 0),
        ldr_offset(1, 1, 0),
        ldr_offset(1, 0, 0x114),
        mov64_immed_u16(5, u.u16[3], 0),
        movk64_immed_u16(5, u.u16[2], 1),
        movk64_immed_u16(5, u.u16[1], 2),
        movk64_immed_u16(5, u.u16[0], 3),
        blr(5)
    );
    EMIT_RestoreRegFrame(ctx, mask);
    *to_done = cbz(t, (uint32_t)(ctx->tc_CodePtr - to_done));
    RA_FreeARMRegister(ctx, t);
    RA_FreeARMRegister(ctx, x);
}

struct vea_addr {
    uint8_t reg;        /* the host GPR holding the guest address                                           */
    uint8_t owned;      /* 1 = allocated here (free it), 0 = an An's own register                           */
    uint8_t postinc;    /* bytes to add to An after the access (mode 3)                                     */
    uint8_t an;         /* the m68k register number (8 + n) for the post-increment                          */
};

static void vea_address(struct TranslatorContext *ctx, const struct ommx2_insn *in, uint8_t *ext, struct vea_addr *a)
{
    uint8_t wb = in->w ? 16u : 8u;
    a->owned = 0; a->postinc = 0; a->an = 0xff;
    switch (in->mode)
    {
        case 2:
            a->reg = RA_MapM68kRegister(ctx, 8 + in->reg);
            break;
        case 3:
            a->reg = RA_MapM68kRegister(ctx, 8 + in->reg);
            a->postinc = wb; a->an = 8 + in->reg;
            break;
        case 4:
            a->reg = RA_MapM68kRegister(ctx, 8 + in->reg);
            EMIT(ctx, sub_immed(a->reg, a->reg, wb));
            RA_SetDirtyM68kRegister(ctx, 8 + in->reg);
            break;
        default:
            a->reg = RA_AllocARMRegister(ctx);
            a->owned = 1;
            EMIT_LoadFromEffectiveAddress(ctx, 0, &a->reg, in->vea, ext, 1, NULL);
            break;
    }
}

static void vea_address_done(struct TranslatorContext *ctx, struct vea_addr *a)
{
    if (a->postinc)
    {
        EMIT(ctx, add_immed(a->reg, a->reg, a->postinc));
        RA_SetDirtyM68kRegister(ctx, a->an);
    }
    if (a->owned)
        RA_FreeARMRegister(ctx, a->reg);
}

/* 8 or 16 guest bytes at addr -> the scratch vector register s (bytes 0-7 -> d[1], 8-15 -> d[0]) */
static void load_guest(struct TranslatorContext *ctx, uint8_t s, uint8_t addr, uint8_t q)
{
    uint8_t x = RA_AllocARMRegister(ctx);
    if (q)
    {
        EMIT(ctx,
            ldr64_offset(addr, x, 8),
            a64s_fmov_d_x(s, x),
            ldr64_offset(addr, x, 0),
            a64s_ins_gen(3, 1, s, x)
        );
    }
    else
    {
        EMIT(ctx,
            ldr64_offset(addr, x, 0),
            a64s_fmov_d_x(s, x)
        );
    }
    RA_FreeARMRegister(ctx, x);
}

/* the vector register v -> 8 or 16 guest bytes at addr */
static void store_guest(struct TranslatorContext *ctx, uint8_t v, uint8_t addr, uint8_t q)
{
    uint8_t x = RA_AllocARMRegister(ctx);
    if (q)
    {
        EMIT(ctx,
            a64s_umov(3, 1, x, v),
            str64_offset(addr, x, 0),
            a64s_fmov_x_d(x, v),
            str64_offset(addr, x, 8)
        );
    }
    else
    {
        EMIT(ctx,
            a64s_fmov_x_d(x, v),
            str64_offset(addr, x, 0)
        );
    }
    RA_FreeARMRegister(ctx, x);
}

/* a #imm literal (8 or 16 bytes, big-endian image = the m68k words in order) into the scratch s */
static void load_literal(struct TranslatorContext *ctx, uint8_t s, uint8_t q, uint8_t *ext)
{
    uint8_t nwords = q ? 8u : 4u;
    uint32_t data[4];
    for (uint8_t i = 0; i < nwords / 2u; i++)
    {
        uint32_t hi = rd_code(&ctx->tc_M68kCodePtr[*ext + 2 * i]);
        uint32_t lo = rd_code(&ctx->tc_M68kCodePtr[*ext + 2 * i + 1]);
        data[i] = (hi << 16) | lo;     /* stored natively (big-endian): the bytes land in memory order */
    }
    *ext += nwords;
    if (q)
        EMIT(ctx, a64s_ldr_q_lit(s, 2), b(5), data[0], data[1], data[2], data[3]);
    else
        EMIT(ctx, a64s_ldr_d_lit(s, 2), b(3), data[0], data[1]);
}

static inline uint8_t qlanes(uint8_t q, uint8_t size)
{
    return (size == 3u) ? 1u : q;
}

static void load_splat(struct TranslatorContext *ctx, uint8_t s, uint8_t q, uint8_t size, uint32_t value)
{
    uint8_t x = RA_AllocARMRegister(ctx);
    EMIT_LoadImmediate(ctx, x, value);
    if (size == 3)
        EMIT(ctx, sbfm64(x, x, 0, 31), a64s_dup_gen(qlanes(q, 3), 3, s, x));
    else
        EMIT(ctx, a64s_dup_gen(qlanes(q, size), size, s, x));
    RA_FreeARMRegister(ctx, x);
}

static void load_scalar(struct TranslatorContext *ctx, uint8_t s, uint8_t q, uint8_t size, uint8_t m68k_reg)
{
    uint8_t dn = RA_MapM68kRegister(ctx, m68k_reg);
    if (size == 3)
    {
        uint8_t x = RA_AllocARMRegister(ctx);
        EMIT(ctx, mov_reg(x, dn), a64s_dup_gen(qlanes(q, 3), 3, s, x));
        RA_FreeARMRegister(ctx, x);
    }
    else
        EMIT(ctx, a64s_dup_gen(qlanes(q, size), size, s, dn));
}

static uint8_t vea_value(struct TranslatorContext *ctx, const struct ommx2_insn *in, uint8_t *ext, uint8_t *scratch)
{
    *scratch = 0xff;
    if (in->mode < 2)
        return read_v(ctx, OMMX2_VEA_VREG(in->vea), scratch);
    uint8_t s = vscratch(ctx);
    *scratch = s;
    if (in->vea == OMMX2_VEA_IMM)
    {
        load_literal(ctx, s, in->w, ext);
        return s;
    }
    if (in->vea == OMMX2_VEA_SPLAT)
    {
        uint32_t w = rd_code(&ctx->tc_M68kCodePtr[(*ext)++]);
        load_splat(ctx, s, in->w, in->s, (uint32_t)(int32_t)(int16_t)w);
        return s;
    }
    if (in->vea == OMMX2_VEA_SCALAR)
    {
        uint32_t w = rd_code(&ctx->tc_M68kCodePtr[(*ext)++]);
        load_scalar(ctx, s, in->w, in->s, (uint8_t)(w & 15u));
        return s;
    }
    struct vea_addr a;
    vea_address(ctx, in, ext, &a);
    load_guest(ctx, s, a.reg, in->w);
    vea_address_done(ctx, &a);
    return s;
}

static void emit_fn2(struct TranslatorContext *ctx, uint8_t q, uint8_t fn, uint8_t out, uint8_t B, uint8_t V)
{
    switch (fn & 15u)
    {
        case 0:  EMIT(ctx, a64s_zero(out)); break;                                       /* 0               */
        case 1:  EMIT(ctx, a64s_orr(q, out, B, V), a64s_not(q, out, out)); break;        /* ~(B | V)  (0,0) */
        case 2:  EMIT(ctx, a64s_bic(q, out, V, B)); break;                               /* ~B & V    (0,1) */
        case 3:  EMIT(ctx, a64s_not(q, out, B)); break;                                  /* ~B              */
        case 4:  EMIT(ctx, a64s_bic(q, out, B, V)); break;                               /* B & ~V    (1,0) */
        case 5:  EMIT(ctx, a64s_not(q, out, V)); break;                                  /* ~V              */
        case 6:  EMIT(ctx, a64s_eor(q, out, B, V)); break;                               /* B ^ V           */
        case 7:  EMIT(ctx, a64s_and(q, out, B, V), a64s_not(q, out, out)); break;        /* ~(B & V)        */
        case 8:  EMIT(ctx, a64s_and(q, out, B, V)); break;                               /* B & V     (1,1) */
        case 9:  EMIT(ctx, a64s_eor(q, out, B, V), a64s_not(q, out, out)); break;        /* ~(B ^ V)        */
        case 10: EMIT(ctx, a64s_mov(q, out, V)); break;                                  /* V               */
        case 11: EMIT(ctx, a64s_orn(q, out, V, B)); break;                               /* ~B | V          */
        case 12: EMIT(ctx, a64s_mov(q, out, B)); break;                                  /* B               */
        case 13: EMIT(ctx, a64s_orn(q, out, B, V)); break;                               /* B | ~V          */
        case 14: EMIT(ctx, a64s_orr(q, out, B, V)); break;                               /* B | V           */
        default: EMIT(ctx, a64s_ones(out)); break;                                       /* 1               */
    }
}

static uint8_t tt_half(uint8_t tt, uint8_t dbit)
{
    uint8_t f = 0;
    for (uint8_t b = 0; b < 2; b++)
        for (uint8_t v = 0; v < 2; v++)
            if ((tt >> ((dbit << 2) | (b << 1) | v)) & 1u)
                f |= (uint8_t)(1u << ((b << 1) | v));
    return f;
}

static void emit_c2p(struct TranslatorContext *ctx, uint8_t q, uint8_t out, uint8_t src)
{
    static const uint32_t masks[3][4] = {
        { 0x00AA00AAu, 0x00AA00AAu, 0x00AA00AAu, 0x00AA00AAu },
        { 0x0000CCCCu, 0x0000CCCCu, 0x0000CCCCu, 0x0000CCCCu },
        { 0x00000000u, 0xF0F0F0F0u, 0x00000000u, 0xF0F0F0F0u },
    };
    static const uint8_t shifts[3] = { 7, 14, 28 };
    uint8_t x = out;
    uint8_t t = vscratch(ctx);
    uint8_t m = vscratch(ctx);
    if (x != src)
        EMIT(ctx, a64s_mov(1, x, src));
    for (int k = 0; k < 3; k++)
    {
        EMIT(ctx, a64s_ldr_q_lit(m, 2), b(5), masks[k][0], masks[k][1], masks[k][2], masks[k][3]);
        EMIT(ctx,
            a64s_ushr(qlanes(q, 3), 3, shifts[k], t, x),
            a64s_eor(q, t, t, x),                  /* t ^= x               */
            a64s_and(q, t, t, m),                  /* t &= mask            */
            a64s_eor(q, x, x, t),                  /* x ^= t               */
            a64s_shl(qlanes(q, 3), 3, shifts[k], t, t),       /* t <<= s              */
            a64s_eor(q, x, x, t)                   /* x ^= t << s          */
        );
    }
    vfree(ctx, m);
    vfree(ctx, t);
}

typedef uint32_t (*enc3_t)(uint8_t q, uint8_t size, uint8_t rd, uint8_t rn, uint8_t rm);

static enc3_t enc3_of(uint8_t op)
{
    switch (op)
    {
        case OMMX2_OP_OADD:     return a64s_add;
        case OMMX2_OP_OSUB:     return a64s_sub;
        case OMMX2_OP_OADDS:    return a64s_sqadd;
        case OMMX2_OP_OSUBS:    return a64s_sqsub;
        case OMMX2_OP_OADDU:    return a64s_uqadd;
        case OMMX2_OP_OSUBU:    return a64s_uqsub;
        case OMMX2_OP_OMUL:     return a64s_mul;
        case OMMX2_OP_OQRDMULH: return a64s_sqrdmulh;
        case OMMX2_OP_OMINS:    return a64s_smin;
        case OMMX2_OP_OMAXS:    return a64s_smax;
        case OMMX2_OP_OMINU:    return a64s_umin;
        case OMMX2_OP_OMAXU:    return a64s_umax;
        case OMMX2_OP_OABDS:    return a64s_sabd;
        case OMMX2_OP_OABDU:    return a64s_uabd;
        case OMMX2_OP_OAVGS:    return a64s_srhadd;
        case OMMX2_OP_OAVGU:    return a64s_urhadd;
        case OMMX2_OP_OCMPEQ:   return a64s_cmeq;
        case OMMX2_OP_OCMPGT:   return a64s_cmgt;
        case OMMX2_OP_OCMPGE:   return a64s_cmge;
        case OMMX2_OP_OCMPHI:   return a64s_cmhi;
        case OMMX2_OP_OCMPHS:   return a64s_cmhs;
        case OMMX2_OP_OPADD:    return a64s_addp;
        case OMMX2_OP_OZIPL:    return a64s_zip1;
        case OMMX2_OP_OZIPH:    return a64s_zip2;
        case OMMX2_OP_OUZPL:    return a64s_uzp1;
        case OMMX2_OP_OUZPH:    return a64s_uzp2;
        case OMMX2_OP_OTRNL:    return a64s_trn1;
        case OMMX2_OP_OTRNH:    return a64s_trn2;
        default: return 0;
    }
}

typedef uint32_t (*encf3_t)(uint8_t q, uint8_t rd, uint8_t rn, uint8_t rm);

static encf3_t encf3_of(uint8_t op)
{
    switch (op)
    {
        case OMMX2_OP_OAND:     return a64s_and;
        case OMMX2_OP_OOR:      return a64s_orr;
        case OMMX2_OP_OEOR:     return a64s_eor;
        case OMMX2_OP_OFADD:    return a64s_fadd;
        case OMMX2_OP_OFSUB:    return a64s_fsub;
        case OMMX2_OP_OFMUL:    return a64s_fmul;
        case OMMX2_OP_OFMIN:    return a64s_fmin;
        case OMMX2_OP_OFMAX:    return a64s_fmax;
        case OMMX2_OP_OFCMPEQ:  return a64s_fcmeq;
        case OMMX2_OP_OFCMPGT:  return a64s_fcmgt;
        case OMMX2_OP_OFCMPGE:  return a64s_fcmge;
        case OMMX2_OP_OFRECPS:  return a64s_frecps;
        case OMMX2_OP_OFRSQRTS: return a64s_frsqrts;
        case OMMX2_OP_OFDIV:    return a64s_fdiv;
        case OMMX2_OP_OFPADD:   return a64s_faddp;
        case OMMX2_OP_OFPMIN:   return a64s_fminp;
        case OMMX2_OP_OFPMAX:   return a64s_fmaxp;
        case OMMX2_OP_OSDOT:    return a64s_sdot;
        case OMMX2_OP_OUDOT:    return a64s_udot;
        default: return 0;
    }
}

/* the group's feature bit must be on (the host has it and the stage shipped it) */
static int group_enabled(const struct ommx2_insn *in)
{
    uint8_t f = in->desc->feature;
    if (f == 0xFF)
        return 1;
    return (ommx2_features >> f) & 1u;
}

uint32_t ommx2_emit_vector(struct TranslatorContext *ctx, const struct ommx2_insn *in)
{
    if (!group_enabled(in))
        return 0;
    const uint8_t op = in->op, q = in->w, size = in->s, regd = in->regd, regb = in->regb;
    uint8_t ext = 0;
    uint32_t imm = 0, imm2 = 0;

    /* the op's own immediate words, then the stream and the tracked PC past word 1, word 2 and them */
    if (in->extra >= 1) imm = rd_code(&ctx->tc_M68kCodePtr[2]);
    if (in->extra >= 2) imm2 = rd_code(&ctx->tc_M68kCodePtr[3]);
    bank_check(ctx);                    /* the running task owns the file before any op of this unit touches it */
    ctx->tc_M68kCodePtr += 2 + in->extra;
    EMIT_AdvancePC(ctx, (uint8_t)(2u * (1u + in->extra)));

    uint8_t sB = 0xff, sV = 0xff, sD = 0xff;
    uint8_t B = 0xff, V = 0xff, D = 0xff;

    switch (op)
    {
        /* ---- data movement ---- */
        case OMMX2_OP_OLOAD:
        {
            V = vea_value(ctx, in, &ext, &sV);
            write_v(ctx, regd, V);
            break;
        }
        case OMMX2_OP_OSTORE:
        {
            struct vea_addr a;
            B = read_v(ctx, regb, &sB);
            vea_address(ctx, in, &ext, &a);
            store_guest(ctx, B, a.reg, q);
            vea_address_done(ctx, &a);
            break;
        }
        case OMMX2_OP_OSTOREM:
        {
            struct vea_addr a;
            uint8_t wb = q ? 16u : 8u;
            B = read_v(ctx, regb, &sB);
            D = read_v(ctx, regd, &sD);            /* the mask */
            vea_address(ctx, in, &ext, &a);
            uint8_t xb = RA_AllocARMRegister(ctx), xm = RA_AllocARMRegister(ctx), xt = RA_AllocARMRegister(ctx);
            for (uint8_t half = 0; half < (q ? 2u : 1u); half++)
            {
                uint8_t lane = q ? (uint8_t)(1u - half) : 0u;     /* bytes 0-7 live in d[1] on .Q */
                EMIT(ctx, a64s_umov(3, lane, xb, B), a64s_umov(3, lane, xm, D));
                for (uint8_t i = 0; i < 8; i++)
                {
                    uint8_t bit = (uint8_t)(63u - 8u * i);
                    EMIT(ctx,
                        a64s_tbz(xm, bit, 3),
                        ubfx64(xt, xb, (uint8_t)(56u - 8u * i), 8),
                        strb_offset(a.reg, xt, (uint16_t)(8u * half + i))
                    );
                }
            }
            RA_FreeARMRegister(ctx, xt); RA_FreeARMRegister(ctx, xm); RA_FreeARMRegister(ctx, xb);
            (void)wb;
            vea_address_done(ctx, &a);
            break;
        }
        case OMMX2_OP_OMOVE:
        {
            B = read_v(ctx, regb, &sB);
            write_v(ctx, regd, B);
            break;
        }
        case OMMX2_OP_ODUP:
        {
            V = vea_value(ctx, in, &ext, &sV);
            write_v(ctx, regd, V);
            break;
        }
        case OMMX2_OP_OINS:
        {
            uint8_t lanes = (uint8_t)((q ? 16u : 8u) >> size);
            uint32_t w = rd_code(&ctx->tc_M68kCodePtr[ext++]);
            if (regb < lanes)
            {
                D = dest_v(ctx, regd, 1, &sD);
                uint8_t dn = RA_MapM68kRegister(ctx, (uint8_t)(w & 15u));
                EMIT(ctx, a64s_ins_gen(size, (uint8_t)(lanes - 1u - regb), D, dn));
                write_v(ctx, regd, D);
            }
            break;
        }
        case OMMX2_OP_OEXT:
        {
            uint8_t lanes = (uint8_t)((q ? 16u : 8u) >> size);
            uint32_t w = rd_code(&ctx->tc_M68kCodePtr[ext++]);
            uint8_t dn = RA_MapM68kRegisterForWrite(ctx, (uint8_t)(w & 15u));
            if (regb < lanes)
            {
                D = read_v(ctx, regd, &sD);
                if (size == 3)
                {
                    uint8_t x = RA_AllocARMRegister(ctx);
                    EMIT(ctx, a64s_umov(3, (uint8_t)(lanes - 1u - regb), x, D), mov_reg(dn, x));
                    RA_FreeARMRegister(ctx, x);
                }
                else
                    EMIT(ctx, a64s_umov(size, (uint8_t)(lanes - 1u - regb), dn, D));
            }
            else
                EMIT(ctx, mov_immed_u16(dn, 0, 0));
            RA_SetDirtyM68kRegister(ctx, (uint8_t)(w & 15u));
            break;
        }
        case OMMX2_OP_OEXTQ:
        {
            B = read_v(ctx, regb, &sB);
            V = vea_value(ctx, in, &ext, &sV);
            D = dest_v(ctx, regd, 0, &sD);
            EMIT(ctx, a64s_ext(q, (uint8_t)(imm & (q ? 15u : 7u)), D, B, V));
            write_v(ctx, regd, D);
            break;
        }

        /* ---- integer, one host instruction ---- */
        case OMMX2_OP_OADD: case OMMX2_OP_OSUB: case OMMX2_OP_OADDS: case OMMX2_OP_OSUBS: case OMMX2_OP_OADDU:
        case OMMX2_OP_OSUBU: case OMMX2_OP_OMUL: case OMMX2_OP_OQRDMULH: case OMMX2_OP_OMINS: case OMMX2_OP_OMAXS:
        case OMMX2_OP_OMINU: case OMMX2_OP_OMAXU: case OMMX2_OP_OABDS: case OMMX2_OP_OABDU: case OMMX2_OP_OAVGS:
        case OMMX2_OP_OAVGU: case OMMX2_OP_OCMPEQ: case OMMX2_OP_OCMPGT: case OMMX2_OP_OCMPGE: case OMMX2_OP_OCMPHI:
        case OMMX2_OP_OCMPHS: case OMMX2_OP_OPADD: case OMMX2_OP_OZIPL: case OMMX2_OP_OZIPH: case OMMX2_OP_OUZPL:
        case OMMX2_OP_OUZPH: case OMMX2_OP_OTRNL: case OMMX2_OP_OTRNH:
        {
            B = read_v(ctx, regb, &sB);
            V = vea_value(ctx, in, &ext, &sV);
            D = dest_v(ctx, regd, 0, &sD);
            EMIT(ctx, enc3_of(op)(qlanes(q, size), size, D, B, V));   /* .D with .Q lanes: the .2D form (qlanes) */
            write_v(ctx, regd, D);
            break;
        }
        case OMMX2_OP_OAND: case OMMX2_OP_OOR: case OMMX2_OP_OEOR:
        {
            B = read_v(ctx, regb, &sB);
            V = vea_value(ctx, in, &ext, &sV);
            D = dest_v(ctx, regd, 0, &sD);
            EMIT(ctx, encf3_of(op)(q, D, B, V));
            write_v(ctx, regd, D);
            break;
        }
        case OMMX2_OP_OANDN:
        {
            B = read_v(ctx, regb, &sB);
            V = vea_value(ctx, in, &ext, &sV);
            D = dest_v(ctx, regd, 0, &sD);
            EMIT(ctx, a64s_bic(q, D, V, B));        /* ~B & V = BIC Vd, Vn=V, Vm=B */
            write_v(ctx, regd, D);
            break;
        }
        case OMMX2_OP_OBSL:
        {
            B = read_v(ctx, regb, &sB);
            V = vea_value(ctx, in, &ext, &sV);
            D = dest_v(ctx, regd, 1, &sD);          /* the selector is D itself */
            EMIT(ctx, a64s_bsl(q, D, B, V));
            write_v(ctx, regd, D);
            break;
        }
        case OMMX2_OP_OMLA: case OMMX2_OP_OMLS:
        {
            B = read_v(ctx, regb, &sB);
            V = vea_value(ctx, in, &ext, &sV);
            D = dest_v(ctx, regd, 1, &sD);
            EMIT(ctx, op == OMMX2_OP_OMLA ? a64s_mla(q, size, D, B, V) : a64s_mls(q, size, D, B, V));
            write_v(ctx, regd, D);
            break;
        }
        case OMMX2_OP_OMULH: case OMMX2_OP_OMUL88:
        {
            uint8_t sh = (op == OMMX2_OP_OMUL88) ? 8u : (uint8_t)(8u << size);
            B = read_v(ctx, regb, &sB);
            V = vea_value(ctx, in, &ext, &sV);
            D = dest_v(ctx, regd, 0, &sD);
            uint8_t t = vscratch(ctx);
            if (q)
            {
                uint8_t t2 = vscratch(ctx);
                EMIT(ctx, a64s_smull(0, size, t, B, V), a64s_smull(1, size, t2, B, V),
                          a64s_shrn(0, size, sh, D, t), a64s_shrn(1, size, sh, D, t2));
                vfree(ctx, t2);
            }
            else
                EMIT(ctx, a64s_smull(0, size, t, B, V), a64s_shrn(0, size, sh, D, t));
            vfree(ctx, t);
            write_v(ctx, regd, D);
            break;
        }
        case OMMX2_OP_OMULLS: case OMMX2_OP_OMULLU:
        {
            B = read_v(ctx, regb, &sB);
            V = vea_value(ctx, in, &ext, &sV);
            D = dest_v(ctx, regd, 0, &sD);
            EMIT(ctx, op == OMMX2_OP_OMULLS ? a64s_smull(0, size, D, B, V) : a64s_umull(0, size, D, B, V));
            write_v(ctx, regd, D);
            break;
        }
        case OMMX2_OP_OSLL: case OMMX2_OP_OSRL: case OMMX2_OP_OSRA: case OMMX2_OP_OSRAR:
        {
            uint32_t w = rd_code(&ctx->tc_M68kCodePtr[ext++]);
            uint8_t bits = (uint8_t)(8u << size);
            uint8_t n = (uint8_t)(w % bits);
            B = read_v(ctx, regb, &sB);
            D = dest_v(ctx, regd, 0, &sD);
            if (n == 0)
            {
                if (D != B) EMIT(ctx, a64s_mov(q, D, B));
            }
            else switch (op)
            {
                case OMMX2_OP_OSLL:  EMIT(ctx, a64s_shl(qlanes(q, size), size, n, D, B)); break;
                case OMMX2_OP_OSRL:  EMIT(ctx, a64s_ushr(qlanes(q, size), size, n, D, B)); break;
                case OMMX2_OP_OSRA:  EMIT(ctx, a64s_sshr(qlanes(q, size), size, n, D, B)); break;
                default:             EMIT(ctx, a64s_srshr(qlanes(q, size), size, n, D, B)); break;
            }
            write_v(ctx, regd, D);
            break;
        }
        case OMMX2_OP_OPACKS: case OMMX2_OP_OPACKU:
        {
            uint8_t ssz = (uint8_t)(size - 1u);
            B = read_v(ctx, regb, &sB);
            V = vea_value(ctx, in, &ext, &sV);
            D = dest_v(ctx, regd, 0, &sD);
            if (q)
            {
                if (D == V)
                {
                    uint8_t t = copy_v(ctx, V);
                    EMIT(ctx, op == OMMX2_OP_OPACKS ? a64s_sqxtn(0, ssz, D, B) : a64s_sqxtun(0, ssz, D, B));
                    EMIT(ctx, op == OMMX2_OP_OPACKS ? a64s_sqxtn(1, ssz, D, t) : a64s_sqxtun(1, ssz, D, t));
                    vfree(ctx, t);
                }
                else
                {
                    EMIT(ctx, op == OMMX2_OP_OPACKS ? a64s_sqxtn(0, ssz, D, B) : a64s_sqxtun(0, ssz, D, B));
                    EMIT(ctx, op == OMMX2_OP_OPACKS ? a64s_sqxtn(1, ssz, D, V) : a64s_sqxtun(1, ssz, D, V));
                }
            }
            else
            {
                uint8_t t = vscratch(ctx);
                EMIT(ctx, a64s_mov(0, t, B), a64s_ins_elem(3, 1, 0, t, V));
                EMIT(ctx, op == OMMX2_OP_OPACKS ? a64s_sqxtn(0, ssz, D, t) : a64s_sqxtun(0, ssz, D, t));
                vfree(ctx, t);
            }
            write_v(ctx, regd, D);
            break;
        }
        case OMMX2_OP_OUNPKSL: case OMMX2_OP_OUNPKSH: case OMMX2_OP_OUNPKUL: case OMMX2_OP_OUNPKUH:
        {
            int high = (op == OMMX2_OP_OUNPKSH || op == OMMX2_OP_OUNPKUH);
            int sgn = (op == OMMX2_OP_OUNPKSL || op == OMMX2_OP_OUNPKSH);
            V = vea_value(ctx, in, &ext, &sV);
            D = dest_v(ctx, regd, 0, &sD);
            if (q)
                EMIT(ctx, sgn ? a64s_sshll(high, size, 0, D, V) : a64s_ushll(high, size, 0, D, V));
            else if (!high)
                EMIT(ctx, sgn ? a64s_sshll(0, size, 0, D, V) : a64s_ushll(0, size, 0, D, V));
            else
            {
                uint8_t t = vscratch(ctx);          /* the high 4 bytes of the .D source first */
                EMIT(ctx, a64s_ext(0, 4, t, V, V));
                EMIT(ctx, sgn ? a64s_sshll(0, size, 0, D, t) : a64s_ushll(0, size, 0, D, t));
                vfree(ctx, t);
            }
            write_v(ctx, regd, D);
            break;
        }
        case OMMX2_OP_OREV16: case OMMX2_OP_OREV32: case OMMX2_OP_OREV64:
        {
            B = read_v(ctx, regb, &sB);
            D = dest_v(ctx, regd, 0, &sD);
            if (op == OMMX2_OP_OREV16) EMIT(ctx, a64s_rev16(q, D, B));
            else if (op == OMMX2_OP_OREV32) EMIT(ctx, a64s_rev32(q, 0, D, B));
            else EMIT(ctx, a64s_rev64(q, 0, D, B));
            write_v(ctx, regd, D);
            break;
        }
        case OMMX2_OP_OTBL:
        {
            B = read_v(ctx, regb, &sB);
            V = vea_value(ctx, in, &ext, &sV);
            D = dest_v(ctx, regd, 1, &sD);          /* D holds the indices */
            if (q)
            {
                /* the table must be two CONSECUTIVE registers: v4/v5 or v6/v7 (take both halves of a pair) */
                uint8_t t0 = vscratch(ctx), t1 = vscratch(ctx), t2 = 0xff;
                if (t1 != (uint8_t)(t0 + 1u) || (t0 & 1u))
                {
                    t2 = vscratch(ctx);             /* three in a row always hold an aligned pair */
                    if (t1 == (uint8_t)(t0 + 1u) && !(t1 & 1u)) { uint8_t x = t0; t0 = t1; t1 = t2; t2 = x; }
                    else if (t2 == (uint8_t)(t1 + 1u) && !(t1 & 1u)) { uint8_t x = t0; t0 = t1; t1 = t2; t2 = x; }
                    else if (t2 == (uint8_t)(t0 + 1u)) { uint8_t x = t1; t1 = t2; t2 = x; }
                }
                EMIT(ctx, a64s_mov(1, t0, B), a64s_mov(1, t1, V), a64s_tbl2(1, D, t0, D));
                if (t2 != 0xff) vfree(ctx, t2);
                vfree(ctx, t1); vfree(ctx, t0);
            }
            else
            {
                uint8_t t = vscratch(ctx);
                EMIT(ctx, a64s_mov(0, t, B), a64s_ins_elem(3, 1, 0, t, V), a64s_tbl1(0, D, t, D));
                vfree(ctx, t);
            }
            write_v(ctx, regd, D);
            break;
        }
        case OMMX2_OP_OPERM:
        {
            uint32_t mask = (imm << 16) | imm2;
            uint8_t idx[8];
            for (uint8_t i = 0; i < 8; i++)
            {
                uint8_t k = (uint8_t)((mask >> (28u - 4u * i)) & 15u);
                idx[7u - i] = (k < 8u) ? (uint8_t)(7u - k) : (uint8_t)(23u - k);
            }
            uint32_t lit0 = ((uint32_t)idx[7] << 24) | ((uint32_t)idx[6] << 16) | ((uint32_t)idx[5] << 8) | idx[4];
            uint32_t lit1 = ((uint32_t)idx[3] << 24) | ((uint32_t)idx[2] << 16) | ((uint32_t)idx[1] << 8) | idx[0];
            B = read_v(ctx, regb, &sB);
            V = vea_value(ctx, in, &ext, &sV);
            D = dest_v(ctx, regd, 0, &sD);
            uint8_t t = vscratch(ctx), ix = vscratch(ctx);
            EMIT(ctx, a64s_mov(0, t, B), a64s_ins_elem(3, 1, 0, t, V));
            EMIT(ctx, a64s_ldr_d_lit(ix, 2), b(3), lit0, lit1);
            EMIT(ctx, a64s_tbl1(0, D, t, ix));
            vfree(ctx, ix); vfree(ctx, t);
            write_v(ctx, regd, D);
            break;
        }
        case OMMX2_OP_OMINT:
        {
            uint8_t tt = (uint8_t)(imm & 0xFFu);
            uint8_t f0 = tt_half(tt, 0), f1 = tt_half(tt, 1);
            B = read_v(ctx, regb, &sB);
            V = vea_value(ctx, in, &ext, &sV);
            if (f0 == f1)
            {
                D = dest_v(ctx, regd, 0, &sD);
                emit_fn2(ctx, q, f0, D, B, V);
            }
            else if (tt == 0xCA)
            {
                D = dest_v(ctx, regd, 1, &sD);
                EMIT(ctx, a64s_bsl(q, D, B, V));
            }
            else
            {
                D = dest_v(ctx, regd, 1, &sD);
                uint8_t t0 = vscratch(ctx), t1 = vscratch(ctx);
                emit_fn2(ctx, q, f0, t0, B, V);
                emit_fn2(ctx, q, f1, t1, B, V);
                EMIT(ctx, a64s_bsl(q, D, t1, t0));
                vfree(ctx, t1); vfree(ctx, t0);
            }
            write_v(ctx, regd, D);
            break;
        }
        case OMMX2_OP_OC2P:
        {
            B = read_v(ctx, regb, &sB);
            D = dest_v(ctx, regd, 0, &sD);
            emit_c2p(ctx, q, D, B);
            write_v(ctx, regd, D);
            break;
        }

        /* ---- float, binary32 lanes ---- */
        case OMMX2_OP_OFADD: case OMMX2_OP_OFSUB: case OMMX2_OP_OFMUL: case OMMX2_OP_OFMIN: case OMMX2_OP_OFMAX:
        case OMMX2_OP_OFCMPEQ: case OMMX2_OP_OFCMPGT: case OMMX2_OP_OFCMPGE: case OMMX2_OP_OFRECPS:
        case OMMX2_OP_OFRSQRTS: case OMMX2_OP_OFDIV: case OMMX2_OP_OFPADD: case OMMX2_OP_OFPMIN: case OMMX2_OP_OFPMAX:
        {
            B = read_v(ctx, regb, &sB);
            V = vea_value(ctx, in, &ext, &sV);
            D = dest_v(ctx, regd, 0, &sD);
            EMIT(ctx, encf3_of(op)(q, D, B, V));
            write_v(ctx, regd, D);
            break;
        }
        case OMMX2_OP_OFMLA: case OMMX2_OP_OFMLS:
        {
            B = read_v(ctx, regb, &sB);
            V = vea_value(ctx, in, &ext, &sV);
            D = dest_v(ctx, regd, 1, &sD);
            uint8_t t = vscratch(ctx);
            EMIT(ctx, a64s_fmul(q, t, B, V));                       /* rounded once ... */
            EMIT(ctx, op == OMMX2_OP_OFMLA ? a64s_fadd(q, D, D, t) : a64s_fsub(q, D, D, t));   /* ... and twice */
            vfree(ctx, t);
            write_v(ctx, regd, D);
            break;
        }
        case OMMX2_OP_OFABS: case OMMX2_OP_OFNEG: case OMMX2_OP_OFSQRT: case OMMX2_OP_OFRECPE: case OMMX2_OP_OFRSQRTE:
        {
            B = read_v(ctx, regb, &sB);
            D = dest_v(ctx, regd, 0, &sD);
            switch (op)
            {
                case OMMX2_OP_OFABS:    EMIT(ctx, a64s_fabs(q, D, B)); break;
                case OMMX2_OP_OFNEG:    EMIT(ctx, a64s_fneg(q, D, B)); break;
                case OMMX2_OP_OFSQRT:   EMIT(ctx, a64s_fsqrt(q, D, B)); break;
                case OMMX2_OP_OFRECPE:  EMIT(ctx, a64s_frecpe(q, D, B)); break;
                default:                EMIT(ctx, a64s_frsqrte(q, D, B)); break;
            }
            write_v(ctx, regd, D);
            break;
        }
        case OMMX2_OP_OFCVTFS: case OMMX2_OP_OFCVTSF:
        {
            uint8_t fb = (uint8_t)(imm & 63u);
            if (fb > 32u) fb = 32u;
            V = vea_value(ctx, in, &ext, &sV);
            D = dest_v(ctx, regd, 0, &sD);
            if (op == OMMX2_OP_OFCVTFS)
                EMIT(ctx, fb ? a64s_scvtf_fixed(q, fb, D, V) : a64s_scvtf(q, D, V));
            else
                EMIT(ctx, fb ? a64s_fcvtzs_fixed(q, fb, D, V) : a64s_fcvtzs(q, D, V));
            write_v(ctx, regd, D);
            break;
        }
        case OMMX2_OP_OFDOT:
        {
            B = read_v(ctx, regb, &sB);
            V = vea_value(ctx, in, &ext, &sV);
            D = dest_v(ctx, regd, 0, &sD);
            uint8_t t = vscratch(ctx);
            EMIT(ctx, a64s_fmul(q, t, B, V), a64s_faddp(q, t, t, t));
            if (q)
                EMIT(ctx, a64s_faddp(q, t, t, t));
            EMIT(ctx, a64s_fmov_s(D, t));
            vfree(ctx, t);
            write_v(ctx, regd, D);
            break;
        }

        /* ---- the feature groups ---- */
        case OMMX2_OP_OFFMA: case OMMX2_OP_OFFMS:
        {
            B = read_v(ctx, regb, &sB);
            V = vea_value(ctx, in, &ext, &sV);
            D = dest_v(ctx, regd, 1, &sD);
            EMIT(ctx, op == OMMX2_OP_OFFMA ? a64s_fmla(q, D, B, V) : a64s_fmls(q, D, B, V));
            write_v(ctx, regd, D);
            break;
        }
        case OMMX2_OP_OFCVTH: case OMMX2_OP_OFCVTHN:
        {
            V = vea_value(ctx, in, &ext, &sV);
            D = dest_v(ctx, regd, 0, &sD);
            EMIT(ctx, op == OMMX2_OP_OFCVTH ? a64s_fcvtl(0, D, V) : a64s_fcvtn(0, D, V));
            write_v(ctx, regd, D);
            break;
        }
        case OMMX2_OP_OSDOT: case OMMX2_OP_OUDOT:
        {
            B = read_v(ctx, regb, &sB);
            V = vea_value(ctx, in, &ext, &sV);
            D = dest_v(ctx, regd, 1, &sD);
            EMIT(ctx, encf3_of(op)(q, D, B, V));
            write_v(ctx, regd, D);
            break;
        }
        case OMMX2_OP_OAESE: case OMMX2_OP_OAESD:
        {
            B = read_v(ctx, regb, &sB);
            V = vea_value(ctx, in, &ext, &sV);
            D = dest_v(ctx, regd, 0, &sD);
            if (D == V)
                EMIT(ctx, op == OMMX2_OP_OAESE ? a64s_aese(D, B) : a64s_aesd(D, B));
            else
            {
                if (D != B)
                    EMIT(ctx, a64s_mov(1, D, B));
                EMIT(ctx, op == OMMX2_OP_OAESE ? a64s_aese(D, V) : a64s_aesd(D, V));
            }
            write_v(ctx, regd, D);
            break;
        }
        default:
            ctx->tc_M68kCodePtr -= 2 + in->extra;
            EMIT_FlushPC(ctx);
            EMIT(ctx, sub_immed(REG_PC, REG_PC, (uint16_t)(2u * (1u + in->extra))));
            return 0;
    }

    vfree(ctx, sD); vfree(ctx, sV); vfree(ctx, sB);
    ctx->tc_M68kCodePtr += ext;
    EMIT_AdvancePC(ctx, (uint8_t)(2u + 2u * ext));
    return 1;
}

uint32_t ommx2_emit_query(struct TranslatorContext *ctx, const struct ommx2_insn *in)
{
    uint8_t n = in->vea & 7u;
    uint8_t dn = RA_MapM68kRegister(ctx, n);
    uint32_t mask = RA_GetTempAllocMask() | REG_PROTECT | 0x3Fu;
    union { uint16_t u16[4]; uint64_t u64; } u;
    u.u64 = (uintptr_t)bm25_ommx2_query;

    EMIT_SaveRegFrame(ctx, mask);
    EMIT(ctx,
        mov_reg(0, dn),
        mov64_immed_u16(5, u.u16[3], 0),
        movk64_immed_u16(5, u.u16[2], 1),
        movk64_immed_u16(5, u.u16[1], 2),
        movk64_immed_u16(5, u.u16[0], 3),
        blr(5),
        mov_reg(dn, 0)
    );
    EMIT_RestoreRegFrame(ctx, mask);
    RA_SetDirtyM68kRegister(ctx, n);
    ctx->tc_M68kCodePtr += 2;
    EMIT_AdvancePC(ctx, 4);
    return 1;
}

uint32_t ommx2_emit_save_restore(struct TranslatorContext *ctx, const struct ommx2_insn *in)
{
    int save = (in->op == OMMX2_OP_OSAVE);
    uint8_t ext = 0;
    struct vea_addr a;
    bank_check(ctx);                    /* OSAVE reads and ORESTORE writes the running task's file: own it first */
    ctx->tc_M68kCodePtr += 2;
    EMIT_AdvancePC(ctx, 2);
    vea_address(ctx, in, &ext, &a);
    uint8_t base = RA_AllocARMRegister(ctx);
    uint8_t x = RA_AllocARMRegister(ctx);
    EMIT(ctx, mov_reg(base, a.reg));
    if (save)
    {
        EMIT_LoadImmediate(ctx, x, (1u << 16) | 260u);
        EMIT(ctx, str_offset(base, x, 0));
    }
    EMIT(ctx, add_immed(base, base, 4));
    for (uint8_t n = 0; n < 16; n++)
    {
        uint8_t s;
        uint16_t off = (uint16_t)(16u * n);
        if (save)
        {
            uint8_t v = read_v(ctx, n, &s);
            EMIT(ctx,
                a64s_umov(3, 1, x, v), str64_offset(base, x, off),
                a64s_fmov_x_d(x, v), str64_offset(base, x, (uint16_t)(off + 8u))
            );
            vfree(ctx, s);
        }
        else
        {
            uint8_t v = (ommx2_vhost[n] != OMMX2_NO_HOST) ? ommx2_vhost[n] : vscratch(ctx);
            EMIT(ctx,
                ldr64_offset(base, x, (uint16_t)(off + 8u)), a64s_fmov_d_x(v, x),
                ldr64_offset(base, x, off), a64s_ins_gen(3, 1, v, x)
            );
            if (ommx2_vhost[n] == OMMX2_NO_HOST)
            {
                write_v(ctx, n, v);
                vfree(ctx, v);
            }
        }
    }
    RA_FreeARMRegister(ctx, x);
    RA_FreeARMRegister(ctx, base);
    vea_address_done(ctx, &a);
    ctx->tc_M68kCodePtr += ext;
    EMIT_AdvancePC(ctx, (uint8_t)(2u + 2u * ext));
    return 1;
}

uint32_t ommx2_host_features(void)
{
    uint64_t isar0, pfr0;
    uint32_t f = OMMX2_FEAT_FMA;
    __asm__ volatile("mrs %0, ID_AA64ISAR0_EL1" : "=r"(isar0));
    __asm__ volatile("mrs %0, ID_AA64PFR0_EL1" : "=r"(pfr0));
    if (((pfr0 >> 16) & 15u) == 1u && ((isar0 >> 44) & 15u) >= 1u)      /* FEAT_FP16 and FEAT_DotProd */
        f |= OMMX2_FEAT_F16DOT;
    if (((isar0 >> 4) & 15u) >= 1u)                                       /* FEAT_AES */
        f |= OMMX2_FEAT_CRYPTO;
    return f;
}

static uint32_t fnv1a(const char *s)
{
    uint32_t h = 0x811C9DC5u;
    while (*s)
        h = (h ^ (uint8_t)*s++) * 0x01000193u;
    return h;
}

uint32_t bm25_ommx2_query(uint32_t leaf)
{
    switch (leaf)
    {
        case 0: return 6u;
        case 1: return 0u;
        case 2: return ommx2_features;
        case 3: return 4u + 16u * 16u;
        case 4: return 0x0300033Fu;
        case 5: return (ommx2_resident << 16) | 128u;
        case 6: return fnv1a("a76");
        default: return 0u;
    }
}

void ommx2_file_zero(void)
{
    __asm__ volatile(
        "movi v16.2d, #0\n\tmovi v17.2d, #0\n\tmovi v18.2d, #0\n\tmovi v22.2d, #0\n\t"
        "movi v23.2d, #0\n\tmovi v24.2d, #0\n\tmovi v25.2d, #0\n\tmovi v26.2d, #0\n\t"
        "movi v27.2d, #0\n\tmovi v28.2d, #0\n\tmovi v29.2d, #0\n\tmovi v31.2d, #0\n\t" ::: "memory");
    for (int i = 0; i < 16; i++)
        for (int j = 0; j < 16; j++)
            ommx2_vfile[i][j] = 0;
}

void ommx2_file_save(uint8_t *dst)
{
    /* the residents -> their slots; the memory-backed ones are copied from the block */
    __asm__ volatile(
        "str q16, [%0, #0]\n\tstr q17, [%0, #16]\n\tstr q18, [%0, #32]\n\tstr q22, [%0, #48]\n\t"
        "str q23, [%0, #64]\n\tstr q24, [%0, #80]\n\tstr q25, [%0, #96]\n\tstr q26, [%0, #112]\n\t"
        "str q27, [%0, #128]\n\tstr q28, [%0, #144]\n\tstr q29, [%0, #160]\n\tstr q31, [%0, #176]\n\t"
        :: "r"(dst) : "memory");
    for (int i = 12; i < 16; i++)
        for (int j = 0; j < 16; j++)
            dst[16 * i + j] = ommx2_vfile[i][j];
}

void ommx2_file_load(const uint8_t *src)
{
    __asm__ volatile(
        "ldr q16, [%0, #0]\n\tldr q17, [%0, #16]\n\tldr q18, [%0, #32]\n\tldr q22, [%0, #48]\n\t"
        "ldr q23, [%0, #64]\n\tldr q24, [%0, #80]\n\tldr q25, [%0, #96]\n\tldr q26, [%0, #112]\n\t"
        "ldr q27, [%0, #128]\n\tldr q28, [%0, #144]\n\tldr q29, [%0, #160]\n\tldr q31, [%0, #176]\n\t"
        :: "r"(src) : "memory");
    for (int i = 12; i < 16; i++)
        for (int j = 0; j < 16; j++)
            ommx2_vfile[i][j] = src[16 * i + j];
}
