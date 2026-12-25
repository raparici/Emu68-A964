/*
    Copyright © 2026 Ruben Aparicio (@raparici)

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

/* DE25-Nano: the PowerPC 3D port's call block. */

#ifndef DE25_PPC3D_H
#define DE25_PPC3D_H
#include <stdint.h>

#define BM25_P3D_PORT           0x00BFFF08u     /* the port word (same 4 KB page as upstream's putmsg 0x00BFFF04) */
#define BM25_P3D_WINDOW         8u              /* 0x00BFFF08..0F: any other store here is a "bad store", skipped */
#define BM25_P3D_MAGIC          0x57335043u     /* 'W3PC' */
#define BM25_P3D_ABI            1u              /* the block's version, and the DT property's second cell */
#define BM25_P3D_BLOCK          64u

#define BM25_P3D_O_MAGIC        0u
#define BM25_P3D_O_VERSION      4u
#define BM25_P3D_O_KIND         8u
#define BM25_P3D_O_CODE         12u
#define BM25_P3D_O_R3           16u             /* r3..r10 at +16..+44 */
#define BM25_P3D_O_R0           48u
#define BM25_P3D_O_R1           52u
#define BM25_P3D_O_STATUS       56u

#define BM25_P3D_K_LVO          1u
#define BM25_P3D_K_ID           2u
#define BM25_P3D_K_PORT         3u
#define BM25_P3D_OP_PING        1u

#define BM25_P3D_LVO_MIN        30u             /* CreateContext */
#define BM25_P3D_LVO_MAX        528u            /* SetFrontFace */
#define BM25_P3D_NLVO           84u             /* (528 - 30) / 6 + 1, Warp3D.fd V1-V4 order */
#define BM25_P3D_ID_MIN         0x0300u
#define BM25_P3D_NID            64u             /* 0x0300..0x033F (a3d_abi.h) */

#define BM25_P3D_S_NONE         0u
#define BM25_P3D_S_OK           1u
#define BM25_P3D_S_NOENGINE     0xE0000001u
#define BM25_P3D_S_BADMAGIC     0xE0000002u
#define BM25_P3D_S_BADID        0xE0000003u
#define BM25_P3D_S_NOTIMPL      0xE0000004u
#define BM25_P3D_S_COLD         0xE0000005u
#define BM25_P3D_S_STOPPING     0xE0000006u

/* the DT property /emu68 bigmig,ppc3d = <port version features>, features: */
#define BM25_P3D_F_PORT         1u              /* the port is served */
#define BM25_P3D_F_LVO          2u              /*  */
#define BM25_P3D_F_ID           4u              /*  */

static inline uint32_t bm25_p3d_caps(int engine_up, uint32_t features, uint32_t a3d_abi, uint32_t a3d_agent)
{
    return (engine_up ? 1u : 0u) | (features & (BM25_P3D_F_LVO | BM25_P3D_F_ID)) |
           ((a3d_abi & 0xffu) << 8) | ((a3d_agent & 0xffu) << 16);
}

/* big-endian guest words, byte by byte (the same on the big-endian image and on a little-endian host) */
static inline uint32_t bm25_p3d_ld(const volatile uint8_t *b, uint32_t off)
{
    return ((uint32_t)b[off] << 24) | ((uint32_t)b[off + 1u] << 16) | ((uint32_t)b[off + 2u] << 8) | b[off + 3u];
}

static inline void bm25_p3d_st(volatile uint8_t *b, uint32_t off, uint32_t v)
{
    b[off] = (uint8_t)(v >> 24); b[off + 1u] = (uint8_t)(v >> 16); b[off + 2u] = (uint8_t)(v >> 8); b[off + 3u] = (uint8_t)v;
}

