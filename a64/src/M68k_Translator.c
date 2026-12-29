/*
    Copyright © 2019 Michal Schulz <michal.schulz@gmx.de>
    https://github.com/michalsc

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

#define _GNU_SOURCE 1

#include "support.h"
#include "EmuFeatures.h"
#include "M68k.h"
#include "RegisterAllocator.h"
#include "lists.h"
#include "tlsf.h"
#include "config.h"
#include "DuffCopy.h"
#include "disasm.h"
#include "cache.h"
#include "globals.h"
#ifdef BIGMIG_DE25
#include "de25_itc.h"
#endif

#if SET_FEATURES_AT_RUNTIME
features_t Features;
#endif

#if SET_OPTIONS_AT_RUNTIME
options_t Options = {
    EMU68_M68K_INSN_DEPTH,
    1,
};
#endif

static inline int globalDebug() {
    return globals.debug;
}

static inline bool globalDisasm() {
    return globals.disasm;
}

struct List ICache[EMU68_HASHSIZE];
struct List LRU;
static struct M68KLocalState *local_state;

/*
    Scratch buffer for code generation. The translator always writes here. Once translation is
    complete, the translation unit is allocated with its exact size and the code is copied into it.
    This works because the generated code is position independent: branches within the unit are
    pc-relative and calls to helpers load absolute addresses.

    Nothing may move during translation, since emitters keep pointers into the buffer (fixups,
    chain slots, exit blocks).
*/
#define JIT_SCRATCH_SIZE        (256 * 1024)
/* Stop fetching further m68k instructions when less than this is left in the scratch buffer */
#define JIT_SCRATCH_RESERVE     (16 * 1024)
/* If a translation was stopped by the reserve, grow the buffer by this step for the next one, up to the maximum */
#define JIT_SCRATCH_STEP        (64 * 1024)
#define JIT_SCRATCH_MAX         (1024 * 1024)
static uint32_t *jit_scratch;
static uint32_t jit_scratch_size;
static int jit_scratch_exhausted;

/*
    Replace the scratch buffer with a larger one. Only called between translations, when nothing
    points into the buffer. The old contents are not needed, so no copy is made. If the allocation
    fails, the old buffer stays in use.
*/
static void M68k_GrowScratch(void)
{
    if (jit_scratch_size >= JIT_SCRATCH_MAX)
        return;

    uint32_t new_size = jit_scratch_size + JIT_SCRATCH_STEP;
    uint32_t *new_scratch = tlsf_malloc_aligned(tlsf, new_size, 64);

    if (new_scratch == NULL)
    {
        kprintf("[ICache] Could not grow JIT scratch buffer to %d kB\n", new_size / 1024);
        return;
    }

    tlsf_free(tlsf, jit_scratch);
    jit_scratch = new_scratch;
    jit_scratch_size = new_size;

    kprintf("[ICache] JIT scratch buffer grown to %d kB at %p\n", jit_scratch_size / 1024, jit_scratch);
}

int32_t _pc_rel = 0;

void EMIT_GetOffsetPC(struct TranslatorContext *ctx, int8_t *offset)
{
    // Calculate new PC relative offset
    int new_offset = _pc_rel + *offset;

    // If overflow would occur then compute PC and get new offset
    if (new_offset > 127 || new_offset < -127)
    {
        if (_pc_rel > 0)
            EMIT(ctx, add_immed(REG_PC, REG_PC, _pc_rel));
        else
            EMIT(ctx, sub_immed(REG_PC, REG_PC, -_pc_rel));

        _pc_rel = 0;
        new_offset = *offset;
    }

    *offset = new_offset;
}

void EMIT_AdvancePC(struct TranslatorContext *ctx, uint8_t offset)
{
//if (debug)    kprintf("Emit_AdvancePC(pc_rel=%d, off=%d)\n", _pc_rel, (int)offset);
    // Calculate new PC relative offset
    _pc_rel += (int)offset;

    // If overflow would occur then compute PC and get new offset
    if (_pc_rel > 120 || _pc_rel < -120)
    {
        if (_pc_rel > 0)
            EMIT(ctx, add_immed(REG_PC, REG_PC, _pc_rel));
        else
            EMIT(ctx, sub_immed(REG_PC, REG_PC, -_pc_rel));

        _pc_rel = 0;
    }
}

void EMIT_FlushPC(struct TranslatorContext *ctx)
{
    if (_pc_rel > 0)
            EMIT(ctx, add_immed(REG_PC, REG_PC, _pc_rel));
    else if (_pc_rel < 0)
            EMIT(ctx, sub_immed(REG_PC, REG_PC, -_pc_rel));

    _pc_rel = 0;
}

void EMIT_ResetOffsetPC(struct TranslatorContext *)
{
    _pc_rel = 0;
}

/* Set the pending PC offset: the code translated next runs with REG_PC + offset = its m68k PC */
void EMIT_SetOffsetPC(struct TranslatorContext *ctx, int32_t offset)
{
    (void)ctx;
    _pc_rel = offset;
}

uint32_t EMIT_lineA(struct TranslatorContext *ctx)
{
    uint16_t opcode = cache_read_16(ICACHE, (uintptr_t)ctx->tc_M68kCodePtr++);

    EMIT_FlushPC(ctx);
    if (globals.debug) {
        EMIT_InjectDebugString(ctx, "[JIT] LINE A exception (opcode %04x) at %08x not implemented\n", opcode, ctx->tc_M68kCodePtr - 1);
    }

    EMIT_Exception(ctx, VECTOR_LINE_A, 0);

    EMIT(ctx, INSN_TO_LE(0xffffffff));

    return 1;
}

static uint32_t (*line_array[16])(struct TranslatorContext *ctx) = {
    EMIT_line0,
    EMIT_move,
    EMIT_move,
    EMIT_move,
    EMIT_line4,
    EMIT_line5,
    EMIT_line6,
    EMIT_moveq,
    EMIT_line8,
    EMIT_line9,
    EMIT_lineA,
    EMIT_lineB,
    EMIT_lineC,
    EMIT_lineD,
    EMIT_lineE,
    EMIT_lineF
};

extern struct M68KState *__m68k_state;

static uint16_t prev_opcode;

static inline int M68K_IsHostFlagsConsumer(uint16_t opcode)
{
    return ((opcode & 0xf000) == 0x6000 && ((opcode >> 8) & 0xf) >= 2) || (opcode & 0xf0f8) == 0x50c8;
}

/* A producer which leaves its host flags in NZCV untouched until the end of its translation */
static inline int M68K_IsHostFlagsProducer(uint16_t opcode)
{
    switch (opcode >> 12)
    {
        case 0x0:   /* BTST/BCHG/BCLR/BSET, dynamic and static */
            return (opcode & 0xf100) == 0x0100 || (opcode & 0xff00) == 0x0800;
        case 0x4:   /* TST */
            return (opcode & 0xff00) == 0x4a00 && ((opcode >> 6) & 3) != 3;
        case 0x5:   /* ADDQ / SUBQ */
            return ((opcode >> 6) & 3) != 3;
        case 0xb:   /* CMP, CMPA */
            return ((opcode >> 6) & 7) <= 3 || ((opcode >> 6) & 7) == 7;
    }

    return 0;
}

static inline int M68K_KeepHostFlags(uint16_t prev, uint16_t opcode)
{
#ifdef BIGMIG_DE25
    if (__m68k_state->JIT_CONTROL2 & BM25_JC2F_NO_NZCV)
        return 0;
#endif

    return M68K_IsHostFlagsConsumer(opcode) && M68K_IsHostFlagsProducer(prev);
}

static uint8_t host_only_candidates;
static uint8_t host_only_cond;

static uint8_t host_only_left;              /* flags the last producer did not write to the CC register */
static uint16_t *host_only_next;            /* where its branch must be translated */
static uint16_t *host_only_at;              /* the producer */
static uint8_t host_only_lost;              /* a producer of this translation lost its flags */
#define HOST_ONLY_VETO_MAX 4
static uint16_t *host_only_veto[HOST_ONLY_VETO_MAX];
static int host_only_veto_count;            /* -1: every producer of the unit */

static void M68K_HostOnlyLost(void)
{
    if (host_only_left == 0)
        return;

    if (host_only_veto_count >= 0 && host_only_veto_count < HOST_ONLY_VETO_MAX)
        host_only_veto[host_only_veto_count++] = host_only_at;
    else
        host_only_veto_count = -1;

    host_only_lost = 1;
    host_only_left = 0;
}

static int M68K_HostOnlyVetoed(uint16_t *producer)
{
    if (host_only_veto_count < 0)
        return 1;

    for (int i = 0; i < host_only_veto_count; i++)
    {
        if (host_only_veto[i] == producer)
            return 1;
    }

    return 0;
}

static void M68K_PrepareHostOnlyFlags(struct TranslatorContext *ctx, uint16_t opcode);

uint8_t M68K_HostOnlyFlags(uint8_t host)
{
    uint8_t need;

    switch (host_only_cond)
    {
        case M_CC_EQ: case M_CC_NE: need = SR_Z; break;
        case M_CC_MI: case M_CC_PL: need = SR_N; break;
        case M_CC_VS: case M_CC_VC: need = SR_V; break;
        case M_CC_GE: case M_CC_LT: need = SR_N | SR_V; break;
        case M_CC_GT: case M_CC_LE: need = SR_N | SR_Z | SR_V; break;
        default: return 0;
    }

    /* The branch can test NZCV only if every flag it needs is a host flag */
    if ((need & host) != need)
        return 0;

    host_only_left |= host_only_candidates & need;
    return host_only_candidates & need;
}

