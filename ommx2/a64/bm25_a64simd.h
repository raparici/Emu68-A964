/*
    Copyright © 2026 Ruben Aparicio (@raparici)

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

/* OMMX2 on AArch64: AdvSIMD instruction encoders. */

#ifndef BM25_A64SIMD_H
#define BM25_A64SIMD_H
#include <stdint.h>

#ifndef A64S_INLINE
#define A64S_INLINE static inline
#endif

/* the stored form: little-endian bytes whatever the data endianness of the build (A64.h's I32) */
A64S_INLINE uint32_t a64s_i32(uint32_t insn)
{
    union { uint32_t u32; uint8_t u8[4]; } v;
    v.u8[3] = (uint8_t)(insn >> 24); v.u8[2] = (uint8_t)(insn >> 16); v.u8[1] = (uint8_t)(insn >> 8); v.u8[0] = (uint8_t)insn;
    return v.u32;
}

#define A64S_Q(q)        ((uint32_t)((q) & 1u) << 30)
#define A64S_U(u)        ((uint32_t)((u) & 1u) << 29)
#define A64S_SZ(size)    ((uint32_t)((size) & 3u) << 22)
#define A64S_RM(r)       ((uint32_t)((r) & 31u) << 16)
#define A64S_RN(r)       ((uint32_t)((r) & 31u) << 5)
#define A64S_RD(r)       ((uint32_t)((r) & 31u))

