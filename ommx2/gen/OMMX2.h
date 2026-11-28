/*
    Copyright © 2026 Ruben Aparicio (@raparici)

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

/* OMMX2: the decoder tables and the instruction length rule (generated from the ISA table). */

#ifndef OMMX2_H
#define OMMX2_H
#include <stdint.h>

#define OMMX2_NAME              "OMMX2"
#define OMMX2_IDENT_VERSION     2u
#define OMMX2_NREGS             16u
#define OMMX2_RESIDENT_A9       8u
#define OMMX2_RESIDENT_A76      12u
#define OMMX2_FEAT_INT        (1u << 0)   /* integer and data-movement base groups */
#define OMMX2_FEAT_FLOAT      (1u << 1)   /* the binary32 float base group */
#define OMMX2_FEAT_FMA        (1u << 2)   /* OFFMA/OFFMS fused multiply-add */
#define OMMX2_FEAT_DIVSQRT    (1u << 3)   /* OFDIV/OFSQRT in one host instruction (informational: both hosts answer them) */
#define OMMX2_FEAT_ONCALL     (1u << 4)   /* ONCALL */
#define OMMX2_FEAT_QUERY      (1u << 5)   /* OQUERY/OSAVE/ORESTORE */
#define OMMX2_FEAT_F16DOT     (1u << 6)   /* OFCVTH/OFCVTHN and OSDOT/OUDOT */
#define OMMX2_FEAT_CRYPTO     (1u << 7)   /* OAESE/OAESD (the Agilex 5's crypto extension, if enabled) */
#define OMMX2_IDENT_WORD(resident, features) \
    ((OMMX2_IDENT_VERSION << 24) | (OMMX2_NREGS << 16) | (((uint32_t)(resident) & 15u) << 12) | ((uint32_t)(features) & 0xFFFu))

#define OMMX2_BLOCK_MASK        0xFE00u
#define OMMX2_BLOCK             0xFC00u
#define OMMX2_IS_BLOCK(w1)      (((w1) & OMMX2_BLOCK_MASK) == OMMX2_BLOCK)
#define OMMX2_W1_W(w1)          (((w1) >> 8) & 1u)      /* 0 = .D (64-bit)  1 = .Q (128-bit) */
#define OMMX2_W1_S(w1)          (((w1) >> 6) & 3u)
#define OMMX2_W1_VEA(w1)        ((w1) & 0x3Fu)
#define OMMX2_W2_REGB(w2)       (((w2) >> 12) & 0xFu)
#define OMMX2_W2_REGD(w2)       (((w2) >> 8) & 0xFu)
#define OMMX2_W2_OP(w2)         ((w2) & 0xFFu)
#define OMMX2_W_D               0u
#define OMMX2_W_Q               1u
#define OMMX2_S_B               0u
#define OMMX2_S_W               1u
#define OMMX2_S_L               2u
#define OMMX2_S_Q               3u
#define OMMX2_VEA_IMM           0x3Cu
#define OMMX2_VEA_SPLAT         0x3Du
#define OMMX2_VEA_SCALAR        0x3Eu   /* scalar from Dn: one word whose low nibble names Dn */
#define OMMX2_VEA_IS_VREG(vea)  (((vea) & 0x30u) == 0u)
#define OMMX2_VEA_VREG(vea)     ((vea) & 0xFu)
/* ONCALL #id: the v1 encoding, unchanged: $FD3C $00E1 id */
#define OMMX2_ONCALL_W1         0xFD3Cu
#define OMMX2_ONCALL_W2         0x00E1u
#define OMMX2_ONCALL_WORDS      3u

