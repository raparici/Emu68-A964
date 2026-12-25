/*
    Copyright © 2026 Ruben Aparicio (@raparici)

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

/* DE25-Nano: the 3D engine's render-target page protection (data-abort side). */

#include <stdint.h>

void kprintf(const char *fmt, ...);
#include "mmu.h"
uint64_t bm25_a3d_rcall(uint32_t (*fn)(uint32_t, uint32_t, uint32_t), uint32_t a, uint32_t b, uint32_t c);
int bm25_cpu3_drain(void);
uint32_t a3d_touch(uint32_t lo, uint32_t hi, uint32_t why);
extern volatile uint32_t g_bm25_a3d_busy;
int bm25_on_cpu3(void);
#if BM25_PPC3D
static volatile uint32_t g_ap_c3_svc, g_ap_c3_busy;
static inline int ap_c3_svc(void)
{
    return g_ap_c3_svc && bm25_on_cpu3();
}
#define AP_BUSY(v)  do { if (ap_c3_svc()) g_ap_c3_busy = (v); else g_bm25_a3d_busy = (v); } while (0)
#else
#define AP_BUSY(v)  g_bm25_a3d_busy = (v)
#endif
static inline int ap_in_agent(void)
{
#if BM25_PPC3D
    if (ap_c3_svc())
        return g_ap_c3_busy;
#endif
    return g_bm25_a3d_busy || bm25_on_cpu3();
}
extern char __bootstrap_start[], __vectors_start[];
#if BM25_PPC3D
#include "de25_p3dlock.h"
#include "de25_ppc3d.h"
#else
#define P3D_HOLD() do { } while (0)
#endif

#define AP_KEYS3D           24u         /* a3d_agent.h A3D_MAX_CTX * A3D_PROT_SLOTS (de25_a3d.c asserts it)          */
#define AP_QKEYS            4u          /* the RTG blit queue's covered memory (zz_card.c ZZ_COVER_MAX)              */
#define AP_KEYS             (AP_KEYS3D + AP_QKEYS)
#define AP_SPLITS           32u         /* 2 MB regions split into pages: the 64 MB window at most                   */
#define AP_WIN_PAGES        16384u      /* 64 MB of 4 KB pages: the protectable window's page bitmap                 */
#define AP_TLB_PAGES_MAX    32u         /* more changed pages than this in one apply: the whole EL1 TLB instead      */
#define AP_PHYS_VIRT        0xffffff9000000000ULL   /* mmu.c PHYS_VIRT_OFFSET: the tables' linear map               */
#define AP_TOUCH_FAULT      1u          /* a3d_agent.h A3D_TOUCH_*                                                   */
#define AP_TOUCH_FENCE      2u
#define AP_TOUCH_SHARED     0x100u

typedef struct
{
    uint32_t base, lo, hi;      /* hi == 0: unused.  [lo, hi) protected; [base, hi) is what fences match            */
    uint32_t armed;
    uint32_t pending;
} ap_key;

static ap_key g_key[AP_KEYS];
static uint32_t g_win_lo, g_win_hi;                 /* the protectable window (guest addresses); hi 0 = none        */
static uint32_t g_split[AP_SPLITS], g_nsplit;       /* the 2 MB regions split into L3 tables (guest addresses)     */
static uint64_t g_bits[AP_WIN_PAGES / 64u];
static uint32_t g_hold;                             /* every page accessible                                        */

volatile uint32_t g_bm25_prot_on;
uint32_t g_ap_faults, g_ap_idle, g_ap_shared, g_ap_self, g_ap_stale;    /* a3d_stats_t's prot_* (de25_a3d.c)       */
uint32_t g_ap_applies, g_ap_pages, g_ap_tlball, g_ap_tlbpages, g_ap_splits, g_ap_refused;
static uint32_t g_qfence, g_qcovered;
uint32_t g_ap_qcovers, g_ap_qfaults, g_ap_qrefused;
void (*g_bm25_qdrain)(void);
void (*g_bm25_ap_hold)(uint32_t guest);
uint32_t bm25_a3d_fence_of_c(uint32_t lo, uint32_t hi, uint32_t unused);
uint32_t bm25_a3d_fence_presented_c(uint32_t fence, uint32_t a, uint32_t b);
uint32_t bm25_a3d_fence_try_c(uint32_t fence, uint32_t a, uint32_t b);
uint32_t bm25_a3d_fence_wait_c(uint32_t fence, uint32_t a, uint32_t b);
static void ap_qfinish(void);
void bm25_a3d_prot_qdrop(void);