static inline uint32_t EmitINSN(struct TranslatorContext *ctx)
{
    if (unlikely((uintptr_t)ctx->tc_M68kCodePtr & 1)) {
        M68K_HostOnlyLost();
        EMIT_FlushPC(ctx);
        EMIT_Exception(ctx, VECTOR_ADDRESS_ERROR, 2, (uint32_t)(uintptr_t)(ctx->tc_M68kCodePtr));
        EMIT(ctx, INSN_TO_LE(0xffffffff));
        return 1;
    } else {
        uint16_t opcode = cache_read_16(ICACHE, (uint32_t)(uintptr_t)ctx->tc_M68kCodePtr);
        uint8_t group = opcode >> 12;

        if (!M68K_KeepHostFlags(prev_opcode, opcode))
            host_flags = 0;
        /* The flags a producer kept in NZCV only: is this its branch, here, on NZCV? (see host_only_left) */
        if (host_only_left)
        {
            if (ctx->tc_M68kCodePtr != host_only_next || !M68K_IsHostFlagsConsumer(opcode) ||
                !EMIT_ConditionOnHostFlags((opcode >> 8) & 15))
                M68K_HostOnlyLost();
            host_only_left = 0;
        }
        prev_opcode = opcode;
        M68K_PrepareHostOnlyFlags(ctx, opcode);
        if (globals.debug > 2)
        {
            EMIT(ctx,
                hint(0),
                mov_immed_u16(31, opcode, 0),
                movk_immed_u16(31, ((uintptr_t)ctx->tc_M68kCodePtr) >> 16, 1),
                movk_immed_u16(31, ((uintptr_t)ctx->tc_M68kCodePtr), 0)
            );
        }
        if (globals.debug > 1)
            EMIT(ctx, hint(1));

        if ((__m68k_state->JIT_CONTROL2 & JC2F_CHIP_SLOWDOWN) && (uintptr_t)ctx->tc_M68kCodePtr < 0x200000)
        {
            static uint32_t counter;
            const uint32_t repeat_every = 1 + ((__m68k_state->JIT_CONTROL2 >> JC2B_CHIP_SLOWDOWN_RATIO) & JC2_CHIP_SLOWDOWN_RATIO_MASK);
            if (counter++ % repeat_every == 0)
            {
                int8_t off = 0;
                EMIT_GetOffsetPC(ctx, &off);
                EMIT(ctx, ldurh_offset(REG_PC, 0, off));
            }
        }

        return line_array[group](ctx);
    }
}

void __clear_cache(void *begin, void *end)
{
    arm_flush_cache((uintptr_t)begin, (uintptr_t)end - (uintptr_t)begin);
    arm_icache_invalidate((uintptr_t)begin, (uintptr_t)end - (uintptr_t)begin);
}

#define RTSTACK_SIZE    32
uint16_t *ReturnStack[RTSTACK_SIZE];
uint16_t ReturnStackDepth = 0;

void M68K_PushReturnAddress(uint16_t *ret_addr)
{
    if (EMU68_USE_RETURN_STACK) {
        if (ReturnStackDepth >= RTSTACK_SIZE) {
            for (int i=1; i < RTSTACK_SIZE; i++) {
                ReturnStack[i-1] = ReturnStack[i];
            }
            ReturnStackDepth--;
        }

        ReturnStack[ReturnStackDepth++] = ret_addr;
    }
}

uint16_t *M68K_PopReturnAddress(uint8_t *success)
{
    uint16_t *ptr;

    if (EMU68_USE_RETURN_STACK && ReturnStackDepth > 0)
    {
        ptr = ReturnStack[--ReturnStackDepth];

        if (success)
            *success = 1;
    }
    else
    {
        ptr = (uint16_t *)0xffffffff;
        if (success)
            *success = 0;
    }

    return ptr;
}

void M68K_ResetReturnStack()
{
    ReturnStackDepth = 0;
}

uint16_t *m68k_high;
uint16_t *m68k_low;
uint32_t insn_count;
uint32_t prologue_size = 0;
uint32_t epilogue_size = 0;
uint32_t conditionals_count = 0;

// Bad hack: two registers holding addresses of Load96bit and Save96bit
uint8_t reg_Load96;
uint8_t reg_Save96;
uint32_t val_FPIAR;

static void EMIT_SyncContext(struct TranslatorContext *ctx, uint32_t insn_fixup);
static void EMIT_ChainJump(struct TranslatorContext *ctx, uint16_t *target);

#ifdef BIGMIG_DE25
static inline bool bm25_exit_unchained(struct TranslatorContext *ctx, uint16_t *pc)
{
    uint32_t jc2 = __m68k_state->JIT_CONTROL2;
    return (jc2 & BM25_JC2F_NO_CHAIN) || ((jc2 & BM25_JC2F_NO_INLOOP) && ctx->tc_OrigM68kCodePtr == pc);
}
#endif

uint32_t M68K_GetLoopEntry(struct TranslatorContext *ctx, uint16_t *target);
uint32_t M68K_GetLoopEntryInsn(struct TranslatorContext *ctx, uint16_t *target);

uint32_t EMIT_LocalExit(struct TranslatorContext *ctx, uint32_t insn_fixup, uint16_t *pc)
{
    uint8_t cpuctx = 0xff;

    /* Check if inner loop is an option: back to the unit start, or to a loop entry inside the unit */
    uint32_t loop_fixup = (ctx->tc_OrigM68kCodePtr == pc) ? 1 : M68K_GetLoopEntry(ctx, pc);
    /* An iteration through a loop entry runs the instructions from the entry on, not from the unit start */
    uint32_t first_insn = (ctx->tc_OrigM68kCodePtr == pc) ? 0 : M68K_GetLoopEntryInsn(ctx, pc);
    bool inner_loop = loop_fixup != 0;
#ifdef BIGMIG_DE25
    if (__m68k_state->JIT_CONTROL2 & BM25_JC2F_NO_INLOOP) inner_loop = FALSE;
#endif

    /* Exit to any other known address is chained with the unit translated for that address */
    if (!inner_loop) {
        EMIT_SyncContext(ctx, insn_fixup);
#ifdef BIGMIG_DE25
        if (bm25_exit_unchained(ctx, pc)) {
            EMIT(ctx, bx_lr());
            return 0;
        }
#endif
        EMIT_ChainJump(ctx, pc);

        return 0;
    }

    if (inner_loop) {
        //kprintf("[JIT] Doing inner loop from local exit!\n");
        cpuctx = RA_GetCTX(ctx);
    }

#if EMU68_INSN_COUNTER
    EMIT(ctx, mov_simd_to_reg(0, CTX_INSN_COUNT));
#endif

    RA_StoreDirtyFPURegs(ctx);
    RA_StoreDirtyM68kRegs(ctx);

    EMIT_FlushPC(ctx);

    RA_FlushCTX(ctx);
    RA_StoreCC(ctx);
    RA_StoreFPCR(ctx);
    RA_StoreFPSR(ctx);
    
    if (inner_loop) {
        EMIT(ctx, ldr64_offset(cpuctx, 1, __builtin_offsetof(struct M68KState, INT64)));
    }
    
#if EMU68_INSN_COUNTER
    EMIT(ctx,
        add64_immed(0, 0, (insn_count - first_insn + insn_fixup) & 0xfff),
        mov_reg_to_simd(CTX_INSN_COUNT, 0)
    );
#else
    (void)insn_fixup;
    (void)first_insn;
#endif
    if (val_FPIAR != 0xffffffff)
    {
        EMIT_LoadImmediate(ctx, 0, val_FPIAR);
        EMIT(ctx, 
            mov_reg_to_simd(REG_FPIAR, 0)
        );
    }

    if (inner_loop)
    {
        EMIT(ctx, cbz_64(1, 0));
    }

    EMIT(ctx, bx_lr());

    return loop_fixup;
}

static void EMIT_SyncContext(struct TranslatorContext *ctx, uint32_t insn_fixup)
{
#if EMU68_INSN_COUNTER
    EMIT(ctx, mov_simd_to_reg(0, CTX_INSN_COUNT));
#endif

    RA_StoreDirtyFPURegs(ctx);
    RA_StoreDirtyM68kRegs(ctx);

    EMIT_FlushPC(ctx);

    RA_StoreCC(ctx);
    RA_StoreFPCR(ctx);
    RA_StoreFPSR(ctx);

#if EMU68_INSN_COUNTER
    EMIT(ctx,
        add64_immed(0, 0, (insn_count + insn_fixup) & 0xfff),
        mov_reg_to_simd(CTX_INSN_COUNT, 0)
    );
#else
    (void)insn_fixup;
#endif
    if (val_FPIAR != 0xffffffff)
    {
        EMIT_LoadImmediate(ctx, 0, val_FPIAR);
        EMIT(ctx, 
            mov_reg_to_simd(REG_FPIAR, 0)
        );
    }
}

