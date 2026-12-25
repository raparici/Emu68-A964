/*
    Copyright © 2026 Ruben Aparicio (@raparici)

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

/* DE25-Nano: the OSD's JIT settings, applied while the guest runs. */

#include <stdint.h>
#include "A64.h"
#include "config.h"
#include "support.h"
#include "M68k.h"
#include "lists.h"
#include "tlsf.h"
#include "bigmig_de25.h"
#include "devicetree.h"

extern struct M68KState *__m68k_state;
extern void LRU_InvalidateAll(void);        /* a64/src/ExecutionLoop.c                                */
#include "globals.h"
#define m68k_jit_virt_base (globals.m68k_jit_virt_base)   /* a64/src/aarch64/start.c: the JIT arena (and its alias) */
extern int bm25_guest_ignore;
uint32_t bm25_launch_word(unsigned off);
void bm25_health_word(unsigned off, uint32_t v);
int bm25_bootarg(const char *token);

uint32_t bm25_jit_ie_mask = CACR_IE;        /* ExecutionLoop's cached test; 0 = every dispatch verified */
volatile uint32_t bm25_jit_flush_req;       /* 1 = drop every unit at the next uncached dispatch        */
uint32_t bm25_guest_tc_raw;                 /* the TC the guest WROTE (EMIT_MOVEC stores it E-cleared)  */

#define DEPTH_SHIFT     JCCB_INSN_DEPTH
#define DEPTH_FIELD     ((uint32_t)JCCB_INSN_DEPTH_MASK << JCCB_INSN_DEPTH)
#define LOOP_FIELD      ((uint32_t)JCCB_LOOP_COUNT_MASK << JCCB_LOOP_COUNT)
#define JC_OSD          (DEPTH_FIELD | LOOP_FIELD | JCCF_SOFT)
#define JC2_OSD         (JC2F_CHIP_SLOWDOWN | JC2F_DBF_SLOWDOWN | ((uint32_t)JC2_CCR_SCAN_MASK << JC2B_CCR_SCAN_DEPTH) \
                         | ((uint32_t)JC2_CHIP_SLOWDOWN_RATIO_MASK << JC2B_CHIP_SLOWDOWN_RATIO) | JC2F_BLITWAIT \
                         | BM25_JC2F_NO_INLOOP)

/* BM25_L_JIT_B bits 8-9: the JIT Cache row */
#define MODE_NORMAL     0u                  /* upstream's soft flush (its boot value)                 */
#define MODE_HARD       1u                  /* JCCF_SOFT clear                                        */
#define MODE_VERIFY     2u                  /* every dispatch CRC-verified (bm25_jit_ie_mask = 0)     */

static const uint32_t g_probe[2] = { 0x00004000u, 0x00040000u };

static int      g_up;                       /* the first tick with a guest state has run              */
static uint32_t g_ack;                      /* the last BM25_L_JIT_SEQ applied                        */
static uint32_t g_base;                     /* the OSD's depth, 1..256 (ICNT at boot)                 */
static uint32_t g_nc;                       /* the NOCACHE window's depth, 0 = none                   */
static uint32_t g_mode;                     /* the JIT Cache row in force, MODE_*                     */
static uint32_t g_mmu_off;                  /* Main turned 5. off                                     */
static uint32_t g_pace;                     /* the Blt Pace code in force (BM25_L_JIT_B bits 16-23)   */
static uint32_t g_jc_set, g_jc2_set;        /* the OSD-owned fields as this file last wrote them      */
static volatile int      g_cache_on;        /* the guest's CACR.IE as check_cacr last saw it          */
static volatile int      g_mmu_nc;          /* 5.: the guest's MMU / ITT makes its BaseMem code uncached */
static volatile int      g_temp;            /* the window's depth is in force                         */
static volatile uint32_t g_saved;           /* the depth field the window replaced (0 = 256)          */
static volatile uint32_t g_off_edges, g_on_edges;
static volatile int      g_dirty;
static uint32_t g_pub_phase;
/* 6. */
static volatile uint32_t g_cacr_last, g_cacr_writes;
static uint32_t g_mmu_edges, g_walk_state, g_walk_desc, g_mmu_logged;