A64S_INLINE uint32_t a64s_3same(uint8_t q, uint8_t u, uint8_t size, uint8_t opcode, uint8_t rd, uint8_t rn, uint8_t rm)
{
    return a64s_i32(0x0E200400u | A64S_Q(q) | A64S_U(u) | A64S_SZ(size) | A64S_RM(rm) | ((uint32_t)(opcode & 31u) << 11) | A64S_RN(rn) | A64S_RD(rd));
}
A64S_INLINE uint32_t a64s_add(uint8_t q, uint8_t size, uint8_t rd, uint8_t rn, uint8_t rm)     { return a64s_3same(q, 0, size, 0x10, rd, rn, rm); }
A64S_INLINE uint32_t a64s_sub(uint8_t q, uint8_t size, uint8_t rd, uint8_t rn, uint8_t rm)     { return a64s_3same(q, 1, size, 0x10, rd, rn, rm); }
A64S_INLINE uint32_t a64s_mul(uint8_t q, uint8_t size, uint8_t rd, uint8_t rn, uint8_t rm)     { return a64s_3same(q, 0, size, 0x13, rd, rn, rm); }
A64S_INLINE uint32_t a64s_mla(uint8_t q, uint8_t size, uint8_t rd, uint8_t rn, uint8_t rm)     { return a64s_3same(q, 0, size, 0x12, rd, rn, rm); }
A64S_INLINE uint32_t a64s_mls(uint8_t q, uint8_t size, uint8_t rd, uint8_t rn, uint8_t rm)     { return a64s_3same(q, 1, size, 0x12, rd, rn, rm); }
A64S_INLINE uint32_t a64s_sqadd(uint8_t q, uint8_t size, uint8_t rd, uint8_t rn, uint8_t rm)   { return a64s_3same(q, 0, size, 0x01, rd, rn, rm); }
A64S_INLINE uint32_t a64s_uqadd(uint8_t q, uint8_t size, uint8_t rd, uint8_t rn, uint8_t rm)   { return a64s_3same(q, 1, size, 0x01, rd, rn, rm); }
A64S_INLINE uint32_t a64s_sqsub(uint8_t q, uint8_t size, uint8_t rd, uint8_t rn, uint8_t rm)   { return a64s_3same(q, 0, size, 0x05, rd, rn, rm); }
A64S_INLINE uint32_t a64s_uqsub(uint8_t q, uint8_t size, uint8_t rd, uint8_t rn, uint8_t rm)   { return a64s_3same(q, 1, size, 0x05, rd, rn, rm); }
A64S_INLINE uint32_t a64s_cmeq(uint8_t q, uint8_t size, uint8_t rd, uint8_t rn, uint8_t rm)    { return a64s_3same(q, 1, size, 0x11, rd, rn, rm); }
A64S_INLINE uint32_t a64s_cmgt(uint8_t q, uint8_t size, uint8_t rd, uint8_t rn, uint8_t rm)    { return a64s_3same(q, 0, size, 0x06, rd, rn, rm); }
A64S_INLINE uint32_t a64s_cmge(uint8_t q, uint8_t size, uint8_t rd, uint8_t rn, uint8_t rm)    { return a64s_3same(q, 0, size, 0x07, rd, rn, rm); }
A64S_INLINE uint32_t a64s_cmhi(uint8_t q, uint8_t size, uint8_t rd, uint8_t rn, uint8_t rm)    { return a64s_3same(q, 1, size, 0x06, rd, rn, rm); }
A64S_INLINE uint32_t a64s_cmhs(uint8_t q, uint8_t size, uint8_t rd, uint8_t rn, uint8_t rm)    { return a64s_3same(q, 1, size, 0x07, rd, rn, rm); }
A64S_INLINE uint32_t a64s_smin(uint8_t q, uint8_t size, uint8_t rd, uint8_t rn, uint8_t rm)    { return a64s_3same(q, 0, size, 0x0D, rd, rn, rm); }
A64S_INLINE uint32_t a64s_smax(uint8_t q, uint8_t size, uint8_t rd, uint8_t rn, uint8_t rm)    { return a64s_3same(q, 0, size, 0x0C, rd, rn, rm); }
A64S_INLINE uint32_t a64s_umin(uint8_t q, uint8_t size, uint8_t rd, uint8_t rn, uint8_t rm)    { return a64s_3same(q, 1, size, 0x0D, rd, rn, rm); }
A64S_INLINE uint32_t a64s_umax(uint8_t q, uint8_t size, uint8_t rd, uint8_t rn, uint8_t rm)    { return a64s_3same(q, 1, size, 0x0C, rd, rn, rm); }
A64S_INLINE uint32_t a64s_sabd(uint8_t q, uint8_t size, uint8_t rd, uint8_t rn, uint8_t rm)    { return a64s_3same(q, 0, size, 0x0E, rd, rn, rm); }
A64S_INLINE uint32_t a64s_uabd(uint8_t q, uint8_t size, uint8_t rd, uint8_t rn, uint8_t rm)    { return a64s_3same(q, 1, size, 0x0E, rd, rn, rm); }
A64S_INLINE uint32_t a64s_srhadd(uint8_t q, uint8_t size, uint8_t rd, uint8_t rn, uint8_t rm)  { return a64s_3same(q, 0, size, 0x02, rd, rn, rm); }
A64S_INLINE uint32_t a64s_urhadd(uint8_t q, uint8_t size, uint8_t rd, uint8_t rn, uint8_t rm)  { return a64s_3same(q, 1, size, 0x02, rd, rn, rm); }
A64S_INLINE uint32_t a64s_sqrdmulh(uint8_t q, uint8_t size, uint8_t rd, uint8_t rn, uint8_t rm){ return a64s_3same(q, 1, size, 0x16, rd, rn, rm); }
A64S_INLINE uint32_t a64s_addp(uint8_t q, uint8_t size, uint8_t rd, uint8_t rn, uint8_t rm)    { return a64s_3same(q, 0, size, 0x17, rd, rn, rm); }
/* the bitwise ones carry their kind in the size field */
A64S_INLINE uint32_t a64s_and(uint8_t q, uint8_t rd, uint8_t rn, uint8_t rm)                   { return a64s_3same(q, 0, 0, 0x03, rd, rn, rm); }
A64S_INLINE uint32_t a64s_bic(uint8_t q, uint8_t rd, uint8_t rn, uint8_t rm)                   { return a64s_3same(q, 0, 1, 0x03, rd, rn, rm); }
A64S_INLINE uint32_t a64s_orr(uint8_t q, uint8_t rd, uint8_t rn, uint8_t rm)                   { return a64s_3same(q, 0, 2, 0x03, rd, rn, rm); }
A64S_INLINE uint32_t a64s_eor(uint8_t q, uint8_t rd, uint8_t rn, uint8_t rm)                   { return a64s_3same(q, 1, 0, 0x03, rd, rn, rm); }
A64S_INLINE uint32_t a64s_bsl(uint8_t q, uint8_t rd, uint8_t rn, uint8_t rm)                   { return a64s_3same(q, 1, 1, 0x03, rd, rn, rm); }
A64S_INLINE uint32_t a64s_mov(uint8_t q, uint8_t rd, uint8_t rn)                               { return a64s_orr(q, rd, rn, rn); }
/* float, 32-bit lanes (sz = 0): the "size" field is a:sz with a = the sub/min/gt/rsqrt kind */
A64S_INLINE uint32_t a64s_fadd(uint8_t q, uint8_t rd, uint8_t rn, uint8_t rm)    { return a64s_3same(q, 0, 0, 0x1A, rd, rn, rm); }
A64S_INLINE uint32_t a64s_fsub(uint8_t q, uint8_t rd, uint8_t rn, uint8_t rm)    { return a64s_3same(q, 0, 2, 0x1A, rd, rn, rm); }
A64S_INLINE uint32_t a64s_fmul(uint8_t q, uint8_t rd, uint8_t rn, uint8_t rm)    { return a64s_3same(q, 1, 0, 0x1B, rd, rn, rm); }
A64S_INLINE uint32_t a64s_fmla(uint8_t q, uint8_t rd, uint8_t rn, uint8_t rm)    { return a64s_3same(q, 0, 0, 0x19, rd, rn, rm); }
A64S_INLINE uint32_t a64s_fmls(uint8_t q, uint8_t rd, uint8_t rn, uint8_t rm)    { return a64s_3same(q, 0, 2, 0x19, rd, rn, rm); }
A64S_INLINE uint32_t a64s_fmax(uint8_t q, uint8_t rd, uint8_t rn, uint8_t rm)    { return a64s_3same(q, 0, 0, 0x1E, rd, rn, rm); }
A64S_INLINE uint32_t a64s_fmin(uint8_t q, uint8_t rd, uint8_t rn, uint8_t rm)    { return a64s_3same(q, 0, 2, 0x1E, rd, rn, rm); }
A64S_INLINE uint32_t a64s_fcmeq(uint8_t q, uint8_t rd, uint8_t rn, uint8_t rm)   { return a64s_3same(q, 0, 0, 0x1C, rd, rn, rm); }
A64S_INLINE uint32_t a64s_fcmge(uint8_t q, uint8_t rd, uint8_t rn, uint8_t rm)   { return a64s_3same(q, 1, 0, 0x1C, rd, rn, rm); }
A64S_INLINE uint32_t a64s_fcmgt(uint8_t q, uint8_t rd, uint8_t rn, uint8_t rm)   { return a64s_3same(q, 1, 2, 0x1C, rd, rn, rm); }
A64S_INLINE uint32_t a64s_frecps(uint8_t q, uint8_t rd, uint8_t rn, uint8_t rm)  { return a64s_3same(q, 0, 0, 0x1F, rd, rn, rm); }
A64S_INLINE uint32_t a64s_frsqrts(uint8_t q, uint8_t rd, uint8_t rn, uint8_t rm) { return a64s_3same(q, 0, 2, 0x1F, rd, rn, rm); }
A64S_INLINE uint32_t a64s_fdiv(uint8_t q, uint8_t rd, uint8_t rn, uint8_t rm)    { return a64s_3same(q, 1, 0, 0x1F, rd, rn, rm); }
A64S_INLINE uint32_t a64s_faddp(uint8_t q, uint8_t rd, uint8_t rn, uint8_t rm)   { return a64s_3same(q, 1, 0, 0x1A, rd, rn, rm); }
A64S_INLINE uint32_t a64s_fmaxp(uint8_t q, uint8_t rd, uint8_t rn, uint8_t rm)   { return a64s_3same(q, 1, 0, 0x1E, rd, rn, rm); }
A64S_INLINE uint32_t a64s_fminp(uint8_t q, uint8_t rd, uint8_t rn, uint8_t rm)   { return a64s_3same(q, 1, 2, 0x1E, rd, rn, rm); }