#ifdef BIGMIG_DE25
int EMIT_KnownTargetExit(struct TranslatorContext *ctx, uint16_t *pc)
{
    if ((__m68k_state->JIT_CONTROL2 & BM25_JC2F_NO_KNOWNJMP) || bm25_exit_unchained(ctx, pc))
        return 0;

    EMIT_SyncContext(ctx, 1);
    EMIT_ChainJump(ctx, pc);

    return 1;
}

int EMIT_IndirectExit(struct TranslatorContext *ctx)
{
    uint32_t w[BM25_ITC_PROBE_WORDS];

    _Static_assert(__builtin_offsetof(struct M68KState, BM25_ITC) % 8 == 0
                   && __builtin_offsetof(struct M68KState, BM25_ITC) < 32768, "ldr x1, [x0, #BM25_ITC] must encode");

    if (__m68k_state->JIT_CONTROL2 & BM25_JC2F_NO_ITC)
        return 0;

    EMIT_SyncContext(ctx, 1);

    const unsigned n = bm25_itc_probe_words(w, __builtin_offsetof(struct M68KState, BM25_ITC),
                                            __builtin_offsetof(struct M68KState, JIT_EPOCH),
                                            __builtin_offsetof(struct M68KState, INT64));
    for (unsigned i = 0; i < n; i++)
        EMIT(ctx, w[i]);

    return 1;
}
#endif

void EMIT_LocalExitNoLoop(struct TranslatorContext *ctx, uint32_t insn_fixup)
{
    EMIT_SyncContext(ctx, insn_fixup);

    EMIT(ctx, bx_lr());
}

/*
    Leave the unit with the m68k context in sync and PC set to target, an address known at
    the translation time. Instead of going back to the main loop, the code branches directly
    to the unit linked in the chain slot. This is done only if the link was made in current
    epoch, no interrupt is pending and the break of JIT loop was not requested (x12
    cleared). Otherwise the code returns to the main loop with address of the slot in x12,
    so that the main loop can link the slot with the unit it executes next.
*/
static void EMIT_ChainJump(struct TranslatorContext *ctx, uint16_t *target)
{
    EMIT(ctx,
        cbz_64(12, 11),
        ldr64_pcrel(0, 11),
        ldr64_pcrel(1, 12),
        mov_simd_to_reg(2, CTX_POINTER),
        ldr64_offset(2, 3, __builtin_offsetof(struct M68KState, JIT_EPOCH)),
        ldr64_offset(2, 2, __builtin_offsetof(struct M68KState, INT64)),
        cmp64_reg(1, 3, LSL, 0),
        ccmp64_reg(2, 31, 0, A64_CC_EQ),
        b_cc(A64_CC_NE, 2),
        br(0),
        adr(12, 8),
        bx_lr()
    );

    HostChainSlot *slot = (HostChainSlot *)ctx->tc_CodePtr;

    EMIT(ctx, 0, 0, 0, 0, 0);

    slot->cs_HostEntry = 0;
    slot->cs_Epoch = CHAIN_EPOCH_NONE;
    slot->cs_M68kAddress = (uint32_t)(uintptr_t)target;
}

uint16_t * m68k_entry_point;
uint8_t host_flags;

#define EMU68_MAX_LOOP_ENTRIES  16

static struct {
    uint16_t *  le_M68kPtr;
    uint32_t    le_ARMOffset;
    uint32_t    le_InsnCount;
} loop_entry[EMU68_MAX_LOOP_ENTRIES];
static int loop_entry_count;
static uint16_t *loop_entry_request;

/* The translation goes on at target after a backward branch: make it a loop entry */
void M68K_RequestLoopEntry(struct TranslatorContext *ctx, uint16_t *target)
{
#ifdef BIGMIG_DE25
    if (__m68k_state->JIT_CONTROL2 & (BM25_JC2F_NO_BACKEDGE | BM25_JC2F_NO_INLOOP))
        return;
#endif
    if (target != ctx->tc_OrigM68kCodePtr)
        loop_entry_request = target;
}

/* 1 + the ARM offset of the loop entry for target, 0 if there is none */
uint32_t M68K_GetLoopEntry(struct TranslatorContext *ctx, uint16_t *target)
{
    (void)ctx;

    for (int i=0; i < loop_entry_count; i++)
    {
        if (loop_entry[i].le_M68kPtr == target)
            return loop_entry[i].le_ARMOffset + 1;
    }

    return 0;
}

/* The instruction count of the unit at the loop entry for target (0 if there is none) */
uint32_t M68K_GetLoopEntryInsn(struct TranslatorContext *ctx, uint16_t *target)
{
    (void)ctx;

    for (int i=0; i < loop_entry_count; i++)
    {
        if (loop_entry[i].le_M68kPtr == target)
            return loop_entry[i].le_InsnCount;
    }

    return 0;
}

static uint16_t *join_target;
static uint32_t *join_branch;
static uint32_t join_branch_type;
static uint16_t *join_from;                 /* the first skipped instruction */

/* The conditional jump at branch (of type FIXUP_BCC or FIXUP_TBZ) goes to target, a join point ahead */
void M68K_RequestJoin(struct TranslatorContext *ctx, uint16_t *target, uint32_t *branch, uint32_t type)
{
    (void)ctx;

    join_target = target;
    join_from = ctx->tc_M68kCodePtr;
    join_branch = branch;
    join_branch_type = type;
}

/* Is a join point pending? (Only one at a time) */
int M68K_JoinPending(struct TranslatorContext *ctx)
{
    (void)ctx;

    return join_target != NULL;
}

static void M68K_PatchJoinBranch(uint32_t *to);

static void M68K_MakeJoin(struct TranslatorContext *ctx)
{
    EMIT_FlushPC(ctx);
    RA_FlushFPURegs(ctx);
    RA_FlushM68kRegs(ctx);
    RA_FlushCC(ctx);
    RA_FlushFPCR(ctx);
    RA_FlushFPSR(ctx);
    RA_FlushCTX(ctx);

    host_flags = 0;

    /* The jumping path enters after the stores above */
    M68K_PatchJoinBranch(ctx->tc_CodePtr);

    join_target = NULL;
    join_branch = NULL;
}

static void M68K_AbandonJoin(struct TranslatorContext *ctx)
{
    kprintf("[JIT] Join point %p not reached (translation at %p): the branch returns to the dispatcher\n",
        (void *)join_target, (void *)ctx->tc_M68kCodePtr);

    EMIT(ctx, b(2));
    M68K_PatchJoinBranch(ctx->tc_CodePtr);
    EMIT(ctx, bx_lr());

    join_target = NULL;
    join_branch = NULL;
}

static void M68K_PatchJoinBranch(uint32_t *to)
{
    int32_t distance = to - join_branch;
    uint32_t op = I32(*join_branch);

    if (join_branch_type == FIXUP_TBZ)
    {
        op &= ~(0x3fff << 5);
        op |= (distance & 0x3fff) << 5;
    }
    else
    {
        op &= ~(0x7ffff << 5);
        op |= (distance & 0x7ffff) << 5;
    }

    *join_branch = I32(op);
}

/* Before a producer is translated: which of its flags may stay in NZCV only (see M68K_HostOnlyFlags) */
static void M68K_PrepareHostOnlyFlags(struct TranslatorContext *ctx, uint16_t opcode)
{
    host_only_candidates = 0;
    host_only_cond = M_CC_T;

    if (!M68K_IsHostFlagsProducer(opcode))
        return;

#ifdef BIGMIG_DE25
    if (__m68k_state->JIT_CONTROL2 & BM25_JC2F_NO_NZCV)
        return;
#endif

    uint16_t *next = ctx->tc_M68kCodePtr + M68K_GetINSNLength(ctx->tc_M68kCodePtr);
    uint16_t next_opcode = cache_read_16(ICACHE, (uint32_t)(uintptr_t)next);

    if (!M68K_IsHostFlagsConsumer(next_opcode))
        return;

    if (next == join_target || next == ctx->tc_OrigM68kCodePtr)
        return;

    uint32_t depth = (__m68k_state->JIT_CONTROL >> JCCB_INSN_DEPTH) & JCCB_INSN_DEPTH_MASK;
    if (depth == 0)
        depth = JCCB_INSN_DEPTH_MASK + 1;
    if (insn_count + 1 >= depth)
        return;

    /* A producer whose flags a first translation of this unit lost (see host_only_left) */
    if (M68K_HostOnlyVetoed(ctx->tc_M68kCodePtr))
        return;

    host_only_cond = (next_opcode >> 8) & 15;
    host_only_candidates = M68K_FlagsDeadAfterBranch(next, SR_NZV);
    host_only_next = next;
    host_only_at = ctx->tc_M68kCodePtr;
}

static int M68K_MayMoveOverlay(uint16_t *insn, uint32_t count)
{
    while (count--)
    {
        int len = M68K_GetINSNLength(insn);

        for (int i = 1; i + 1 < len; i++)
        {
            uint32_t v = ((uint32_t)cache_read_16(ICACHE, (uintptr_t)&insn[i]) << 16) | cache_read_16(ICACHE, (uintptr_t)&insn[i + 1]);

            if (v == 0x00bfe001 || v == 0x00bfe201)
                return 1;
        }

        insn += len;
    }

    return 0;
}