static inline uint32_t depth_field(uint32_t d) { return (d & JCCB_INSN_DEPTH_MASK) << DEPTH_SHIFT; }   /* 256 -> 0 */
static inline uint32_t depth_of(uint32_t jc)  { uint32_t d = (jc >> DEPTH_SHIFT) & JCCB_INSN_DEPTH_MASK; return d ? d : 256u; }
static inline int guest_off(void)             { return !g_cache_on || g_mmu_nc; }

static void retire_units(void)
{
    __m68k_state->JIT_EPOCH = JIT_EPOCH_NEXT_UNITS(__m68k_state->JIT_EPOCH);
    LRU_InvalidateAll();
}

static void update_mask(void)
{
    uint32_t m = (g_mode == MODE_VERIFY || g_mmu_nc) ? 0u : (uint32_t)CACR_IE;
    if (m != bm25_jit_ie_mask && __m68k_state)
        __m68k_state->JIT_EPOCH++;
    bm25_jit_ie_mask = m;
}

static inline uint32_t window_depth(uint32_t base)
{
    return (g_nc && g_nc < base) ? g_nc : base;
}

static void window_enter(void)
{
    if (g_nc && !g_temp) {
        uint32_t jc = __m68k_state->JIT_CONTROL;
        g_saved = jc & DEPTH_FIELD;
        g_temp = 1;
        jc = (jc & ~DEPTH_FIELD) | depth_field(window_depth(depth_of(jc)));
        __m68k_state->JIT_CONTROL = jc;
        g_jc_set = (g_jc_set & ~DEPTH_FIELD) | (jc & DEPTH_FIELD);
    }
}

static int window_leave(void)
{
    if (!g_temp)
        return 0;
    uint32_t jc = __m68k_state->JIT_CONTROL;
    g_temp = 0;
    jc = (jc & ~DEPTH_FIELD) | g_saved;
    __m68k_state->JIT_CONTROL = jc;
    g_jc_set = (g_jc_set & ~DEPTH_FIELD) | (jc & DEPTH_FIELD);
    return 1;
}

void bm25_cacr_edge(uint32_t change, uint32_t cacr)
{
    g_cacr_last = cacr;                     /* 6.: every write, not only the edges */
    g_cacr_writes++;
    if (!(change & CACR_IE) || !__m68k_state)
        return;
    const int was_off = guest_off();
    if (!(cacr & CACR_IE)) {
        g_cache_on = 0;
        g_off_edges++;
        if (!was_off)
            window_enter();                 /* upstream frees every unit right after this returns (but the caller's) */
    } else {
        g_cache_on = 1;
        g_on_edges++;
        if (!guest_off() && window_leave())
            retire_units();
    }
    g_dirty = 1;
}

void bm25_jit_flush_service(void)
{
    extern struct List LRU;
    extern void *jit_tlsf;
    struct Node *n;
    bm25_jit_flush_req = 0;
    while ((n = REMTAIL(&LRU)))
    {
        struct M68KTranslationUnit *u = (void *)((char *)n - __builtin_offsetof(struct M68KTranslationUnit, mt_LRUNode));
        REMOVE(&u->mt_HashNode);
        tlsf_free(jit_tlsf, u);
        __m68k_state->JIT_UNIT_COUNT--;
    }
    __m68k_state->JIT_CACHE_FREE = tlsf_get_free_size(jit_tlsf);
    __m68k_state->JIT_EPOCH = JIT_EPOCH_NEXT_UNITS(__m68k_state->JIT_EPOCH);
    LRU_InvalidateAll();
}

uint32_t bm25_cpuram_phys(uint32_t m68k, uint32_t len);
static inline int ram_ok(uint32_t a)    { return !(a & 3u) && bm25_cpuram_phys(a, 4u) != 0u; }
static inline uint32_t rd(uint32_t a)   { return *(volatile const uint32_t *)(uintptr_t)a; }

/* g_walk_state values (published) */
#define WALK_NONE       0u                  /* no MMU asked, no ITT match: cacheable                  */
#define WALK_ITT        1u
#define WALK_TABLE      2u                  /* the tables were walked to a page descriptor            */
#define WALK_UNREAD     3u                  /* a table lies outside the fast RAM: not walked          */
#define WALK_INVALID    4u                  /* an invalid descriptor on the way                       */
#define WALK_8K         5u