#define BM25_P3D_ST_NONE        0
#define BM25_P3D_ST_CALL        1
#define BM25_P3D_ST_BAD         2
static inline int bm25_p3d_store_class(uint64_t esr, uint64_t far, unsigned size)
{
    if ((esr >> 26) != 0x25u || !(esr & (1u << 6)))
        return BM25_P3D_ST_NONE;
    if (far < (uint64_t)BM25_P3D_PORT || far >= (uint64_t)BM25_P3D_PORT + BM25_P3D_WINDOW)
        return BM25_P3D_ST_NONE;
    return (far == (uint64_t)BM25_P3D_PORT && size == 4u) ? BM25_P3D_ST_CALL : BM25_P3D_ST_BAD;
}

struct bm25_p3d_span { uint32_t base, bytes; };

static inline int bm25_p3d_block_ok(uint32_t p, const struct bm25_p3d_span *s, unsigned n)
{
    if (p & 3u)
        return 0;
    for (unsigned i = 0; i < n; i++)
        if (s[i].bytes && (uint64_t)p >= s[i].base &&
            (uint64_t)p + BM25_P3D_BLOCK <= (uint64_t)s[i].base + s[i].bytes)
            return 1;
    return 0;
}

static inline int bm25_p3d_index(uint32_t kind, uint32_t code)
{
    switch (kind) {
    case BM25_P3D_K_LVO:
        if (code < BM25_P3D_LVO_MIN || code > BM25_P3D_LVO_MAX || (code - BM25_P3D_LVO_MIN) % 6u)
            return -1;
        return (int)((code - BM25_P3D_LVO_MIN) / 6u);
    case BM25_P3D_K_ID:
        if (code < BM25_P3D_ID_MIN || code >= BM25_P3D_ID_MIN + BM25_P3D_NID)
            return -1;
        return (int)(code - BM25_P3D_ID_MIN);
    case BM25_P3D_K_PORT:
        return code == BM25_P3D_OP_PING ? 0 : -1;
    default:
        return -1;
    }
}

/* the Warp3D name of kind 1 index i (Warp3D.fd V1-V4 order, design B.2; informational, for [PPC3DLVO]) */
static inline const char *bm25_p3d_lvo_name(unsigned i)
{
    static const char *const n[BM25_P3D_NLVO] = {
        "CreateContext", "DestroyContext", "GetState", "SetState", "CheckDriver", "LockHardware", "UnLockHardware",
        "WaitIdle", "CheckIdle", "Query", "GetTexFmtInfo", "AllocTexObj", "FreeTexObj", "ReleaseTexture",
        "FlushTextures", "SetFilter", "SetTexEnv", "SetWrapMode", "UpdateTexImage", "UploadTexture", "DrawLine",
        "DrawPoint", "DrawTriangle", "DrawTriFan", "DrawTriStrip", "SetAlphaMode", "SetBlendMode", "SetDrawRegion",
        "SetFogParams", "SetColorMask", "SetStencilFunc", "AllocZBuffer", "FreeZBuffer", "ClearZBuffer",
        "ReadZPixel", "ReadZSpan", "SetZCompareMode", "AllocStencilBuffer", "ClearStencilBuffer",
        "FillStencilBuffer", "FreeStencilBuffer", "ReadStencilPixel", "ReadStencilSpan", "SetLogicOp", "Hint",
        "SetDrawRegionWBM", "GetDriverState", "Flush", "SetPenMask", "SetStencilOp", "SetWriteMask",
        "WriteStencilPixel", "WriteStencilSpan", "WriteZPixel", "WriteZSpan", "SetCurrentColor", "SetCurrentPen",
        "UpdateTexSubImage", "FreeAllTexObj", "GetDestFmt", "DrawLineStrip", "DrawLineLoop", "GetDrivers",
        "QueryDriver", "GetDriverTexFmtInfo", "RequestMode", "SetScissor", "FlushFrame", "TestMode",
        "SetChromaTestBounds", "ClearDrawRegion", "DrawTriangleV", "DrawTriFanV", "DrawTriStripV",
        "GetScreenmodeList", "FreeScreenmodeList", "BestModeID", "VertexPointer", "TexCoordPointer", "ColorPointer",
        "BindTexture", "DrawArray", "DrawElements", "SetFrontFace"
    };
    return i < BM25_P3D_NLVO ? n[i] : "?";
}

