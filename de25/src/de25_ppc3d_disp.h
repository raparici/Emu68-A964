/*
    Copyright © 2026 Ruben Aparicio (@raparici)

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

/* DE25-Nano: the PowerPC 3D port's Warp3D calls served by the firmware. */

#ifndef DE25_PPC3D_DISP_H
#define DE25_PPC3D_DISP_H
#include <stdint.h>
#include "de25_ppc3d.h"
#include "a3d_abi.h"                        /* the shared ONCALL interface (byte-identical with bigmigW3D's include/) */
#include "a3d_w3d.h"                        /* the shared Warp3D offsets and constants (idem) */

#define BM25_W3D_P_LOCKHANDLE       (A3D_P_STUB + 0u)   /* bigmigw3d.h P_LOCKHANDLE */
#define BM25_W3D_P_STUBFLAGS        (A3D_P_STUB + 4u)   /* bigmigw3d.h P_STUBFLAGS */
#define BM25_W3D_PF_FRAMEMARK       0x0001u
#define BM25_W3D_PF_BLENDSET        0x0002u
#define BM25_W3D_PF_BLENDMODE       0x0004u
#define BM25_W3D_MAXTEX             256u                /* bigmigw3d.h A3D_MAXTEX */
#define BM25_W3D_ENABLE             1u                  /* bigmig_w3d.h */
#define BM25_W3D_DISABLE            2u
#define BM25_W3D_ENABLED            1u
#define BM25_W3D_DISABLED           2u
#define BM25_W3D_FULLY_SUPPORTED    3u
#define BM25_W3D_PARTIALLY_SUPPORTED 4u
#define BM25_W3D_NOT_SUPPORTED      5u
#define BM25_W3D_TEXFMT_SUPPORTED   (1u << 0)
#define BM25_W3D_TEXFMT_UNSUPPORTED (1u << 1)
#define BM25_W3D_TEXFMT_FAST        (1u << 16)
#define BM25_W3D_A_NEVER            1u
#define BM25_W3D_A_ALWAYS           8u
#define BM25_W3D_LO_CLEAR           1u
#define BM25_W3D_LO_SET             16u
#define BM25_W3D_H_FAST             1u
#define BM25_W3D_H_NICE             3u
#define BM25_W3D_UNSUPPORTEDZCMP    (-13)
#define BM25_W3D_UNSUPPORTEDATEST   (-14)
#define BM25_W3D_UNSUPPORTEDFOG     (-16)
#define BM25_W3D_UNSUPPORTEDLOGICOP (-20)
#define BM25_W3D_NOSTENCILBUFFER    (-26)
#define BM25_W3D_UNSUPPORTED        (-30)
/* w3d_target.c a3d_dest_formats(): what the engine renders into */
#define BM25_W3D_DEST_FORMATS       (W3D_FMT_R5G6B5 | W3D_FMT_B5G6R5 | W3D_FMT_R5G6B5PC | W3D_FMT_B5G6R5PC     \
                                     | W3D_FMT_R5G5B5 | W3D_FMT_B5G5R5 | W3D_FMT_R5G5B5PC | W3D_FMT_B5G5R5PC  \
                                     | W3D_FMT_R8G8B8 | W3D_FMT_B8G8R8                                        \
                                     | W3D_FMT_A8R8G8B8 | W3D_FMT_A8B8G8R8 | W3D_FMT_R8G8B8A8 | W3D_FMT_B8G8R8A8)
#define BM25_W3D_Q_DRAW_POINT       1u
#define BM25_W3D_Q_DRAW_LINE        2u
#define BM25_W3D_Q_DRAW_TRIANGLE    3u
#define BM25_W3D_Q_DRAW_POINT_X     4u
#define BM25_W3D_Q_DRAW_LINE_X      5u
#define BM25_W3D_Q_TEXMAPPING       11u
#define BM25_W3D_Q_MIPMAPPING       12u
#define BM25_W3D_Q_BILINEARFILTER   13u
#define BM25_W3D_Q_MMFILTER         14u
#define BM25_W3D_Q_LINEAR_REPEAT    15u
#define BM25_W3D_Q_LINEAR_CLAMP     16u
#define BM25_W3D_Q_PERSPECTIVE      17u
#define BM25_W3D_Q_PERSP_REPEAT     18u
#define BM25_W3D_Q_PERSP_CLAMP      19u
#define BM25_W3D_Q_ENV_REPLACE      20u
#define BM25_W3D_Q_ENV_DECAL        21u
#define BM25_W3D_Q_ENV_MODULATE     22u
#define BM25_W3D_Q_ENV_BLEND        23u
#define BM25_W3D_Q_WRAP_ASYM        24u
#define BM25_W3D_Q_BLEND_DECAL_FOG  26u
#define BM25_W3D_Q_FLATSHADING      31u
#define BM25_W3D_Q_GOURAUDSHADING   32u
#define BM25_W3D_Q_ZBUFFER          41u
#define BM25_W3D_Q_ZBUFFERUPDATE    42u
#define BM25_W3D_Q_ZCOMPAREMODES    43u
#define BM25_W3D_Q_ALPHATEST        51u
#define BM25_W3D_Q_ALPHATESTMODES   52u
#define BM25_W3D_Q_BLENDING         61u
#define BM25_W3D_Q_SRCFACTORS       62u
#define BM25_W3D_Q_DESTFACTORS      63u
#define BM25_W3D_Q_ONE_ONE          64u
#define BM25_W3D_Q_FOGGING          71u
#define BM25_W3D_Q_LINEAR           72u
#define BM25_W3D_Q_EXPONENTIAL      73u
#define BM25_W3D_Q_S_EXPONENTIAL    74u
#define BM25_W3D_Q_INTERPOLATED     75u
#define BM25_W3D_Q_DITHERING        91u
#define BM25_W3D_Q_SCISSOR          101u
#define BM25_W3D_Q_MAXTEXWIDTH      111u
#define BM25_W3D_Q_MAXTEXHEIGHT     112u
#define BM25_W3D_Q_MAXTEXWIDTH_P    113u
#define BM25_W3D_Q_MAXTEXHEIGHT_P   114u
#define BM25_W3D_Q_LOGICOP          121u
#define BM25_W3D_Q_MASKING          131u
#define BM25_W3D_Q_CULLFACE         162u