/* 1 = the code page at `a` is NonCachable for a supervisor fetch, 0 = cacheable, -1 = unknown. */
static int code_page_nc(uint32_t a)
{
    const uint32_t itt[2] = { __m68k_state->ITT0, __m68k_state->ITT1 };
    for (int i = 0; i < 2; i++) {
        const uint32_t t = itt[i];
        if (!(t & 0x8000u) || ((t >> 13) & 3u) == 0u)      /* disabled, or user accesses only */
            continue;
        const uint32_t mask = (t >> 16) & 0xFFu, base = t >> 24;
        if ((((a >> 24) ^ base) & ~mask & 0xFFu) == 0u) {
            g_walk_state = WALK_ITT; g_walk_desc = t;
            return ((t >> 5) & 3u) >= 2u;
        }
    }
    const uint32_t tc = bm25_guest_tc_raw;
    if (!(tc & 0x8000u)) { g_walk_state = WALK_NONE; g_walk_desc = 0; return 0; }
    if (tc & 0x4000u)    { g_walk_state = WALK_8K;   g_walk_desc = tc; return -1; }
    uint32_t root = __m68k_state->SRP ? __m68k_state->SRP : __m68k_state->URP;
    uint32_t p = (root & ~0x1FFu) + ((a >> 25) & 0x7Fu) * 4u;
    if (!ram_ok(p)) { g_walk_state = WALK_UNREAD; g_walk_desc = p; return -1; }
    uint32_t d = rd(p);
    if (!(d & 2u)) { g_walk_state = WALK_INVALID; g_walk_desc = d; return -1; }
    p = (d & ~0x1FFu) + ((a >> 18) & 0x7Fu) * 4u;
    if (!ram_ok(p)) { g_walk_state = WALK_UNREAD; g_walk_desc = p; return -1; }
    d = rd(p);
    if (!(d & 2u)) { g_walk_state = WALK_INVALID; g_walk_desc = d; return -1; }
    p = (d & ~0xFFu) + ((a >> 12) & 0x3Fu) * 4u;
    if (!ram_ok(p)) { g_walk_state = WALK_UNREAD; g_walk_desc = p; return -1; }
    d = rd(p);
    if ((d & 3u) == 2u) {                   /* indirect */
        p = d & ~3u;
        if (!ram_ok(p)) { g_walk_state = WALK_UNREAD; g_walk_desc = p; return -1; }
        d = rd(p);
    }
    if ((d & 3u) == 0u || (d & 3u) == 2u) { g_walk_state = WALK_INVALID; g_walk_desc = d; return -1; }
    g_walk_state = WALK_TABLE; g_walk_desc = d;
    return ((d >> 5) & 3u) >= 2u;
}

static void mmu_eval(void)
{
    int nc = 0;
    if (!bm25_guest_ignore && !g_mmu_off) {
        for (unsigned i = 0; i < 2 && nc != 1; i++) {
            const int r = code_page_nc(g_probe[i]);
            if (r == 1) nc = 1;
        }
    }
    if (nc == g_mmu_nc)
        return;
    const int was_off = guest_off();
    g_mmu_nc = nc;
    g_mmu_edges++;
    update_mask();
    if (!was_off && guest_off()) {
        window_enter();
        bm25_jit_flush_req = 1;
    } else if (was_off && !guest_off()) {
        window_leave();
        retire_units();
    }
    g_dirty = 1;
    if (g_mmu_logged < 16u) {
        g_mmu_logged++;
        kprintf("[DE25] JIT: the guest's MMU marks its BaseMem code %s (TC %04x SRP %08x URP %08x ITT0 %08x ITT1 %08x, "
                "descriptor %08x, walk %u): %s\n", nc ? "NonCachable" : "cacheable", bm25_guest_tc_raw & 0xFFFFu,
                __m68k_state->SRP, __m68k_state->URP, __m68k_state->ITT0, __m68k_state->ITT1, g_walk_desc,
                g_walk_state, nc ? "Verify + the NOCACHE window, as a CACR.IE clear" : "back to the cached JIT");
    }
}