#ifdef BIGMIG_DE25
static int M68K_IsIntenaEnable(uint16_t *insn, uint32_t count)
{
    while (count--)
    {
        uint16_t op = cache_read_16(ICACHE, (uintptr_t)insn);

        if (op == 0x33fc)
        {
            uint16_t imm = cache_read_16(ICACHE, (uintptr_t)&insn[1]);
            uint32_t a = ((uint32_t)cache_read_16(ICACHE, (uintptr_t)&insn[2]) << 16) | cache_read_16(ICACHE, (uintptr_t)&insn[3]);

            if ((imm & 0xc000) == 0xc000 && a == 0x00dff09a)
                return 1;
        }
        else if (op == 0x23fc)
        {
            uint32_t imm = ((uint32_t)cache_read_16(ICACHE, (uintptr_t)&insn[1]) << 16) | cache_read_16(ICACHE, (uintptr_t)&insn[2]);
            uint32_t a = ((uint32_t)cache_read_16(ICACHE, (uintptr_t)&insn[3]) << 16) | cache_read_16(ICACHE, (uintptr_t)&insn[4]);

            if ((a == 0x00dff09a && ((imm >> 16) & 0xc000) == 0xc000) || (a == 0x00dff098 && (imm & 0xc000) == 0xc000))
                return 1;
        }

        insn += M68K_GetINSNLength(insn);
    }

    return 0;
}
#endif

static void M68K_MakeLoopEntry(struct TranslatorContext *ctx)
{
    RA_FlushFPURegs(ctx);
    RA_FlushM68kRegs(ctx);

    EMIT_FlushPC(ctx);
    RA_FlushCC(ctx);
    RA_FlushFPCR(ctx);
    RA_FlushFPSR(ctx);
    RA_FlushCTX(ctx);

    if (val_FPIAR != 0xffffffff)
    {
        EMIT_LoadImmediate(ctx, 0, val_FPIAR);
        EMIT(ctx, mov_reg_to_simd(REG_FPIAR, 0));
        val_FPIAR = 0xffffffff;
    }

    if (reg_Load96 != 0xff)
    {
        RA_FreeARMRegister(ctx, reg_Load96);
        reg_Load96 = 0xff;
    }

    if (reg_Save96 != 0xff)
    {
        RA_FreeARMRegister(ctx, reg_Save96);
        reg_Save96 = 0xff;
    }

    host_flags = 0;

    /* Only a state with nothing left in temporary registers is the one of a unit start */
    if (RA_GetTempAllocMask() == 0 && loop_entry_count < EMU68_MAX_LOOP_ENTRIES)
    {
        loop_entry[loop_entry_count].le_M68kPtr = ctx->tc_M68kCodePtr;
        loop_entry[loop_entry_count].le_ARMOffset = ctx->tc_CodePtr - ctx->tc_CodeStart;
        loop_entry[loop_entry_count].le_InsnCount = insn_count;
        loop_entry_count++;
    }
}

struct DisasmOut {
    uint16_t *do_M68kAddr;
    uint32_t *do_ArmAddr;
    uint32_t do_M68kCount;
    uint32_t do_ArmCount;
} disasm_items[512], *disasm_ptr;