/* how the port decides a call: PING is answered here, kind 2 goes to the engine, any other valid call is NOTIMPL */
struct bm25_p3d_env
{
    int engine_up;          /* g_bm25_a3d_up */
    int stopping;           /* g_bm25_ppc.stop */
    uint32_t caps;
    int kind2;
};
#define BM25_P3D_FEATURES       (BM25_P3D_F_PORT | BM25_P3D_F_LVO | BM25_P3D_F_ID)
#define BM25_P3D_D_ENGINE       0x00000100u

static inline uint32_t bm25_p3d_decide(uint32_t magic, uint32_t version, uint32_t kind, uint32_t code,
                                       const struct bm25_p3d_env *e)
{
    if (magic != BM25_P3D_MAGIC || version != BM25_P3D_ABI)
        return BM25_P3D_S_BADMAGIC;
    if (bm25_p3d_index(kind, code) < 0)
        return BM25_P3D_S_BADID;
    if (e->stopping)
        return BM25_P3D_S_STOPPING;
    if (kind == BM25_P3D_K_PORT)
        return BM25_P3D_S_OK;                   /* PING: the only op */
    if (!e->engine_up)
        return BM25_P3D_S_NOENGINE;
    if (kind == BM25_P3D_K_ID && e->kind2)
        return BM25_P3D_D_ENGINE;
    return BM25_P3D_S_NOTIMPL;                  /* kind 1 and kind 2 are not answered here */
}

static inline uint32_t bm25_p3d_serve(volatile uint8_t *b, const struct bm25_p3d_env *e, uint32_t *kind, uint32_t *code)
{
    const uint32_t magic = bm25_p3d_ld(b, BM25_P3D_O_MAGIC), version = bm25_p3d_ld(b, BM25_P3D_O_VERSION);
    *kind = bm25_p3d_ld(b, BM25_P3D_O_KIND);
    *code = bm25_p3d_ld(b, BM25_P3D_O_CODE);
    const uint32_t st = bm25_p3d_decide(magic, version, *kind, *code, e);
    if (st == BM25_P3D_D_ENGINE)
        return st;
    if (st == BM25_P3D_S_OK && *kind == BM25_P3D_K_PORT) {
        bm25_p3d_st(b, BM25_P3D_O_R0, BM25_P3D_ABI);
        bm25_p3d_st(b, BM25_P3D_O_R1, e->caps);
    }
    bm25_p3d_st(b, BM25_P3D_O_STATUS, st);
    return st;
}

#define BM25_P3D_D_LVO          0x00000200u
static inline uint32_t bm25_p3d_serve_x(volatile uint8_t *b, const struct bm25_p3d_env *e, uint32_t *kind,
                                        uint32_t *code)
{
    const uint32_t magic = bm25_p3d_ld(b, BM25_P3D_O_MAGIC), version = bm25_p3d_ld(b, BM25_P3D_O_VERSION);
    *kind = bm25_p3d_ld(b, BM25_P3D_O_KIND);
    *code = bm25_p3d_ld(b, BM25_P3D_O_CODE);
    const uint32_t st = bm25_p3d_decide(magic, version, *kind, *code, e);
    if (*kind == BM25_P3D_K_LVO && (st == BM25_P3D_S_NOTIMPL || st == BM25_P3D_S_NOENGINE))
        return BM25_P3D_D_LVO;
    return bm25_p3d_serve(b, e, kind, code);
}

static inline int bm25_p3d_wait_exact(int ppc_mode, int bootarg_exact)
{
    (void)ppc_mode;
    return bootarg_exact;
}

