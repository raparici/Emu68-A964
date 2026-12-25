/*
    Copyright © 2026 Ruben Aparicio (@raparici)

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

/* DE25-Nano: the PowerPC 3D port's deferred draws. */

#ifndef DE25_P3DRING_H
#define DE25_P3DRING_H
#include <stdint.h>
#include "de25_ppc3d_disp.h"                /* the dispatcher's guest access (struct bm25_p3d_dx), the offsets */

#define BM25_P3DA_MASK_DRAWARRAY    1u
#define BM25_P3DA_MASK_KNOWN        1u          /* the bits this firmware implements                                */
#define BM25_P3DA_LVO               516u        /* W3D_DrawArray                                                    */
#define BM25_P3DA_IDX               ((BM25_P3DA_LVO - BM25_P3D_LVO_MIN) / 6u)  /* 81: its bm25_p3d_index(1, ...) */

#define BM25_P3DA_KEY               0xFE000000u /* the shadow's guest key (above: why it is free)                   */
#define BM25_P3DA_BYTES             0x40000u    /* 256 KB of entries                                                */
#define BM25_P3DA_NENT              128u        /* entries at most (a power of 2)                                   */
#define BM25_P3DA_ENT_MAX           0x8000u     /* one entry at most: 32 KB (larger draws run synchronously)        */
#define BM25_P3DA_MERGE             256u        /* field arrays this close in the guest share an interval           */
#define BM25_P3DA_PAD               256u        /* the bytes between two intervals in the copy                      */
#define BM25_P3DA_AW_LO             A3D_P_PENDING
#define BM25_P3DA_AW_HI             (A3D_P_ERRORS + 4u)     /* ... up to ERRORS's end, 116                      */
#define BM25_P3DA_TW                7u          /* the target words TBASE .. TFLAGS                                 */
_Static_assert(BM25_P3DA_KEY >= 0x80000000u && BM25_P3DA_KEY + BM25_P3DA_BYTES > BM25_P3DA_KEY,
               "the shadow sits above Zorro III space and does not wrap");
_Static_assert((BM25_P3DA_NENT & (BM25_P3DA_NENT - 1u)) == 0u, "BM25_P3DA_NENT: a power of 2");
_Static_assert(A3D_P_TFLAGS - A3D_P_TBASE == 4u * (BM25_P3DA_TW - 1u), "the 7 target words");
_Static_assert(BM25_P3DA_AW_LO == 96u && BM25_P3DA_AW_HI == 116u, "the agent words PENDING .. ERRORS");

/* why a DrawArray was not deferred (the [PPC3D] async line's `sync` counters; 0 = it was) */
#define BM25_P3DA_GO                0u
#define BM25_P3DA_R_NOTARMED        1u          /* no synchronous W3D_SUCCESS on this context since the last disarm  */
#define BM25_P3DA_R_TARGET          2u          /* armed, but the target words changed                              */
#define BM25_P3DA_R_UNTAGGED        3u          /* the context is not PPC-driven (de25_ppc3d.h bm25_p3d_tag)        */
#define BM25_P3DA_R_SYNCHRON        4u          /* W3D_SYNCHRON: the call waits for the drawing                     */
#define BM25_P3DA_R_INPUT           5u          /* prim, count, base: the engine would refuse (exact answer: sync)   */
#define BM25_P3DA_R_ARRAYS          6u          /* VPMODE, a stride: the engine would refuse                        */
#define BM25_P3DA_R_SPAN            7u          /* a field outside the Fast RAM spans                               */
#define BM25_P3DA_R_SPLIT           8u          /* u, v, w in different intervals                                   */
#define BM25_P3DA_R_SIZE            9u          /* the entry would exceed BM25_P3DA_ENT_MAX                         */
#define BM25_P3DA_R_FULL            10u         /* no room in the ring (entries or bytes): drained, then sync       */
#define BM25_P3DA_NR                11u

