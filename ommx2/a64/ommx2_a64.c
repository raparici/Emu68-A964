/*
    Copyright © 2026 Ruben Aparicio (@raparici)

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

/* OMMX2 on AArch64: the linker wraps, the decoder dispatch, OIDENT and ONCALL. */

#include <stdint.h>
#include "support.h"
#include "M68k.h"
#include "RegisterAllocator.h"
#include "A64.h"
#include "cache.h"
#define OMMX2_IMPLEMENTATION
#include "OMMX2.h"
#include "ommx2_a64.h"
#include "ommx2_emit.h"

int      ommx2_enabled;
uint32_t ommx2_features;                    /* the OIDENT feature word this image answers                   */
uint32_t ommx2_resident = OMMX2_RESIDENT_A76;
struct ommx2_stats ommx2_stats;

uint32_t __real_EMIT_lineF(struct TranslatorContext *ctx);
uint32_t __real_EMIT_line4(struct TranslatorContext *ctx);
int __real_M68K_GetINSNLength(uint16_t *insn_stream);
void __real_RA_ClearChangedMask(void);

extern uint32_t ommx2_bank_switches, ommx2_bank_misses;

void ommx2_a64_enable(int on)
{
    ommx2_enabled = on ? 1 : 0;
    ommx2_features = on ? (OMMX2_FEAT_INT | OMMX2_FEAT_FLOAT | OMMX2_FEAT_DIVSQRT | OMMX2_FEAT_ONCALL | OMMX2_FEAT_QUERY
                           | ommx2_host_features()) : 0u;
    ommx2_file_zero();
    ommx2_bank_forget();
    ommx2_touched = 0;
    kprintf("[OMMX2] %s: OIDENT $%08x (version %u, %u registers, %u resident, features $%03x%s%s%s), ONCALL -> %s\n",
            on ? "enabled" : "disabled", OMMX2_IDENT_WORD(ommx2_resident, ommx2_features), OMMX2_IDENT_VERSION,
            OMMX2_NREGS, ommx2_resident, ommx2_features,
            (ommx2_features & OMMX2_FEAT_FMA) ? " FMA" : "", (ommx2_features & OMMX2_FEAT_F16DOT) ? " F16+DOT" : "",
            (ommx2_features & OMMX2_FEAT_CRYPTO) ? " AES" : "", on ? "the stub engine (no backend)" : "Line-F");
}

/* the guest reset (de25_seam.c's hook list): the file zeroed, the banks forgotten, the flag down */
void ommx2_a64_reset(void)
{
    ommx2_file_zero();
    ommx2_bank_forget();
    ommx2_touched = 0;
}

void ommx2_a64_report(void)
{
    kprintf("[OMMX2] translated: OIDENT %u, ONCALL %u (HELLO %u, other %u), OQUERY %u, OSAVE/ORESTORE %u, vector %u; "
            "trapped %u; bank switches %u (misses %u)\n",
            ommx2_stats.oident, ommx2_stats.oncall, ommx2_stats.oncall_hello, ommx2_stats.oncall_other,
            ommx2_stats.query, ommx2_stats.saverestore, ommx2_stats.vector, ommx2_stats.trapped,
            ommx2_bank_switches, ommx2_bank_misses);
}

static uint16_t rd_code(const uint16_t *p)
{
    return cache_read_16(ICACHE, (uint32_t)(uintptr_t)p);
}

/* OIDENT Dn: the word into Dn, nothing else touched (no CCR) */
static uint32_t emit_oident(struct TranslatorContext *ctx, const struct ommx2_insn *in)
{
    uint8_t dn = in->vea & 7u;
    uint8_t reg = RA_MapM68kRegisterForWrite(ctx, dn);

    EMIT_LoadImmediate(ctx, reg, OMMX2_IDENT_WORD(ommx2_resident, ommx2_features));
    RA_SetDirtyM68kRegister(ctx, dn);
    ommx2_stats.oident++;

    ctx->tc_M68kCodePtr += 2;
    EMIT_AdvancePC(ctx, 4);
    return 1;
}