static inline uintptr_t M68K_TranslatePass(struct TranslatorContext *ctx)
{
    struct List exitList;
    m68k_entry_point = ctx->tc_M68kCodeStart;
    uintptr_t hash = (uintptr_t)ctx->tc_M68kCodeStart;
    int var_EMU68_MAX_LOOP_COUNT = (__m68k_state->JIT_CONTROL >> JCCB_LOOP_COUNT) & JCCB_LOOP_COUNT_MASK;
    if (var_EMU68_MAX_LOOP_COUNT == 0)
        var_EMU68_MAX_LOOP_COUNT = JCCB_LOOP_COUNT_MASK + 1;
    uint32_t var_EMU68_M68K_INSN_DEPTH = (__m68k_state->JIT_CONTROL >> JCCB_INSN_DEPTH) & JCCB_INSN_DEPTH_MASK;
    if (var_EMU68_M68K_INSN_DEPTH == 0)
        var_EMU68_M68K_INSN_DEPTH = JCCB_INSN_DEPTH_MASK + 1;

    ctx->tc_CodePtr = ctx->tc_CodeStart;
    ctx->tc_OrigM68kCodePtr = ctx->tc_M68kCodeStart;
    ctx->tc_M68kCodePtr = ctx->tc_M68kCodeStart;

    uint16_t *last_rev_jump = (uint16_t *)0xffffffff;

    NEWLIST(&exitList);

    disasm_ptr = disasm_items;

    host_flags = 0;
    reg_Load96 = 0xff;
    reg_Save96 = 0xff;
    val_FPIAR = 0xffffffff;

    int debug = 0;
    int disasm = 0;

    if ((uint32_t)(uintptr_t)ctx->tc_M68kCodePtr >= globals.debug_range_min && (uint32_t)(uintptr_t)ctx->tc_M68kCodePtr <= globals.debug_range_max) {
        debug = globalDebug();
        disasm = globalDisasm();
    }

    if (RA_GetTempAllocMask()) {
        kprintf("[ICache] Temporary register alloc mask on translate start is non-zero %x\n", RA_GetTempAllocMask());

        while(1);
    }

    M68K_ResetReturnStack();

    loop_entry_count = 0;
    loop_entry_request = NULL;
    join_target = NULL;
    prev_opcode = 0;

    if (debug) {
        uint32_t hash_calc = (hash >> EMU68_HASHSHIFT) & EMU68_HASHMASK;
        kprintf("[ICache] Creating new translation unit with hash %04x (m68k code @ %p)\n", hash_calc, (void*)ctx->tc_M68kCodePtr);
        if (debug > 1)
            M68K_PrintContext(__m68k_state);
    }

    int lr_is_saved = 0;
    
    prologue_size = 0;
    epilogue_size = 0;
    conditionals_count = 0;

    insn_count = 0;

    (void)prologue_size;
    (void)lr_is_saved;

    RA_ClearChangedMask();

    prologue_size = ctx->tc_CodePtr - ctx->tc_CodeStart;

    int break_loop = FALSE;
    uint32_t pending_exit_words = 0;
    int inner_loop = FALSE;
    int soft_break = FALSE;
    int max_rev_jumps = 0;

    int inner_loop_length = 0;
    int inner_loop_limit = 0;

    m68k_low = ctx->tc_M68kCodePtr;
    m68k_high = ctx->tc_M68kCodePtr + 2;

    while (break_loop == FALSE && soft_break == FALSE && insn_count < var_EMU68_M68K_INSN_DEPTH &&
           (intptr_t)(ctx->tc_CodeEnd - ctx->tc_CodePtr) - (intptr_t)pending_exit_words > JIT_SCRATCH_RESERVE / 4)
    {
        uint16_t insn_consumed;
        uint16_t * const in_code = ctx->tc_M68kCodePtr;
        uint32_t * const out_code = ctx->tc_CodePtr;

        if (insn_count && ((uintptr_t)ctx->tc_M68kCodePtr < (uintptr_t)local_state[insn_count-1].mls_M68kPtr))
        {
            int found = -1;

            for (int i=insn_count - 1; i >= 0; --i)
            {
                if (local_state[i].mls_M68kPtr == ctx->tc_M68kCodePtr)
                {
                    found = i;
                    break;
                }
            }

            if (found > 0)
            {
                if ((insn_count - found - 1) > (var_EMU68_M68K_INSN_DEPTH - insn_count))
                {
                    break;
                }
            }
        }

        if (join_target != NULL)
        {
            if (join_target == ctx->tc_M68kCodePtr)
                M68K_MakeJoin(ctx);
            else if (ctx->tc_M68kCodePtr > join_target || ctx->tc_M68kCodePtr < join_from)
                M68K_AbandonJoin(ctx);
        }

        /* The translation goes on at the target of a backward branch: make it a loop entry */
        if (loop_entry_request != NULL)
        {
            if (loop_entry_request == ctx->tc_M68kCodePtr)
                M68K_MakeLoopEntry(ctx);
            loop_entry_request = NULL;
        }

        local_state[insn_count].mls_HostOffset = ctx->tc_CodePtr - ctx->tc_CodeStart;
        local_state[insn_count].mls_M68kPtr = ctx->tc_M68kCodePtr;
        local_state[insn_count].mls_PCRel = _pc_rel;

        insn_consumed = EmitINSN(ctx);

        if (!break_loop && !soft_break && M68K_MayMoveOverlay(in_code, insn_consumed))
            soft_break = TRUE;

#ifdef BIGMIG_DE25
        if (!break_loop && !soft_break && !(__m68k_state->JIT_CONTROL2 & BM25_JC2F_NO_ENBRK)
            && M68K_IsIntenaEnable(in_code, insn_consumed))
            soft_break = TRUE;
#endif

        /* A fused group of instructions: its host flags are not known to be the first one's */
        if (insn_consumed != 1)
            prev_opcode = 0;

        if (host_only_left && (insn_consumed != 1 || (I32(ctx->tc_CodePtr[-1]) & 0xffff0000) == 0xffff0000))
            M68K_HostOnlyLost();

        if (ctx->tc_M68kCodePtr < m68k_low)
            m68k_low = ctx->tc_M68kCodePtr;
        if (ctx->tc_M68kCodePtr > m68k_high)
            m68k_high = ctx->tc_M68kCodePtr;

        insn_count+=insn_consumed;
        if (ctx->tc_CodePtr[-1] == INSN_TO_LE(0xfffffff0))
        {
            lr_is_saved = 1;
            ctx->tc_CodePtr--;
        }
        if (ctx->tc_CodePtr[-1] == INSN_TO_LE(MARKER_STOP))
        {
            ctx->tc_CodePtr--;
            break_loop = TRUE;
        }
        if (ctx->tc_CodePtr[-1] == INSN_TO_LE(MARKER_BREAK))
        {
            ctx->tc_CodePtr--;
            soft_break = TRUE;
        }
        if (ctx->tc_CodePtr[-1] == INSN_TO_LE(MARKER_EXIT_BLOCK))
        {
            struct ExitBlock *eb;
            
            ctx->tc_CodePtr -= 5;
            
            uint32_t loop_fixup = ctx->tc_CodePtr[3];
            uint32_t insn_count = ctx->tc_CodePtr[2];
            uint32_t fixup_type = ctx->tc_CodePtr[1];
            uint32_t fixup_target = ctx->tc_CodePtr[0];

            eb = tlsf_malloc(tlsf, sizeof(struct ExitBlock) + 4 * insn_count);

            eb->eb_Type = MARKER_EXIT_BLOCK;
            eb->eb_InstructionCount = insn_count;
            eb->eb_LoopFixup = loop_fixup;
            eb->eb_FixupType = fixup_type;
            eb->eb_FixupLocation = ctx->tc_CodePtr - fixup_target;

            ctx->tc_CodePtr -= insn_count;

            for (unsigned i=0; i < insn_count; i++) {
                eb->eb_HostCode[i] = ctx->tc_CodePtr[i];
            }

            ADDTAIL(&exitList, &eb->eb_Node);
            pending_exit_words += insn_count;
        }
        if (ctx->tc_CodePtr[-1] == INSN_TO_LE(MARKER_DOUBLE_EXIT))
        {
            struct DoubleExitBlock *eb;

            ctx->tc_CodePtr -= 7;

            uint32_t loop_fixup = ctx->tc_CodePtr[5];
            uint32_t insn_count = ctx->tc_CodePtr[4];
            uint32_t fixup2_type = ctx->tc_CodePtr[3];
            uint32_t fixup2_target = ctx->tc_CodePtr[2];
            uint32_t fixup1_type = ctx->tc_CodePtr[1];
            uint32_t fixup1_target = ctx->tc_CodePtr[0];

            eb = tlsf_malloc(tlsf, sizeof(struct DoubleExitBlock) + 4 * insn_count);

            eb->eb_Type = MARKER_DOUBLE_EXIT;
            eb->eb_InstructionCount = insn_count;
            eb->eb_LoopFixup = loop_fixup;
            eb->eb_Fixup1Type = fixup1_type;
            eb->eb_Fixup1Location = ctx->tc_CodePtr - fixup1_target;
            eb->eb_Fixup2Type = fixup2_type;
            eb->eb_Fixup2Location = ctx->tc_CodePtr - fixup2_target;

            ctx->tc_CodePtr -= insn_count;

            for (unsigned i = 0; i < insn_count; i++)
            {
                eb->eb_HostCode[i] = ctx->tc_CodePtr[i];
            }

            ADDTAIL(&exitList, &eb->eb_Node);
            pending_exit_words += insn_count;
        }
        if (ctx->tc_CodePtr[-1] == INSN_TO_LE(0xfffffffe))
        {
            uint32_t *tmpptr;
            uint32_t *branch_mod[10];
            uint32_t branch_cnt;
            int local_branch_done = 0;
            ctx->tc_CodePtr--;
            ctx->tc_CodePtr--;  /* Remove branch target (unused!) */
            branch_cnt = *--ctx->tc_CodePtr;

            for (unsigned i=0; i < branch_cnt; i++)
            {
                uintptr_t ptr = *(uint32_t *)--ctx->tc_CodePtr;
                ptr |= (uintptr_t)ctx->tc_CodePtr & 0xffffffff00000000;
                branch_mod[i] = (uint32_t *)ptr;
            }

            tmpptr = ctx->tc_CodePtr;

            conditionals_count++;
            prev_opcode = 0;        /* a local exit was inserted: the host flags are not the producer's any more */

            if (!local_branch_done)
            {
                EMIT_LocalExitNoLoop(ctx, 0);
            }
            int distance = ctx->tc_CodePtr - tmpptr;

            for (unsigned i=0; i < branch_cnt; i++) {
                //kprintf("[ICache] Branch modification at %p : distance increase by %d\n", (void*) branch_mod[i], distance);
                *(branch_mod[i]) = INSN_TO_LE((INSN_TO_LE(*(branch_mod[i])) + (distance << 5)));
            }
            epilogue_size += distance;
        }

        if (disasm) {
            disasm_ptr->do_M68kAddr = in_code;
            disasm_ptr->do_ArmAddr = out_code;
            disasm_ptr->do_M68kCount = insn_consumed;
            disasm_ptr->do_ArmCount = ctx->tc_CodePtr - out_code;
            disasm_ptr++;
        }

        if (in_code > ctx->tc_M68kCodePtr)
        {
            if (last_rev_jump == ctx->tc_M68kCodePtr) {
                if (--max_rev_jumps == 0) {
                    break;
                }
            }
            else {
                last_rev_jump = ctx->tc_M68kCodePtr;
                max_rev_jumps = var_EMU68_MAX_LOOP_COUNT - 1;
            }
        }

        if (!break_loop && (ctx->tc_OrigM68kCodePtr == ctx->tc_M68kCodePtr))
        {
            inner_loop = TRUE;

            if (inner_loop_length == 0) {
                inner_loop_length = insn_count;
                int capacity = var_EMU68_M68K_INSN_DEPTH / insn_count;
                if (capacity > var_EMU68_MAX_LOOP_COUNT) capacity = var_EMU68_MAX_LOOP_COUNT;

                if (capacity <= 1) break;

                inner_loop_limit = capacity - 1;
            } else {
                if (--inner_loop_limit == 0) break;
            }

            if (soft_break) break;
        }
    }

    M68K_HostOnlyLost();

    /* The unit ends at the target of a short forward branch: the join point is here */
    if (join_target != NULL)
    {
        if (join_target == ctx->tc_M68kCodePtr)
            M68K_MakeJoin(ctx);
        else
            M68K_AbandonJoin(ctx);
    }

    /* Translation was cut short by the scratch reserve? Let the caller grow the buffer for next time */
    if ((intptr_t)(ctx->tc_CodeEnd - ctx->tc_CodePtr) - (intptr_t)pending_exit_words <= JIT_SCRATCH_RESERVE / 4)
        jit_scratch_exhausted = 1;

    if (ctx->tc_OrigM68kCodePtr != ctx->tc_M68kCodePtr) inner_loop = FALSE;
#ifdef BIGMIG_DE25
    if (__m68k_state->JIT_CONTROL2 & BM25_JC2F_NO_INLOOP) inner_loop = FALSE;
#endif

    uint32_t *out_code = ctx->tc_CodePtr;
    uint32_t *tmpptr = ctx->tc_CodePtr;

#if EMU68_INSN_COUNTER
    EMIT(ctx, mov_simd_to_reg(0, CTX_INSN_COUNT));
#endif
    RA_FlushFPURegs(ctx);
    RA_FlushM68kRegs(ctx);

    EMIT_FlushPC(ctx);
    RA_FlushCC(ctx);
    RA_FlushFPCR(ctx);
    RA_FlushFPSR(ctx);

#if EMU68_INSN_COUNTER
    EMIT(ctx, add64_immed(0, 0, insn_count & 0xfff));
#endif

    uint8_t tmp2 = RA_AllocARMRegister(ctx);
    if (inner_loop)
    {
        uint8_t cpuctx = RA_GetCTX(ctx);
        EMIT(ctx, ldr64_offset(cpuctx, tmp2, __builtin_offsetof(struct M68KState, INT64)));
    }
#if EMU68_INSN_COUNTER
    EMIT(ctx, mov_reg_to_simd(CTX_INSN_COUNT, 0));
#endif
    if (val_FPIAR != 0xffffffff)
    {
        EMIT_LoadImmediate(ctx, 1, val_FPIAR);
        EMIT(ctx,
            mov_reg_to_simd(REG_FPIAR, 1)
        );
    }

    if (inner_loop)
    {
        uint32_t *tmpptr = ctx->tc_CodePtr;
        EMIT(ctx, cbz_64(tmp2, ctx->tc_CodeStart - tmpptr));
    }
    
    /* If translation has not stopped at a jump to unknown location, the unit ends at known address */
    if (break_loop || inner_loop)
        EMIT(ctx, bx_lr());
#ifdef BIGMIG_DE25
    else if (bm25_exit_unchained(ctx, ctx->tc_M68kCodePtr))
        EMIT(ctx, bx_lr());
#endif
    else
        EMIT_ChainJump(ctx, ctx->tc_M68kCodePtr);
    
    uint32_t *_tmpptr = ctx->tc_CodePtr;
    RA_FreeARMRegister(ctx, tmp2);
    RA_FlushCTX(ctx);
    ctx->tc_CodePtr = _tmpptr;
    
    epilogue_size += ctx->tc_CodePtr - tmpptr;

    if (disasm) {
        disasm_ptr->do_M68kAddr = NULL;
        disasm_ptr->do_M68kCount = 0;
        disasm_ptr->do_ArmAddr = out_code;
        disasm_ptr->do_ArmCount = ctx->tc_CodePtr - out_code;
        disasm_ptr++;
    }

    /* Get all exit entries and append them here */
    union {
        struct Node *n;
        struct ExitBlock *eb;
        struct DoubleExitBlock *deb;
    } u;
    //int exit_num = 0;
    while ((u.n = REMHEAD(&exitList)))
    {
        uint32_t *old_end = ctx->tc_CodePtr;
        uint32_t op;

        if (u.eb->eb_Type == MARKER_DOUBLE_EXIT)
        {
            struct DoubleExitBlock *eb2 = u.deb;

            for (unsigned i = 0; i < eb2->eb_InstructionCount; i++)
            {
                EMIT(ctx, eb2->eb_HostCode[i]);
            }

            if (eb2->eb_LoopFixup) {
                ctx->tc_CodePtr[-2] |= LE32(((ctx->tc_CodeStart + (eb2->eb_LoopFixup - 1) - ctx->tc_CodePtr + 2) & 0x7ffff) << 5);
            }

            switch (eb2->eb_Fixup1Type)
            {
                case FIXUP_BCC:
                    op = I32(*eb2->eb_Fixup1Location);
                    op &= ~(0x7ffff << 5);
                    op |= ((old_end - eb2->eb_Fixup1Location) & 0x7ffff) << 5;
                    *eb2->eb_Fixup1Location = I32(op);
                    break;

                case FIXUP_TBZ:
                    op = I32(*eb2->eb_Fixup1Location);
                    op &= ~(0x3fff << 5);
                    op |= ((old_end - eb2->eb_Fixup1Location) & 0x3fff) << 5;
                    *eb2->eb_Fixup1Location = I32(op);
                    break;

                default:
                    kprintf("[JIT] I don't know how to deal with fixup type 0x%08x\n", eb2->eb_Fixup1Type);
                    /* The jump has no valid target, stop here instead of running it */
                    *eb2->eb_Fixup1Location = udf(0x0bad);
                    break;
            }

            switch (eb2->eb_Fixup2Type)
            {
                case FIXUP_BCC:
                    op = I32(*eb2->eb_Fixup2Location);
                    op &= ~(0x7ffff << 5);
                    op |= ((old_end - eb2->eb_Fixup2Location) & 0x7ffff) << 5;
                    *eb2->eb_Fixup2Location = I32(op);
                    break;

                case FIXUP_TBZ:
                    op = I32(*eb2->eb_Fixup2Location);
                    op &= ~(0x3fff << 5);
                    op |= ((old_end - eb2->eb_Fixup2Location) & 0x3fff) << 5;
                    *eb2->eb_Fixup2Location = I32(op);
                    break;

                default:
                    kprintf("[JIT] I don't know how to deal with fixup type 0x%08x\n", eb2->eb_Fixup2Type);
                    /* The jump has no valid target, stop here instead of running it */
                    *eb2->eb_Fixup2Location = udf(0x0bad);
                    break;
            }
        }
        else
        {
            struct ExitBlock *eb = u.eb;
            
            for (unsigned i = 0; i < eb->eb_InstructionCount; i++)
            {
                EMIT(ctx, eb->eb_HostCode[i]);
            }

            if (eb->eb_LoopFixup) {
                ctx->tc_CodePtr[-2] |= LE32(((ctx->tc_CodeStart + (eb->eb_LoopFixup - 1) - ctx->tc_CodePtr + 2) & 0x7ffff) << 5);
            }

            switch (eb->eb_FixupType)
            {
                case FIXUP_BCC:
                    op = I32(*eb->eb_FixupLocation);
                    op &= ~(0x7ffff << 5);
                    op |= ((old_end - eb->eb_FixupLocation) & 0x7ffff) << 5;
                    *eb->eb_FixupLocation = I32(op);
                    break;

                case FIXUP_TBZ:
                    op = I32(*eb->eb_FixupLocation);
                    op &= ~(0x3fff << 5);
                    op |= ((old_end - eb->eb_FixupLocation) & 0x3fff) << 5;
                    *eb->eb_FixupLocation = I32(op);
                    break;

                default:
                    kprintf("[JIT] I don't know how to deal with fixup type 0x%08x\n", eb->eb_FixupType);
                    /* The jump has no valid target, stop here instead of running it */
                    *eb->eb_FixupLocation = udf(0x0bad);
                    break;
            }
        }

        if (disasm) {
            disasm_ptr->do_M68kAddr = NULL;
            disasm_ptr->do_M68kCount = 0;
            disasm_ptr->do_ArmAddr = old_end;
            disasm_ptr->do_ArmCount = ctx->tc_CodePtr - old_end;
            disasm_ptr++;
        }

        tlsf_free(tlsf, u.n);
    }

    disasm_ptr->do_ArmAddr = NULL;

    if (disasm) {
        int exit_num = 0;
        for (disasm_ptr = disasm_items; disasm_ptr->do_ArmAddr; disasm_ptr++)
        {
            if (disasm_ptr->do_M68kAddr == NULL) {
                if (exit_num == 0) {
                    kprintf("[JIT] EXIT_DEF:\n");
                } else {
                    kprintf("[JIT] EXIT_%03d:\n", exit_num);
                }
                exit_num++;
            }
            #ifdef EMU68_ENABLE_DISASM
            disasm_print(
                disasm_ptr->do_M68kAddr, disasm_ptr->do_M68kCount,
                disasm_ptr->do_ArmAddr, 4 * disasm_ptr->do_ArmCount, ctx->tc_CodeStart);
            #endif
        }
    }

    // Put a marker at the end of translation unit
    EMIT(ctx, 0xffffffff);

    if (reg_Load96)
        RA_FreeARMRegister(NULL, reg_Load96);
    
    if (reg_Save96)
        RA_FreeARMRegister(NULL, reg_Save96);

    if (debug)
    {
        kprintf("[ICache]   Translated %d M68k instructions to %d ARM instructions\n", insn_count, (int)(ctx->tc_CodePtr - ctx->tc_CodeStart));
        kprintf("[ICache]   Prologue size: %d, Epilogue size: %d, Conditionals: %d\n",
            prologue_size, epilogue_size, conditionals_count);
        kprintf("[ICache]   Mean epilogue size pro exit point: %d\n", epilogue_size / (1 + conditionals_count));
        uint32_t mean = 100 * (ctx->tc_CodePtr - ctx->tc_CodeStart - (prologue_size + epilogue_size));
        mean = mean / insn_count;
        uint32_t mean_n = mean / 100;
        uint32_t mean_f = mean % 100;
        kprintf("[ICache]   Mean ARM instructions per m68k instruction: %d.%02d\n", mean_n, mean_f);
    }

    if (ctx->tc_CodePtr > ctx->tc_CodeEnd) {
        kprintf("[JIT] The generated code exceeded allowed memory region by %d bytes!\n", 4 * (ctx->tc_CodePtr - ctx->tc_CodeEnd));
        while(1) asm volatile("wfi");
    }

    return (uintptr_t)ctx->tc_CodePtr - (uintptr_t)ctx->tc_CodeStart;
}