static uint64_t *ap_l2(uint32_t va)
{
    uint64_t ttbr;
    __asm__ volatile("mrs %0, TTBR0_EL1" : "=r"(ttbr));
    const uint64_t *l1 = (const uint64_t *)((ttbr & 0x0000fffffffff000ULL) + AP_PHYS_VIRT);
    const uint64_t e1 = l1[(va >> 30) & 0x1ffu];
    if ((e1 & 3u) != 3u)
        return 0;
    uint64_t *l2 = (uint64_t *)((e1 & 0x0000fffffffff000ULL) + AP_PHYS_VIRT);
    return &l2[(va >> 21) & 0x1ffu];
}

/* the L3 entry of va's page, or 0 when its 2 MB is not a page table */
static uint64_t *ap_l3(uint32_t va)
{
    const uint64_t *l2e = ap_l2(va);
    if (!l2e || (*l2e & 3u) != 3u)
        return 0;
    uint64_t *l3 = (uint64_t *)((*l2e & 0x0000fffffffff000ULL) + AP_PHYS_VIRT);
    return &l3[(va >> 12) & 0x1ffu];
}

/* every VA the guest's page is reached at: its address and upstream's two mirrors (mmu.c mirror_page) */
static void ap_tlbi_page(uint32_t va)
{
    const uint64_t v = va;
    const uint64_t vas[3] = { v, v + 0x100000000ULL, 0xffffffff00000000ULL | v };
    for (uint32_t i = 0; i < 3u; i++)
        __asm__ volatile("tlbi vaae1is, %0" :: "r"((vas[i] >> 12) & 0x00000fffffffffffULL) : "memory");
}

static void ap_tlbi_all(void)
{
    __asm__ volatile("dsb ishst; tlbi vmalle1is; dsb ish; isb" ::: "memory");
    g_ap_tlball++;
}

static int ap_split_ensure(uint32_t va2m)
{
    for (uint32_t i = 0; i < g_nsplit; i++)
        if (g_split[i] == va2m)
            return 1;
    if (g_nsplit >= AP_SPLITS)
        return 0;
    uint64_t *l2e = ap_l2(va2m);
    if (!l2e)
        return 0;
    const uint64_t e = *l2e;
    if ((e & 3u) == 1u)
    {
        const uint64_t pa = e & 0x0000ffffffe00000ULL, attrs = e & 0xfff0000000000ffcULL;
        *l2e = 0;
        __asm__ volatile("dsb ishst" ::: "memory");
        ap_tlbi_page(va2m);
        __asm__ volatile("dsb ish; isb" ::: "memory");
        mmu_map(pa, va2m, 4096, 0, 0);
        uint64_t *l3 = ap_l3(va2m);
        if (!l3)
        {
            *l2e = e;                           /* cannot happen: put the block back */
            __asm__ volatile("dsb ish; isb" ::: "memory");
            return 0;
        }
        for (uint32_t i = 0; i < 512u; i++)
            l3[i] = (pa + ((uint64_t)i << 12)) | attrs | 3u;
        __asm__ volatile("dsb ish; isb" ::: "memory");
        g_ap_splits++;
    }
    else if ((e & 3u) != 3u)
        return 0;                               /* unmapped: nothing to protect */
    g_split[g_nsplit++] = va2m;
    return 1;
}