static uint32_t emit_oncall(struct TranslatorContext *ctx, const struct ommx2_insn *in)
{
    (void)in;
    uint16_t id = rd_code(&ctx->tc_M68kCodePtr[2]);
    uint8_t d0 = RA_MapM68kRegister(ctx, 0);
    uint8_t d1 = RA_MapM68kRegister(ctx, 1);
    uint8_t a0 = RA_MapM68kRegister(ctx, 8);
    uint8_t a1 = RA_MapM68kRegister(ctx, 9);
    uint32_t mask = RA_GetTempAllocMask() | REG_PROTECT | 0x3Fu;
    union { uint16_t u16[4]; uint64_t u64; } u;

    u.u64 = (uintptr_t)bm25_oncall;

    EMIT_SaveRegFrame(ctx, mask);
    EMIT(ctx,
        mov_reg(1, d0),
        mov_reg(2, d1),
        mov_reg(3, a0),
        mov_reg(4, a1),
        mov_immed_u16(0, id, 0),

        mov64_immed_u16(5, u.u16[3], 0),
        movk64_immed_u16(5, u.u16[2], 1),
        movk64_immed_u16(5, u.u16[1], 2),
        movk64_immed_u16(5, u.u16[0], 3),
        blr(5),

        mov_reg(d0, 0),
        lsr64(d1, 0, 32)
    );
    EMIT_RestoreRegFrame(ctx, mask);
    RA_SetDirtyM68kRegister(ctx, 0);
    RA_SetDirtyM68kRegister(ctx, 1);
    ommx2_stats.oncall++;

    ctx->tc_M68kCodePtr += OMMX2_ONCALL_WORDS;
    EMIT_AdvancePC(ctx, 2 * OMMX2_ONCALL_WORDS);
    return 1;
}

uint32_t __wrap_EMIT_lineF(struct TranslatorContext *ctx)
{
    if (ommx2_enabled)
    {
        uint16_t w1 = rd_code(&ctx->tc_M68kCodePtr[0]);
        if (OMMX2_IS_BLOCK(w1))
        {
            struct ommx2_insn in;
            uint16_t w2 = rd_code(&ctx->tc_M68kCodePtr[1]);
            ommx2_decode(w1, w2, &ctx->tc_M68kCodePtr[2], rd_code, &in);
            if (in.valid)
            {
                uint32_t r = 0;
                switch (in.op)
                {
                    case OMMX2_OP_OIDENT:   r = emit_oident(ctx, &in); break;
                    case OMMX2_OP_ONCALL:   r = emit_oncall(ctx, &in); break;
                    case OMMX2_OP_OQUERY:   r = ommx2_emit_query(ctx, &in); if (r) ommx2_stats.query++; break;
                    case OMMX2_OP_OSAVE:    /* fallthrough */
                    case OMMX2_OP_ORESTORE: r = ommx2_emit_save_restore(ctx, &in); if (r) ommx2_stats.saverestore++; break;
                    default:                r = ommx2_emit_vector(ctx, &in); if (r) ommx2_stats.vector++; break;
                }
                if (r)
                    return r;
            }
            ommx2_stats.trapped++;
        }
    }
    return __real_EMIT_lineF(ctx);
}

int __wrap_M68K_GetINSNLength(uint16_t *insn_stream)
{
    uint16_t w1 = rd_code(&insn_stream[0]);
    if (OMMX2_IS_BLOCK(w1))
        return ommx2_length(w1, rd_code(&insn_stream[1]), &insn_stream[2], rd_code);
    return __real_M68K_GetINSNLength(insn_stream);
}

uint32_t __wrap_EMIT_line4(struct TranslatorContext *ctx)
{
    return __real_EMIT_line4(ctx);
}

void __wrap_RA_ClearChangedMask(void)
{
    ommx2_unit_begin();
    __real_RA_ClearChangedMask();
}