#define BM25_P3D_K1_NOTIMPL     0           /* not served: status NOTIMPL, B's library forwards the call (Run68K) */
#define BM25_P3D_K1_SET         1           /* served from guest memory only */
#define BM25_P3D_K1_ENGINE      2

static inline int bm25_p3d_k1_served(unsigned i)
{
    static const uint8_t s[BM25_P3D_NLVO] = {
        /*  30 CreateContext 0     36 DestroyContext 0    42 GetState 1          48 SetState 1          */ 0, 0, 1, 1,
        /*  54 CheckDriver 0       60 LockHardware 1      66 UnLockHardware 1    72 WaitIdle 1          */ 0, 1, 1, 1,
        /*  78 CheckIdle 1         84 Query 1             90 GetTexFmtInfo 1     96 AllocTexObj 0       */ 1, 1, 1, 0,
        /* 102 FreeTexObj 0       108 ReleaseTexture 1   114 FlushTextures 1    120 SetFilter 1         */ 0, 1, 1, 1,
        /* 126 SetTexEnv 1        132 SetWrapMode 1      138 UpdateTexImage 0   144 UploadTexture 1     */ 1, 1, 0, 1,
        /* 150 DrawLine 1         156 DrawPoint 1        162 DrawTriangle 1     168 DrawTriFan 1        */ 1, 1, 1, 1,
        /* 174 DrawTriStrip 1     180 SetAlphaMode 1     186 SetBlendMode 1     192 SetDrawRegion 0     */ 1, 1, 1, 0,
        /* 198 SetFogParams 1     204 SetColorMask 1     210 SetStencilFunc 1   216 AllocZBuffer 1      */ 1, 1, 1, 1,
        /* 222 FreeZBuffer 1      228 ClearZBuffer 1     234 ReadZPixel 1       240 ReadZSpan 1         */ 1, 1, 1, 1,
        /* 246 SetZCompareMode 1  252 AllocStencilBuffer 1 258 ClearStencilBuffer 1 264 FillStencilBuffer 1 */ 1, 1, 1, 1,
        /* 270 FreeStencilBuffer 1 276 ReadStencilPixel 1 282 ReadStencilSpan 1 288 SetLogicOp 1          */ 1, 1, 1, 1,
        /* 294 Hint 1             300 SetDrawRegionWBM 0 306 GetDriverState 1   312 Flush 1             */ 1, 0, 1, 1,
        /* 318 SetPenMask 1       324 SetStencilOp 1     330 SetWriteMask 1     336 WriteStencilPixel 1 */ 1, 1, 1, 1,
        /* 342 WriteStencilSpan 1 348 WriteZPixel 1      354 WriteZSpan 1       360 SetCurrentColor 1   */ 1, 1, 1, 1,
        /* 366 SetCurrentPen 1    372 UpdateTexSubImage 0 378 FreeAllTexObj 0   384 GetDestFmt 0        */ 1, 0, 0, 0,
        /* 390 DrawLineStrip 1    396 DrawLineLoop 1     402 GetDrivers 0       408 QueryDriver 0       */ 1, 1, 0, 0,
        /* 414 GetDriverTexFmtInfo 0 420 RequestMode 0   426 SetScissor 1       432 FlushFrame 1        */ 0, 0, 1, 1,
        /* 438 TestMode 0         444 SetChromaTestBounds 1 450 ClearDrawRegion 1 456 DrawTriangleV 1   */ 0, 1, 1, 1,
        /* 462 DrawTriFanV 1      468 DrawTriStripV 1    474 GetScreenmodeList 0 480 FreeScreenmodeList 0 */ 1, 1, 0, 0,
        /* 486 BestModeID 0       492 VertexPointer 1    498 TexCoordPointer 1  504 ColorPointer 1      */ 0, 1, 1, 1,
        /* 510 BindTexture 1      516 DrawArray 1        522 DrawElements 1     528 SetFrontFace 1      */ 1, 1, 1, 1,
    };
    return i < BM25_P3D_NLVO ? s[i] : 0;
}

struct bm25_p3d_dx
{
    const struct bm25_p3d_span *sp;         /* the guest memory this code may read and write: the Fast RAM spans */
    unsigned nsp;
    volatile uint8_t *(*at)(void *u, uint32_t g);                  /* where guest address g is, here */
    uint64_t (*op)(void *u, uint32_t id, uint32_t d0, uint32_t d1, uint32_t a0, uint32_t a1);
    void (*relax)(void *u);
    void *u;
    uint32_t agent_version;                 /* HELLO's d0, what bigmigW3D's W3DBase->agent_version holds: 4 */
};