enum ommx2_op {
    OMMX2_OP_OLOAD     = 0x01,
    OMMX2_OP_OSTORE    = 0x02,
    OMMX2_OP_OSTOREM   = 0x03,
    OMMX2_OP_OMOVE     = 0x04,
    OMMX2_OP_ODUP      = 0x05,
    OMMX2_OP_OINS      = 0x06,
    OMMX2_OP_OEXT      = 0x07,
    OMMX2_OP_OEXTQ     = 0x08,
    OMMX2_OP_OADD      = 0x10,
    OMMX2_OP_OSUB      = 0x11,
    OMMX2_OP_OADDS     = 0x12,
    OMMX2_OP_OSUBS     = 0x13,
    OMMX2_OP_OADDU     = 0x14,
    OMMX2_OP_OSUBU     = 0x15,
    OMMX2_OP_OMUL      = 0x16,
    OMMX2_OP_OMULH     = 0x17,
    OMMX2_OP_OMUL88    = 0x18,
    OMMX2_OP_OMLA      = 0x19,
    OMMX2_OP_OMLS      = 0x1A,
    OMMX2_OP_OMULLS    = 0x1B,
    OMMX2_OP_OMULLU    = 0x1C,
    OMMX2_OP_OQRDMULH  = 0x1D,
    OMMX2_OP_OMINS     = 0x1E,
    OMMX2_OP_OMAXS     = 0x1F,
    OMMX2_OP_OMINU     = 0x20,
    OMMX2_OP_OMAXU     = 0x21,
    OMMX2_OP_OABDS     = 0x22,
    OMMX2_OP_OABDU     = 0x23,
    OMMX2_OP_OAVGS     = 0x24,
    OMMX2_OP_OAVGU     = 0x25,
    OMMX2_OP_OCMPEQ    = 0x26,
    OMMX2_OP_OCMPGT    = 0x27,
    OMMX2_OP_OCMPGE    = 0x28,
    OMMX2_OP_OCMPHI    = 0x29,
    OMMX2_OP_OCMPHS    = 0x2A,
    OMMX2_OP_OAND      = 0x2B,
    OMMX2_OP_OOR       = 0x2C,
    OMMX2_OP_OEOR      = 0x2D,
    OMMX2_OP_OANDN     = 0x2E,
    OMMX2_OP_OBSL      = 0x2F,
    OMMX2_OP_OSLL      = 0x30,
    OMMX2_OP_OSRL      = 0x31,
    OMMX2_OP_OSRA      = 0x32,
    OMMX2_OP_OSRAR     = 0x33,
    OMMX2_OP_OPADD     = 0x34,
    OMMX2_OP_OPACKS    = 0x35,
    OMMX2_OP_OPACKU    = 0x36,
    OMMX2_OP_OUNPKSL   = 0x37,
    OMMX2_OP_OUNPKSH   = 0x38,
    OMMX2_OP_OUNPKUL   = 0x39,
    OMMX2_OP_OUNPKUH   = 0x3A,
    OMMX2_OP_OZIPL     = 0x3B,
    OMMX2_OP_OZIPH     = 0x3C,
    OMMX2_OP_OUZPL     = 0x3D,
    OMMX2_OP_OUZPH     = 0x3E,
    OMMX2_OP_OTRNL     = 0x3F,
    OMMX2_OP_OTRNH     = 0x40,
    OMMX2_OP_OREV16    = 0x41,
    OMMX2_OP_OREV32    = 0x42,
    OMMX2_OP_OREV64    = 0x43,
    OMMX2_OP_OTBL      = 0x44,
    OMMX2_OP_OPERM     = 0x45,
    OMMX2_OP_OMINT     = 0x46,
    OMMX2_OP_OC2P      = 0x47,
    OMMX2_OP_OFADD     = 0x60,
    OMMX2_OP_OFSUB     = 0x61,
    OMMX2_OP_OFMUL     = 0x62,
    OMMX2_OP_OFMLA     = 0x63,
    OMMX2_OP_OFMLS     = 0x64,
    OMMX2_OP_OFMIN     = 0x65,
    OMMX2_OP_OFMAX     = 0x66,
    OMMX2_OP_OFABS     = 0x67,
    OMMX2_OP_OFNEG     = 0x68,
    OMMX2_OP_OFCMPEQ   = 0x69,
    OMMX2_OP_OFCMPGT   = 0x6A,
    OMMX2_OP_OFCMPGE   = 0x6B,
    OMMX2_OP_OFRECPE   = 0x6C,
    OMMX2_OP_OFRECPS   = 0x6D,
    OMMX2_OP_OFRSQRTE  = 0x6E,
    OMMX2_OP_OFRSQRTS  = 0x6F,
    OMMX2_OP_OFCVTFS   = 0x70,
    OMMX2_OP_OFCVTSF   = 0x71,
    OMMX2_OP_OFDIV     = 0x72,
    OMMX2_OP_OFSQRT    = 0x73,
    OMMX2_OP_OFDOT     = 0x74,
    OMMX2_OP_OFPADD    = 0x75,
    OMMX2_OP_OFPMIN    = 0x76,
    OMMX2_OP_OFPMAX    = 0x77,
    OMMX2_OP_OFFMA     = 0x80,
    OMMX2_OP_OFFMS     = 0x81,
    OMMX2_OP_OFCVTH    = 0x82,
    OMMX2_OP_OFCVTHN   = 0x83,
    OMMX2_OP_OSDOT     = 0x84,
    OMMX2_OP_OUDOT     = 0x85,
    OMMX2_OP_OAESE     = 0x86,
    OMMX2_OP_OAESD     = 0x87,
    OMMX2_OP_OIDENT    = 0xE0,
    OMMX2_OP_ONCALL    = 0xE1,
    OMMX2_OP_OQUERY    = 0xE2,
    OMMX2_OP_OSAVE     = 0xE3,
    OMMX2_OP_ORESTORE  = 0xE4,
};