A64S_INLINE uint32_t a64s_2misc(uint8_t q, uint8_t u, uint8_t size, uint8_t opcode, uint8_t rd, uint8_t rn)
{
    return a64s_i32(0x0E200800u | A64S_Q(q) | A64S_U(u) | A64S_SZ(size) | ((uint32_t)(opcode & 31u) << 12) | A64S_RN(rn) | A64S_RD(rd));
}
A64S_INLINE uint32_t a64s_rev64(uint8_t q, uint8_t size, uint8_t rd, uint8_t rn)  { return a64s_2misc(q, 0, size, 0x00, rd, rn); }
A64S_INLINE uint32_t a64s_rev16(uint8_t q, uint8_t rd, uint8_t rn)                { return a64s_2misc(q, 0, 0, 0x01, rd, rn); }
A64S_INLINE uint32_t a64s_rev32(uint8_t q, uint8_t size, uint8_t rd, uint8_t rn)  { return a64s_2misc(q, 1, size, 0x00, rd, rn); }
A64S_INLINE uint32_t a64s_xtn(uint8_t q, uint8_t size, uint8_t rd, uint8_t rn)    { return a64s_2misc(q, 0, size, 0x12, rd, rn); }
A64S_INLINE uint32_t a64s_sqxtn(uint8_t q, uint8_t size, uint8_t rd, uint8_t rn)  { return a64s_2misc(q, 0, size, 0x14, rd, rn); }
A64S_INLINE uint32_t a64s_sqxtun(uint8_t q, uint8_t size, uint8_t rd, uint8_t rn) { return a64s_2misc(q, 1, size, 0x12, rd, rn); }
A64S_INLINE uint32_t a64s_uqxtn(uint8_t q, uint8_t size, uint8_t rd, uint8_t rn)  { return a64s_2misc(q, 1, size, 0x14, rd, rn); }
/* float, 32-bit lanes */
A64S_INLINE uint32_t a64s_fabs(uint8_t q, uint8_t rd, uint8_t rn)     { return a64s_2misc(q, 0, 2, 0x0F, rd, rn); }
A64S_INLINE uint32_t a64s_fneg(uint8_t q, uint8_t rd, uint8_t rn)     { return a64s_2misc(q, 1, 2, 0x0F, rd, rn); }
A64S_INLINE uint32_t a64s_fsqrt(uint8_t q, uint8_t rd, uint8_t rn)    { return a64s_2misc(q, 1, 2, 0x1F, rd, rn); }
A64S_INLINE uint32_t a64s_frecpe(uint8_t q, uint8_t rd, uint8_t rn)   { return a64s_2misc(q, 0, 2, 0x1D, rd, rn); }
A64S_INLINE uint32_t a64s_frsqrte(uint8_t q, uint8_t rd, uint8_t rn)  { return a64s_2misc(q, 1, 2, 0x1D, rd, rn); }
A64S_INLINE uint32_t a64s_scvtf(uint8_t q, uint8_t rd, uint8_t rn)    { return a64s_2misc(q, 0, 0, 0x1D, rd, rn); }   /* s32 -> f32 */
A64S_INLINE uint32_t a64s_fcvtzs(uint8_t q, uint8_t rd, uint8_t rn)   { return a64s_2misc(q, 0, 2, 0x1B, rd, rn); }   /* f32 -> s32, toward zero */
A64S_INLINE uint32_t a64s_fcvtl(uint8_t q, uint8_t rd, uint8_t rn)    { return a64s_2misc(q, 0, 0, 0x17, rd, rn); }   /* f16 -> f32 (q = the high half) */
A64S_INLINE uint32_t a64s_fcvtn(uint8_t q, uint8_t rd, uint8_t rn)    { return a64s_2misc(q, 0, 0, 0x16, rd, rn); }   /* f32 -> f16 */