static inline uintptr_t M68K_Translate(struct TranslatorContext *ctx)
{
    uintptr_t length;

    host_only_veto_count = 0;

    for (int pass = 0; ; pass++)
    {
        host_only_lost = 0;
        host_only_left = 0;

        length = M68K_TranslatePass(ctx);

        if (!host_only_lost)
            return length;

        if (pass > 0)
            host_only_veto_count = -1;
    }
}

/*
    Verify if the translated code has changed since the unit was created. In order
    to do this fingerprint and crc32 of the block is compared with the previousy calculated one.

    If th sums are not same, the block is removed form LRU cache and hashtable and memory
    is released.

    The function returns poitner to verified unit or NULL if the unit changed
*/
struct M68KTranslationUnit *M68K_VerifyUnit(struct M68KTranslationUnit *unit)
{
    if (unit)
    {
        uint32_t crc = 0;

        /* If JIT settings from the moment of compilation are different than now, the unit is invalid */
        if (unit->mt_JIT_CONTROL != __m68k_state->JIT_CONTROL ||
            unit->mt_JIT_CONTROL2 != __m68k_state->JIT_CONTROL2)
        {
            LRU_InvalidateByM68kAddress(unit->mt_M68kAddress);
            REMOVE(&unit->mt_LRUNode);
            REMOVE(&unit->mt_HashNode);
            tlsf_free(jit_tlsf, unit);

            __m68k_state->JIT_UNIT_COUNT--;
            __m68k_state->JIT_CACHE_FREE = tlsf_get_free_size(jit_tlsf);

            return NULL;
        }

        /* Quick path - ROM is always valid as long as we don't use any fancy remapping, at least on Amiga */
        if (unit->mt_M68kAddress >= 0xf80000 && unit->mt_M68kAddress < 0x1000000) {
            /* Update EPOCH of the unit */
            unit->mt_Epoch = JIT_EPOCH_UNITS(__m68k_state->JIT_EPOCH);

            /* Move the unit to the beginning of LRU list */
            REMOVE(&unit->mt_LRUNode);
            ADDHEAD(&LRU, &unit->mt_LRUNode);
            return unit;
        }

        /* 
            First check fingerprint - if this one changed then there is no need to calculate CRC32
            of the whole block.

            HOWEVER - calculate fingerprint **only** if CRC32 block would take longer, i.e. block 
            is larger than 8 bytes!
        */
        uint32_t fp = 0;

        if (unit->mt_M68kHigh - unit->mt_M68kAddress > 8) {
            fp = cache_read_32(ICACHE, unit->mt_M68kAddress) ^ cache_read_32(ICACHE, unit->mt_M68kAddress + 4);
        } else {
            fp = unit->mt_Fingerprint;
        }

        /* If FP matches, calculate CRC32 */
        if (fp == unit->mt_Fingerprint)
        {
            crc = CalcCRC32((void *)(uintptr_t)unit->mt_M68kLow, (void*)(uintptr_t)unit->mt_M68kHigh);
        }

        /* In case of FP or CRC mismatch, remove the unit and reclaim memory */
        if (fp != unit->mt_Fingerprint || crc != unit->mt_CRC32)
        {
            LRU_InvalidateByM68kAddress(unit->mt_M68kAddress);   
            REMOVE(&unit->mt_LRUNode);
            REMOVE(&unit->mt_HashNode);
            tlsf_free(jit_tlsf, unit);

            __m68k_state->JIT_UNIT_COUNT--;
            __m68k_state->JIT_CACHE_FREE = tlsf_get_free_size(jit_tlsf);

            unit = NULL;
        }
        else
        {
            /* Update EPOCH of the unit */
            unit->mt_Epoch = JIT_EPOCH_UNITS(__m68k_state->JIT_EPOCH);

            /* Move the unit to the beginning of LRU list */
            REMOVE(&unit->mt_LRUNode);
            ADDHEAD(&LRU, &unit->mt_LRUNode);

            /* Move the unit to the beginning of bucket - need to check if really important */
            uint32_t hash = (unit->mt_M68kAddress >> EMU68_HASHSHIFT) & EMU68_HASHMASK;
            REMOVE(&unit->mt_HashNode);
            ADDHEAD(&ICache[hash], &unit->mt_HashNode);
        }
    }