enum ommx2_shape {
    OMMX2_SH_DBV    ,
    OMMX2_SH_DV     , /* D <- f(VEA)                         (B unused) */
    OMMX2_SH_DB     , /* D <- f(B)                           (VEA unused, must be 000000) */
    OMMX2_SH_VB     , /* VEA <- B                            (a store; D unused) */
    OMMX2_SH_VBM    , /* VEA <- B masked by D's bytes        (OSTOREM: bit 7 of a mask byte = write that byte) */
    OMMX2_SH_INS    ,
    OMMX2_SH_EXT    ,
    OMMX2_SH_DBVN   , /* D <- bytes n.. of B:VEA             (n in the extra word) */
    OMMX2_SH_DBVSH  ,
    OMMX2_SH_PERM   , /* D <- 16 nibbles of mask32 select 8 bytes of B:VEA   (.D only; mask32 = the two extra words) */
    OMMX2_SH_MINT   , /* D <- tt(D, B, VEA)                  (the 8-bit truth table in the extra word) */
    OMMX2_SH_SYS    , /* system op: the fields as the op states */
};

enum ommx2_group { OMMX2_G_MOVE, OMMX2_G_INT, OMMX2_G_FLOAT, OMMX2_G_FMA, OMMX2_G_F16, OMMX2_G_DOT, OMMX2_G_CRYPTO, OMMX2_G_SYS };

struct ommx2_opdesc {
    const char *name;
    uint8_t num;
    uint8_t shape;      /* enum ommx2_shape */
    uint8_t widths;     /* bit 0 = .D allowed, bit 1 = .Q allowed */
    uint8_t sizes;
    uint8_t extra;      /* immediate words after word 2, before the EA's extension words */
    uint8_t stage;
    uint8_t feature;    /* OIDENT feature bit the op belongs to, 0xFF = none (system) */
    uint8_t group;      /* enum ommx2_group */
};

struct ommx2_insn {
    uint16_t w1, w2;
    uint8_t op, w, s, regb, regd, vea, mode, reg;
    uint8_t shape, extra, ea_words;
    uint8_t known;      /* the op number is in the table */
    uint8_t valid;
    uint8_t length;     /* total words: 2 + extra + ea_words (the length rule) */
    const struct ommx2_opdesc *desc;
};

extern const struct ommx2_opdesc ommx2_ops[256];
int ommx2_decode(uint16_t w1, uint16_t w2, const uint16_t *ext, uint16_t (*rd)(const uint16_t *), struct ommx2_insn *out);
int ommx2_length(uint16_t w1, uint16_t w2, const uint16_t *ext, uint16_t (*rd)(const uint16_t *));
int ommx2_ea_words(uint8_t vea, uint8_t w, uint8_t shape, const uint16_t *ext, uint16_t (*rd)(const uint16_t *));