A64S_INLINE uint32_t a64s_shimm(uint8_t q, uint8_t u, uint8_t immh_immb, uint8_t opcode, uint8_t rd, uint8_t rn)
{
    return a64s_i32(0x0F000400u | A64S_Q(q) | A64S_U(u) | ((uint32_t)(immh_immb & 0x7Fu) << 16) | ((uint32_t)(opcode & 31u) << 11) | A64S_RN(rn) | A64S_RD(rd));
}
A64S_INLINE uint32_t a64s_shl(uint8_t q, uint8_t size, uint8_t shift, uint8_t rd, uint8_t rn)   { return a64s_shimm(q, 0, (uint8_t)((8u << size) + shift), 0x0A, rd, rn); }
A64S_INLINE uint32_t a64s_ushr(uint8_t q, uint8_t size, uint8_t shift, uint8_t rd, uint8_t rn)  { return a64s_shimm(q, 1, (uint8_t)((16u << size) - shift), 0x00, rd, rn); }
A64S_INLINE uint32_t a64s_sshr(uint8_t q, uint8_t size, uint8_t shift, uint8_t rd, uint8_t rn)  { return a64s_shimm(q, 0, (uint8_t)((16u << size) - shift), 0x00, rd, rn); }
A64S_INLINE uint32_t a64s_srshr(uint8_t q, uint8_t size, uint8_t shift, uint8_t rd, uint8_t rn) { return a64s_shimm(q, 0, (uint8_t)((16u << size) - shift), 0x04, rd, rn); }
A64S_INLINE uint32_t a64s_sshll(uint8_t q, uint8_t size, uint8_t shift, uint8_t rd, uint8_t rn) { return a64s_shimm(q, 0, (uint8_t)((8u << size) + shift), 0x14, rd, rn); }
A64S_INLINE uint32_t a64s_ushll(uint8_t q, uint8_t size, uint8_t shift, uint8_t rd, uint8_t rn) { return a64s_shimm(q, 1, (uint8_t)((8u << size) + shift), 0x14, rd, rn); }
/* fixed-point conversions on 32-bit lanes: fbits 1..32 */
A64S_INLINE uint32_t a64s_scvtf_fixed(uint8_t q, uint8_t fbits, uint8_t rd, uint8_t rn)  { return a64s_shimm(q, 0, (uint8_t)(64u - fbits), 0x1C, rd, rn); }
A64S_INLINE uint32_t a64s_fcvtzs_fixed(uint8_t q, uint8_t fbits, uint8_t rd, uint8_t rn) { return a64s_shimm(q, 0, (uint8_t)(64u - fbits), 0x1F, rd, rn); }