static int ap_apply(void)
{
    g_ap_applies++;
    for (uint32_t k = 0; k < AP_KEYS; k++)
    {
        if (!g_key[k].hi)
            continue;
        for (uint32_t r = g_key[k].lo & ~0x1FFFFFu; r < g_key[k].hi && r >= (g_key[k].lo & ~0x1FFFFFu); r += 0x200000u)
            if (!ap_split_ensure(r))
                return 0;
    }
    uint64_t want[AP_WIN_PAGES / 64u];
    for (uint32_t w = 0; w < AP_WIN_PAGES / 64u; w++)
        want[w] = 0;
    if (!g_hold)
        for (uint32_t k = 0; k < AP_KEYS; k++)
        {
            if (!g_key[k].hi || !g_key[k].armed)
                continue;
            const uint32_t p0 = (g_key[k].lo - g_win_lo) >> 12, p1 = (g_key[k].hi - 1u - g_win_lo) >> 12;
            for (uint32_t p = p0; p <= p1 && p < AP_WIN_PAGES; p++)
                want[p >> 6] |= 1ULL << (p & 63u);
        }
    uint32_t changed = 0, pages = 0, tlb_n = 0;
    uint32_t tlb_va[AP_TLB_PAGES_MAX];
    for (uint32_t w = 0; w < AP_WIN_PAGES / 64u; w++)
    {
        const uint64_t diff = want[w] ^ g_bits[w];
        for (uint64_t v = want[w]; v; v &= v - 1u)
            pages++;
        if (!diff)
            continue;
        for (uint32_t b = 0; b < 64u; b++)
        {
            if (!((diff >> b) & 1u))
                continue;
            const uint32_t va = g_win_lo + ((w * 64u + b) << 12);
            uint64_t *e = ap_l3(va);
            if (!e)
            {
                want[w] &= ~(1ULL << b);        /* not a page (cannot happen after the splits): left as it is */
                continue;
            }
            if ((want[w] >> b) & 1u)
                *e &= ~1ULL;                    /* invalid: a translation fault, the rest of the entry kept */
            else
                *e |= 1ULL;
            if (tlb_n < AP_TLB_PAGES_MAX)
                tlb_va[tlb_n] = va;
            tlb_n++;
            changed++;
        }
        g_bits[w] = want[w];
    }
    if (changed)
    {
        if (tlb_n > AP_TLB_PAGES_MAX)
            ap_tlbi_all();
        else
        {
            __asm__ volatile("dsb ishst" ::: "memory");
            for (uint32_t t = 0; t < tlb_n; t++)
                ap_tlbi_page(tlb_va[t]);
            __asm__ volatile("dsb ish; isb" ::: "memory");
            g_ap_tlbpages += tlb_n;
        }
    }
    g_ap_pages = pages;
    g_bm25_prot_on = pages != 0;
    return 1;
}

#if BM25_PPC3D
uint32_t g_ap_c3_touch, g_ap_c3_done, g_ap_c3_fw, g_ap_retry2, g_ap_retry3;    /* de25_ppc.c's [PPC3D] prot line */

static int ap_mapped(uint32_t va)
{
    const uint64_t *l2e = ap_l2(va);
    if (!l2e)
        return 0;
    if ((*l2e & 3u) == 1u)
        return 1;
    const uint64_t *l3e = ap_l3(va);
    return l3e && (*l3e & 3u) == 3u;
}

static int ap_ppc_win(uint64_t esr, uint64_t far)
{
    return g_bm25_ppc_mode && bm25_p3d_prot3_candidate(esr, far, g_win_lo, g_win_hi);
}

void bm25_a3d_prot_win(uint32_t *lo, uint32_t *hi)
{
    *lo = g_win_lo;
    *hi = g_win_hi;
}
#endif

void bm25_a3d_prot_window(uint32_t lo, uint32_t bytes)
{
    g_win_lo = lo;
    g_win_hi = bytes && bytes <= AP_WIN_PAGES * 4096u ? lo + bytes : 0;
}

int bm25_a3d_prot_set(uint32_t key, uint32_t base, uint32_t lo, uint32_t bytes)
{
    if (key >= AP_KEYS3D)
        return 0;
    if (bytes == 0)
    {
        if (g_key[key].hi)
        {
            g_key[key].hi = 0;
            g_key[key].armed = g_key[key].pending = 0;
            ap_apply();
        }
        return 1;
    }
    const uint32_t hi = lo + bytes;
    if (!g_win_hi || hi < lo || lo < g_win_lo || hi > g_win_hi)
    {
        g_ap_refused++;
        return 0;
    }
    g_key[key].base = base <= lo ? base : lo;
    g_key[key].lo = lo;
    g_key[key].hi = hi;
    g_key[key].armed = 1;
    g_key[key].pending = 1;
    if (!ap_apply())
    {
        g_key[key].hi = 0;
        g_key[key].armed = g_key[key].pending = 0;
        ap_apply();
        g_ap_refused++;
        return 0;
    }
    return 1;
}

int bm25_a3d_prot_pending(uint32_t key, uint32_t on)
{
    if (key >= AP_KEYS3D || !g_key[key].hi)
        return 0;
    g_key[key].pending = on ? 1u : 0u;
    if (on && !g_key[key].armed)
    {
        g_key[key].armed = 1;
        ap_apply();
    }
    return 1;
}