    return unit;
}

/*
    Verify if the translated code has changed since the unit was created. In order
    to do this, only crc32 of the block is compared with the previousy calculated one.

    If th sums are not same, the block is removed form LRU cache and hashtable and memory
    is released.

    The function returns poitner to verified unit or NULL if the unit changed
*/
struct M68KTranslationUnit *M68K_VerifyUnitCRC32(struct M68KTranslationUnit *unit)
{
    if (unit)
    {
        uint32_t crc = CalcCRC32((void *)(uintptr_t)unit->mt_M68kLow, (void*)(uintptr_t)unit->mt_M68kHigh);

        /* In case of FP or CRC mismatch, remove the unit and reclaim memory */
        if (crc != unit->mt_CRC32)
        {
            LRU_InvalidateByM68kAddress(unit->mt_M68kAddress);
            REMOVE(&unit->mt_LRUNode);
            REMOVE(&unit->mt_HashNode);
            tlsf_free(jit_tlsf, unit);

            __m68k_state->JIT_UNIT_COUNT--;
            __m68k_state->JIT_CACHE_FREE = tlsf_get_free_size(jit_tlsf);

            unit = NULL;
#ifdef BIGMIG_DE25
            __m68k_state->JIT_EPOCH++;
#endif
        }
    }

    return unit;
}

/* Create translation unit of specified size, evict least recently used units if necessary */
static struct M68KTranslationUnit *M68k_AllocUnit(uint64_t initial_alloc)
{
    struct M68KTranslationUnit *unit = NULL;

    do {
        /* Allocate as much as you can */
        unit = tlsf_malloc_aligned(jit_tlsf, initial_alloc, 64);

        /* Update free coutner */
        __m68k_state->JIT_CACHE_FREE = tlsf_get_free_size(jit_tlsf);

        if (unit == NULL)
        {
            if (globalDebug() > 0)
            {
                kprintf("[ICache] Requested block was %d bytes long\n", initial_alloc);
                kprintf("[ICache] JIT cache free: %d kB, total: %d kB\n", __m68k_state->JIT_CACHE_FREE, __m68k_state->JIT_CACHE_TOTAL);
            }

            for (int i=0; i < 64; i++) {
                struct Node *n = REMTAIL(&LRU);

                if (n == NULL)
                    break;

                void *ptr = (char *)n - __builtin_offsetof(struct M68KTranslationUnit, mt_LRUNode);
                REMOVE((struct Node *)ptr);

                // Fush the unit from LRU cache in case it was there
                struct M68KTranslationUnit *u = ptr;
                LRU_InvalidateByM68kAddress(u->mt_M68kAddress);

                if (globalDebug() > 0)
                {    
                    kprintf("[ICache] Run out of cache. Removing least recently used cache line node @ %p\n", ptr);
                }
                tlsf_free(jit_tlsf, ptr);
                __m68k_state->JIT_UNIT_COUNT--;
            }
            __m68k_state->JIT_CACHE_FREE = tlsf_get_free_size(jit_tlsf);

            // Break the links to removed units
            __m68k_state->JIT_EPOCH++;
            
            __asm__ volatile("mov "CTX_LAST_PC_ASM", %w0"::"r"(0xffffffff));
        }
    } while(unit == NULL);
    
    return unit;
}

/*
    Get M68K code unit from the instruction cache. Return NULL if code was not found and needs to be
    translated first.

    If the code was found, update its position in the LRU cache.
*/
struct M68KTranslationUnit *M68K_GetTranslationUnit(uint16_t *m68kcodeptr)
{
    struct M68KTranslationUnit *unit = NULL;
    uintptr_t hash = (uintptr_t)m68kcodeptr;
    uint16_t *orig_m68kcodeptr = m68kcodeptr;

    int debug = 0;

    if ((uint32_t)(uintptr_t)m68kcodeptr >= globals.debug_range_min && (uint32_t)(uintptr_t)m68kcodeptr <= globals.debug_range_max) {
        debug = globalDebug();
    }

    /* Get 16-bit has from the pointer to m68k code */
    hash = (hash >> EMU68_HASHSHIFT) & EMU68_HASHMASK;

    if (debug > 2)
        kprintf("[ICache] GetTranslationUnit(%08x)\n[ICache] Hash: 0x%04x\n", (void*)m68kcodeptr, (int)hash);

    /* Translate into the scratch buffer */
    struct TranslatorContext ctx;
    ctx.tc_CodeStart = jit_scratch;
    ctx.tc_CodeEnd = (uint32_t *)((uintptr_t)jit_scratch + jit_scratch_size);
    ctx.tc_M68kCodeStart = m68kcodeptr;

    uintptr_t line_length = M68K_Translate(&ctx);
    uintptr_t arm_insn_count = line_length/4 - 1;

    /* Allocate the translation unit with exact size and move the code there */
    uintptr_t unit_length = (line_length + 63 + sizeof(struct M68KTranslationUnit)) & ~63;
    unit = M68k_AllocUnit(unit_length);
    /* Both buffers are 64-byte aligned and unit_length is rounded up to 64 bytes */
    CopyAligned64(&unit->mt_HostCode[0], jit_scratch, line_length);

    /* The scratch buffer is free again. If this translation ran out of it, provide more space for the next one */
    if (jit_scratch_exhausted)
    {
        jit_scratch_exhausted = 0;
        M68k_GrowScratch();
    }

    /* Set-up entry point */
    unit->mt_HostEntryPoint = &unit->mt_HostCode[0];
    unit->mt_HostEntryPoint = (void *)((uintptr_t)unit->mt_HostEntryPoint | 0x0000001000000000ULL);

    /* The code is ready, so flush the caches*/
    arm_flush_dcache_for_jit((uintptr_t)&unit->mt_HostCode[0], line_length);
    arm_flush_icache_for_jit((uintptr_t)unit->mt_HostEntryPoint, line_length);

    /* Tell CPU we are going to execute the code soon, give it time to prefetch while CRC is still calculated */
    asm volatile ("prfm plil1keep, [%0]"::"r"(unit->mt_HostEntryPoint));
    /* If more than 16 ARM instructions were generated, prefetch another line of cache */
    if (arm_insn_count > 16)
        asm volatile ("prfm plil1keep, [%0, #64]"::"r"(unit->mt_HostEntryPoint));
    
    //m68k_low = (uint16_t *)(((uintptr_t)m68k_low) & ~7);
    //m68k_high = (uint16_t *)(((uintptr_t)m68k_high + 7) & ~7);

    unit->mt_Epoch = JIT_EPOCH_UNITS(__m68k_state->JIT_EPOCH);
    unit->mt_M68kInsnCnt = insn_count;
    unit->mt_HostInsnCnt = arm_insn_count;
    unit->mt_UseCount = 0;
    unit->mt_FetchCount = 0;
    unit->mt_M68kAddress = (uint32_t)(uintptr_t)orig_m68kcodeptr;
    unit->mt_M68kLow = (uint32_t)(uintptr_t)m68k_low;
    unit->mt_M68kHigh = (uint32_t)(uintptr_t)m68k_high;
    unit->mt_Fingerprint = cache_read_32(ICACHE, unit->mt_M68kAddress) ^ cache_read_32(ICACHE, unit->mt_M68kAddress + 4);
    unit->mt_CRC32 = CalcCRC32(m68k_low, m68k_high);
    unit->mt_PrologueSize = prologue_size;
    unit->mt_EpilogueSize = epilogue_size;
    unit->mt_Conditionals = conditionals_count;

