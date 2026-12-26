/*
    Copyright © 2026 Ruben Aparicio (@raparici)

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

/* The guest's 68040 / 68060 MMU on the Cortex-A9's own MMU: shadow page tables, the per-instruction fault records. */

#ifndef _GUEST_MMU_H
#define _GUEST_MMU_H

#include <stdint.h>

#ifdef EMU68_GUEST_MMU

struct M68KState;

/* CACR_REQ bits the emitters stage (bit 0 = CACR, bit 1 = the JIT's own registers: jit_levers.c) */
#define GMMU_REQ_CTL     4u      /* MOVEC to TC / URP / SRP / ITTn / DTTn */
#define GMMU_REQ_PFLUSH  8u      /* PFLUSH / PFLUSHN / PFLUSHA / PFLUSHAN */
#define GMMU_REQ_REFETCH 16u
#define GMMU_REQ_OP      32u     /* phase 2c/3: PTEST, PLPA, PFLUSH (An) -- the opcode in CACR_REQ bits 16-31 */
#define GMMU_REQ_SPACE   64u     /* phase 3: a unit was entered in the other space than it was translated for: drop it */

/* phase 3: the ARM ASIDs of the two spaces (CONTEXTIDR); 0 = the boot table / one space */
#define GMMU_ASID_S      1u
#define GMMU_ASID_U      2u
struct gmmu_sw { uint32_t ttbr, asid; };
extern struct gmmu_sw g_gmmu_sw[2];      /* [0] supervisor, [1] user: what a switch writes (the emitted ones read it) */

extern volatile uint32_t g_gmmu_lever;
extern volatile uint32_t g_gmmu_active;