static inline int p3d_k1_in(const struct bm25_p3d_dx *dx, uint32_t g, uint32_t len)
{
    return bm25_p3d_range_ok(g, len, dx->sp, dx->nsp);
}
static inline uint32_t p3d_k1_l32(const struct bm25_p3d_dx *dx, uint32_t g) { return bm25_p3d_ld(dx->at(dx->u, g), 0); }
static inline void p3d_k1_s32(const struct bm25_p3d_dx *dx, uint32_t g, uint32_t v) { bm25_p3d_st(dx->at(dx->u, g), 0, v); }
static inline uint32_t p3d_k1_l16(const struct bm25_p3d_dx *dx, uint32_t g)
{
    const volatile uint8_t *b = dx->at(dx->u, g);
    return ((uint32_t)b[0] << 8) | b[1];
}
static inline void p3d_k1_s16(const struct bm25_p3d_dx *dx, uint32_t g, uint32_t v)
{
    volatile uint8_t *b = dx->at(dx->u, g);
    b[0] = (uint8_t)(v >> 8);
    b[1] = (uint8_t)v;
}
static inline int32_t p3d_k1_op(const struct bm25_p3d_dx *dx, uint32_t id, uint32_t d0, uint32_t d1, uint32_t a0,
                                uint32_t a1)
{
    return (int32_t)(uint32_t)dx->op(dx->u, id, d0, d1, a0, a1);        /* d0, a signed Warp3D code or value */
}

static inline int bm25_p3d_k1_ctx(const struct bm25_p3d_dx *dx, uint32_t c, uint32_t *priv)
{
    if (!c || (c & 1u) || !p3d_k1_in(dx, c, W3D_CTX_SIZE_V4))
        return 0;
    const uint32_t p = p3d_k1_l32(dx, c + W3D_CTX_DRIVER);
    if (!p || (p & 1u) || !p3d_k1_in(dx, p, A3D_PRIV_SIZE))
        return 0;
    if (p3d_k1_l32(dx, p + A3D_P_MAGIC) != A3D_PRIV_MAGIC || p3d_k1_l32(dx, p + A3D_P_VERSION) != A3D_ABI_VERSION)
        return 0;
    *priv = p;
    return 1;
}

/* a W3D_Texture and its block (W3D_TEX_DRIVER, bigmigw3d.h TPRIV) inside the spans */
static inline int p3d_k1_tex(const struct bm25_p3d_dx *dx, uint32_t t, uint32_t *tp)
{
    if (!p3d_k1_in(dx, t, W3D_TEX_SIZE))
        return 0;
    *tp = p3d_k1_l32(dx, t + W3D_TEX_DRIVER);
    return p3d_k1_in(dx, *tp, A3D_TPRIV_SIZE);
}

static inline int bm25_p3d_owner_match(uint32_t used, uint32_t gen, uint32_t gctx, uint32_t gpriv, uint32_t ctx,
                                       uint32_t priv, uint32_t handle)
{
    return used && gen == (handle >> 8) && gctx == ctx && gpriv == priv;
}

static inline int32_t p3d_k1_wait_fence(const struct bm25_p3d_dx *dx, uint32_t ctx, uint32_t fence)
{
    for (uint32_t n = 0;; n++) {
        const int32_t r = p3d_k1_op(dx, A3D_WAIT, fence, 0, ctx, 0);
        if (r != 1)
            return r < 0 ? r : W3D_SUCCESS;
        if ((n & 3u) == 3u)
            dx->relax(dx->u);
    }
}

/* bigmigW3D a3d_sync_if_synchron */
static inline void p3d_k1_sync(const struct bm25_p3d_dx *dx, uint32_t ctx)
{
    if (p3d_k1_l32(dx, ctx + W3D_CTX_STATE) & W3D_SYNCHRON)
        (void)p3d_k1_wait_fence(dx, ctx, 0);
}

static inline int32_t p3d_k1_draw(const struct bm25_p3d_dx *dx, uint32_t ctx, uint32_t kind, uint32_t a1)
{
    const int32_t r = p3d_k1_op(dx, A3D_DRAW, kind, 0, ctx, a1);
    p3d_k1_sync(dx, ctx);
    return r;
}

/* bigmigW3D a3d_query */
static inline uint32_t bm25_p3d_k1_query(uint32_t q, uint32_t destfmt, uint32_t agent)
{
    if (destfmt && !(destfmt & BM25_W3D_DEST_FORMATS))
        return BM25_W3D_NOT_SUPPORTED;
    switch (q) {
    case BM25_W3D_Q_DRAW_POINT: case BM25_W3D_Q_DRAW_LINE: case BM25_W3D_Q_DRAW_TRIANGLE:
    case BM25_W3D_Q_DRAW_POINT_X: case BM25_W3D_Q_DRAW_LINE_X:
    case BM25_W3D_Q_TEXMAPPING: case BM25_W3D_Q_MIPMAPPING: case BM25_W3D_Q_BILINEARFILTER:
    case BM25_W3D_Q_LINEAR_REPEAT: case BM25_W3D_Q_LINEAR_CLAMP: case BM25_W3D_Q_PERSPECTIVE:
    case BM25_W3D_Q_PERSP_REPEAT: case BM25_W3D_Q_PERSP_CLAMP:
    case BM25_W3D_Q_ENV_REPLACE: case BM25_W3D_Q_ENV_DECAL: case BM25_W3D_Q_ENV_MODULATE: case BM25_W3D_Q_ENV_BLEND:
    case BM25_W3D_Q_WRAP_ASYM: case BM25_W3D_Q_FLATSHADING: case BM25_W3D_Q_GOURAUDSHADING:
    case BM25_W3D_Q_ZBUFFER: case BM25_W3D_Q_ZBUFFERUPDATE: case BM25_W3D_Q_ZCOMPAREMODES:
    case BM25_W3D_Q_ALPHATEST: case BM25_W3D_Q_ALPHATESTMODES: case BM25_W3D_Q_BLENDING: case BM25_W3D_Q_ONE_ONE:
    case BM25_W3D_Q_DITHERING: case BM25_W3D_Q_SCISSOR: case BM25_W3D_Q_LOGICOP: case BM25_W3D_Q_MASKING:
    case BM25_W3D_Q_CULLFACE:
        return BM25_W3D_FULLY_SUPPORTED;
    case BM25_W3D_Q_FOGGING: case BM25_W3D_Q_LINEAR: case BM25_W3D_Q_EXPONENTIAL: case BM25_W3D_Q_S_EXPONENTIAL:
    case BM25_W3D_Q_BLEND_DECAL_FOG:
        return agent >= 3 ? BM25_W3D_FULLY_SUPPORTED : BM25_W3D_NOT_SUPPORTED;
    case BM25_W3D_Q_INTERPOLATED:
        return agent >= 3 ? BM25_W3D_PARTIALLY_SUPPORTED : BM25_W3D_NOT_SUPPORTED;
    case BM25_W3D_Q_MMFILTER:
    case BM25_W3D_Q_SRCFACTORS: case BM25_W3D_Q_DESTFACTORS:
        return BM25_W3D_PARTIALLY_SUPPORTED;
    case BM25_W3D_Q_MAXTEXWIDTH: case BM25_W3D_Q_MAXTEXHEIGHT: case BM25_W3D_Q_MAXTEXWIDTH_P:
    case BM25_W3D_Q_MAXTEXHEIGHT_P:
        return BM25_W3D_MAXTEX;
    default:
        return BM25_W3D_NOT_SUPPORTED;
    }
}

