/*
    Copyright © 2026 Ruben Aparicio (@raparici)

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

/* DE25-Nano: what de25_ppc.c and de25_ppc_poll.c share. */

#ifndef DE25_PPC_H
#define DE25_PPC_H
#include <stdint.h>
#include <stddef.h>

#ifndef BM25_PPC3D
#define BM25_PPC3D 0
#endif
#if BM25_PPC3D && !BM25_PPC
#error "BM25_PPC3D=1 needs BM25_PPC=1 (the port is served by cpu3's PPC vectors)"
#endif
#define BM25_P3D_LOCKCHECK 0

#define BM25_PPC_DOWN       0u
#define BM25_PPC_BOOTING    1u      /* CPU_ON asked; cpu3 in InitPPC()                                  */
#define BM25_PPC_INIT       2u
#define BM25_PPC_ARMED      3u      /* PPCStart armed (cpu2 saw it): upstream's release may come        */
#define BM25_PPC_RUNNING    4u      /* the PPC loop polled at least once                                */
#define BM25_PPC_DEAD       5u      /* an exception cpu3 does not serve: waiting for the stop           */
#define BM25_PPC_RETURNED   6u
#define BM25_PPC_OFF        7u      /* PSCI CPU_OFF asked by cpu3 itself                                */

struct bm25_ppc
{
    volatile uint32_t state;        /*  0 BM25_PPC_*                                                    */
    volatile uint32_t stop;         /*  4 cpu2: leave                                                   */
    volatile uint32_t irqs;         /*  8 IRQ/FIQ taken on cpu3 (the vectors' asm writes this offset)   */
    uint32_t polls;                 /* 12 ppc_platform_poll calls (the PPC loop's dispatches)           */
    uint32_t decs;                  /* 16 decrementer exceptions posted from CNTP's status              */
    uint32_t aborts;
    uint32_t unserved;              /* 24 exceptions not served (the first is recorded below)           */
    uint32_t poll_timer;            /* 28 1: no GIC -- the poll posts the decrementer                   */
    volatile uint8_t *ints;         /* 32 the PPC's INT bytes (ARM, ARM_err, EXT, RESET, DEC), from the poll */
    uint64_t esr, far, elr;         /* 40 the first unserved exception                                  */
    uint32_t hb_pc;                 /* 64 the PPC's PC (w18) at the poll                                */
    uint32_t hb_msr;                /* 68 its MSR                                                       */
    uint64_t hb_int64;              /* 72 its INT bytes (ARM, ARM_err, EXT, RESET, DEC, ...)            */
    uint32_t hb_xrng;               /* 80 the word at 0xFFEFFF80 as cpu3 reads it (the boot-message pointer) */
    uint32_t hb_seq;                /* 84 bumped at every clean                                         */
    uint32_t vec_ee;
    uint32_t msg_dup;               /* 92 putmsg lines collapsed as repeats of the previous one         */
#if BM25_PPC3D
    uint32_t p3d_calls;             /* 96 32-bit stores to the port word (every call, valid or not)      */
    uint32_t p3d_ping;              /*100 PING answered OK                                              */
    uint32_t p3d_refused;           /*104 a valid block answered with an error status (NOTIMPL, BADID...) */
    uint32_t p3d_badblock;          /*108 a block not 4-aligned or not inside one Fast RAM span: untouched */
    uint32_t p3d_badstore;          /*112 any other store in 0x00BFFF08..0F: skipped                    */
    uint32_t p3d_max_ticks;         /*116 the longest call, CNTPCT ticks                                */
    uint32_t p3d_first;             /*120 1 once the first call was printed                             */
    uint32_t p3d_nested;            /*124 nested aborts inside a port call's engine run, served by the 3D protection */
    uint32_t p3d_tags;              /*128 contexts tagged PPC-driven (first port call on a context)    */
    uint32_t p3d_engine;            /*132 kind 2 calls the engine ran on cpu3 (status OK)               */
    uint32_t p3d_cold;              /*136 kind 2 calls cpu2 did not lend the engine for in time (COLD)  */
    uint32_t p3d_grant_max_ticks;   /*140 the longest wait for cpu2's loan, CNTPCT ticks (kind 2 and kind 1) */
    uint32_t p3d_k1_set;            /*144 kind 1 calls served from guest memory alone (SET)             */
    uint32_t p3d_k1_engine;         /*148 kind 1 calls served with the engine, under the loan (ENGINE)  */
    uint32_t p3d_k1_notimpl;        /*152 kind 1 calls answered NOTIMPL (cold LVO, or an input it does not serve) */
    uint32_t p3d_k1_cold;           /*156 kind 1 ENGINE calls cpu2 did not lend the engine for in time (COLD) */
    uint32_t p3d_k1_notowned;       /*160 ... lent, but the context is not the engine's (NOTIMPL, nothing done) */
    uint32_t p3d_k1_ops;            /*164 ONCALL ids run for kind 1 calls                               */
    uint32_t p3d_k1_relax;          /*168 loans given back inside a wait (bigmigW3D's WaitTOF), then asked again */
    uint32_t p3d_k1_rewait;         /*172 ... asks that timed out (BM25_P3D_GRANT_MS) and were made again */
#endif
};
#if BM25_PPC3D
#include "de25_ppc3d.h"
struct bm25_p3d_tab
{
    uint32_t lvo_calls[84], lvo_refused[84];
    uint32_t id_calls[64], id_refused[64];
    struct bm25_p3d_tag ctx[BM25_P3D_NCTX];
};
extern struct bm25_p3d_tab g_bm25_p3d_tab;
struct bm25_p3d_lockst
{
    uint32_t c2_takes;              /* cpu2 sites that took it afresh in PPC mode (not nested)          */
    uint32_t c2_waits;              /* ... of them, the ones that waited for cpu3                       */
    uint64_t c2_wait_max;           /* cpu2's longest wait, CNTVCT ticks (the 68k's cost of the lock)   */
    uint32_t tick_aside;            /* cpu2's ticks that stood aside: the lock not free                 */
    uint32_t c3_takes;              /* cpu3's takes (port calls, re-takes after a relax)                */
    uint64_t c3_hold_max;           /* cpu3's longest hold, CNTPCT ticks                                */
    uint32_t order_bad;             /* LOCKCHECK: the engine lock taken with the seam lock held (0)     */
    uint32_t unheld;                /* LOCKCHECK: the engine entered in PPC mode without the lock (0)   */
    uint32_t c3_site_bad;           /* a cpu2 site reached on cpu3 outside a port call's hold (0)      */
};
extern struct bm25_elock g_bm25_p3d_elock;
extern struct bm25_p3d_lockst g_bm25_p3d_lockst;
struct bm25_p3d_protst
{
    uint32_t c3_faults;             /* PPC translation faults inside the protectable window (the path entered)  */
    uint32_t c3_served;             /* ... served: the page released (or found in transition), the access re-run */
    uint32_t c3_notours;            /* ... not a protected page nor one in transition (the other paths)       */
    uint32_t c3_waited;             /* ... that waited for the engine lock (cpu2 held it)                     */
    uint64_t c3_wait_max;           /* the longest of those waits, CNTPCT ticks                               */
    uint32_t c3_timeouts;           /* rounds of BM25_P3D_LOCK_MS that ended without the lock (the wait goes on) */
    uint32_t c3_nested;             /* faults taken while cpu3 already held the lock (one level deeper)       */
};
extern struct bm25_p3d_protst g_bm25_p3d_protst;
#endif
#define BM25_PPCS_INT64     416
#define BM25_PPCS_LR        (136 - 416)     /* LR, CTR, PC: as of the last saveContext()    */
#define BM25_PPCS_CTR       (140 - 416)
#define BM25_PPCS_PC        (144 - 416)
#define BM25_PPCS_MSR       (424 - 416)
#define BM25_PPCS_SRR0      (428 - 416)
#define BM25_PPCS_SRR1      (432 - 416)
#define BM25_PPCS_BASEREG   (512 - 416)     /* mtspr 944 (setBASE): the kernel's PowerPCBase */
#define BM25_PPC_IRQS_OFF_S "8"
_Static_assert(offsetof(struct bm25_ppc, irqs) == 8, "de25_ppc.c's IRQ vector writes offset 8");

extern struct bm25_ppc g_bm25_ppc;

#endif