#ifdef OMMX2_IMPLEMENTATION
const struct ommx2_opdesc ommx2_ops[256] = {
    [0x01] = { "OLOAD", 0x01, OMMX2_SH_DV, 0x3, 0xF, 0, 2, 0x00, OMMX2_G_MOVE },
    [0x02] = { "OSTORE", 0x02, OMMX2_SH_VB, 0x3, 0xF, 0, 2, 0x00, OMMX2_G_MOVE },
    [0x03] = { "OSTOREM", 0x03, OMMX2_SH_VBM, 0x3, 0xF, 0, 2, 0x00, OMMX2_G_MOVE },
    [0x04] = { "OMOVE", 0x04, OMMX2_SH_DB, 0x3, 0xF, 0, 2, 0x00, OMMX2_G_MOVE },
    [0x05] = { "ODUP", 0x05, OMMX2_SH_DV, 0x3, 0xF, 0, 2, 0x00, OMMX2_G_MOVE },
    [0x06] = { "OINS", 0x06, OMMX2_SH_INS, 0x3, 0xF, 0, 2, 0x00, OMMX2_G_MOVE },
    [0x07] = { "OEXT", 0x07, OMMX2_SH_EXT, 0x3, 0xF, 0, 2, 0x00, OMMX2_G_MOVE },
    [0x08] = { "OEXTQ", 0x08, OMMX2_SH_DBVN, 0x3, 0xF, 1, 2, 0x00, OMMX2_G_MOVE },
    [0x10] = { "OADD", 0x10, OMMX2_SH_DBV, 0x3, 0xF, 0, 2, 0x00, OMMX2_G_INT },
    [0x11] = { "OSUB", 0x11, OMMX2_SH_DBV, 0x3, 0xF, 0, 2, 0x00, OMMX2_G_INT },
    [0x12] = { "OADDS", 0x12, OMMX2_SH_DBV, 0x3, 0xF, 0, 2, 0x00, OMMX2_G_INT },
    [0x13] = { "OSUBS", 0x13, OMMX2_SH_DBV, 0x3, 0xF, 0, 2, 0x00, OMMX2_G_INT },
    [0x14] = { "OADDU", 0x14, OMMX2_SH_DBV, 0x3, 0xF, 0, 2, 0x00, OMMX2_G_INT },
    [0x15] = { "OSUBU", 0x15, OMMX2_SH_DBV, 0x3, 0xF, 0, 2, 0x00, OMMX2_G_INT },
    [0x16] = { "OMUL", 0x16, OMMX2_SH_DBV, 0x3, 0x7, 0, 2, 0x00, OMMX2_G_INT },
    [0x17] = { "OMULH", 0x17, OMMX2_SH_DBV, 0x3, 0x6, 0, 2, 0x00, OMMX2_G_INT },
    [0x18] = { "OMUL88", 0x18, OMMX2_SH_DBV, 0x3, 0x2, 0, 2, 0x00, OMMX2_G_INT },
    [0x19] = { "OMLA", 0x19, OMMX2_SH_DBV, 0x3, 0x7, 0, 2, 0x00, OMMX2_G_INT },
    [0x1A] = { "OMLS", 0x1A, OMMX2_SH_DBV, 0x3, 0x7, 0, 2, 0x00, OMMX2_G_INT },
    [0x1B] = { "OMULLS", 0x1B, OMMX2_SH_DBV, 0x2, 0x7, 0, 2, 0x00, OMMX2_G_INT },
    [0x1C] = { "OMULLU", 0x1C, OMMX2_SH_DBV, 0x2, 0x7, 0, 2, 0x00, OMMX2_G_INT },
    [0x1D] = { "OQRDMULH", 0x1D, OMMX2_SH_DBV, 0x3, 0x6, 0, 2, 0x00, OMMX2_G_INT },
    [0x1E] = { "OMINS", 0x1E, OMMX2_SH_DBV, 0x3, 0x7, 0, 2, 0x00, OMMX2_G_INT },
    [0x1F] = { "OMAXS", 0x1F, OMMX2_SH_DBV, 0x3, 0x7, 0, 2, 0x00, OMMX2_G_INT },
    [0x20] = { "OMINU", 0x20, OMMX2_SH_DBV, 0x3, 0x7, 0, 2, 0x00, OMMX2_G_INT },
    [0x21] = { "OMAXU", 0x21, OMMX2_SH_DBV, 0x3, 0x7, 0, 2, 0x00, OMMX2_G_INT },
    [0x22] = { "OABDS", 0x22, OMMX2_SH_DBV, 0x3, 0x7, 0, 2, 0x00, OMMX2_G_INT },
    [0x23] = { "OABDU", 0x23, OMMX2_SH_DBV, 0x3, 0x7, 0, 2, 0x00, OMMX2_G_INT },
    [0x24] = { "OAVGS", 0x24, OMMX2_SH_DBV, 0x3, 0x7, 0, 2, 0x00, OMMX2_G_INT },
    [0x25] = { "OAVGU", 0x25, OMMX2_SH_DBV, 0x3, 0x7, 0, 2, 0x00, OMMX2_G_INT },
    [0x26] = { "OCMPEQ", 0x26, OMMX2_SH_DBV, 0x3, 0x7, 0, 2, 0x00, OMMX2_G_INT },
    [0x27] = { "OCMPGT", 0x27, OMMX2_SH_DBV, 0x3, 0x7, 0, 2, 0x00, OMMX2_G_INT },
    [0x28] = { "OCMPGE", 0x28, OMMX2_SH_DBV, 0x3, 0x7, 0, 2, 0x00, OMMX2_G_INT },
    [0x29] = { "OCMPHI", 0x29, OMMX2_SH_DBV, 0x3, 0x7, 0, 2, 0x00, OMMX2_G_INT },
    [0x2A] = { "OCMPHS", 0x2A, OMMX2_SH_DBV, 0x3, 0x7, 0, 2, 0x00, OMMX2_G_INT },
    [0x2B] = { "OAND", 0x2B, OMMX2_SH_DBV, 0x3, 0xF, 0, 2, 0x00, OMMX2_G_INT },
    [0x2C] = { "OOR", 0x2C, OMMX2_SH_DBV, 0x3, 0xF, 0, 2, 0x00, OMMX2_G_INT },
    [0x2D] = { "OEOR", 0x2D, OMMX2_SH_DBV, 0x3, 0xF, 0, 2, 0x00, OMMX2_G_INT },
    [0x2E] = { "OANDN", 0x2E, OMMX2_SH_DBV, 0x3, 0xF, 0, 2, 0x00, OMMX2_G_INT },
    [0x2F] = { "OBSL", 0x2F, OMMX2_SH_DBV, 0x3, 0xF, 0, 2, 0x00, OMMX2_G_INT },
    [0x30] = { "OSLL", 0x30, OMMX2_SH_DBVSH, 0x3, 0xF, 0, 2, 0x00, OMMX2_G_INT },
    [0x31] = { "OSRL", 0x31, OMMX2_SH_DBVSH, 0x3, 0xF, 0, 2, 0x00, OMMX2_G_INT },
    [0x32] = { "OSRA", 0x32, OMMX2_SH_DBVSH, 0x3, 0xF, 0, 2, 0x00, OMMX2_G_INT },
    [0x33] = { "OSRAR", 0x33, OMMX2_SH_DBVSH, 0x3, 0xF, 0, 2, 0x00, OMMX2_G_INT },
    [0x34] = { "OPADD", 0x34, OMMX2_SH_DBV, 0x3, 0x7, 0, 2, 0x00, OMMX2_G_INT },
    [0x35] = { "OPACKS", 0x35, OMMX2_SH_DBV, 0x3, 0xE, 0, 2, 0x00, OMMX2_G_INT },
    [0x36] = { "OPACKU", 0x36, OMMX2_SH_DBV, 0x3, 0xE, 0, 2, 0x00, OMMX2_G_INT },
    [0x37] = { "OUNPKSL", 0x37, OMMX2_SH_DV, 0x3, 0x7, 0, 2, 0x00, OMMX2_G_INT },
    [0x38] = { "OUNPKSH", 0x38, OMMX2_SH_DV, 0x3, 0x7, 0, 2, 0x00, OMMX2_G_INT },
    [0x39] = { "OUNPKUL", 0x39, OMMX2_SH_DV, 0x3, 0x7, 0, 2, 0x00, OMMX2_G_INT },
    [0x3A] = { "OUNPKUH", 0x3A, OMMX2_SH_DV, 0x3, 0x7, 0, 2, 0x00, OMMX2_G_INT },
    [0x3B] = { "OZIPL", 0x3B, OMMX2_SH_DBV, 0x3, 0x7, 0, 2, 0x00, OMMX2_G_INT },
    [0x3C] = { "OZIPH", 0x3C, OMMX2_SH_DBV, 0x3, 0x7, 0, 2, 0x00, OMMX2_G_INT },
    [0x3D] = { "OUZPL", 0x3D, OMMX2_SH_DBV, 0x3, 0x7, 0, 2, 0x00, OMMX2_G_INT },
    [0x3E] = { "OUZPH", 0x3E, OMMX2_SH_DBV, 0x3, 0x7, 0, 2, 0x00, OMMX2_G_INT },
    [0x3F] = { "OTRNL", 0x3F, OMMX2_SH_DBV, 0x3, 0x7, 0, 2, 0x00, OMMX2_G_INT },
    [0x40] = { "OTRNH", 0x40, OMMX2_SH_DBV, 0x3, 0x7, 0, 2, 0x00, OMMX2_G_INT },
    [0x41] = { "OREV16", 0x41, OMMX2_SH_DB, 0x3, 0xF, 0, 2, 0x00, OMMX2_G_INT },
    [0x42] = { "OREV32", 0x42, OMMX2_SH_DB, 0x3, 0xF, 0, 2, 0x00, OMMX2_G_INT },
    [0x43] = { "OREV64", 0x43, OMMX2_SH_DB, 0x3, 0xF, 0, 2, 0x00, OMMX2_G_INT },
    [0x44] = { "OTBL", 0x44, OMMX2_SH_DBV, 0x3, 0xF, 0, 2, 0x00, OMMX2_G_INT },
    [0x45] = { "OPERM", 0x45, OMMX2_SH_PERM, 0x1, 0xF, 2, 2, 0x00, OMMX2_G_INT },
    [0x46] = { "OMINT", 0x46, OMMX2_SH_MINT, 0x3, 0xF, 1, 2, 0x00, OMMX2_G_INT },
    [0x47] = { "OC2P", 0x47, OMMX2_SH_DB, 0x3, 0xF, 0, 2, 0x00, OMMX2_G_INT },
    [0x60] = { "OFADD", 0x60, OMMX2_SH_DBV, 0x3, 0x4, 0, 3, 0x01, OMMX2_G_FLOAT },
    [0x61] = { "OFSUB", 0x61, OMMX2_SH_DBV, 0x3, 0x4, 0, 3, 0x01, OMMX2_G_FLOAT },
    [0x62] = { "OFMUL", 0x62, OMMX2_SH_DBV, 0x3, 0x4, 0, 3, 0x01, OMMX2_G_FLOAT },
    [0x63] = { "OFMLA", 0x63, OMMX2_SH_DBV, 0x3, 0x4, 0, 3, 0x01, OMMX2_G_FLOAT },
    [0x64] = { "OFMLS", 0x64, OMMX2_SH_DBV, 0x3, 0x4, 0, 3, 0x01, OMMX2_G_FLOAT },
    [0x65] = { "OFMIN", 0x65, OMMX2_SH_DBV, 0x3, 0x4, 0, 3, 0x01, OMMX2_G_FLOAT },
    [0x66] = { "OFMAX", 0x66, OMMX2_SH_DBV, 0x3, 0x4, 0, 3, 0x01, OMMX2_G_FLOAT },
    [0x67] = { "OFABS", 0x67, OMMX2_SH_DB, 0x3, 0x4, 0, 3, 0x01, OMMX2_G_FLOAT },
    [0x68] = { "OFNEG", 0x68, OMMX2_SH_DB, 0x3, 0x4, 0, 3, 0x01, OMMX2_G_FLOAT },
    [0x69] = { "OFCMPEQ", 0x69, OMMX2_SH_DBV, 0x3, 0x4, 0, 3, 0x01, OMMX2_G_FLOAT },
    [0x6A] = { "OFCMPGT", 0x6A, OMMX2_SH_DBV, 0x3, 0x4, 0, 3, 0x01, OMMX2_G_FLOAT },
    [0x6B] = { "OFCMPGE", 0x6B, OMMX2_SH_DBV, 0x3, 0x4, 0, 3, 0x01, OMMX2_G_FLOAT },
    [0x6C] = { "OFRECPE", 0x6C, OMMX2_SH_DB, 0x3, 0x4, 0, 3, 0x01, OMMX2_G_FLOAT },
    [0x6D] = { "OFRECPS", 0x6D, OMMX2_SH_DBV, 0x3, 0x4, 0, 3, 0x01, OMMX2_G_FLOAT },
    [0x6E] = { "OFRSQRTE", 0x6E, OMMX2_SH_DB, 0x3, 0x4, 0, 3, 0x01, OMMX2_G_FLOAT },
    [0x6F] = { "OFRSQRTS", 0x6F, OMMX2_SH_DBV, 0x3, 0x4, 0, 3, 0x01, OMMX2_G_FLOAT },
    [0x70] = { "OFCVTFS", 0x70, OMMX2_SH_DV, 0x3, 0x4, 1, 3, 0x01, OMMX2_G_FLOAT },
    [0x71] = { "OFCVTSF", 0x71, OMMX2_SH_DV, 0x3, 0x4, 1, 3, 0x01, OMMX2_G_FLOAT },
    [0x72] = { "OFDIV", 0x72, OMMX2_SH_DBV, 0x3, 0x4, 0, 3, 0x01, OMMX2_G_FLOAT },
    [0x73] = { "OFSQRT", 0x73, OMMX2_SH_DB, 0x3, 0x4, 0, 3, 0x01, OMMX2_G_FLOAT },
    [0x74] = { "OFDOT", 0x74, OMMX2_SH_DBV, 0x3, 0x4, 0, 3, 0x01, OMMX2_G_FLOAT },
    [0x75] = { "OFPADD", 0x75, OMMX2_SH_DBV, 0x3, 0x4, 0, 3, 0x01, OMMX2_G_FLOAT },
    [0x76] = { "OFPMIN", 0x76, OMMX2_SH_DBV, 0x3, 0x4, 0, 3, 0x01, OMMX2_G_FLOAT },
    [0x77] = { "OFPMAX", 0x77, OMMX2_SH_DBV, 0x3, 0x4, 0, 3, 0x01, OMMX2_G_FLOAT },
    [0x80] = { "OFFMA", 0x80, OMMX2_SH_DBV, 0x3, 0x4, 0, 5, 0x02, OMMX2_G_FMA },
    [0x81] = { "OFFMS", 0x81, OMMX2_SH_DBV, 0x3, 0x4, 0, 5, 0x02, OMMX2_G_FMA },
    [0x82] = { "OFCVTH", 0x82, OMMX2_SH_DV, 0x3, 0x4, 0, 5, 0x06, OMMX2_G_F16 },
    [0x83] = { "OFCVTHN", 0x83, OMMX2_SH_DV, 0x3, 0x4, 0, 5, 0x06, OMMX2_G_F16 },
    [0x84] = { "OSDOT", 0x84, OMMX2_SH_DBV, 0x3, 0x4, 0, 5, 0x06, OMMX2_G_DOT },
    [0x85] = { "OUDOT", 0x85, OMMX2_SH_DBV, 0x3, 0x4, 0, 5, 0x06, OMMX2_G_DOT },
    [0x86] = { "OAESE", 0x86, OMMX2_SH_DBV, 0x2, 0xF, 0, 5, 0x07, OMMX2_G_CRYPTO },
    [0x87] = { "OAESD", 0x87, OMMX2_SH_DBV, 0x2, 0xF, 0, 5, 0x07, OMMX2_G_CRYPTO },
    [0xE0] = { "OIDENT", 0xE0, OMMX2_SH_SYS, 0x3, 0xF, 0, 1, 0xFF, OMMX2_G_SYS },
    [0xE1] = { "ONCALL", 0xE1, OMMX2_SH_SYS, 0x3, 0xF, 1, 1, 0x04, OMMX2_G_SYS },
    [0xE2] = { "OQUERY", 0xE2, OMMX2_SH_SYS, 0x3, 0xF, 0, 3, 0x05, OMMX2_G_SYS },
    [0xE3] = { "OSAVE", 0xE3, OMMX2_SH_SYS, 0x3, 0xF, 0, 3, 0x05, OMMX2_G_SYS },
    [0xE4] = { "ORESTORE", 0xE4, OMMX2_SH_SYS, 0x3, 0xF, 0, 3, 0x05, OMMX2_G_SYS },
};