/* bigmigW3D a3d_texfmtinfo */
static inline uint32_t bm25_p3d_k1_texfmtinfo(uint32_t texfmt, uint32_t destfmt)
{
    if (destfmt && !(destfmt & BM25_W3D_DEST_FORMATS))
        return BM25_W3D_TEXFMT_UNSUPPORTED;
    switch (texfmt) {
    case W3D_R5G6B5: case W3D_A1R5G5B5: case W3D_A4R4G4B4:
        return BM25_W3D_TEXFMT_SUPPORTED | BM25_W3D_TEXFMT_FAST;
    case W3D_R8G8B8: case W3D_A8R8G8B8: case W3D_R8G8B8A8:
    case W3D_A8: case W3D_L8: case W3D_L8A8: case W3D_I8:
        return BM25_W3D_TEXFMT_SUPPORTED;
    default:
        return BM25_W3D_TEXFMT_UNSUPPORTED;
    }
}

#define P3D_K1_SERVE(cls)   do { if (!run) return (cls); if ((cls) == BM25_P3D_K1_ENGINE && !engine_ok) \
                                     return BM25_P3D_K1_NOTIMPL; } while (0)
#define P3D_K1_RET(cls, v)  do { P3D_K1_SERVE(cls); *r0 = (uint32_t)(v); return (cls); } while (0)