/* the drain sites (the line's `run` counters) */
#define BM25_P3DA_S3_CALL           0u          /* cpu3: a kind 1 ENGINE call (and a DrawArray that runs sync)      */
#define BM25_P3DA_S3_KIND2          1u          /* cpu3: a kind 2 call                                              */
#define BM25_P3DA_S3_NOTIMPL        2u          /* cpu3: before a NOTIMPL answer (the call goes to the 68k)         */
#define BM25_P3DA_S3_TPRIV          3u          /* cpu3: before SetFilter / SetTexEnv / SetWrapMode                 */
#define BM25_P3DA_S3_PROT           4u          /* cpu3: before the PPC's protection fault is served                */
#define BM25_P3DA_S3_FULL           5u          /* cpu3: a full ring                                                */
#define BM25_P3DA_S2_SITE           6u          /* cpu2: a fresh take of the engine lock (ONCALL, card, fault, ...) */
#define BM25_P3DA_NS                7u

/* one deferred draw (the producer writes it before publishing; nothing writes it after) */
struct bm25_p3da_ent
{
    uint32_t off, len;                      /* its bytes in the ring's buffer                                    */
    uint32_t ctx, priv, handle;             /* the real W3D_Context, its private block, the handle at the call    */
    uint32_t kind;                          /* A3D_DK_ARRAY                                                      */
    uint32_t sctx, spriv;                   /* their copies' guest addresses (in the shadow)                      */
    uint32_t gen;                           /* the ring's generation it was checked against (above: STALE)        */
};

/* the context the last synchronous W3D_SUCCESS armed (cpu3's alone) */
struct bm25_p3da_arm
{
    uint32_t on, ctx, priv, handle, gen;
    uint32_t tw[BM25_P3DA_TW];
};

struct bm25_p3da_ring
{
    volatile uint32_t head __attribute__((aligned(64)));    /* producer: entries published (release)             */
    uint32_t bh;                                            /* producer: the next entry's byte offset             */
    struct bm25_p3da_arm arm;                               /* producer: the armed context                        */
    volatile uint32_t tail __attribute__((aligned(64)));    /* consumers, under the engine lock: entries run      */
    volatile uint32_t gen;                                  /* cpu2: + 1 at a 68k ONCALL and at a discard         */
    volatile uint32_t off;                                  /* a deferred draw failed: no more for this launch    */
    volatile uint32_t reset;                                /* cpu2: a guest RESET is discarding (never drain)    */
    struct bm25_p3da_ent e[BM25_P3DA_NENT];
    uint8_t *buf;                                           /* BM25_P3DA_BYTES, 64-aligned, at BM25_P3DA_KEY      */
};

/* the context's array words, as a3d_draw.c a3d_arrays_read reads them (unit 0) */
struct bm25_p3da_arr { uint32_t vp, vstride, vmode, tp, tstride, tvoff, twoff, cp, cstride, cmode; };
static inline void bm25_p3da_arr_read(const struct bm25_p3d_dx *dx, uint32_t ctx, struct bm25_p3da_arr *a)
{
    a->vp = p3d_k1_l32(dx, ctx + W3D_CTX_VERTEXPOINTER);
    a->vstride = p3d_k1_l32(dx, ctx + W3D_CTX_VPSTRIDE);
    a->vmode = p3d_k1_l32(dx, ctx + W3D_CTX_VPMODE);
    a->tp = p3d_k1_l32(dx, ctx + W3D_CTX_TEXCOORDPOINTER);
    a->tstride = p3d_k1_l32(dx, ctx + W3D_CTX_TPSTRIDE);
    a->tvoff = p3d_k1_l32(dx, ctx + W3D_CTX_TPVOFFS);
    a->twoff = p3d_k1_l32(dx, ctx + W3D_CTX_TPWOFFS);
    a->cp = p3d_k1_l32(dx, ctx + W3D_CTX_COLORPOINTER);
    a->cstride = p3d_k1_l32(dx, ctx + W3D_CTX_CPSTRIDE);
    a->cmode = p3d_k1_l32(dx, ctx + W3D_CTX_CPMODE);
}

#define BM25_P3DA_NFA               5u          /* field arrays: position, u, v, w, colour                          */
#define BM25_P3DA_G_POS             0u
#define BM25_P3DA_G_TEX             1u
#define BM25_P3DA_G_COL             2u
struct bm25_p3da_plan
{
    uint32_t n;                             /* merged intervals                                                  */
    uint32_t lo[BM25_P3DA_NFA], hi[BM25_P3DA_NFA];          /* [lo, hi) guest, sorted                             */
    uint32_t soff[BM25_P3DA_NFA];           /* their offsets in the entry                                        */
    int32_t giv[3];                         /* group -> its interval, -1 = the group reads nothing                */
    uint32_t sctx_off, spriv_off;           /* the context's and the private block's copies in the entry          */
    uint32_t len;                           /* the entry's bytes (16-aligned)                                    */
};