int ommx2_ea_words(uint8_t vea, uint8_t w, uint8_t shape, const uint16_t *ext, uint16_t (*rd)(const uint16_t *))
{
    uint8_t mode = (vea >> 3) & 7u, reg = vea & 7u;
    if (shape == OMMX2_SH_SYS)
    {
        /* OIDENT/OQUERY name a Dn in the VEA; OSAVE/ORESTORE take a memory EA with no immediates */
        if (mode < 2u) return 0;
    }
    if (mode < 5u) return 0;                         /* V0-V15 direct, (An), (An)+, -(An) */
    if (mode == 5u) return 1;                        /* (d16,An) */
    if (mode == 6u || (mode == 7u && reg == 3u))     /* (d8,An,Xn) brief or full, (d8,PC,Xn) */
    {
        uint16_t brief = (ext && rd) ? rd(ext) : 0u;
        int n = 1;
        if (brief & 0x100u)
        {
            switch (brief & 3u) { case 2u: n += 1; break; case 3u: n += 2; break; default: break; }
            switch (brief & 0x30u) { case 0x20u: n += 1; break; case 0x30u: n += 2; break; default: break; }
        }
        return n;
    }
    /* mode 7 */
    switch (reg)
    {
        case 0u: return 1;
        case 1u: return 2;                           /* abs.L */
        case 2u: return 1;                           /* (d16,PC) */
        case 4u: return (shape == OMMX2_SH_SYS) ? 0 : (w ? 8 : 4);   /* #imm: 16 or 8 bytes */
        case 5u: return 1;
        case 6u: return 1;                           /* scalar from Dn */
        default: return 0;
    }
}