/* 1 = [p, p + len) lies inside ONE span (64-bit arithmetic: no wrap); len > 0 */
static inline int bm25_p3d_range_ok(uint32_t p, uint32_t len, const struct bm25_p3d_span *s, unsigned n)
{
    for (unsigned i = 0; i < n; i++)
        if (s[i].bytes && (uint64_t)p >= s[i].base && (uint64_t)p + len <= (uint64_t)s[i].base + s[i].bytes)
            return 1;
    return 0;
}

#define BM25_P3D_NCTX           8u              /* a3d_agent.h A3D_MAX_CTX */
struct bm25_p3d_tag { uint32_t handle, calls; };

#define BM25_P3D_PRIV_MAGIC     0x41334431u     /* a3d_abi.h A3D_PRIV_MAGIC 'A3D1' */
static inline uint32_t bm25_p3d_ctx_handle(uint32_t a0, const struct bm25_p3d_span *s, unsigned n,
                                           const volatile uint8_t *(*at)(uint32_t))
{
    if (!a0 || (a0 & 1u) || !bm25_p3d_range_ok(a0, 4u, s, n))
        return 0;
    const uint32_t priv = bm25_p3d_ld(at(a0), 0);
    if (!priv || (priv & 1u) || !bm25_p3d_range_ok(priv, 12u, s, n))
        return 0;
    const volatile uint8_t *p = at(priv);
    if (bm25_p3d_ld(p, 0) != BM25_P3D_PRIV_MAGIC)
        return 0;
    return bm25_p3d_ld(p, 8);
}

static inline int bm25_p3d_tag(struct bm25_p3d_tag *t, uint32_t handle)
{
    const uint32_t slot = (handle & 0xFFu) - 1u;
    if (!handle || slot >= BM25_P3D_NCTX)
        return -1;
    struct bm25_p3d_tag *e = &t[slot];
    if (e->handle == handle) {
        e->calls++;
        return 0;
    }
    e->handle = handle;
    e->calls = 1;
    return 1;
}

struct bm25_p3d_k2 { uint32_t d0, d1, a0, a1; };
static inline struct bm25_p3d_k2 bm25_p3d_k2_args(const volatile uint8_t *b)
{
    const struct bm25_p3d_k2 a = { bm25_p3d_ld(b, BM25_P3D_O_R3 + 4u), bm25_p3d_ld(b, BM25_P3D_O_R3 + 8u),
                                   bm25_p3d_ld(b, BM25_P3D_O_R3 + 12u), bm25_p3d_ld(b, BM25_P3D_O_R3 + 16u) };
    return a;
}

static inline void bm25_p3d_finish(volatile uint8_t *b, uint32_t st, uint32_t r0, uint32_t r1)
{
    if (st == BM25_P3D_S_OK) {
        bm25_p3d_st(b, BM25_P3D_O_R0, r0);
        bm25_p3d_st(b, BM25_P3D_O_R1, r1);
    }
    bm25_p3d_st(b, BM25_P3D_O_STATUS, st);
}

#define BM25_ELOCK_FREE         0u
#define BM25_ELOCK_CPU2         2u
#define BM25_ELOCK_CPU3         3u
#define BM25_P3D_LOCK_MS        50u         /*  */

struct bm25_elock
{
    volatile uint32_t owner;                /* BM25_ELOCK_FREE or the core holding it */
    uint32_t depth[4];                      /* nested holds, by core (written by that core only, while it owns) */
};

static inline int bm25_elock_try(struct bm25_elock *l, uint32_t me, int nest)
{
    if (__atomic_load_n(&l->owner, __ATOMIC_RELAXED) == me) {
        if (!nest)
            return 0;
        l->depth[me & 3u]++;
        return 1;
    }
    uint32_t e = BM25_ELOCK_FREE;
    if (!__atomic_compare_exchange_n(&l->owner, &e, me, 0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED))
        return 0;
    l->depth[me & 3u] = 1u;
    return 1;
}