static inline int p3da_fa(int64_t *lo, int64_t *hi, uint32_t p, int32_t off, uint32_t stride, uint32_t base,
                          uint32_t count, uint32_t size)
{
    *lo = (int64_t)p + off + (int64_t)base * stride;
    *hi = (int64_t)p + off + (int64_t)(base + count - 1u) * stride + size;
    return *lo >= 0 && *hi < (int64_t)0x100000000ll;
}

static inline uint32_t p3da_up16(uint32_t x) { return (x + 15u) & ~15u; }
static inline uint32_t p3da_place(uint32_t cur, uint32_t g) { return p3da_up16(cur) + (g & 15u); }

/* the vertex fields of [base, base + count) and the entry's layout: BM25_P3DA_GO or a BM25_P3DA_R_* */
static inline uint32_t bm25_p3da_plan(const struct bm25_p3da_arr *a, uint32_t ctx, uint32_t priv, uint32_t base,
                                      uint32_t count, const struct bm25_p3d_span *sp, unsigned nsp,
                                      struct bm25_p3da_plan *pl)
{
    if (a->vmode > W3D_VERTEX_D_D_D || a->vstride > 0x10000u || (a->tp && a->tstride > 0x10000u)
        || (a->cp && a->cstride > 0x10000u))
        return BM25_P3DA_R_ARRAYS;          /* a3d_fetch_array refuses these: the call's answer is the engine's */
    int64_t flo[BM25_P3DA_NFA], fhi[BM25_P3DA_NFA];
    uint32_t grp[BM25_P3DA_NFA], nf = 0;
    const uint32_t vsz = a->vmode == W3D_VERTEX_F_F_F ? 12u : (a->vmode == W3D_VERTEX_F_F_D ? 16u : 24u);
    if (!p3da_fa(&flo[nf], &fhi[nf], a->vp, 0, a->vstride, base, count, vsz))
        return BM25_P3DA_R_SPAN;
    grp[nf++] = BM25_P3DA_G_POS;
    if (a->tp) {
        const int32_t ov[3] = { 0, (int32_t)a->tvoff, (int32_t)a->twoff };
        for (uint32_t k = 0; k < (a->twoff ? 3u : 2u); k++) {
            if (!p3da_fa(&flo[nf], &fhi[nf], a->tp, ov[k], a->tstride, base, count, 4u))
                return BM25_P3DA_R_SPAN;
            grp[nf++] = BM25_P3DA_G_TEX;
        }
    }
    if (a->cp) {
        const uint32_t m = a->cmode & 0x1Fu;
        const uint32_t n = (m == W3D_CMODE_RGB || m == W3D_CMODE_BGR) ? 3u : 4u;
        if (!p3da_fa(&flo[nf], &fhi[nf], a->cp, 0, a->cstride, base, count, (a->cmode & W3D_COLOR_FLOAT) ? 4u * n : n))
            return BM25_P3DA_R_SPAN;
        grp[nf++] = BM25_P3DA_G_COL;
    }
    /* sort by start (insertion, five at most), then merge what overlaps or lies within BM25_P3DA_MERGE */
    for (uint32_t i = 1; i < nf; i++)
        for (uint32_t j = i; j > 0 && flo[j] < flo[j - 1u]; j--) {
            const int64_t l = flo[j], h = fhi[j];
            const uint32_t g = grp[j];
            flo[j] = flo[j - 1u]; fhi[j] = fhi[j - 1u]; grp[j] = grp[j - 1u];
            flo[j - 1u] = l; fhi[j - 1u] = h; grp[j - 1u] = g;
        }
    int32_t fiv[BM25_P3DA_NFA];
    pl->n = 0;
    for (uint32_t i = 0; i < nf; i++) {
        if (pl->n && flo[i] <= (int64_t)pl->hi[pl->n - 1u] + BM25_P3DA_MERGE) {
            if (fhi[i] > (int64_t)pl->hi[pl->n - 1u])
                pl->hi[pl->n - 1u] = (uint32_t)fhi[i];
        } else {
            pl->lo[pl->n] = (uint32_t)flo[i];
            pl->hi[pl->n] = (uint32_t)fhi[i];
            pl->n++;
        }
        fiv[i] = (int32_t)pl->n - 1;
    }
    pl->giv[0] = pl->giv[1] = pl->giv[2] = -1;
    for (uint32_t i = 0; i < nf; i++) {
        if (pl->giv[grp[i]] >= 0 && pl->giv[grp[i]] != fiv[i])
            return BM25_P3DA_R_SPLIT;       /* u, v, w apart: one texture pointer cannot follow two deltas */
        pl->giv[grp[i]] = fiv[i];
    }
    for (uint32_t k = 0; k < pl->n; k++)
        if (!bm25_p3d_range_ok(pl->lo[k], pl->hi[k] - pl->lo[k], sp, nsp))
            return BM25_P3DA_R_SPAN;        /* the engine reads only inside a range: what lies outside is not ours */
    /* the layout: the context, the private block, then each interval (alignment kept, the pad between two) */
    uint32_t cur = 0;
    pl->sctx_off = p3da_place(cur, ctx);
    cur = pl->sctx_off + W3D_CTX_SIZE_V4;
    pl->spriv_off = p3da_place(cur, priv);
    cur = pl->spriv_off + A3D_PRIV_SIZE;
    for (uint32_t k = 0; k < pl->n; k++) {
        if (k)
            cur += BM25_P3DA_PAD;
        if (cur > BM25_P3DA_ENT_MAX || pl->hi[k] - pl->lo[k] > BM25_P3DA_ENT_MAX)
            return BM25_P3DA_R_SIZE;
        pl->soff[k] = p3da_place(cur, pl->lo[k]);
        cur = pl->soff[k] + (pl->hi[k] - pl->lo[k]);
    }
    pl->len = p3da_up16(cur);
    return pl->len <= BM25_P3DA_ENT_MAX ? BM25_P3DA_GO : BM25_P3DA_R_SIZE;
}