void bm25_a3d_prot_hold(uint32_t on)
{
    if (g_hold == on)
        return;
    g_hold = on;
    ap_apply();
}

uint32_t bm25_a3d_prot_held(void)
{
    return g_hold;
}

void bm25_a3d_prot_reset(void)
{
    for (uint32_t k = 0; k < AP_KEYS; k++)
        g_key[k].hi = g_key[k].armed = g_key[k].pending = 0;
    g_hold = 0;
    g_qcovered = 0;
    g_qfence = 0;
    if (g_win_hi)
        ap_apply();
    for (uint32_t w = 0; w < AP_WIN_PAGES / 64u; w++)
        g_bits[w] = 0;
    g_nsplit = 0;
    g_win_lo = g_win_hi = 0;
    g_bm25_prot_on = 0;
}

static int ap_page_protected(uint32_t a)
{
    if (!g_win_hi || a < g_win_lo || a >= g_win_hi)
        return 0;
    const uint32_t p = (a - g_win_lo) >> 12;
    return (g_bits[p >> 6] >> (p & 63u)) & 1u;
}

static int ap_key_on_page(const ap_key *k, uint32_t page)
{
    return k->hi && page < ((k->hi + 0xFFFu) & ~0xFFFu) && page + 0x1000u > (k->lo & ~0xFFFu);
}

#if BM25_PPC3D
static int ap_fault(uint64_t esr, uint64_t far, uint64_t elr, int ppc)
#else
int bm25_a3d_prot_fault(uint64_t esr, uint64_t far, uint64_t elr)
#endif
{
#if BM25_PPC3D
    if (!g_bm25_prot_on && !ap_ppc_win(esr, far))
#else
    if (!g_bm25_prot_on)
#endif
        return 0;
    if ((esr & 0x3Cu) != 0x04u)                 /* DFSC 0b0001xx: a translation fault (what a protected page gives) */
        return 0;
    P3D_HOLD();
    if ((far >> 32) == 1u || (far >> 32) == 0xffffffffu)
        far &= 0xffffffffu;                     /* upstream's mirrors of the guest's 4 GB */
    if (!(far >> 32) && (uint32_t)far - g_win_lo < g_win_hi - g_win_lo && bm25_cpu3_drain()
        && !ap_page_protected((uint32_t)far))
        return 1;   /* the replay was changing the window's pages (a break-before-make's moment): run the access again */
#if BM25_PPC3D
    if (g_bm25_ppc_mode && !(far >> 32) &&
        bm25_p3d_prot_verdict(g_win_hi && (uint32_t)far - g_win_lo < g_win_hi - g_win_lo,
                              ap_page_protected((uint32_t)far), ap_mapped((uint32_t)far)) == BM25_P3D_V_RETRY)
    {
        if (ppc)
            g_ap_retry3++;
        else
            g_ap_retry2++;
        return 1;
    }
#endif
    if ((far >> 32) || !ap_page_protected((uint32_t)far))
        return 0;
    const uint32_t a = (uint32_t)far;
    g_ap_faults++;
#if BM25_PPC3D
    const int fw = elr >= (uintptr_t)__bootstrap_start && elr < (uintptr_t)__vectors_start + 0x800u;
    if (ppc && fw)
        g_ap_c3_fw++;
    if (!ppc && (fw || ap_in_agent()))
#else
    if ((elr >= (uintptr_t)__bootstrap_start && elr < (uintptr_t)__vectors_start + 0x800u) || ap_in_agent())
#endif
    {
        if (g_ap_self++ < 4u)
            kprintf("[DE25] 3D protection: firmware code at %p touched protected $%08x -- released (hold)\n",
                    (void *)elr, a);
        bm25_a3d_prot_hold(1);
        return 1;
    }
    const uint32_t page = a & ~0xFFFu;
    uint32_t pending = 0, qpending = 0, inside = 0, any = 0;
    for (uint32_t k = 0; k < AP_KEYS; k++)
    {
        if (!g_key[k].armed || !ap_key_on_page(&g_key[k], page))
            continue;
        any = 1;
        if (k < AP_KEYS3D)
            pending |= g_key[k].pending;
        else
            qpending |= g_key[k].pending;
        if (a >= g_key[k].lo && a < g_key[k].hi)
            inside = 1;
    }
    if (!inside)
        g_ap_shared++;
    if (pending)
    {
        /* the guest CPU reached work it was promised: finish the contexts this page belongs to */
        AP_BUSY(1);
#if BM25_PPC3D
        const uint32_t n = (uint32_t)bm25_a3d_rcall(a3d_touch, page, page + 0x1000u,
                                                    AP_TOUCH_FAULT | (inside ? 0u : AP_TOUCH_SHARED));
        if (ppc)
        {
            g_ap_c3_touch++;
            g_ap_c3_done += n;                  /* ... and it finished n contexts' promised work */
        }
#else
        (void)bm25_a3d_rcall(a3d_touch, page, page + 0x1000u, AP_TOUCH_FAULT | (inside ? 0u : AP_TOUCH_SHARED));
#endif
        AP_BUSY(0);
    }
    if (qpending)
    {
        g_ap_qfaults++;
        ap_qfinish();
    }
    else if (pending)
        ;
    else if (any)
        g_ap_idle++;                            /* the work was already finished: nothing to run */
    else
        g_ap_stale++;                           /* a protected page no armed key claims: released below */
    for (uint32_t k = 0; k < AP_KEYS; k++)
        if (ap_key_on_page(&g_key[k], page))
            g_key[k].armed = 0;
    ap_apply();
    if (ap_page_protected(a))
    {
        g_ap_stale++;                           /* cannot happen: drop the protection rather than fault for ever */
        bm25_a3d_prot_hold(1);
    }
    if (g_bm25_ap_hold)
        g_bm25_ap_hold(a);
    return 1;
}