int ommx2_decode(uint16_t w1, uint16_t w2, const uint16_t *ext, uint16_t (*rd)(const uint16_t *), struct ommx2_insn *out)
{
    out->w1 = w1; out->w2 = w2;
    out->op = (uint8_t)OMMX2_W2_OP(w2); out->w = (uint8_t)OMMX2_W1_W(w1); out->s = (uint8_t)OMMX2_W1_S(w1);
    out->regb = (uint8_t)OMMX2_W2_REGB(w2); out->regd = (uint8_t)OMMX2_W2_REGD(w2); out->vea = (uint8_t)OMMX2_W1_VEA(w1);
    out->mode = (uint8_t)((out->vea >> 3) & 7u); out->reg = (uint8_t)(out->vea & 7u);
    out->shape = 0; out->extra = 0; out->ea_words = 0; out->known = 0; out->valid = 0; out->length = 2; out->desc = 0;
    if (!OMMX2_IS_BLOCK(w1))
        return 0;
    const struct ommx2_opdesc *d = &ommx2_ops[out->op];
    if (d->name == 0)
        return 0;
    out->known = 1; out->desc = d; out->shape = d->shape; out->extra = d->extra;
    if (out->op == OMMX2_OP_ONCALL)
    {
        out->valid = (w1 == OMMX2_ONCALL_W1);        /* the exact v1 word pair */
        out->length = OMMX2_ONCALL_WORDS;
        return out->valid;
    }
    out->ea_words = (uint8_t)ommx2_ea_words(out->vea, out->w, out->shape, ext ? ext + d->extra : 0, rd);
    out->length = (uint8_t)(2u + d->extra + out->ea_words);
    int ok = ((d->widths >> out->w) & 1u) && ((d->sizes >> out->s) & 1u);
    /* the shapes that pin the VEA form */
    switch (d->shape)
    {
        case OMMX2_SH_DB:    ok = ok && out->vea == 0u; break;                          /* no VEA operand */
        case OMMX2_SH_DBVSH: ok = ok && out->vea == OMMX2_VEA_SPLAT; break;             /* the shift count */
        case OMMX2_SH_INS:   /* fallthrough: the scalar names Dn */
        case OMMX2_SH_EXT:   ok = ok && out->vea == OMMX2_VEA_SCALAR; break;
        case OMMX2_SH_VB:    /* fallthrough */
        case OMMX2_SH_VBM:   ok = ok && out->mode >= 2u && out->mode <= 6u; break;      /* a memory destination, no (d16,PC)/#imm */
        case OMMX2_SH_SYS:
            if (out->op == OMMX2_OP_OIDENT || out->op == OMMX2_OP_OQUERY) ok = (out->mode == 0u);
            else ok = (out->mode >= 2u && out->mode <= 6u) || (out->mode == 7u && out->reg <= 1u);
            break;
        default: break;
    }
    if (d->shape != OMMX2_SH_SYS && out->mode == 7u && out->reg > 6u) ok = 0;
    if (d->shape != OMMX2_SH_SYS && out->mode == 7u && out->reg == 4u && d->shape == OMMX2_SH_DB) ok = 0;
    out->valid = (uint8_t)ok;
    return out->valid;
}

int ommx2_length(uint16_t w1, uint16_t w2, const uint16_t *ext, uint16_t (*rd)(const uint16_t *))
{
    struct ommx2_insn i;
    ommx2_decode(w1, w2, ext, rd, &i);
    return i.length;
}
#endif /* OMMX2_IMPLEMENTATION */
#endif /* OMMX2_H */