A64S_INLINE uint32_t a64s_perm(uint8_t q, uint8_t size, uint8_t opcode, uint8_t rd, uint8_t rn, uint8_t rm)
{
    return a64s_i32(0x0E000800u | A64S_Q(q) | A64S_SZ(size) | A64S_RM(rm) | ((uint32_t)(opcode & 7u) << 12) | A64S_RN(rn) | A64S_RD(rd));
}
A64S_INLINE uint32_t a64s_uzp1(uint8_t q, uint8_t size, uint8_t rd, uint8_t rn, uint8_t rm) { return a64s_perm(q, size, 1, rd, rn, rm); }
A64S_INLINE uint32_t a64s_trn1(uint8_t q, uint8_t size, uint8_t rd, uint8_t rn, uint8_t rm) { return a64s_perm(q, size, 2, rd, rn, rm); }
A64S_INLINE uint32_t a64s_zip1(uint8_t q, uint8_t size, uint8_t rd, uint8_t rn, uint8_t rm) { return a64s_perm(q, size, 3, rd, rn, rm); }
A64S_INLINE uint32_t a64s_uzp2(uint8_t q, uint8_t size, uint8_t rd, uint8_t rn, uint8_t rm) { return a64s_perm(q, size, 5, rd, rn, rm); }
A64S_INLINE uint32_t a64s_trn2(uint8_t q, uint8_t size, uint8_t rd, uint8_t rn, uint8_t rm) { return a64s_perm(q, size, 6, rd, rn, rm); }
A64S_INLINE uint32_t a64s_zip2(uint8_t q, uint8_t size, uint8_t rd, uint8_t rn, uint8_t rm) { return a64s_perm(q, size, 7, rd, rn, rm); }