#if BM25_PPC3D
int bm25_a3d_prot_fault(uint64_t esr, uint64_t far, uint64_t elr)
{
    return ap_fault(esr, far, elr, 0);
}

uint64_t bm25_a3d_prot_fault_ppc(uint32_t esr, uint32_t far, uint32_t elr_lo, uint32_t elr_hi, uint32_t unused)
{
    (void)unused;
    g_ap_c3_busy = 0;
    g_ap_c3_svc = 1;
    const int r = ap_fault(esr, far, (uint64_t)elr_hi << 32 | elr_lo, 1);
    g_ap_c3_svc = 0;
    return (uint64_t)r;
}
#endif

static uint32_t ap_fence3d(uint32_t lo, uint32_t hi)
{
    P3D_HOLD();
    bm25_cpu3_drain();
    if (!g_bm25_prot_on || ap_in_agent())
        return 0;
    uint32_t hit = 0;
    for (uint32_t k = 0; k < AP_KEYS3D; k++)        /* the 3D targets only: the card orders its own queue */
        if (g_key[k].hi && g_key[k].pending && lo < g_key[k].hi && hi > g_key[k].base)
            hit = 1;
    if (!hit)
        return 0;
    AP_BUSY(1);
    (void)bm25_a3d_rcall(a3d_touch, lo, hi, AP_TOUCH_FENCE);
    AP_BUSY(0);
    return 1;
}

void bm25_a3d_fence(uint32_t lo, uint32_t hi)
{
    (void)ap_fence3d(lo, hi);
}

uint32_t g_ap_qdma;
uint32_t bm25_a3d_fence_dma(uint32_t lo, uint32_t hi)
{
    P3D_HOLD();
    const uint32_t did = ap_fence3d(lo, hi);
    if (!g_qcovered || ap_in_agent())
        return did;
    uint32_t hit = 0;
    for (uint32_t i = 0; i < AP_QKEYS; i++)
    {
        const ap_key *k = &g_key[AP_KEYS3D + i];
        if (k->hi && k->pending && lo < k->hi && hi > k->lo)
            hit = 1;
    }
    if (!hit)
        return did;
    g_ap_qdma++;
    ap_qfinish();
    return did | 2u;
}

uint32_t bm25_a3d_fence_of(uint32_t lo, uint32_t hi)
{
    P3D_HOLD();
    bm25_cpu3_drain();
    if (!g_bm25_prot_on || ap_in_agent())
        return 0;
    uint32_t hit = 0;
    for (uint32_t k = 0; k < AP_KEYS3D; k++)
        if (g_key[k].hi && g_key[k].pending && lo < g_key[k].hi && hi > g_key[k].base)
            hit = 1;
    if (!hit)
        return 0;
    AP_BUSY(1);
    const uint32_t f = (uint32_t)bm25_a3d_rcall(bm25_a3d_fence_of_c, lo, hi, 0);
    AP_BUSY(0);
    return f;
}