#if defined(DE10NANO)
#define GMMU_ROOM(name, words, ...) __attribute__((naked, used, ##__VA_ARGS__)) static void name(void) \
    { __asm__ volatile(".rept " #words "\n\tudf #0\n\t.endr"); }
#endif

int  gmmu_service(struct M68KState *m68k, uint32_t rq);

#define GMMU_ABT_CONTINUE 0      /* not ours, or *dfar translated: the handler carries on            */
#define GMMU_ABT_RETRY    1      /* a mapping was installed: re-execute the faulting instruction     */
#define GMMU_ABT_DONE     2
int  gmmu_abort(uint32_t *dfar, uint32_t dfsr, int is_write, uint32_t *regs);
void gmmu_fwview_enter(void);
void gmmu_fwview_leave(void);

struct gmmu_frec {
    uint32_t arm_off;      /* word offset of its first ARM instruction in the unit's code     */
    uint32_t pc;           /* its m68k (logical) address                                      */
    uint8_t  map[16];      /* D0-D7/A0-A7: ARM register | 0x80 dirty, 0xff = in the context only */
    uint8_t  fpd;          /* FP0-FP7 dirty in d8-d15                                         */
    uint8_t  cc;           /* bit 0: the SR is in r10, bit 1: r10 is ahead of the context     */
    uint8_t  fpcr, fpsr;   /* ARM register | 0x80 dirty, 0xff = not cached                    */
    uint16_t ommx;         /* E8-E23 dirty in d16-d31                                         */
    uint16_t flags;        /* GMMU_FREC_*                                                     */
};
#define GMMU_FREC_IFETCH 1u
#define GMMU_FREC_MOVES  2u
struct gmmu_ftab {
    uint32_t magic;        /* GMMU_FTAB_MAGIC                                                 */
    uint32_t n;
    struct gmmu_frec r[];
};
#define GMMU_FTAB_MAGIC 0x47464D54u

#define GMMU_XL_GO     0         /* translate the instruction                                         */
#define GMMU_XL_STOP   1         /* end the unit before it: its page is not mapped (or the table is full) */
#define GMMU_XL_IFAULT 2
#define GMMU_XL_CHECK0      0xEE1DCF30u          /* mrc p15, 0, ip, c13, c0, 1 */
#define GMMU_XL_CHECK_WORDS 7u
uint32_t *gmmu_xl_emit_check(uint32_t *ptr);       /* at the unit's start, before the prologue push (no-op: one space) */
uint32_t *gmmu_xl_emit_to_super(uint32_t *ptr);    /* an exception's entry in a user-space unit: the supervisor space */
uint32_t *gmmu_xl_emit_moves(uint32_t *ptr, int to_user_dfc, int back);  /* MOVES: the SFC/DFC space, and back */
void      gmmu_xl_begin(uint32_t *code_base, uint32_t max_bytes);
int       gmmu_xl_insn(uint16_t *pc, uint32_t arm_off, uint32_t insn_count);
uint32_t *gmmu_xl_emit_ifetch(uint32_t *ptr, uint16_t *pc);
uint32_t  gmmu_xl_size(void);                 /* bytes of the table to keep behind the unit, 0 = none */
void     *gmmu_xl_store(void *dst, void *unit); /* copy it behind the unit's code; returns dst (NULL: none) */
/* the allocator's view at an instruction's start (src/armhf/RegisterAllocator.c) */
void RA_GmmuSnap(struct gmmu_frec *r);
/* the translator read code at this logical address (a later PFLUSH (An) there marks the JIT's units) */
void gmmu_code_mark(uint32_t la);
/* a unit at this m68k address dropped (src/M68k_Translator.c) */
void M68K_DropUnitAt(uint16_t *pc);

#define GMMU_FW_FLOOR_SEC  0xD00u
#define GMMU_FW_FLOOR_VA   (GMMU_FW_FLOOR_SEC << 20)
#define GMMU_HOLE_NSEC     0x100u
#define GMMU_HOLE_SEC      0xE00u
#define GMMU_TOP_SEC       0xFFFu
#define GMMU_TOP_FREE(la)  ((la) >= 0xFFFF8000u)
static inline int gmmu_fw_sec(uint32_t s) { return s >= GMMU_FW_FLOOR_SEC && s - GMMU_HOLE_SEC >= GMMU_HOLE_NSEC; }

void gmmu_reserve(uint32_t va, uint32_t mb);
void gmmu_boot_changed(void);

#define GMMU_PALIAS_SEC  0xDFBu      /* + 0xDFC: the command block */
#define GMMU_PMAINT_SEC  0xDFDu      /* a buffer's megabyte for the cache maintenance */
volatile uint32_t *gmmu_phys_map(uint32_t gp, uint32_t len);
int  gmmu_phys_maint(uint32_t gp, uint32_t len, int inval_only);
void gmmu_phys_unmap(void);
#define SHARE_DB_CMD_LEN 32u

void gmmu_off(void);
void gmmu_reset(struct M68KState *m);
int  jit_gmmu_lever_apply(uint32_t feats2, int ok);

void     gmmu_space_sync(struct M68KState *m);   /* the space SR.S names                          */
void     gmmu_space_super(void);                 /* the supervisor space (before an exception frame) */
uint32_t gmmu_xl_space(void);                    /* the translator: the ASID of the unit (0 = no check) */
#define GMMU_SPACE_SYNC(m) do { if (g_gmmu_active) gmmu_space_sync(m); } while (0)
#define GMMU_SPACE_SUPER() do { if (g_gmmu_active) gmmu_space_super(); } while (0)
#define GMMU_ACTIVE()      (g_gmmu_active != 0u)   /* C code reaching guest memory: a logical address, not the seam's */

#else
#define GMMU_SPACE_SYNC(m) do { } while (0)
#define GMMU_SPACE_SUPER() do { } while (0)
#define GMMU_ACTIVE()      0
#endif /* EMU68_GUEST_MMU */
#ifdef DE10NANO
#define B192_LATE __attribute__((section(".b192_late_text"), noinline, noclone, optimize("Os")))
#else
#define B192_LATE __attribute__((noinline, noclone))
#endif
#endif /* _GUEST_MMU_H */