A64S_INLINE uint32_t a64s_ext(uint8_t q, uint8_t index, uint8_t rd, uint8_t rn, uint8_t rm)
{
    return a64s_i32(0x2E000000u | A64S_Q(q) | A64S_RM(rm) | ((uint32_t)(index & 15u) << 11) | A64S_RN(rn) | A64S_RD(rd));
}
/* TBL Vd.16B, {Vn.16B, Vn+1.16B}, Vm.16B (two consecutive table registers; rn names the first) */
A64S_INLINE uint32_t a64s_tbl2(uint8_t q, uint8_t rd, uint8_t rn, uint8_t rm)
{
    return a64s_i32(0x0E002000u | A64S_Q(q) | A64S_RM(rm) | A64S_RN(rn) | A64S_RD(rd));
}
A64S_INLINE uint32_t a64s_tbl1(uint8_t q, uint8_t rd, uint8_t rn, uint8_t rm)
{
    return a64s_i32(0x0E000000u | A64S_Q(q) | A64S_RM(rm) | A64S_RN(rn) | A64S_RD(rd));
}

A64S_INLINE uint32_t a64s_dup_gen(uint8_t q, uint8_t size, uint8_t rd, uint8_t rn)
{
    return a64s_i32(0x0E000C00u | A64S_Q(q) | ((uint32_t)(1u << size) << 16) | A64S_RN(rn) | A64S_RD(rd));
}
/* INS Vd.Ts[index], Wn/Xn: imm5 = (index << (size + 1)) | (1 << size) */
A64S_INLINE uint32_t a64s_ins_gen(uint8_t size, uint8_t index, uint8_t rd, uint8_t rn)
{
    return a64s_i32(0x4E001C00u | ((uint32_t)(((index << (size + 1u)) | (1u << size)) & 31u) << 16) | A64S_RN(rn) | A64S_RD(rd));
}
/* UMOV Wd/Xd, Vn.Ts[index] (Xd for 64-bit lanes: q = 1) */
A64S_INLINE uint32_t a64s_umov(uint8_t size, uint8_t index, uint8_t rd, uint8_t rn)
{
    return a64s_i32(0x0E003C00u | A64S_Q(size == 3u) | ((uint32_t)(((index << (size + 1u)) | (1u << size)) & 31u) << 16) | A64S_RN(rn) | A64S_RD(rd));
}
A64S_INLINE uint32_t a64s_fmov_d_x(uint8_t vd, uint8_t xn) { return a64s_i32(0x9E670000u | A64S_RN(xn) | A64S_RD(vd)); }
A64S_INLINE uint32_t a64s_fmov_x_d(uint8_t xd, uint8_t vn) { return a64s_i32(0x9E660000u | A64S_RN(vn) | A64S_RD(xd)); }
/* MOVI Vd.2D, #0: the whole register zeroed */
A64S_INLINE uint32_t a64s_zero(uint8_t rd) { return a64s_i32(0x6F00E400u | A64S_RD(rd)); }

A64S_INLINE uint32_t a64s_ldr_q(uint8_t rt, uint8_t rn, uint16_t offset) { return a64s_i32(0x3DC00000u | ((uint32_t)((offset >> 4) & 0xFFFu) << 10) | A64S_RN(rn) | A64S_RD(rt)); }
A64S_INLINE uint32_t a64s_str_q(uint8_t rt, uint8_t rn, uint16_t offset) { return a64s_i32(0x3D800000u | ((uint32_t)((offset >> 4) & 0xFFFu) << 10) | A64S_RN(rn) | A64S_RD(rt)); }
A64S_INLINE uint32_t a64s_ldr_d(uint8_t rt, uint8_t rn, uint16_t offset) { return a64s_i32(0xFD400000u | ((uint32_t)((offset >> 3) & 0xFFFu) << 10) | A64S_RN(rn) | A64S_RD(rt)); }
A64S_INLINE uint32_t a64s_str_d(uint8_t rt, uint8_t rn, uint16_t offset) { return a64s_i32(0xFD000000u | ((uint32_t)((offset >> 3) & 0xFFFu) << 10) | A64S_RN(rn) | A64S_RD(rt)); }
/* PC-relative literals (offset in words, signed 19 bits) */
A64S_INLINE uint32_t a64s_ldr_q_lit(uint8_t rt, int32_t offset19) { return a64s_i32(0x9C000000u | (((uint32_t)offset19 & 0x7FFFFu) << 5) | A64S_RD(rt)); }
A64S_INLINE uint32_t a64s_ldr_d_lit(uint8_t rt, int32_t offset19) { return a64s_i32(0x5C000000u | (((uint32_t)offset19 & 0x7FFFFu) << 5) | A64S_RD(rt)); }