uint32_t a3d_fence_presented(uint32_t fence);
static uint32_t ap_fence_try(uint32_t fence, uint32_t every)
{
    if (fence == 0)
        return 1;
    P3D_HOLD();
    bm25_cpu3_drain();
    if (ap_in_agent())
    {
        return a3d_fence_presented(fence);
    }
    AP_BUSY(1);
    uint32_t ready = (uint32_t)bm25_a3d_rcall(bm25_a3d_fence_presented_c, fence, 0, 0);
    if (!ready)
    {
        static uint32_t n_ask;
        if ((++n_ask % every) == 0)
            ready = (uint32_t)bm25_a3d_rcall(bm25_a3d_fence_try_c, fence, 0, 0);
    }
    AP_BUSY(0);
    return ready;
}

uint32_t bm25_a3d_fence_try(uint32_t fence)
{
    return ap_fence_try(fence, 8u);
}

uint32_t bm25_a3d_fence_kick(uint32_t fence)
{
    return ap_fence_try(fence, 1u);
}

void bm25_a3d_fence_wait(uint32_t fence)
{
    P3D_HOLD();
    bm25_cpu3_drain();
    if (fence == 0 || ap_in_agent())
        return;
    AP_BUSY(1);
    (void)bm25_a3d_rcall(bm25_a3d_fence_wait_c, fence, 0, 0);
    AP_BUSY(0);
}

static void ap_qfinish(void)
{
    if (g_qfence)
        bm25_a3d_fence_wait(g_qfence);
    if (g_bm25_qdrain)
        g_bm25_qdrain();
}

int bm25_a3d_prot_qcover(const uint32_t *lo, const uint32_t *hi, uint32_t n, uint32_t fence)
{
    if (n == 0 || n > AP_QKEYS || !g_win_hi)
    {
        g_ap_qrefused++;
        return 0;
    }
    for (uint32_t i = 0; i < n; i++)
        if (hi[i] <= lo[i] || lo[i] < g_win_lo || hi[i] > g_win_hi)
        {
            g_ap_qrefused++;
            return 0;
        }
    uint32_t same = 1;
    for (uint32_t i = 0; i < AP_QKEYS; i++)
    {
        const ap_key *k = &g_key[AP_KEYS3D + i];
        if (i < n ? (k->lo != lo[i] || k->hi != hi[i]) : k->hi != 0)
            same = 0;
    }
    if (same)
    {
        /* the same memory as the last cover: pending again, re-armed if a fault disarmed it */
        uint32_t rearm = 0;
        for (uint32_t i = 0; i < n; i++)
        {
            ap_key *k = &g_key[AP_KEYS3D + i];
            k->pending = 1;
            rearm |= !k->armed;
            k->armed = 1;
        }
        if (rearm && !ap_apply())
        {
            bm25_a3d_prot_qdrop();
            g_ap_qrefused++;
            return 0;
        }
    }
    else
    {
        for (uint32_t i = 0; i < AP_QKEYS; i++)
        {
            ap_key *k = &g_key[AP_KEYS3D + i];
            if (i < n)
            {
                k->base = lo[i];
                k->lo = lo[i];
                k->hi = hi[i];
                k->armed = 1;
                k->pending = 1;
            }
            else
            {
                k->hi = 0;
                k->armed = k->pending = 0;
            }
        }
        if (!ap_apply())
        {
            bm25_a3d_prot_qdrop();
            g_ap_qrefused++;
            return 0;
        }
    }
    g_qfence = fence;
    g_qcovered = 1;
    g_ap_qcovers++;
    return 1;
}

void bm25_a3d_prot_quncover(void)
{
    for (uint32_t i = 0; i < AP_QKEYS; i++)
        g_key[AP_KEYS3D + i].pending = 0;
    g_qcovered = 0;
    g_qfence = 0;
}

/* forget the queue keys (the card was re-initialised: a mode change or a guest reset) */
void bm25_a3d_prot_qdrop(void)
{
    uint32_t any = 0;
    for (uint32_t i = 0; i < AP_QKEYS; i++)
    {
        ap_key *k = &g_key[AP_KEYS3D + i];
        any |= k->hi != 0;
        k->hi = 0;
        k->armed = k->pending = 0;
    }
    g_qcovered = 0;
    g_qfence = 0;
    if (any && g_win_hi)
        ap_apply();
}

uint32_t bm25_a3d_prot_qcovered(void)
{
    return g_qcovered;
}
