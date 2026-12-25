/*
    Copyright © 2026 Ruben Aparicio (@raparici)

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

/* DE25-Nano: the PowerPC kernel restarted on a guest RESET. */

#ifndef DE25_PPCRST_H
#define DE25_PPCRST_H
#include <stdint.h>
#include "de25_ppc.h"                       /* the BM25_PPC_* states */

#define BM25_PPC_RST_MS     200u            /* cpu2's bound for cpu3's ack (cpu3 may be finishing an engine call) */

#define BM25_PPC_RST_NONE   0               /* no PPC kernel to restart: never started, or stopped */
#define BM25_PPC_RST_ASK    1               /* ask cpu3 */
#define BM25_PPC_RST_STOP   2               /* cpu3 cannot answer: stop it at once */

#define BM25_PPC_RST_C_DOORBELL 1u          /* the ROM's STARTUP_DOORBELL 0xFFEFFF80 (the boot message's pointer)   */
#define BM25_PPC_RST_C_INTF     2u
#define BM25_PPC_RST_C_INT      3u

struct bm25_ppc_rst
{
    volatile uint32_t req;                  /* cpu2: + 1 per request                                            */
    volatile uint32_t ack;
    uint32_t taking;                        /* cpu3: the request read by leave3, acked by ack3                  */
    uint32_t resets;                        /* cpu2: guest RESETs met in PPC mode                               */
    uint32_t restarts;                      /* cpu2: ... answered: the kernel restarted                         */
    uint32_t stops;                         /* cpu2: ... not answered (or not answerable): the PPC stopped      */
    /* cpu3's look at the kernel it left, written before the ack (cpu2 prints it) */
    uint32_t old_state, old_pc, old_msr, old_polls;
    uint32_t epoch;                         /* the PPC JIT's epoch from the restart on                          */
    uint32_t dropped;                       /* bit 0 the engine lock was cpu3's, bit 1 the engine-run flag was up */
};

/* what a guest RESET does with the PPC in `state` */
static inline int bm25_ppc_rst_plan(uint32_t state)
{
    switch (state) {
    case BM25_PPC_DOWN:
    case BM25_PPC_OFF:
        return BM25_PPC_RST_NONE;
    case BM25_PPC_ARMED:
    case BM25_PPC_RUNNING:
        return BM25_PPC_RST_ASK;
    default:                                /* BOOTING, INIT (a start that did not finish), DEAD, RETURNED */
        return BM25_PPC_RST_STOP;
    }
}

struct bm25_ppc_rst_io
{
    uint64_t (*now)(void *u);               /* ticks                                                            */
    void (*kick)(void *u);                  /* INT.ARM raised (when cpu3's INT bytes are known), full barrier, event */
    void (*clear)(void *u, unsigned what);  /* one BM25_PPC_RST_C_* zeroed                                      */
    void (*release)(void *u);               /* PPCStart released                                                */
    void *u;
};

static inline int bm25_ppc_rst_ask(struct bm25_ppc_rst *r, const struct bm25_ppc_rst_io *io, uint64_t bound,
                                   uint64_t *ticks)
{
    const uint32_t want = r->req + 1u;
    __atomic_store_n(&r->req, want, __ATOMIC_RELEASE);
    const uint64_t t0 = io->now(io->u);
    uint64_t t = t0;
    int got;
    for (;;) {
        io->kick(io->u);
        got = __atomic_load_n(&r->ack, __ATOMIC_ACQUIRE) == want;
        t = io->now(io->u);
        if (got || t - t0 >= bound)
            break;
    }
    *ticks = t - t0;
    return got;
}

static inline void bm25_ppc_rst_finish(const struct bm25_ppc_rst_io *io, int go)
{
    io->clear(io->u, BM25_PPC_RST_C_DOORBELL);
    io->clear(io->u, BM25_PPC_RST_C_INTF);
    if (!go)
        return;                             /* INT.ARM stays raised: the stop that follows wants it */
    io->clear(io->u, BM25_PPC_RST_C_INT);
    io->release(io->u);
}

static inline int bm25_ppc_rst_asked(const struct bm25_ppc_rst *r)
{
    return __atomic_load_n(&r->req, __ATOMIC_RELAXED) != r->ack;
}

struct bm25_ppc_rst_leave
{
    void (*drop)(void *u);                  /* every lock cpu3 holds given back (bm25_ppc_off's way)            */
    void (*quiet)(void *u);                 /* the decrementer quiet, the reservation cleared                   */
    void *u;
};

static inline void bm25_ppc_rst_leave3(struct bm25_ppc_rst *r, const struct bm25_ppc_rst_leave *lv)
{
    lv->drop(lv->u);
    lv->quiet(lv->u);
    r->taking = __atomic_load_n(&r->req, __ATOMIC_ACQUIRE);
}

/* ... and says so (after everything it recorded for cpu2's line) */
static inline void bm25_ppc_rst_ack3(struct bm25_ppc_rst *r)
{
    __atomic_store_n(&r->ack, r->taking, __ATOMIC_RELEASE);
}

#endif