static void apply_words(uint32_t a, uint32_t b)
{
    uint32_t d = a & 0x1FFu;
    uint32_t nc = (a >> 9) & 0x1FFu;
    uint32_t ccrd = (a >> 18) & 0x1Fu;
    uint32_t lcnt = (a >> 24) & 0x1Fu;
    uint32_t cs = (b >> 4) & 0xFu;
    uint32_t mode = (b >> 8) & 3u;
    if (d == 0) d = 1;
    if (d > 256) d = 256;
    if (nc > 256) nc = 256;
    if (cs > 8) cs = 8;
    if (lcnt > 16) lcnt = 16;
    if (mode > MODE_VERIFY) mode = MODE_NORMAL;
    g_base = d;
    g_nc = nc;
    g_mmu_off = (b >> 10) & 1u;
    {
        extern uint32_t bm25_bltpace_ns;
        const uint32_t pc = (b >> 16) & 0xFFu;
        g_pace = pc;
        bm25_bltpace_ns = (pc == 0u || pc == 255u) ? 0u : pc * 100u;
    }

    uint32_t jc = __m68k_state->JIT_CONTROL, jc2 = __m68k_state->JIT_CONTROL2;
    uint32_t njc = jc & ~DEPTH_FIELD;
    if (g_temp && g_nc) {
        g_saved = depth_field(d);               /* restored when the guest's cache comes back */
        njc |= depth_field(window_depth(d));
    } else {
        g_temp = 0;
        njc |= depth_field(d);
    }
    if (lcnt)
        njc = (njc & ~LOOP_FIELD) | ((lcnt & JCCB_LOOP_COUNT_MASK) << JCCB_LOOP_COUNT);   /* 16 -> 0, as upstream reads it */
    njc = (mode == MODE_HARD) ? (njc & ~(uint32_t)JCCF_SOFT) : (njc | JCCF_SOFT);
    uint32_t njc2 = (jc2 & ~JC2_OSD)
                  | ((b & 1u) ? JC2F_DBF_SLOWDOWN : 0u)
                  | ((b & 2u) ? JC2F_BLITWAIT : 0u)
                  | ((b & (1u << 11)) ? BM25_JC2F_NO_INLOOP : 0u)
                  | ((ccrd & JC2_CCR_SCAN_MASK) << JC2B_CCR_SCAN_DEPTH)
                  | (cs ? (JC2F_CHIP_SLOWDOWN | (((cs - 1u) & JC2_CHIP_SLOWDOWN_RATIO_MASK) << JC2B_CHIP_SLOWDOWN_RATIO)) : 0u);
    const int was_verify = bm25_jit_ie_mask == 0u;
    g_mode = mode;
    update_mask();
    if (njc != jc || njc2 != jc2) {
        __m68k_state->JIT_CONTROL = njc;
        __m68k_state->JIT_CONTROL2 = njc2;
        retire_units();
    } else if (was_verify && bm25_jit_ie_mask) {
        retire_units();                         /* out of Verify: what ran verified is looked up afresh */
    }
    g_jc_set = njc & JC_OSD;
    g_jc2_set = njc2 & JC2_OSD;
}

static void publish(void)
{
    uint32_t jc = __m68k_state->JIT_CONTROL, jc2 = __m68k_state->JIT_CONTROL2;
    uint32_t f = BM25_JF_LIVE
               | (((jc & JC_OSD) != g_jc_set || (jc2 & JC2_OSD) != g_jc2_set) ? BM25_JF_GUEST_OVERRIDE : 0u)
               | (guest_off() ? BM25_JF_CACHE_OFF : 0u)
               | (g_temp ? BM25_JF_TEMP_DEPTH : 0u)
               | (bm25_guest_ignore ? BM25_JF_GUEST_IGNORE : 0u)
               | (bm25_jit_ie_mask == 0u ? BM25_JF_VERIFY : 0u)
               | (g_mmu_nc ? BM25_JF_MMU_NC : 0u)
               | BM25_JF_CACHE_ROW;
    bm25_health_word(BM25_H_JIT + 4, g_ack);
    bm25_health_word(BM25_H_JIT + 8, f);
    bm25_health_word(BM25_H_JIT + 12, jc);
    bm25_health_word(BM25_H_JIT + 16, jc2);
    bm25_health_word(BM25_H_JIT + 20, (g_base & 0x1FFu) | ((g_nc & 0x1FFu) << 16));
    bm25_health_word(BM25_H_JIT + 24, g_off_edges);
    bm25_health_word(BM25_H_JIT + 28, g_on_edges);
    /* 6. the guest's requests (BM25_H_JIT2) */
    bm25_health_word(BM25_H_JIT2 + 4, g_cacr_last);
    bm25_health_word(BM25_H_JIT2 + 8, (bm25_guest_tc_raw & 0xFFFFu) | (g_cacr_writes << 16));
    bm25_health_word(BM25_H_JIT2 + 12, __m68k_state->ITT0);
    bm25_health_word(BM25_H_JIT2 + 16, __m68k_state->ITT1);
    bm25_health_word(BM25_H_JIT2 + 20, __m68k_state->SRP);
    bm25_health_word(BM25_H_JIT2 + 24, __m68k_state->URP);
    bm25_health_word(BM25_H_JIT2 + 28, g_walk_desc);
    bm25_health_word(BM25_H_JIT2 + 32, g_mode | (g_mmu_off << 2) | (g_walk_state << 4) | (g_pace << 8) | (g_mmu_edges << 16));
    bm25_health_word(BM25_H_JIT2 + 36, __m68k_state->DTT0);
    bm25_health_word(BM25_H_JIT2 + 40, __m68k_state->DTT1);
    __asm__ volatile("dsb sy" ::: "memory");
    bm25_health_word(BM25_H_JIT, BM25_JIT_MAGIC);
    bm25_health_word(BM25_H_JIT2, BM25_JIT2_MAGIC);
}