/* room for `len` bytes and one entry (the producer only): 1 = *off is where it goes */
static inline int bm25_p3da_reserve(const struct bm25_p3da_ring *r, uint32_t len, uint32_t *off)
{
    const uint32_t h = r->head, t = __atomic_load_n(&r->tail, __ATOMIC_ACQUIRE);
    if (h - t >= BM25_P3DA_NENT || len > BM25_P3DA_BYTES)
        return 0;
    if (h == t) {
        *off = 0;                           /* empty: from the start again */
        return 1;
    }
    const uint32_t old = r->e[t & (BM25_P3DA_NENT - 1u)].off, bh = r->bh;
    if (bh > old) {                         /* the live bytes are [old, bh) */
        if (bh + len <= BM25_P3DA_BYTES) {
            *off = bh;
            return 1;
        }
        if (len <= old) {
            *off = 0;                       /* the end of the buffer skipped until the entries before it are run */
            return 1;
        }
        return 0;
    }
    if (bh + len <= old) {                  /* wrapped: [old, end) and [0, bh) live, [bh, old) free */
        *off = bh;
        return 1;
    }
    return 0;
}

static inline uint8_t *bm25_p3da_host(const struct bm25_p3da_ring *r, uint32_t g)
{
    return r->buf + (g - BM25_P3DA_KEY);
}

static inline void p3da_copy(uint8_t *d, const uint8_t *s, uint32_t n)
{
    while (n && ((uintptr_t)d & 7u)) {
        *d++ = *s++;
        n--;
    }
    for (; n >= 8u; n -= 8u, d += 8, s += 8) {
        uint64_t w;
        __builtin_memcpy(&w, s, 8);
        __builtin_memcpy(d, &w, 8);
    }
    while (n--)
        *d++ = *s++;
}

/* the delta of interval k: its copy's guest address minus its own */
static inline uint32_t p3da_delta(const struct bm25_p3da_plan *pl, uint32_t g, int32_t k)
{
    return k < 0 ? 0u : g + pl->soff[k] - pl->lo[k];
}