A64S_INLINE uint32_t a64s_smull(uint8_t q, uint8_t size, uint8_t rd, uint8_t rn, uint8_t rm) { return a64s_i32(0x0E20C000u | A64S_Q(q) | A64S_SZ(size) | A64S_RM(rm) | A64S_RN(rn) | A64S_RD(rd)); }
A64S_INLINE uint32_t a64s_umull(uint8_t q, uint8_t size, uint8_t rd, uint8_t rn, uint8_t rm) { return a64s_i32(0x2E20C000u | A64S_Q(q) | A64S_SZ(size) | A64S_RM(rm) | A64S_RN(rn) | A64S_RD(rd)); }
A64S_INLINE uint32_t a64s_sdot(uint8_t q, uint8_t rd, uint8_t rn, uint8_t rm) { return a64s_i32(0x0E809400u | A64S_Q(q) | A64S_RM(rm) | A64S_RN(rn) | A64S_RD(rd)); }
A64S_INLINE uint32_t a64s_udot(uint8_t q, uint8_t rd, uint8_t rn, uint8_t rm) { return a64s_i32(0x2E809400u | A64S_Q(q) | A64S_RM(rm) | A64S_RN(rn) | A64S_RD(rd)); }
A64S_INLINE uint32_t a64s_aese(uint8_t rd, uint8_t rn) { return a64s_i32(0x4E284800u | A64S_RN(rn) | A64S_RD(rd)); }
A64S_INLINE uint32_t a64s_aesd(uint8_t rd, uint8_t rn) { return a64s_i32(0x4E285800u | A64S_RN(rn) | A64S_RD(rd)); }

A64S_INLINE uint32_t a64s_not(uint8_t q, uint8_t rd, uint8_t rn)                  { return a64s_2misc(q, 1, 0, 0x05, rd, rn); }
A64S_INLINE uint32_t a64s_orn(uint8_t q, uint8_t rd, uint8_t rn, uint8_t rm)      { return a64s_3same(q, 0, 3, 0x03, rd, rn, rm); }   /* Vn | ~Vm */
A64S_INLINE uint32_t a64s_ones(uint8_t rd)                                        { return a64s_i32(0x6F07E7E0u | A64S_RD(rd)); }      /* MOVI Vd.2D, #0xFFFFFFFFFFFFFFFF */
A64S_INLINE uint32_t a64s_fmov_s(uint8_t rd, uint8_t rn)                          { return a64s_i32(0x1E204000u | A64S_RN(rn) | A64S_RD(rd)); }   /* FMOV Sd, Sn: bits 127:32 cleared */
/* INS Vd.Ts[dst], Vn.Ts[src]: imm5 = (dst << (size + 1)) | (1 << size), imm4 = src << size */
A64S_INLINE uint32_t a64s_ins_elem(uint8_t size, uint8_t dst, uint8_t src, uint8_t rd, uint8_t rn)
{
    return a64s_i32(0x6E000400u | ((uint32_t)(((dst << (size + 1u)) | (1u << size)) & 31u) << 16) | ((uint32_t)((src << size) & 15u) << 11) | A64S_RN(rn) | A64S_RD(rd));
}
A64S_INLINE uint32_t a64s_shrn(uint8_t q, uint8_t size, uint8_t shift, uint8_t rd, uint8_t rn) { return a64s_shimm(q, 0, (uint8_t)((16u << size) - shift), 0x10, rd, rn); }

A64S_INLINE uint32_t a64s_tbz(uint8_t rt, uint8_t bit, int16_t offset14)
{
    return a64s_i32(0x36000000u | ((uint32_t)(bit & 32u) << 26) | ((uint32_t)(bit & 31u) << 19) | (((uint32_t)offset14 & 0x3FFFu) << 5) | A64S_RD(rt));
}
A64S_INLINE uint32_t a64s_tbnz(uint8_t rt, uint8_t bit, int16_t offset14)
{
    return a64s_i32(0x37000000u | ((uint32_t)(bit & 32u) << 26) | ((uint32_t)(bit & 31u) << 19) | (((uint32_t)offset14 & 0x3FFFu) << 5) | A64S_RD(rt));
}

#endif /* BM25_A64SIMD_H */