void bm25_jitlive_init(void)
{
    uint32_t emu68_icnt = dt_get_property_value_u32(dt_find_node("/emu68/defaults"), "insn-count", EMU68_M68K_INSN_DEPTH, 0);
    bm25_health_word(BM25_H_JIT, 0);
    bm25_health_word(BM25_H_JIT2, 0);
    g_up = 0;
    g_base = (uint32_t)emu68_icnt;
    g_nc = 0;
    g_temp = 0;
    g_mode = MODE_NORMAL;
    g_mmu_off = 0;
    g_pace = 0;
    {
        extern uint32_t bm25_bltpace_ns;
        bm25_bltpace_ns = 0;
    }
    g_mmu_nc = 0;
    g_mmu_edges = g_mmu_logged = 0;
    g_walk_state = WALK_NONE;
    g_walk_desc = 0;
    g_cacr_last = g_cacr_writes = 0;
    bm25_guest_tc_raw = 0;
    bm25_jit_flush_req = 0;
    update_mask();
    g_cache_on = bm25_guest_ignore || bm25_bootarg("enable_cache");
    g_off_edges = g_on_edges = 0;
    kprintf("[DE25] JIT live: the OSD's JIT page applies live (de25_jitlive.c), readback at health + 0x%x / + 0x%x\n",
            (unsigned)BM25_H_JIT, (unsigned)BM25_H_JIT2);
}

/* cpu2's tick, once a millisecond (de25_irq.c). elr = where the tick interrupted. */
void bm25_jitlive_tick(uint64_t elr)
{
    if (!__m68k_state)
        return;
    if (!g_up) {
        g_up = 1;
        g_jc_set = __m68k_state->JIT_CONTROL & JC_OSD;
        g_jc2_set = __m68k_state->JIT_CONTROL2 & JC2_OSD;
        g_dirty = 1;
    }
    const uint64_t base = (uint64_t)(uintptr_t)m68k_jit_virt_base;
    /* the arena and its read-only alias 64 GB above it (start.c maps both); a JIT is a few tens of MB */
    const int in_jit = base && elr - base < (1ULL << 36) + (1ULL << 30);
    uint32_t seq = bm25_launch_word(BM25_L_JIT_SEQ);
    if (seq != g_ack && in_jit) {
        __asm__ volatile("dmb ish" ::: "memory");
        uint32_t a = bm25_launch_word(BM25_L_JIT_A), b = bm25_launch_word(BM25_L_JIT_B);
        apply_words(a, b);
        g_ack = seq;
        g_dirty = 1;
        kprintf("[DE25] JIT live: seq %u applied: depth %u (in force %u%s), window %u, cache mode %u%s, JIT_CONTROL %08x "
                "JIT_CONTROL2 %08x\n", seq, g_base, depth_of(__m68k_state->JIT_CONTROL), g_temp ? ", NOCACHE window" : "",
                g_nc, g_mode, g_mmu_off ? ", MMU cache modes ignored" : "", __m68k_state->JIT_CONTROL,
                __m68k_state->JIT_CONTROL2);
    }
    if (in_jit)
        mmu_eval();
    if (g_dirty || ++g_pub_phase >= 250u) {
        g_dirty = 0;
        g_pub_phase = 0;
        publish();
    }
}
