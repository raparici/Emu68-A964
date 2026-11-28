/*
    Copyright © 2026 Ruben Aparicio (@raparici)

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

/* OMMX2 on AArch64: the emitter's shared declarations. */

#ifndef OMMX2_EMIT_H
#define OMMX2_EMIT_H
#include <stdint.h>
#include "OMMX2.h"

struct TranslatorContext;

#define OMMX2_NO_HOST 0xFFu
extern const uint8_t ommx2_vhost[16];
extern uint8_t ommx2_vfile[16][16] __attribute__((aligned(16)));
extern uint32_t ommx2_touched;

struct ommx2_bank_ctl {
    uint32_t owner;                     /* the guest task whose values are in the registers; 0 = nobody */
    uint32_t execbase;                  /* ExecBase as last read from $4; 0 = not yet (the check then always calls) */
};
extern struct ommx2_bank_ctl ommx2_bank_ctl;
void ommx2_bank_switch(uint32_t task, uint32_t execbase);
void ommx2_bank_forget(void);
void ommx2_unit_begin(void);

/* the emitter: 1 = the instruction was translated, 0 = not (the caller takes upstream's Line-F trap) */
uint32_t ommx2_emit_vector(struct TranslatorContext *ctx, const struct ommx2_insn *in);
uint32_t ommx2_emit_query(struct TranslatorContext *ctx, const struct ommx2_insn *in);
uint32_t ommx2_emit_save_restore(struct TranslatorContext *ctx, const struct ommx2_insn *in);

/* the OIDENT word's feature bits of this image (ommx2_a64.c) and the host's extensions (ommx2_emit.c) */
extern uint32_t ommx2_features;
extern uint32_t ommx2_resident;
uint32_t ommx2_host_features(void);     /* FMA, F16DOT, CRYPTO as the running A76 reports them */

/* leaf routines that name the residents by hand (asm): the audit allows them by name */
void ommx2_file_zero(void);             /* every resident <- 0 (reset, a fresh bank) */
void ommx2_file_save(uint8_t *dst);     /* the 16 registers -> 256 bytes (the residents from their registers) */
void ommx2_file_load(const uint8_t *src);

/* OQUERY's C side (JIT-callable flags) */
uint32_t bm25_ommx2_query(uint32_t leaf);

#endif