    /* Remember settings of JIT for this compiled fragment */
    unit->mt_JIT_CONTROL = __m68k_state->JIT_CONTROL;
    unit->mt_JIT_CONTROL2 = __m68k_state->JIT_CONTROL2;

    ADDHEAD(&LRU, &unit->mt_LRUNode);
    ADDHEAD(&ICache[hash], &unit->mt_HashNode);

    __m68k_state->JIT_UNIT_COUNT++;
    __m68k_state->JIT_CACHE_MISS++;

    if (debug) {
        kprintf("[ICache]   Block checksum: %08x, Fingerprint: %08x\n", unit->mt_CRC32, unit->mt_Fingerprint);
        kprintf("[ICache]   ARM code at %p\n", unit->mt_HostEntryPoint);
    }

    if (debug)
    {
        kprintf("-- ARM Code dump --\n");
        for (uint32_t i=0; i < unit->mt_HostInsnCnt; i++)
        {
            if ((i % 5) == 0)
                kprintf("   ");
            uint32_t insn = LE32(unit->mt_HostCode[i]);
            kprintf(" %02x %02x %02x %02x", insn & 0xff, (insn >> 8) & 0xff, (insn >> 16) & 0xff, (insn >> 24) & 0xff);
            if ((i % 5) == 4)
                kprintf("\n");
        }
        if (unit->mt_HostInsnCnt % 5 != 0)
            kprintf("\n");
        if (debug > 3)
        {
            kprintf("\n-- Local State --\n");
            for (unsigned i=0; i < insn_count; i++)
            {
                kprintf("    %p -> %08x", local_state[i].mls_M68kPtr, local_state[i].mls_HostOffset);
                for (int r=0; r < 16; r++) {
                    if (local_state[i].mls_RegMap[r] != 0xff) {
                        kprintf(" %c%d=r%d%s", r < 8 ? 'D' : 'A', r % 8, local_state[i].mls_RegMap[r] & 15,
                        local_state[i].mls_RegMap[r] & 0x80 ? "!":"");
                    }
                }
                kprintf(" PC_Rel=%d\n", local_state[i].mls_PCRel);
            }
        }
    }

    return unit;
}

void M68K_InitializeCache()
{
    kprintf("[ICache] Initializing caches\n");

    kprintf("[ICache] Setting up LRU\n");
    NEWLIST(&LRU);

    kprintf("[ICache] Setting up ICache\n");

    jit_scratch_size = JIT_SCRATCH_SIZE;
    jit_scratch = tlsf_malloc_aligned(tlsf, jit_scratch_size, 64);
    /* M68K_StartEmu() calls this before it sets __m68k_state (and sets JIT_CACHE_FREE itself right after) */
    if (__m68k_state)
        __m68k_state->JIT_CACHE_FREE = tlsf_get_free_size(jit_tlsf);
    kprintf("[ICache] JIT scratch buffer at %p, %d kB\n", jit_scratch, jit_scratch_size / 1024);
    local_state = tlsf_malloc(tlsf, sizeof(struct M68KLocalState)*(JCCB_INSN_DEPTH_MASK + 1)*2);
    kprintf("[ICache] ICache array at %p\n", ICache);

    for (int i=0; i < 65536; i++)
        NEWLIST(&ICache[i]);
}

/*
    Throw all translation units away at once. Must not be called from translated code. The caller has to
    start a new epoch and to invalidate the LRU cache of the execution loop.
*/
void M68K_ResetCache()
{
    tlsf_reset(jit_tlsf);
    NEWLIST(&LRU);

    for (int i=0; i < EMU68_HASHSIZE; i++)
        NEWLIST(&ICache[i]);

    __m68k_state->JIT_UNIT_COUNT = 0;
    __m68k_state->JIT_CACHE_FREE = tlsf_get_free_size(jit_tlsf);
}

void M68K_DumpStats()
{
    struct M68KTranslationUnit *unit = NULL;
    struct Node *n;
    unsigned cnt = 0;
    uintptr_t size = 0;
    unsigned m68k_count = 0;
    unsigned arm_count = 0;
    unsigned total_arm_count = 0;

    if (globals.debug) {
        kprintf("[ICache] Listing translation units:\n");
    }

    ForeachNode(&LRU, n)
    {
        cnt++;
        unit = (void *)((char *)n - __builtin_offsetof(struct M68KTranslationUnit, mt_LRUNode));
        if (globals.debug) {
            kprintf("[ICache]   Unit %p, mt_UseCount=%lld, mt_FetchCount=%lld, M68K address %08x (range %08x-%08x)\n[ICache]      M68K insn count=%d, ARM insn count=%d\n", 
                (void*)unit, unit->mt_UseCount, unit->mt_FetchCount,
                unit->mt_M68kAddress, unit->mt_M68kLow, unit->mt_M68kHigh, 
                unit->mt_M68kInsnCnt, unit->mt_HostInsnCnt);
        }
        size = size + (uintptr_t)(&unit->mt_HostCode[unit->mt_HostInsnCnt]) - (uintptr_t)unit;
        m68k_count += unit->mt_M68kInsnCnt;
        total_arm_count += unit->mt_HostInsnCnt;
        arm_count += unit->mt_HostInsnCnt - (unit->mt_PrologueSize + unit->mt_EpilogueSize);
    }
    kprintf("[ICache] In total %d units (%d bytes) in cache\n", cnt, size);

    if (m68k_count > 0) {
        uint32_t mean = 100 * (arm_count);
        mean = mean / m68k_count;
        uint32_t mean_n = mean / 100;
        uint32_t mean_f = mean % 100;
        kprintf("[ICache] Mean ARM instructions per m68k instruction: %d.%02d\n", mean_n, mean_f);

        mean = 100 * (total_arm_count);
        mean = mean / m68k_count;
        mean_n = mean / 100;
        mean_f = mean % 100;
        kprintf("[ICache] Mean total ARM instructions per m68k instruction: %d.%02d\n", mean_n, mean_f);
    }
}

void EMIT_InjectPrintContext(struct TranslatorContext *ctx)
{
    union {
        uint64_t u64;
        uint16_t u16[4];
    } u;

    u.u64 = (uintptr_t)M68K_PrintContext;

    EMIT(ctx, 
        stp64_preindex(31, 0, 1, -80),
        stp64(31, 2, 3, 16),
        stp64(31, 4, 5, 32),
        stp64(31, 6, 7, 48),
        str64_offset(31, 30, 64),

        mov_simd_to_reg(0, CTX_POINTER),

        mov64_immed_u16(1, u.u16[3], 0),
        movk64_immed_u16(1, u.u16[2], 1),
        movk64_immed_u16(1, u.u16[1], 2),
        movk64_immed_u16(1, u.u16[0], 3),

        blr(1),

        ldp64(31, 2, 3, 16),
        ldp64(31, 4, 5, 32),
        ldp64(31, 6, 7, 48),
        ldr64_offset(31, 30, 64),
        ldp64_postindex(31, 0, 1, 80)
    );
}

static void put_to_stream(void *d, char c)
{
    char **pptr = (char**)d;
    char *ptr = *pptr;

    *ptr++ = c;

    *pptr = ptr;
}

void EMIT_InjectDebugStringV(struct TranslatorContext *ctx, const char * restrict format, va_list args)
{
    void *tmp;
    uint32_t *tmpptr;

    union {
        uint64_t u64;
        uint16_t u16[4];
    } u;

    u.u64 = (uintptr_t)kprintf;

    EMIT(ctx, stp64_preindex(31, 0, 1, -256));
    for (int i=2; i < 30; i += 2)
        EMIT(ctx, stp64(31, i, i+1, i*8));
    EMIT(ctx, str64_offset(31, 30, 240));

    tmpptr = ctx->tc_CodePtr;
    
    EMIT(ctx, 
        adr(0, 48),

        mov64_immed_u16(1, u.u16[3], 0),
        movk64_immed_u16(1, u.u16[2], 1),
        movk64_immed_u16(1, u.u16[1], 2),
        movk64_immed_u16(1, u.u16[0], 3),

        blr(1)
    );

    for (int i=2; i < 30; i += 2)
        EMIT(ctx, ldp64(31, i, i+1, i*8));
    
    EMIT(ctx, 
        ldr64_offset(31, 30, 240),
        ldp64_postindex(31, 0, 1, 256)
    );

    EMIT(ctx, b(0));
    tmp = ctx->tc_CodePtr;

    *tmpptr = adr(0, (uintptr_t)ctx->tc_CodePtr - (uintptr_t)tmpptr);

    vkprintf_raw(put_to_stream, &tmp, format, args);

    *(char*)tmp = 0;

    tmp = (void*)(((uintptr_t)tmp + 4) & ~3);

    ctx->tc_CodePtr[-1] = b(1 + ((uintptr_t)tmp - (uintptr_t)ctx->tc_CodePtr) / 4);
    
    ctx->tc_CodePtr = (uint32_t *)tmp;
}

void EMIT_InjectDebugString(struct TranslatorContext *ctx, const char * restrict format, ...)
{
    va_list v;
    va_start(v, format);
    EMIT_InjectDebugStringV(ctx, format, v);
    va_end(v);
}