/* one level back; the last one frees it */
static inline void bm25_elock_release(struct bm25_elock *l, uint32_t me)
{
    if (--l->depth[me & 3u] == 0u)
        __atomic_store_n(&l->owner, BM25_ELOCK_FREE, __ATOMIC_RELEASE);
}

/* every level at once, if `me` holds it (a core that leaves: PSCI CPU_OFF from inside a call) */
static inline void bm25_elock_drop(struct bm25_elock *l, uint32_t me)
{
    if (__atomic_load_n(&l->owner, __ATOMIC_RELAXED) == me) {
        l->depth[me & 3u] = 0u;
        __atomic_store_n(&l->owner, BM25_ELOCK_FREE, __ATOMIC_RELEASE);
    }
}

static inline int bm25_elock_held(const struct bm25_elock *l, uint32_t me)
{
    return __atomic_load_n(&l->owner, __ATOMIC_RELAXED) == me;
}

struct bm25_elock_wait
{
    uint64_t (*now)(void *u);
    void (*spin)(void *u, int expired);
    void *u;
};

static inline uint64_t bm25_elock_take(struct bm25_elock *l, uint32_t me, const struct bm25_elock_wait *w,
                                       uint64_t bound)
{
    if (bm25_elock_try(l, me, 1))
        return 0;
    const uint64_t t0 = w->now(w->u);
    uint64_t t = t0;
    while (!bm25_elock_try(l, me, 1)) {
        w->spin(w->u, t - t0 > bound);
        t = w->now(w->u);
    }
    return t - t0 ? t - t0 : 1u;
}

static inline int bm25_elock_take_bounded(struct bm25_elock *l, uint32_t me, const struct bm25_elock_wait *w,
                                          uint64_t bound, uint64_t *waited)
{
    const uint64_t t0 = w->now(w->u);
    uint64_t t = t0;
    int got;
    while (!(got = bm25_elock_try(l, me, 0))) {
        if (t - t0 > bound)
            break;
        w->spin(w->u, 0);
        t = w->now(w->u);
    }
    *waited = t - t0;
    return got;
}

static inline int bm25_lock_order_ok(uint32_t seam_holder, uint32_t me)
{
    return seam_holder != me;
}

#define BM25_P3D_V_NOTOURS      0
#define BM25_P3D_V_SERVE        1
#define BM25_P3D_V_RETRY        2

static inline int bm25_p3d_prot3_candidate(uint64_t esr, uint64_t far, uint32_t win_lo, uint32_t win_hi)
{
    if ((esr >> 26) != 0x25u || (esr & 0x3Cu) != 0x04u || !win_hi)
        return 0;
    if ((far >> 32) == 1u || (far >> 32) == 0xffffffffu)
        far &= 0xffffffffu;                     /* upstream's mirrors of the guest's 4 GB (mmu.c mirror_page) */
    return !(far >> 32) && (uint32_t)far >= win_lo && (uint32_t)far < win_hi;
}

static inline int bm25_p3d_prot3_take(struct bm25_elock *l, const struct bm25_elock_wait *w, uint64_t bound,
                                      uint64_t *waited, uint32_t *timeouts)
{
    *waited = 0;
    if (bm25_elock_held(l, BM25_ELOCK_CPU3)) {
        (void)bm25_elock_try(l, BM25_ELOCK_CPU3, 1);
        return 2;
    }
    for (;;) {
        uint64_t t = 0;
        const int got = bm25_elock_take_bounded(l, BM25_ELOCK_CPU3, w, bound, &t);
        *waited += t;
        if (got)
            return 1;
        (*timeouts)++;
    }
}

/* under the lock: what the fault is (BM25_P3D_V_*) */
static inline int bm25_p3d_prot_verdict(int in_window, int protected_now, int mapped_now)
{
    if (protected_now)
        return BM25_P3D_V_SERVE;
    if (in_window && mapped_now)
        return BM25_P3D_V_RETRY;
    return BM25_P3D_V_NOTOURS;
}

#endif