static inline void bm25_p3da_build(struct bm25_p3da_ring *r, uint32_t off, const struct bm25_p3da_plan *pl,
                                   const struct bm25_p3da_arr *a, const struct bm25_p3d_dx *dx, uint32_t ctx,
                                   uint32_t priv, uint32_t handle, uint32_t kind, uint32_t gen)
{
    uint8_t *d = r->buf + off;
    const uint32_t g = BM25_P3DA_KEY + off;     /* the entry's first byte, as a guest address */
    p3da_copy(d + pl->sctx_off, (const uint8_t *)dx->at(dx->u, ctx), W3D_CTX_SIZE_V4);     /* the context */
    p3da_copy(d + pl->spriv_off, (const uint8_t *)dx->at(dx->u, priv), A3D_PRIV_SIZE);     /* the private block */
    for (uint32_t k = 0; k < pl->n; k++)
        p3da_copy(d + pl->soff[k], (const uint8_t *)dx->at(dx->u, pl->lo[k]), pl->hi[k] - pl->lo[k]);
    volatile uint8_t *sc = d + pl->sctx_off;
    bm25_p3d_st(sc, W3D_CTX_DRIVER, g + pl->spriv_off);
    bm25_p3d_st(sc, W3D_CTX_VERTEXPOINTER, a->vp + p3da_delta(pl, g, pl->giv[BM25_P3DA_G_POS]));
    bm25_p3d_st(sc, W3D_CTX_TEXCOORDPOINTER, a->tp + p3da_delta(pl, g, pl->giv[BM25_P3DA_G_TEX]));
    bm25_p3d_st(sc, W3D_CTX_COLORPOINTER, a->cp + p3da_delta(pl, g, pl->giv[BM25_P3DA_G_COL]));
    struct bm25_p3da_ent *e = &r->e[r->head & (BM25_P3DA_NENT - 1u)];
    e->off = off;
    e->len = pl->len;
    e->ctx = ctx;
    e->priv = priv;
    e->handle = handle;
    e->kind = kind;
    e->sctx = g + pl->sctx_off;
    e->spriv = g + pl->spriv_off;
    e->gen = gen;
}

/* the entry built last goes to the consumers */
static inline void bm25_p3da_publish(struct bm25_p3da_ring *r)
{
    const struct bm25_p3da_ent *e = &r->e[r->head & (BM25_P3DA_NENT - 1u)];
    r->bh = e->off + e->len;
    __atomic_store_n(&r->head, r->head + 1u, __ATOMIC_RELEASE);
}

static inline int bm25_p3da_pending(const struct bm25_p3da_ring *r)
{
    return __atomic_load_n(&r->head, __ATOMIC_ACQUIRE) != __atomic_load_n(&r->tail, __ATOMIC_RELAXED);
}

/* the arm (cpu3's alone) */
static inline void bm25_p3da_tw_read(const struct bm25_p3d_dx *dx, uint32_t priv, uint32_t tw[BM25_P3DA_TW])
{
    for (uint32_t k = 0; k < BM25_P3DA_TW; k++)
        tw[k] = p3d_k1_l32(dx, priv + A3D_P_TBASE + 4u * k);
}

static inline void bm25_p3da_arm(struct bm25_p3da_arm *m, uint32_t ctx, uint32_t priv, uint32_t handle, uint32_t gen,
                                 const uint32_t tw[BM25_P3DA_TW])
{
    m->ctx = ctx;
    m->priv = priv;
    m->handle = handle;
    m->gen = gen;
    for (uint32_t k = 0; k < BM25_P3DA_TW; k++)
        m->tw[k] = tw[k];
    m->on = 1;
}

static inline void bm25_p3da_disarm(struct bm25_p3da_arm *m)
{
    m->on = 0;
}

static inline int bm25_p3da_drains_before(unsigned i)
{
    const uint32_t lvo = BM25_P3D_LVO_MIN + 6u * i;
    return lvo == 120u || lvo == 126u || lvo == 132u;
}