static inline int bm25_p3d_k1(unsigned i, const uint32_t *a, const struct bm25_p3d_dx *dx, int run, int engine_ok,
                              uint32_t *r0)
{
    if (!bm25_p3d_k1_served(i))
        return BM25_P3D_K1_NOTIMPL;
    const uint32_t ctx = a[0];
    uint32_t p, tp;
    if (!bm25_p3d_k1_ctx(dx, ctx, &p))
        return BM25_P3D_K1_NOTIMPL;         /* NULL / not a bigmigW3D context: its answer is the 68k's (cold) */
    *r0 = 0;
    const uint32_t lvo = BM25_P3D_LVO_MIN + 6u * i;
    switch (lvo) {
    case 42:
        P3D_K1_RET(BM25_P3D_K1_SET, (p3d_k1_l32(dx, ctx + W3D_CTX_STATE) & a[1]) ? BM25_W3D_ENABLED : BM25_W3D_DISABLED);
    case 48: {
        const uint32_t state = a[1], action = a[2];
        if (action == BM25_W3D_ENABLE && (state & p3d_k1_l32(dx, ctx + W3D_CTX_ENABLEMASK)) != state)
            P3D_K1_RET(BM25_P3D_K1_SET, W3D_UNSUPPORTEDSTATE);
        if (action != BM25_W3D_ENABLE && action != BM25_W3D_DISABLE)
            P3D_K1_RET(BM25_P3D_K1_SET, W3D_ILLEGALINPUT);
        P3D_K1_SERVE(BM25_P3D_K1_SET);
        uint32_t s = p3d_k1_l32(dx, ctx + W3D_CTX_STATE);
        s = action == BM25_W3D_ENABLE ? (s | state) : (s & ~state);
        if (state & W3D_BLENDING)       /* both actions: "the program set W3D_BLENDING itself" */
            p3d_k1_s32(dx, p + BM25_W3D_P_STUBFLAGS, p3d_k1_l32(dx, p + BM25_W3D_P_STUBFLAGS) | BM25_W3D_PF_BLENDSET);
        p3d_k1_s32(dx, ctx + W3D_CTX_STATE, s);
        return BM25_P3D_K1_SET;
    }
    case 60:
        if (!p3d_k1_l16(dx, ctx + W3D_CTX_HWLOCKED))
            return BM25_P3D_K1_NOTIMPL;
        P3D_K1_RET(BM25_P3D_K1_SET, W3D_SUCCESS);
    case 66:
        if (!p3d_k1_l16(dx, ctx + W3D_CTX_HWLOCKED))
            P3D_K1_RET(BM25_P3D_K1_SET, 0);                     /* not locked: nothing */
        if (p3d_k1_l32(dx, p + BM25_W3D_P_LOCKHANDLE))
            return BM25_P3D_K1_NOTIMPL;                         /* a3d_target_unlock would call UnLockBitMap */
        P3D_K1_SERVE(BM25_P3D_K1_ENGINE);
        if (dx->agent_version >= 2)
            (void)p3d_k1_op(dx, A3D_UNLOCK, 0, 0, ctx, 0);
        if (p3d_k1_l32(dx, p + A3D_P_POLICY) & A3D_POL_UNLOCK_WAIT)
            (void)p3d_k1_wait_fence(dx, ctx, 0);
        else if (!(p3d_k1_l32(dx, p + BM25_W3D_P_STUBFLAGS) & BM25_W3D_PF_FRAMEMARK))
            (void)p3d_k1_op(dx, A3D_FRAME, 0, 0, ctx, 0);       /* a program that never ends frames: the unlock does */
        p3d_k1_s32(dx, p + BM25_W3D_P_LOCKHANDLE, 0);           /* a3d_target_unlock with no bitmap lock held */
        p3d_k1_s16(dx, ctx + W3D_CTX_HWLOCKED, 0);
        return BM25_P3D_K1_ENGINE;
    case 72:
        P3D_K1_SERVE(BM25_P3D_K1_ENGINE);
        (void)p3d_k1_wait_fence(dx, ctx, 0);
        return BM25_P3D_K1_ENGINE;
    case 78: {
        P3D_K1_SERVE(BM25_P3D_K1_ENGINE);
        const int32_t r = p3d_k1_op(dx, A3D_WAIT, 0, 0, ctx, 0);
        *r0 = (uint32_t)(r == 0 ? W3D_SUCCESS : (r == 1 ? W3D_BUSY : r));
        return BM25_P3D_K1_ENGINE;
    }
    case 84:
        P3D_K1_RET(BM25_P3D_K1_SET, bm25_p3d_k1_query(a[1], a[2], dx->agent_version));
    case 90:
        P3D_K1_RET(BM25_P3D_K1_SET, bm25_p3d_k1_texfmtinfo(a[1], a[2]));
    case 108:
    case 114:
    case 144:
        P3D_K1_RET(BM25_P3D_K1_SET, W3D_SUCCESS);
    case 120: {
        uint32_t minf = a[2], magf = a[3];
        if (magf >= W3D_NEAREST_MIP_NEAREST && magf <= W3D_LINEAR_MIP_LINEAR && minf >= W3D_NEAREST && minf <= W3D_LINEAR) {
            const uint32_t x = minf;
            minf = magf;
            magf = x;
        }
        if (a[1] == 0 || minf < W3D_NEAREST || minf > W3D_LINEAR_MIP_LINEAR || magf < W3D_NEAREST || magf > W3D_LINEAR)
            P3D_K1_RET(BM25_P3D_K1_SET, W3D_ILLEGALINPUT);
        if (!p3d_k1_tex(dx, a[1], &tp))
            return BM25_P3D_K1_NOTIMPL;
        P3D_K1_SERVE(BM25_P3D_K1_SET);
        p3d_k1_s32(dx, tp + A3D_T_MINFILTER, minf);
        p3d_k1_s32(dx, tp + A3D_T_MAGFILTER, magf);
        return BM25_P3D_K1_SET;
    }
    case 126: {
        const uint32_t env = a[2], col = a[3];
        if (env < W3D_REPLACE || env > W3D_BLEND)
            P3D_K1_RET(BM25_P3D_K1_SET, W3D_UNSUPPORTEDTEXENV);
        if (col && !p3d_k1_in(dx, col, 16u))
            return BM25_P3D_K1_NOTIMPL;
        uint32_t mode_at, color_at;
        if (a[1] == 0 || (p3d_k1_l32(dx, ctx + W3D_CTX_STATE) & W3D_GLOBALTEXENV)) {
            mode_at = ctx + W3D_CTX_GLOBALTEXENVMODE;           /* the global environment (4.108's rule) */
            color_at = ctx + W3D_CTX_GLOBALTEXENVCOLOR;
        } else {
            if (!p3d_k1_tex(dx, a[1], &tp))
                return BM25_P3D_K1_NOTIMPL;
            mode_at = tp + A3D_T_ENVMODE;
            color_at = tp + A3D_T_ENVCOLOR;
        }
        P3D_K1_SERVE(BM25_P3D_K1_SET);
        p3d_k1_s32(dx, mode_at, env);
        if (col)
            for (uint32_t k = 0; k < 4u; k++)
                p3d_k1_s32(dx, color_at + 4u * k, p3d_k1_l32(dx, col + 4u * k));
        return BM25_P3D_K1_SET;
    }
    case 132: {
        const uint32_t s = a[2], t = a[3];
        if (a[1] == 0 || s < W3D_REPEAT || s > W3D_CLAMP || t < W3D_REPEAT || t > W3D_CLAMP)
            P3D_K1_RET(BM25_P3D_K1_SET, W3D_ILLEGALINPUT);
        if (!p3d_k1_tex(dx, a[1], &tp))
            return BM25_P3D_K1_NOTIMPL;
        P3D_K1_SERVE(BM25_P3D_K1_SET);
        p3d_k1_s32(dx, tp + A3D_T_WRAP_S, s);
        p3d_k1_s32(dx, tp + A3D_T_WRAP_T, t);
        return BM25_P3D_K1_SET;
    }
    case 150: case 156: case 162: case 168: case 174:   /* LibW3D_DrawLine / Point / Triangle / TriFan / TriStrip */
    case 390: case 396:                                 /* LibW3D_DrawLineStrip / LineLoop */
    case 456: case 462: case 468: {                     /* LibW3D_DrawTriangleV / TriFanV / TriStripV */
        if (!p3d_k1_l16(dx, ctx + W3D_CTX_HWLOCKED))
            return BM25_P3D_K1_NOTIMPL;                         /* a3d_unlocked: TypeOfMem (cold) */
        uint32_t kind;
        switch (lvo) {
        case 150: kind = A3D_DK_LINE; break;
        case 156: kind = A3D_DK_POINT; break;
        case 162: kind = A3D_DK_TRIANGLE; break;
        case 168: kind = A3D_DK_TRIFAN; break;
        case 174: kind = A3D_DK_TRISTRIP; break;
        case 390: kind = A3D_DK_LINESTRIP; break;
        case 396: kind = A3D_DK_LINELOOP; break;
        case 456: kind = A3D_DK_TRIANGLEV; break;
        case 462: kind = A3D_DK_TRIFANV; break;
        default:  kind = A3D_DK_TRISTRIPV; break;
        }
        P3D_K1_SERVE(BM25_P3D_K1_ENGINE);
        *r0 = (uint32_t)p3d_k1_draw(dx, ctx, kind, a[1]);
        return BM25_P3D_K1_ENGINE;
    }
    case 180: {
        const uint32_t mode = a[1], ref = a[2];
        if (mode < BM25_W3D_A_NEVER || mode > BM25_W3D_A_ALWAYS)
            P3D_K1_RET(BM25_P3D_K1_SET, BM25_W3D_UNSUPPORTEDATEST);
        if (ref && !p3d_k1_in(dx, ref, 4u))
            return BM25_P3D_K1_NOTIMPL;
        P3D_K1_SERVE(BM25_P3D_K1_SET);
        p3d_k1_s32(dx, p + A3D_P_ALPHA_FUNC, mode);
        if (ref)
            p3d_k1_s32(dx, p + A3D_P_ALPHA_REF, p3d_k1_l32(dx, ref));     /* the float's bits */
        return BM25_P3D_K1_SET;
    }
    case 186: {
        const uint32_t src = a[1], dst = a[2];
        if (src < W3D_ZERO || src > W3D_SRC_ALPHA_SATURATE || src == W3D_SRC_COLOR || src == W3D_ONE_MINUS_SRC_COLOR
            || dst < W3D_ZERO || dst > W3D_ONE_MINUS_DST_ALPHA || dst == W3D_DST_COLOR || dst == W3D_ONE_MINUS_DST_COLOR)
            P3D_K1_RET(BM25_P3D_K1_SET, W3D_ILLEGALINPUT);
        P3D_K1_SERVE(BM25_P3D_K1_SET);
        p3d_k1_s32(dx, p + A3D_P_BLEND_SRC, src);
        p3d_k1_s32(dx, p + A3D_P_BLEND_DST, dst);
        const uint32_t s = p3d_k1_l32(dx, p + BM25_W3D_P_STUBFLAGS);
        if (!(s & (BM25_W3D_PF_BLENDSET | BM25_W3D_PF_BLENDMODE)))
            p3d_k1_s32(dx, ctx + W3D_CTX_STATE, p3d_k1_l32(dx, ctx + W3D_CTX_STATE) | W3D_BLENDING);
        p3d_k1_s32(dx, p + BM25_W3D_P_STUBFLAGS, s | BM25_W3D_PF_BLENDMODE);
        return BM25_P3D_K1_SET;
    }
    case 198: {
        const uint32_t fog = a[1], mode = a[2];
        if (mode < W3D_FOG_LINEAR || mode > W3D_FOG_INTERPOLATED)
            P3D_K1_RET(BM25_P3D_K1_SET, BM25_W3D_UNSUPPORTEDFOG);
        if (fog && !p3d_k1_in(dx, fog, W3D_FG_SIZE))
            return BM25_P3D_K1_NOTIMPL;
        P3D_K1_SERVE(BM25_P3D_K1_SET);
        if (fog)
            for (uint32_t k = 0; k < W3D_FG_SIZE / 4u; k++)
                p3d_k1_s32(dx, ctx + W3D_CTX_FOG + 4u * k, p3d_k1_l32(dx, fog + 4u * k));
        p3d_k1_s32(dx, p + A3D_P_FOGMODE, mode);
        *r0 = (uint32_t)(dx->agent_version >= 3 ? W3D_SUCCESS : BM25_W3D_UNSUPPORTEDFOG);
        return BM25_P3D_K1_SET;
    }
    case 204: {
        P3D_K1_SERVE(BM25_P3D_K1_SET);
        p3d_k1_s32(dx, p + A3D_P_COLORMASK, ((a[1] & 0xFFFFu) ? 1u : 0u) | ((a[2] & 0xFFFFu) ? 2u : 0u) |
                                            ((a[3] & 0xFFFFu) ? 4u : 0u) | ((a[4] & 0xFFFFu) ? 8u : 0u));
        return BM25_P3D_K1_SET;
    }
    case 210: case 252: case 258: case 264: case 276: case 282:     /* the stencil calls: no stencil buffer */
    case 324: case 330: case 336: case 342:
        P3D_K1_RET(BM25_P3D_K1_SET, BM25_W3D_NOSTENCILBUFFER);
    case 270:   /* LibW3D_FreeStencilBuffer: W3D_SUCCESS */
    case 306:
    case 318:   /* LibW3D_SetPenMask: CLUT only, no effect */
    case 366:   /* LibW3D_SetCurrentPen */
        P3D_K1_RET(BM25_P3D_K1_SET, W3D_SUCCESS);
    case 216:
        P3D_K1_SERVE(BM25_P3D_K1_SET);
        p3d_k1_s16(dx, ctx + W3D_CTX_ZBUFFERALLOC, 1);
        return BM25_P3D_K1_SET;
    case 222:
        if (!p3d_k1_l16(dx, ctx + W3D_CTX_ZBUFFERALLOC))
            P3D_K1_RET(BM25_P3D_K1_SET, W3D_NOZBUFFER);
        P3D_K1_SERVE(BM25_P3D_K1_SET);
        p3d_k1_s16(dx, ctx + W3D_CTX_ZBUFFERALLOC, 0);
        return BM25_P3D_K1_SET;
    case 228: {
        const uint32_t cv = a[1];
        if (cv == 0)
            P3D_K1_RET(BM25_P3D_K1_SET, W3D_ILLEGALINPUT);
        if (!p3d_k1_l16(dx, ctx + W3D_CTX_ZBUFFERALLOC))
            P3D_K1_RET(BM25_P3D_K1_SET, W3D_NOZBUFFER);
        if (!p3d_k1_in(dx, cv, 8u))
            return BM25_P3D_K1_NOTIMPL;
        P3D_K1_SERVE(BM25_P3D_K1_ENGINE);
        p3d_k1_s32(dx, p + A3D_P_ZCLEAR, p3d_k1_l32(dx, cv));         /* the W3D_Double, next to the context */
        p3d_k1_s32(dx, p + A3D_P_ZCLEAR + 4u, p3d_k1_l32(dx, cv + 4u));
        p3d_k1_s32(dx, p + BM25_W3D_P_STUBFLAGS, p3d_k1_l32(dx, p + BM25_W3D_P_STUBFLAGS) | BM25_W3D_PF_FRAMEMARK);
        *r0 = (uint32_t)p3d_k1_op(dx, A3D_CLEAR, 2, 0, ctx, p + A3D_P_ZCLEAR);
        p3d_k1_sync(dx, ctx);
        return BM25_P3D_K1_ENGINE;
    }
    case 234: case 240: case 348: case 354: {  /* LibW3D_ReadZPixel / ReadZSpan / WriteZPixel / WriteZSpan: a3d_zspan */
        uint32_t op, x = a[1], y = a[2], n = 1, z, mask = 0;
        switch (lvo) {
        case 234: op = A3D_ZS_READPIXEL; z = a[3]; break;           /* (context, x, y, z *) */
        case 240: op = A3D_ZS_READSPAN; n = a[3]; z = a[4]; break;  /* (context, x, y, n, z *) */
        case 348: op = A3D_ZS_WRITEPIXEL; z = a[3]; break;          /* (context, x, y, z *): void */
        default:  op = A3D_ZS_WRITESPAN; n = a[3]; z = a[4]; mask = a[5]; break;   /* (context, x, y, n, z *, mask *) */
        }
        if (z == 0)
            P3D_K1_RET(BM25_P3D_K1_SET, (lvo == 234 || lvo == 240) ? (uint32_t)W3D_ILLEGALINPUT : 0u);
        if (!p3d_k1_l16(dx, ctx + W3D_CTX_ZBUFFERALLOC))
            P3D_K1_RET(BM25_P3D_K1_SET, (lvo == 234 || lvo == 240) ? (uint32_t)W3D_NOZBUFFER : 0u);
        P3D_K1_SERVE(BM25_P3D_K1_ENGINE);
        const uint32_t blk = p + A3D_P_SCRATCH;
        p3d_k1_s32(dx, blk + 0u, x);
        p3d_k1_s32(dx, blk + 4u, y);
        p3d_k1_s32(dx, blk + 8u, n);
        p3d_k1_s32(dx, blk + 12u, z);
        p3d_k1_s32(dx, blk + 16u, mask);
        const int32_t r = p3d_k1_op(dx, A3D_ZSPAN, op, 0, ctx, blk);
        *r0 = (lvo == 234 || lvo == 240) ? (uint32_t)r : 0u;
        return BM25_P3D_K1_ENGINE;
    }
    case 246:
        if (a[1] < W3D_Z_NEVER || a[1] > W3D_Z_ALWAYS)
            P3D_K1_RET(BM25_P3D_K1_SET, BM25_W3D_UNSUPPORTEDZCMP);
        P3D_K1_SERVE(BM25_P3D_K1_SET);
        p3d_k1_s32(dx, p + A3D_P_ZCOMPARE, a[1]);
        return BM25_P3D_K1_SET;
    case 288:
        if (a[1] < BM25_W3D_LO_CLEAR || a[1] > BM25_W3D_LO_SET)
            P3D_K1_RET(BM25_P3D_K1_SET, BM25_W3D_UNSUPPORTEDLOGICOP);
        P3D_K1_SERVE(BM25_P3D_K1_SET);
        p3d_k1_s32(dx, p + A3D_P_LOGICOP, a[1]);
        return BM25_P3D_K1_SET;
    case 294:
        P3D_K1_RET(BM25_P3D_K1_SET, (a[2] < BM25_W3D_H_FAST || a[2] > BM25_W3D_H_NICE) ? (uint32_t)W3D_ILLEGALINPUT
                                                                                      : (uint32_t)W3D_SUCCESS);
    case 312:
        P3D_K1_SERVE(BM25_P3D_K1_ENGINE);
        *r0 = (uint32_t)p3d_k1_op(dx, A3D_FLUSH, 0, 0, ctx, 0);
        return BM25_P3D_K1_ENGINE;
    case 360: {
        const uint32_t col = a[1];
        if (col == 0)
            P3D_K1_RET(BM25_P3D_K1_SET, W3D_ILLEGALINPUT);
        if (!p3d_k1_in(dx, col, 16u))
            return BM25_P3D_K1_NOTIMPL;
        P3D_K1_SERVE(BM25_P3D_K1_SET);
        for (uint32_t k = 0; k < 4u; k++)
            p3d_k1_s32(dx, p + A3D_P_CURCOLOR + 4u * k, p3d_k1_l32(dx, col + 4u * k));
        return BM25_P3D_K1_SET;
    }
    case 426: {
        const uint32_t sc = a[1];
        if (sc && !p3d_k1_in(dx, sc, 16u))
            return BM25_P3D_K1_NOTIMPL;
        P3D_K1_SERVE(BM25_P3D_K1_SET);
        if (sc)
            for (uint32_t k = 0; k < 4u; k++)
                p3d_k1_s32(dx, ctx + W3D_CTX_SCISSOR + 4u * k, p3d_k1_l32(dx, sc + 4u * k));
        return BM25_P3D_K1_SET;
    }
    case 432:
        P3D_K1_SERVE(BM25_P3D_K1_ENGINE);
        p3d_k1_s32(dx, p + BM25_W3D_P_STUBFLAGS, p3d_k1_l32(dx, p + BM25_W3D_P_STUBFLAGS) | BM25_W3D_PF_FRAMEMARK);
        (void)p3d_k1_op(dx, A3D_FRAME, 0, 0, ctx, 0);
        return BM25_P3D_K1_ENGINE;
    case 444:   /* LibW3D_SetChromaTestBounds: W3D_UNSUPPORTED, writes nothing */
        P3D_K1_RET(BM25_P3D_K1_SET, BM25_W3D_UNSUPPORTED);
    case 450: {
        if (!p3d_k1_l16(dx, ctx + W3D_CTX_HWLOCKED))
            return BM25_P3D_K1_NOTIMPL;                         /* a3d_unlocked: TypeOfMem (cold) */
        P3D_K1_SERVE(BM25_P3D_K1_ENGINE);
        *r0 = (uint32_t)p3d_k1_op(dx, A3D_CLEAR, 1, a[1], ctx, 0);
        p3d_k1_sync(dx, ctx);
        return BM25_P3D_K1_ENGINE;
    }
    case 492:
        if (a[3] > W3D_VERTEX_D_D_D)
            P3D_K1_RET(BM25_P3D_K1_SET, W3D_ILLEGALINPUT);
        P3D_K1_SERVE(BM25_P3D_K1_SET);
        p3d_k1_s32(dx, ctx + W3D_CTX_VERTEXPOINTER, a[1]);
        p3d_k1_s32(dx, ctx + W3D_CTX_VPSTRIDE, a[2]);
        p3d_k1_s32(dx, ctx + W3D_CTX_VPMODE, a[3]);
        p3d_k1_s32(dx, ctx + W3D_CTX_VPFLAGS, a[4]);
        return BM25_P3D_K1_SET;
    case 498: {
        const int32_t unit = (int32_t)a[3];
        if (unit < 0 || unit > 15)
            P3D_K1_RET(BM25_P3D_K1_SET, W3D_ILLEGALINPUT);
        P3D_K1_SERVE(BM25_P3D_K1_SET);
        const uint32_t u4 = 4u * (uint32_t)unit;
        p3d_k1_s32(dx, ctx + W3D_CTX_TEXCOORDPOINTER + u4, a[1]);
        p3d_k1_s32(dx, ctx + W3D_CTX_TPSTRIDE + u4, a[2]);
        p3d_k1_s32(dx, ctx + W3D_CTX_TPVOFFS + u4, a[4]);
        p3d_k1_s32(dx, ctx + W3D_CTX_TPWOFFS + u4, a[5]);
        p3d_k1_s32(dx, ctx + W3D_CTX_TPFLAGS + u4, a[6]);
        return BM25_P3D_K1_SET;
    }
    case 504:
        P3D_K1_SERVE(BM25_P3D_K1_SET);
        p3d_k1_s32(dx, ctx + W3D_CTX_COLORPOINTER, a[1]);
        p3d_k1_s32(dx, ctx + W3D_CTX_CPSTRIDE, a[2]);
        p3d_k1_s32(dx, ctx + W3D_CTX_CPMODE, a[4] | a[3]);
        p3d_k1_s32(dx, ctx + W3D_CTX_CPFLAGS, a[5]);
        return BM25_P3D_K1_SET;
    case 510:
        if (a[1] > 0u)
            P3D_K1_RET(BM25_P3D_K1_SET, W3D_ILLEGALINPUT);
        P3D_K1_SERVE(BM25_P3D_K1_SET);
        p3d_k1_s32(dx, ctx + W3D_CTX_CURRENTTEX, a[2]);
        return BM25_P3D_K1_SET;
    case 516: case 522: {
        if (!p3d_k1_l16(dx, ctx + W3D_CTX_HWLOCKED))
            return BM25_P3D_K1_NOTIMPL;                         /* a3d_unlocked: TypeOfMem (cold) */
        P3D_K1_SERVE(BM25_P3D_K1_ENGINE);
        const uint32_t blk = p + A3D_P_SCRATCH;
        p3d_k1_s32(dx, blk + 0u, a[1]);
        p3d_k1_s32(dx, blk + 4u, a[2]);
        p3d_k1_s32(dx, blk + 8u, a[3]);
        if (lvo == 522)
            p3d_k1_s32(dx, blk + 12u, a[4]);
        *r0 = (uint32_t)p3d_k1_draw(dx, ctx, lvo == 516 ? A3D_DK_ARRAY : A3D_DK_ELEMENTS, blk);
        return BM25_P3D_K1_ENGINE;
    }
    case 528:
        P3D_K1_SERVE(BM25_P3D_K1_SET);
        if (a[1] == W3D_CW || a[1] == W3D_CCW)
            p3d_k1_s32(dx, ctx + W3D_CTX_FRONTFACEORDER, a[1]);
        return BM25_P3D_K1_SET;
    default:
        return BM25_P3D_K1_NOTIMPL;         /* (a served LVO without a case: the table check catches it) */
    }
}
#undef P3D_K1_SERVE
#undef P3D_K1_RET

#endif