static inline uint32_t bm25_p3da_check(const struct bm25_p3da_ring *r, const struct bm25_p3d_dx *dx, const uint32_t *a,
                                       uint32_t priv, uint32_t handle, uint32_t tagged, uint32_t gen,
                                       struct bm25_p3da_plan *pl, struct bm25_p3da_arr *ar, uint32_t *off)
{
    const uint32_t ctx = a[0], prim = a[1], base = a[2], count = a[3];
    const struct bm25_p3da_arm *m = &r->arm;
    if (!m->on || m->ctx != ctx || m->priv != priv || m->handle != handle || m->gen != gen)
        return BM25_P3DA_R_NOTARMED;
    uint32_t tw[BM25_P3DA_TW];
    bm25_p3da_tw_read(dx, priv, tw);
    for (uint32_t k = 0; k < BM25_P3DA_TW; k++)
        if (tw[k] != m->tw[k])
            return BM25_P3DA_R_TARGET;
    if (tagged != handle)
        return BM25_P3DA_R_UNTAGGED;
    if (p3d_k1_l32(dx, ctx + W3D_CTX_STATE) & W3D_SYNCHRON)
        return BM25_P3DA_R_SYNCHRON;
    if (prim > W3D_PRIMITIVE_LINESTRIP || count == 0 || count > 0x100000u || base > 0x00FFFFFFu
        || count - 1u > 0x00FFFFFFu - base)
        return BM25_P3DA_R_INPUT;
    bm25_p3da_arr_read(dx, ctx, ar);
    const uint32_t why = bm25_p3da_plan(ar, ctx, priv, base, count, dx->sp, dx->nsp, pl);
    if (why != BM25_P3DA_GO)
        return why;
    return bm25_p3da_reserve(r, pl->len, off) ? BM25_P3DA_GO : BM25_P3DA_R_FULL;
}

struct bm25_p3da_cap
{
    struct bm25_p3da_ring *r;
    const struct bm25_p3da_plan *pl;
    const struct bm25_p3da_arr *ar;
    const struct bm25_p3d_dx *dx;           /* the guest as the dispatcher reads it                               */
    uint32_t off, ctx, priv, handle;
    uint32_t gen;                           /* the generation bm25_p3da_check was given                           */
    uint32_t done, bad;                     /* the entry built; an op that was not the one expected (never)       */
};
static inline uint64_t bm25_p3da_capture(void *u, uint32_t id, uint32_t d0, uint32_t d1, uint32_t a0, uint32_t a1)
{
    struct bm25_p3da_cap *c = (struct bm25_p3da_cap *)u;
    (void)d1;
    if (c->done || id != A3D_DRAW || d0 != A3D_DK_ARRAY || a0 != c->ctx || a1 != c->priv + A3D_P_SCRATCH) {
        c->bad++;
        return 0;
    }
    bm25_p3da_build(c->r, c->off, c->pl, c->ar, c->dx, c->ctx, c->priv, c->handle, A3D_DK_ARRAY, c->gen);
    c->done = 1;
    return 0;
}

struct bm25_p3da_ops
{
    volatile uint8_t *(*at)(void *u, uint32_t g);          /* the real private block, here                       */
    int32_t (*run)(void *u, const struct bm25_p3da_ent *e, int *lost);
    uint64_t (*now)(void *u);               /* the budget's clock (0 = no budget)                                */
    void *u;
};
struct bm25_p3da_res
{
    uint32_t run, failed, lost;
    uint32_t stale;                         /* entries checked against an older generation (run all the same)     */
    int32_t err;                            /* the first failure's d0                                            */
    uint32_t err_ctx;
};

static inline uint32_t bm25_p3da_drain(struct bm25_p3da_ring *r, uint32_t max, uint64_t budget,
                                       const struct bm25_p3da_ops *o, struct bm25_p3da_res *res)
{
    uint32_t t = r->tail;
    const uint32_t h = __atomic_load_n(&r->head, __ATOMIC_ACQUIRE);
    const uint64_t t0 = budget && o->now ? o->now(o->u) : 0u;
    uint32_t n = 0;
    while (t != h && n < max) {
        const struct bm25_p3da_ent *e = &r->e[t & (BM25_P3DA_NENT - 1u)];
        if (e->gen != r->gen) {             /* published across a 68k ONCALL's drain and its generation bump */
            if (!res->stale && !res->failed && !res->lost)
                res->err_ctx = e->ctx;
            res->stale++;
        }
        uint8_t *sp = bm25_p3da_host(r, e->spriv);
        volatile uint8_t *rp = o->at(o->u, e->priv);
        for (uint32_t k = 0; k < 4u; k++)
            sp[A3D_P_HANDLE + k] = rp[A3D_P_HANDLE + k];
        for (uint32_t k = BM25_P3DA_AW_LO; k < BM25_P3DA_AW_HI; k++)
            sp[k] = rp[k];
        int lost = 0;
        const int32_t d0 = o->run(o->u, e, &lost);
        if (!lost)
            for (uint32_t k = BM25_P3DA_AW_LO; k < BM25_P3DA_AW_HI; k++)
                rp[k] = sp[k];
        if (lost || d0 < 0) {
            if (!res->failed && !res->lost) {
                res->err = lost ? 0 : d0;   /* the first one: the line's */
                res->err_ctx = e->ctx;
            }
            if (lost)
                res->lost++;
            else
                res->failed++;
        }
        t++;
        __atomic_store_n(&r->tail, t, __ATOMIC_RELEASE);
        n++;
        if (budget && o->now && o->now(o->u) - t0 > budget)
            break;
    }
    res->run += n;
    return n;
}

static inline uint32_t bm25_p3da_discard(struct bm25_p3da_ring *r)
{
    const uint32_t h = __atomic_load_n(&r->head, __ATOMIC_ACQUIRE), n = h - r->tail;
    __atomic_store_n(&r->tail, h, __ATOMIC_RELEASE);
    __atomic_store_n(&r->gen, r->gen + 1u, __ATOMIC_RELEASE);
    return n;
}

struct bm25_p3da_st
{
    uint32_t enq;                           /* DrawArray answered at once, its engine work deferred              */
    uint32_t run[BM25_P3DA_NS];             /* deferred draws run, by drain site (BM25_P3DA_S*)                   */
    uint32_t sync[BM25_P3DA_NR];
    uint32_t derr, lost, dropped;           /* deferred draws that failed / whose context was gone / discarded    */
    uint32_t stale;
    uint32_t arms, peak_n, peak_len;        /* arms taken; the most entries waiting at once; the largest entry    */
    uint32_t capbad;                        /* the dispatcher's run with the capture op did not build (never)     */
    uint32_t lockwait;                      /* cpu3's 50 ms rounds without the lock before a drain (it waits on)   */
};
extern uint32_t g_bm25_p3d_async;
extern struct bm25_p3da_ring g_bm25_p3da;
extern struct bm25_p3da_st g_bm25_p3dast;
uint32_t bm25_p3da_drain2_c(uint32_t max, uint32_t site, uint32_t budget_us);
uint64_t bm25_p3da_drain3_c(uint32_t max, uint32_t site, uint32_t budget_us, uint32_t unused1, uint32_t unused2);

#ifdef BM25_P3DA_ENGINE_SIDE
static inline int bm25_p3da_eng_open(const struct bm25_p3da_ring *r, a3d_grange saved[A3D_GR_MAX], uint32_t *n)
{
    const a3d_grange *g = a3d_guest_ranges(n);
    if (*n >= A3D_GR_MAX)
        return 0;
    for (uint32_t i = 0; i < *n; i++) {
        saved[i] = g[i];
        if (g[i].lo < BM25_P3DA_KEY + BM25_P3DA_BYTES && BM25_P3DA_KEY < g[i].hi)
            return 0;
    }
    return a3d_guest_add(BM25_P3DA_KEY, BM25_P3DA_BYTES, r->buf, 0u, A3D_GR_READ | A3D_GR_WRITE);
}

static inline void bm25_p3da_eng_close(const a3d_grange saved[A3D_GR_MAX], uint32_t n)
{
    a3d_guest_reset();
    for (uint32_t i = 0; i < n; i++)
        (void)a3d_guest_add(saved[i].lo, saved[i].hi - saved[i].lo, saved[i].host, saved[i].phys, saved[i].flags);
}

static inline int32_t bm25_p3da_eng_draw(const struct bm25_p3da_ent *e,
                                         uint64_t (*body)(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t), int *lost)
{
    const uint32_t slot = (e->handle & 0xFFu) - 1u;
    *lost = 1;
    if (!e->handle || slot >= A3D_MAX_CTX)
        return W3D_ILLEGALINPUT;
    a3d_ctx *c = &a3d_ctxs[slot];
    if (!bm25_p3d_owner_match(c->used, c->gen, c->gctx, c->gpriv, e->ctx, e->priv, e->handle))
        return W3D_ILLEGALINPUT;
    *lost = 0;
    c->gctx = e->sctx;
    c->gpriv = e->spriv;
    const uint64_t d = body(A3D_DRAW, e->kind, 0u, e->sctx, e->spriv + A3D_P_SCRATCH);
    c->gctx = e->ctx;
    c->gpriv = e->priv;
    return (int32_t)(uint32_t)d;
}
#endif

#endif
