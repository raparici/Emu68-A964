/*
    Copyright © 2026 Ruben Aparicio (@raparici)

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

/* The guest's 68040 / 68060 MMU on the Cortex-A9's own MMU: the shadow page tables, table walks, access faults, PTEST / PFLUSH. */

#include <stdint.h>
#include "support.h"
#include "M68k.h"
#include "mmu.h"
#include "guest_mmu.h"
#include "config.h"
#include "tlsf.h"

#ifdef EMU68_GUEST_MMU

extern uint32_t mmu_table[4096];          /* the boot table (src/armhf/start.c): guest physical = ARM virtual */

volatile uint32_t g_gmmu_lever  = 0;
volatile uint32_t g_gmmu_active = 0;
struct gmmu_stat  g_gmmu_stat;

#define GMMU_FW_FLOOR_SEC  0xC00u         /* sections from here up are the firmware's, always               */
#define GMMU_ALIAS_SEC     0xDFFu         /* the walk's window onto guest physical memory (firmware-private) */
#define GMMU_ALIAS_VA      (GMMU_ALIAS_SEC << 20)
#define GMMU_OPENBUS_VA    0xBFFFF000u    /* a fault handed on with this address is open bus in every map    */
#define GMMU_POOL          256u           /* L2 tables (1 KB each, 1 MB of logical space each)               */

#define GMMU_NEG_PFLUSH 0u
#define GMMU_NEG_M 0
#define GMMU_NEG_CODE 0
#define GMMU_NEG_PTEST 0
/* phase 3: 7 = one space whatever SRP / URP say (the separate-spaces rows red) */
#define GMMU_NEG_SPLIT 0
/* phase 3: 10 = the boot table's coarse L2 pages not read (handed on as I/O: the coarse rows red) */
#define GMMU_NEG_COARSE 0
#define GMMU_NEG_DELTA 0
#define GMMU_NEG_MAP 0

static uint32_t *gmmu_l1;                 /* the space being filled: gmmu_l1s[0] or [1]                     */
static uint32_t (*gmmu_l2)[256];          /* GMMU_POOL tables, 1 KB aligned, shared by the two spaces        */
static uint16_t *gmmu_l2_of;              /* the space being filled: section -> pool index + 1 (0 = none)   */
static uint32_t *gmmu_l1s[2];
static uint16_t gmmu_l2of_tab[2][4096];
static uint32_t gmmu_split;               /* SRP != URP: two spaces                                         */
static uint32_t gmmu_resv_alias;          /* a page filled from a protectable window's megabyte since the last wipe */
int a3d_fw_prot_window_has(uint32_t a) __attribute__((weak));   /* src/de10nano/agent3d/a3d_fw_prot.c (A3D builds) */
static inline int fill_in_window(uint32_t pa) { return a3d_fw_prot_window_has && a3d_fw_prot_window_has(pa); }
static int      gmmu_walk_super = 1;      /* the space the current fill walks (set by cur_space)            */
struct gmmu_sw  g_gmmu_sw[2];             /* what a switch to each space writes (the emitted switches read it) */
static uint32_t gmmu_resv[4096 / 32];
static uint32_t gmmu_pool_next;
static uint32_t gmmu_alias_of = 0xFFFFFFFFu;
static uint32_t gmmu_base_ttbr, gmmu_shadow_ttbr;
static int      gmmu_ready;

/* the guest's MMU registers as the last service saw them */
static struct { uint32_t tc, urp, srp, itt0, itt1, dtt0, dtt1; } gmmu_regs;
static struct M68KState *gmmu_ctx;

#define GPERF(i) ((void)0)
static inline void tlb_all(void)
{
    GPERF(1);
    asm volatile("dsb\n\tmcr p15,0,%0,c8,c7,0\n\tdsb\n\tisb" :: "r"(0) : "memory");
}
static inline void tlb_va(uint32_t va)
{
    GPERF(2);
    asm volatile("dsb\n\tmcr p15,0,%0,c8,c7,3\n\tdsb\n\tisb" :: "r"(va & 0xFFFFF000u) : "memory");  /* TLBIMVAA */
}
static inline void set_ttbr0(uint32_t v)
{
    GPERF(3);
    asm volatile("dsb\n\tmcr p15,0,%0,c2,c0,0\n\tisb" :: "r"(v) : "memory");
    tlb_all();
}
static inline void desc_sync(void *p, uint32_t len)
{
    arm_flush_cache((uintptr_t)p, len);
    asm volatile("dsb" ::: "memory");
}

static inline int sec_reserved(uint32_t s)
{
    return s >= GMMU_FW_FLOOR_SEC || (gmmu_resv[s >> 5] & (1u << (s & 31)));
}
static inline int is_section(uint32_t b) { return (b & 3u) == 2u; }
static inline uint32_t sec_pa(uint32_t b, uint32_t gp)
{
    return (b & (1u << 18)) ? ((b & 0xFF000000u) | (gp & 0x00FFFFFFu)) : ((b & 0xFFF00000u) | (gp & 0x000FFFFFu));
}
/* read-only at every privilege: AP2 set, or AP[1:0] other than full access */
static inline int sec_ro(uint32_t b) { return (b & (1u << 15)) || ((b >> 10) & 3u) != 3u; }
/* a plain section entry for guest physical section s (a supersection's attributes, domain 0) */
static inline uint32_t sec_plain(uint32_t b, uint32_t s)
{
    return (sec_pa(b, s << 20) & 0xFFF00000u) | (b & 0x000BFC1Eu) | ((b & (1u << 18)) ? 0u : (b & 0x1E0u));
}
static inline uint32_t small_from_sec(uint32_t b, uint32_t pa, int ro)
{
    uint32_t d = (pa & 0xFFFFF000u) | 2u | (b & 0xCu) | ((b >> 4) & 1u)
               | (((b >> 10) & 3u) << 4) | (((b >> 12) & 7u) << 6) | (((b >> 15) & 1u) << 9)
               | (((b >> 16) & 1u) << 10) | (((b >> 17) & 1u) << 11);
    if (ro) d = (d | (1u << 9) | (3u << 4));
    return d | (1u << 11);                 /* nG: tagged with the space's ASID */
}

static uint32_t gmmu_l2_delta;            /* boot table PA - VA: the coarse tables are firmware data like mmu_table */
static int phys_desc(uint32_t pa, int ro, uint32_t *desc, int *boot_ro)
{
    uint32_t b = mmu_table[pa >> 20];
    if (is_section(b)) {
        *boot_ro = sec_ro(b);
        *desc = small_from_sec(b, sec_pa(b, pa), ro);
        return 1;
    }
    if ((b & 3u) == 1u && !GMMU_NEG_COARSE) {
        const volatile uint32_t *l2 = (const volatile uint32_t *)(uintptr_t)((b & 0xFFFFFC00u) - gmmu_l2_delta);
        uint32_t d = l2[(pa >> 12) & 0xFFu];
        if (d & 2u) {
            *boot_ro = ((d >> 9) & 1u) || ((d >> 4) & 3u) != 3u;
            if (ro) d |= (1u << 9) | (3u << 4);
            *desc = d | (1u << 11);        /* nG */
            g_gmmu_stat.l2_fills++;
            return 1;
        }
    }
    return 0;
}

#ifdef DE10NANO
#define PTC_TEXT __attribute__((noinline, section(".ptc_tail_text")))
#define PTC_DATA __attribute__((section(".ptc_tail_data")))
#else
#define PTC_TEXT __attribute__((noinline))
#define PTC_DATA
#endif
#define PTC_N 16u
static struct { uint32_t key, pa, gen; } ptc[PTC_N] PTC_DATA;
static uint32_t ptc_gen PTC_DATA = 1u;
static PTC_TEXT void ptc_flush(void) { ptc_gen++; }
static inline uint32_t ptc_key(uint32_t la, uint32_t super) { return (la & 0xFFFFF000u) | (super ? 2u : 0u) | 1u; }
static PTC_TEXT void ptc_put(uint32_t la, uint32_t pa, uint32_t wp, uint32_t m)
{
    uint32_t i = (la >> 12) & (PTC_N - 1u);
    ptc[i].key = ptc_key(la, gmmu_walk_super); ptc[i].pa = (pa & 0xFFFFF000u) | (wp ? 1u : 0u) | (m ? 2u : 0u); ptc[i].gen = ptc_gen;
}
/* a hit: *dfar = the physical address; a write needs M set and WP clear (bit 1 M, bit 0 WP) */
static PTC_TEXT int ptc_hit(uint32_t la, int write, uint32_t *dfar)
{
    uint32_t i = (la >> 12) & (PTC_N - 1u);
    if (ptc[i].key != ptc_key(la, gmmu_walk_super) || ptc[i].gen != ptc_gen || (write && (ptc[i].pa & 3u) != 2u)) return 0;
    g_gmmu_stat.passthru++;
    *dfar = (ptc[i].pa & 0xFFFFF000u) | (la & 0xFFFu);
    return 1;
}
static uint32_t gmmu_fwv_pa PTC_DATA;     /* the physical address the last abort handed on */
static PTC_TEXT int fwv_skip(void)
{
    uint32_t pa = gmmu_fwv_pa;
    if (pa >= 0x00200000u && pa - 0x00DFF000u >= 0x200u && pa - 0x00BFD000u >= 0x2000u) return 0;
#ifdef EMU68_UAESND
    {   extern uint32_t g_uaesnd_staging; extern volatile uint32_t g_uaesnd_active;
        if (g_uaesnd_staging && g_uaesnd_active) return 0; }
#endif
    return 1;
}

static void shadow_wipe_sp(uint32_t sp)
{
    uint32_t *l1 = gmmu_l1s[sp];
    uint16_t *of = gmmu_l2of_tab[sp];
    ptc_flush();
    for (uint32_t s = 0; s < 4096u; s++) {
        l1[s] = sec_reserved(s) ? mmu_table[s] : 0u;
        of[s] = 0;
    }
    if (gmmu_alias_of != 0xFFFFFFFFu) l1[GMMU_ALIAS_SEC] = gmmu_l1s[sp ^ 1u][GMMU_ALIAS_SEC];
    desc_sync(l1, 16384u);
    if (g_gmmu_active) tlb_all();
    g_gmmu_stat.resets++;
}
static void fwv_sync_all(void);           /* the firmware view (below) */
static void shadow_wipe(void)
{
    gmmu_alias_of = 0xFFFFFFFFu;
    gmmu_resv_alias = 0;
    fwv_sync_all();
    shadow_wipe_sp(0);
    if (gmmu_split) shadow_wipe_sp(1);
    gmmu_pool_next = 0;
}

static inline uint32_t space_now(void)
{
    uint32_t c;
    asm volatile("mrc p15,0,%0,c13,c0,1" : "=r"(c));
    return (c & 0xFFu) == GMMU_ASID_U;
}
static inline void cur_space(uint32_t sp, int super)
{
    gmmu_l1 = gmmu_l1s[gmmu_split ? sp : 0u];
    gmmu_l2_of = gmmu_l2of_tab[gmmu_split ? sp : 0u];
    gmmu_walk_super = super;
}
static void set_space(uint32_t sp)
{
    const struct gmmu_sw *w = &g_gmmu_sw[sp];
    asm volatile("mcr p15,0,%0,c13,c0,1\n\tisb\n\t"
                 "mcr p15,0,%1,c2,c0,0\n\tisb\n\t"
                 "mcr p15,0,%2,c13,c0,1\n\tisb" :: "r"(0), "r"(w->ttbr), "r"(w->asid) : "memory");
}
static void sw_setup(int on)
{
    if (on) {
        g_gmmu_sw[0].ttbr = (uint32_t)mmu_virt2phys((uintptr_t)gmmu_l1s[0]) | (gmmu_base_ttbr & 0x7Fu);
        g_gmmu_sw[0].asid = GMMU_ASID_S;
        g_gmmu_sw[1].ttbr = (uint32_t)mmu_virt2phys((uintptr_t)gmmu_l1s[gmmu_split ? 1 : 0]) | (gmmu_base_ttbr & 0x7Fu);
        g_gmmu_sw[1].asid = gmmu_split ? GMMU_ASID_U : GMMU_ASID_S;
    } else {
        g_gmmu_sw[0].ttbr = g_gmmu_sw[1].ttbr = gmmu_base_ttbr;
        g_gmmu_sw[0].asid = g_gmmu_sw[1].asid = 0u;
    }
    arm_flush_cache((uintptr_t)g_gmmu_sw, sizeof(g_gmmu_sw));
    asm volatile("dsb" ::: "memory");
}
void gmmu_space_sync(struct M68KState *m)
{
    if (!g_gmmu_active || !gmmu_split) return;
    uint32_t want = (BE16(m->SR) & SR_S) ? 0u : 1u;
    if (space_now() != want) { set_space(want); g_gmmu_stat.space_sw++; }
}
void gmmu_space_super(void)
{
    if (g_gmmu_active && gmmu_split && space_now() != 0u) { set_space(0u); g_gmmu_stat.space_sw++; }
}
uint32_t gmmu_xl_space(void)              /* the translator: the ASID the unit being translated will run under */
{
    return (g_gmmu_active && gmmu_split) ? (space_now() ? GMMU_ASID_U : GMMU_ASID_S) : 0u;
}

static void gmmu_init(void)
{
    uint32_t t;
    asm volatile("mrc p15,0,%0,c2,c0,0" : "=r"(t));
    gmmu_base_ttbr = t;
    gmmu_l2_delta = (t & 0xFFFFC000u) - (uint32_t)(uintptr_t)mmu_table;
    gmmu_ready = 1;
}

extern void *tlsf, *jit_tlsf;
void M68K_InvalidateAllUnits(void);
#define GMMU_ASID_F 3u
#ifdef DE10NANO
#define GMMU_L1_BYTES 49152u
#else
#define GMMU_L1_BYTES 32768u
#endif
static uint32_t *gmmu_fwv, gmmu_fwv_ttbr;
static uint32_t gmmu_fwv_on, gmmu_fwv_saved_ttbr, gmmu_fwv_saved_asid;
uint32_t g_gmmu_fwv_n;
static inline uint32_t fwv_entry(uint32_t b) { return is_section(b) ? (b | (1u << 17)) : b; }
static void fwv_sync_all(void)
{
    if (!gmmu_fwv) return;
    for (uint32_t s = 0; s < 4096u; s++) gmmu_fwv[s] = fwv_entry(mmu_table[s]);
    desc_sync(gmmu_fwv, 16384u);
}
void gmmu_fwview_enter(void)
{
    if (!g_gmmu_active || !gmmu_fwv || gmmu_fwv_on || fwv_skip()) return;
    uint32_t t, c;
    asm volatile("mrc p15,0,%0,c2,c0,0" : "=r"(t));
    asm volatile("mrc p15,0,%0,c13,c0,1" : "=r"(c));
    gmmu_fwv_saved_ttbr = t; gmmu_fwv_saved_asid = c;
    asm volatile("mcr p15,0,%0,c13,c0,1\n\tisb\n\t"
                 "mcr p15,0,%1,c2,c0,0\n\tisb\n\t"
                 "mcr p15,0,%2,c13,c0,1\n\tisb" :: "r"(0), "r"(gmmu_fwv_ttbr), "r"(GMMU_ASID_F) : "memory");
    gmmu_fwv_on = 1;
    g_gmmu_fwv_n++;
}
void gmmu_fwview_leave(void)
{
    if (!gmmu_fwv_on) return;
    gmmu_fwv_on = 0;
    asm volatile("mcr p15,0,%0,c13,c0,1\n\tisb\n\t"
                 "mcr p15,0,%1,c2,c0,0\n\tisb\n\t"
                 "mcr p15,0,%2,c13,c0,1\n\tisb" :: "r"(0), "r"(gmmu_fwv_saved_ttbr), "r"(gmmu_fwv_saved_asid) : "memory");
}
static void *gmmu_l1_raw, *gmmu_l2_raw;
static int gmmu_tables(void)
{
    if (gmmu_l1s[0]) return 1;
    void *a = tlsf_malloc(tlsf, 16384u + GMMU_L1_BYTES);   /* + the firmware view on the DE10 */
    void *b = tlsf_malloc(tlsf, GMMU_POOL * 1024u + 1024u);
    if ((!a || !b) && jit_tlsf == tlsf) {
        if (a) tlsf_free(tlsf, a);
        if (b) tlsf_free(tlsf, b);
        M68K_InvalidateAllUnits();
        a = tlsf_malloc(tlsf, 16384u + GMMU_L1_BYTES);
        b = tlsf_malloc(tlsf, GMMU_POOL * 1024u + 1024u);
    }
    if (!a || !b) {
        if (a) tlsf_free(tlsf, a);
        if (b) tlsf_free(tlsf, b);
        g_gmmu_stat.unsupported++;
        return 0;
    }
    gmmu_l1_raw = a; gmmu_l2_raw = b;
    gmmu_l1s[0] = (uint32_t *)(((uintptr_t)a + 16383u) & ~(uintptr_t)16383u);
    gmmu_l1s[1] = gmmu_l1s[0] + 4096;
#ifdef DE10NANO
    gmmu_fwv = gmmu_l1s[0] + 8192;
#endif
    gmmu_fwv_ttbr = (uint32_t)mmu_virt2phys((uintptr_t)gmmu_fwv) | (gmmu_base_ttbr & 0x7Fu);
    fwv_sync_all();
    gmmu_l2 = (uint32_t (*)[256])(((uintptr_t)b + 1023u) & ~(uintptr_t)1023u);
    gmmu_shadow_ttbr = (uint32_t)mmu_virt2phys((uintptr_t)gmmu_l1s[0]) | (gmmu_base_ttbr & 0x7Fu);   /* the boot table's walk attributes */
    cur_space(0u, 1);
    return 1;
}

void gmmu_reserve(uint32_t va, uint32_t mb)
{
    for (uint32_t s = va >> 20; mb && s < GMMU_FW_FLOOR_SEC; s++, mb--)
        gmmu_resv[s >> 5] |= 1u << (s & 31);
}
void gmmu_unreserve(uint32_t va, uint32_t mb)
{
    for (uint32_t s = va >> 20; mb && s < GMMU_FW_FLOOR_SEC; s++, mb--)
        gmmu_resv[s >> 5] &= ~(1u << (s & 31));
}
uint32_t g_gmmu_pg_kept;                  /* page flips that kept the shadow                                  */
void gmmu_boot_pages_changed(void)
{
    ptc_flush();
    if (!g_gmmu_active) return;
    if (gmmu_resv_alias) { gmmu_boot_changed(); return; }
    g_gmmu_pg_kept++;
}
uint32_t g_gmmu_resv_refresh;             /* L1 changes served by a copy, not a wipe                          */
void gmmu_boot_resv_changed(void)
{
    ptc_flush();
    if (!g_gmmu_active) return;
    if (gmmu_resv_alias) { gmmu_boot_changed(); return; }
    uint32_t n = 0;
    for (uint32_t w = 0; w < 4096u / 32u; w++) {
        uint32_t bits = gmmu_resv[w];
        while (bits) {
            uint32_t s = w * 32u + (uint32_t)__builtin_ctz(bits);
            bits &= bits - 1u;
            for (uint32_t sp = 0; sp < 2u; sp++)
                if (gmmu_l1s[sp][s] != mmu_table[s]) {
                    gmmu_l1s[sp][s] = mmu_table[s];
                    desc_sync(&gmmu_l1s[sp][s], 4u);
                    n++;
                }
            if (gmmu_fwv && gmmu_fwv[s] != fwv_entry(mmu_table[s])) {
                gmmu_fwv[s] = fwv_entry(mmu_table[s]);
                desc_sync(&gmmu_fwv[s], 4u);
                n++;
            }
        }
    }
    if (n) tlb_all();
    g_gmmu_resv_refresh++;
}
void gmmu_boot_changed(void)
{
    ptc_flush();
    if (!g_gmmu_active) return;
    shadow_wipe();
}

extern volatile uint32_t g_jit_levers_dirty;   /* the LVR1 readback carries "the guest's MMU on" (the OSD's "(L)") */
void gmmu_off(void)
{
    ptc_flush();
    if (g_gmmu_active) {
        g_gmmu_active = 0;
        g_jit_levers_dirty = 1;
        sw_setup(0);
        set_space(0u);
        tlb_all();
    }
    gmmu_split = 0;
    if (gmmu_l1s[0]) {
        tlsf_free(tlsf, gmmu_l1_raw);
        tlsf_free(tlsf, gmmu_l2_raw);
        gmmu_l1 = gmmu_l1s[0] = gmmu_l1s[1] = 0;
        gmmu_fwv = 0; gmmu_fwv_on = 0;
        gmmu_l2 = 0;
    }
}

/* the L2 entry for logical la, or NULL when its section has no L2 table yet */
static inline uint32_t *l2_slot(uint32_t la)
{
    uint32_t i = gmmu_l2_of[la >> 20];
    return i ? &gmmu_l2[i - 1u][(la >> 12) & 0xFFu] : (uint32_t *)0;
}

static int install_page(uint32_t la, uint32_t desc)
{
    uint32_t s = la >> 20;
    uint32_t *e = l2_slot(la);
    if (!e) {
        if (gmmu_pool_next >= GMMU_POOL) {
            g_gmmu_stat.pool_full++;
            shadow_wipe();
            return 0;
        }
        uint32_t i = gmmu_pool_next++;
        for (uint32_t k = 0; k < 256u; k++) gmmu_l2[i][k] = 0u;
        desc_sync(gmmu_l2[i], 1024u);
        gmmu_l2_of[s] = (uint16_t)(i + 1u);
        uint32_t b = mmu_table[s];
        uint32_t dom = (is_section(b) && !(b & (1u << 18))) ? (b & 0x1E0u) : 0u;
        gmmu_l1[s] = ((uint32_t)mmu_virt2phys((uintptr_t)gmmu_l2[i]) & 0xFFFFFC00u) | dom | 1u;
        desc_sync(&gmmu_l1[s], 4u);
        e = &gmmu_l2[i][(la >> 12) & 0xFFu];
    }
    int was = (*e & 2u) != 0u;
    *e = desc;
    desc_sync(e, 4u);
    if (was) tlb_va(la);
    else asm volatile("isb" ::: "memory");
    return 1;
}

static int gphys_ptr(uint32_t gp, volatile uint32_t **p)
{
    uint32_t s = gp >> 20, b = mmu_table[s];
    if (!is_section(b)) return 0;                  /* tables outside plain RAM: phase 1 cannot reach them */
    if (gmmu_alias_of != s) {
        gmmu_l1s[0][GMMU_ALIAS_SEC] = gmmu_l1s[1][GMMU_ALIAS_SEC] = sec_plain(b, s);   /* both spaces: a walk may run under either */
        desc_sync(&gmmu_l1s[0][GMMU_ALIAS_SEC], 4u);
        desc_sync(&gmmu_l1s[1][GMMU_ALIAS_SEC], 4u);
        tlb_va(GMMU_ALIAS_VA);
        gmmu_alias_of = s;
    }
    *p = (volatile uint32_t *)(uintptr_t)(GMMU_ALIAS_VA | (gp & 0x000FFFFCu));
    return 1;
}
static int gread(uint32_t gp, uint32_t *v)
{
    volatile uint32_t *p;
    if (!gphys_ptr(gp, &p)) return 0;
    *v = *p;
    return 1;
}
static void gset_bits(uint32_t gp, uint32_t old, uint32_t bits)
{
    volatile uint32_t *p;
    if ((old & bits) == bits || !gphys_ptr(gp, &p)) return;
    *p = old | bits;
}

typedef struct {
    uint32_t pa;       /* guest physical address of la                     */
    uint32_t wp;       /* write-protected at some level (or by the TT)     */
    uint32_t m;        /* the page's M bit after this walk                 */
    uint32_t tt;       /* matched a transparent-translation register       */
    uint32_t page8k;   /* 8 KB pages                                       */
    uint32_t desc;     /* the page descriptor as the walk left it (PTEST's MMUSR) */
} gwalk_t;

static int tt_match(uint32_t tt, uint32_t la, int super)
{
    if (!(tt & 0x8000u)) return 0;
    uint32_t sf = (tt >> 13) & 3u;                 /* 00 user only, 01 supervisor only, 1x both */
    if (sf == 0u && super) return 0;
    if (sf == 1u && !super) return 0;
    uint32_t base = tt >> 24, mask = (tt >> 16) & 0xFFu;
    return (((la >> 24) ^ base) & ~mask & 0xFFu) == 0u;
}

static struct { uint32_t why, root, rd, pd, d; } walk_fail;
#define WALK_FAIL(lv) do { walk_fail.why = (lv) | ((uint32_t)super << 4) | (gmmu_split << 5) | (space_now() << 6) \
                              | (la & 0xFFFFF000u); walk_fail.root = root; walk_fail.rd = rd; walk_fail.pd = pd; walk_fail.d = d; } while (0)
static int gmmu_walk(uint32_t la, int write, int super, gwalk_t *w)
{
    w->tt = 0; w->wp = 0; w->m = 1; w->desc = 0; w->page8k = (gmmu_regs.tc & 0x4000u) != 0u;
    for (int k = 0; k < 2; k++) {
        uint32_t tt = k ? gmmu_regs.dtt1 : gmmu_regs.dtt0;
        if (tt_match(tt, la, super)) { w->tt = 1; w->pa = la; w->wp = (tt >> 2) & 1u; return 1; }
    }
    uint32_t root = (super ? gmmu_regs.srp : gmmu_regs.urp) & 0xFFFFFE00u;
    uint32_t ra = root + ((la >> 25) << 2), rd = 0, pa_, pd = 0, da, d = 0;
    if (!gread(ra, &rd)) { WALK_FAIL(1); goto itt; }
    if (!(rd & 2u)) { WALK_FAIL(2); goto itt; }
    w->wp |= (rd >> 2) & 1u;
    pa_ = (rd & 0xFFFFFE00u) + (((la >> 18) & 0x7Fu) << 2);
    if (!gread(pa_, &pd)) { WALK_FAIL(3); goto itt; }
    if (!(pd & 2u)) { WALK_FAIL(4); goto itt; }
    w->wp |= (pd >> 2) & 1u;
    if (w->page8k) da = (pd & 0xFFFFFF80u) + (((la >> 13) & 0x1Fu) << 2);
    else           da = (pd & 0xFFFFFF00u) + (((la >> 12) & 0x3Fu) << 2);
    if (!gread(da, &d)) { WALK_FAIL(5); goto itt; }
    if ((d & 3u) == 2u) {                          /* indirect: the descriptor points at the page descriptor */
        da = d & 0xFFFFFFFCu;
        if (!gread(da, &d)) { WALK_FAIL(6); goto itt; }
    }
    if ((d & 3u) == 0u || (d & 3u) == 2u) { WALK_FAIL(7); goto itt; }
    if (gmmu_split && !super && (d & 0x80u)) { WALK_FAIL(8); g_gmmu_stat.s_refused++; return 0; }   /* a supervisor-only page */
    w->wp |= (d >> 2) & 1u;
    w->pa = w->page8k ? ((d & 0xFFFFE000u) | (la & 0x1FFFu)) : ((d & 0xFFFFF000u) | (la & 0xFFFu));
    /* history bits, as the 040 writes them: U on every level used, M on the page when a write is allowed */
    gset_bits(ra, rd, 8u);
    gset_bits(pa_, pd, 8u);
    {
        uint32_t nb = 8u | ((write && !w->wp) ? 0x10u : 0u);
        gset_bits(da, d, nb);
        w->m = ((d | nb) >> 4) & 1u;
        w->desc = d | nb;
    }
    return 1;
itt:
    for (int k = 0; k < 2; k++) {
        uint32_t tt = k ? gmmu_regs.itt1 : gmmu_regs.itt0;
        if (tt_match(tt, la, super)) { w->tt = 1; w->pa = la; w->wp = (tt >> 2) & 1u; return 1; }
    }
    return 0;
}

static inline int cur_super(void)
{
    return gmmu_ctx ? ((BE16(gmmu_ctx->SR) & 0x2000u) != 0u) : 1;
}

static inline void cur_space_now(void)
{
    if (gmmu_split) { uint32_t sp = space_now(); cur_space(sp, !sp); }
    else cur_space(0u, cur_super());
}
/* what the guest's translation refused in this abort (phase 2 delivers it as a 68k access fault) */
#define REFUSE_NONE 0u
#define REFUSE_PF   1u        /* no translation (an invalid descriptor at some level)  */
#define REFUSE_WP   2u        /* a write to a write-protected page                     */
static uint32_t refuse_kind, refuse_la, refuse_tt;
static inline void refuse(uint32_t kind, uint32_t la, uint32_t tt)
{
    if (refuse_kind == REFUSE_NONE) { refuse_kind = kind; refuse_la = la; refuse_tt = tt; }
}

/* fill the shadow for la; GMMU_ABT_RETRY or GMMU_ABT_CONTINUE with *dfar set */
static int gmmu_fill(uint32_t la, int write, uint32_t *dfar)
{
    gwalk_t w;
    if (!gmmu_walk(la, write, gmmu_walk_super, &w)) {
        refuse(REFUSE_PF, la, 0);
        g_gmmu_stat.unmapped++; g_gmmu_stat.last_bad_la = la;
        *dfar = GMMU_OPENBUS_VA | (la & 0xFFFu);
        return GMMU_ABT_CONTINUE;
    }
    if (w.tt) {
        uint32_t s = la >> 20, b = mmu_table[s];
        if (fill_in_window(la)) gmmu_resv_alias = 1;              /* a section or page copy of a window */
        if (write && w.wp) { refuse(REFUSE_WP, la, 1); g_gmmu_stat.wprot++; g_gmmu_stat.last_bad_la = la; *dfar = GMMU_OPENBUS_VA | (la & 0xFFFu); }
        if (is_section(b) && gmmu_l1[s] == 0u) {
            /* the whole megabyte, as the boot table has it (write-protected if the TT says so) */
            gmmu_l1[s] = (w.wp ? ((b & ~(3u << 10)) | (1u << 15) | (3u << 10)) : b) | (1u << 17);   /* nG */
            desc_sync(&gmmu_l1[s], 4u);
            asm volatile("isb" ::: "memory");
            g_gmmu_stat.tt_fills++;
        } else {
            int bro;
            uint32_t desc;
            if (!phys_desc(la, w.wp, &desc, &bro)) {
                g_gmmu_stat.passthru++; *dfar = la;
                if (!(write && w.wp)) ptc_put(la, la, w.wp, 1u);
                return GMMU_ABT_CONTINUE;
            }
            if (!install_page(la, desc)) return GMMU_ABT_RETRY;
            g_gmmu_stat.tt_fills++;
        }
        return (write && w.wp) ? GMMU_ABT_CONTINUE : GMMU_ABT_RETRY;
    }
    int ro = w.wp || (!w.m && !GMMU_NEG_M), bro;
    uint32_t desc;
    if (fill_in_window(w.pa)) gmmu_resv_alias = 1;            /* a copy the page flips would not reach */
    if (!phys_desc(w.pa, ro, &desc, &bro)) {
        g_gmmu_stat.passthru++; *dfar = w.pa;
        ptc_put(la, w.pa, w.wp, w.m);
        return GMMU_ABT_CONTINUE;
    }
    if (!install_page(la, desc)) return GMMU_ABT_RETRY;            /* pool wiped: the retry walks again */
    if (w.page8k) {                                                /* the other 4 KB half of the 8 KB page */
        uint32_t la2 = la ^ 0x1000u, pa2 = w.pa ^ 0x1000u, d2;
        if ((la2 >> 20) == (la >> 20) && phys_desc(pa2, ro, &d2, &bro))
            (void)install_page(la2, d2);
    }
    g_gmmu_stat.fills++;
    if (write && w.wp) {                       /* the page is mapped for reads; the write is refused */
        refuse(REFUSE_WP, la, 0);
        g_gmmu_stat.wprot++; g_gmmu_stat.last_bad_la = la;
        *dfar = GMMU_OPENBUS_VA | (la & 0xFFFu);
        return GMMU_ABT_CONTINUE;
    }
    return GMMU_ABT_RETRY;
}

static int gmmu_abort_fill(uint32_t *dfar, uint32_t dfsr, int is_write)
{
    uint32_t la = *dfar;
    if (sec_reserved(la >> 20)) return GMMU_ABT_CONTINUE;
    if (ptc_hit(la, is_write, dfar)) return GMMU_ABT_CONTINUE;   /* a page that only passes through (the chipset, the CIAs) */
    uint32_t fs = (dfsr & 0xFu) | ((dfsr >> 6) & 0x10u);

    if (fs == 0x05u || fs == 0x07u || fs == 0x01u) {
        uint32_t *e = l2_slot(la);
        if (e && (*e & 2u)) {
            /* this page is in: an access that crosses into the next one (DFAR names its start) */
            uint32_t nx = (la & 0xFFFFF000u) + 0x1000u;
            uint32_t *e2 = l2_slot(nx);
            if (!sec_reserved(nx >> 20) && !(e2 && (*e2 & 2u))) {
                uint32_t d2 = nx;
                int r = gmmu_fill(nx, is_write, &d2);
                if (r == GMMU_ABT_RETRY) return r;
            }
            /* the shadow already holds a page here: the fault is about the PHYSICAL side */
        } else if (gmmu_l1[la >> 20] == 0u || (gmmu_l1[la >> 20] & 3u) == 1u) {
            return gmmu_fill(la, is_write, dfar);
        }
        gwalk_t w;
        if (gmmu_walk(la, 0, gmmu_walk_super, &w)) { g_gmmu_stat.passthru++; *dfar = w.pa; ptc_put(la, w.pa, w.wp, w.m); }
        return GMMU_ABT_CONTINUE;
    }
    if ((fs == 0x0Du || fs == 0x0Fu) && is_write) {
        gwalk_t w;
        if (!gmmu_walk(la, 1, gmmu_walk_super, &w)) {
            refuse(REFUSE_PF, la, 0);
            g_gmmu_stat.unmapped++; g_gmmu_stat.last_bad_la = la;
            *dfar = GMMU_OPENBUS_VA | (la & 0xFFFu);
            return GMMU_ABT_CONTINUE;
        }
        uint32_t desc; int bro;
        if (fill_in_window(w.pa)) gmmu_resv_alias = 1;
        if (!phys_desc(w.pa, 0, &desc, &bro) || bro) {   /* ROM, the chip window */
            g_gmmu_stat.passthru++; *dfar = w.pa;
            if (!w.wp) ptc_put(la, w.pa, 0u, 1u);           /* this walk was a write: M is set */
            return GMMU_ABT_CONTINUE;
        }
        if (w.wp) {
            refuse(REFUSE_WP, la, w.tt);
            g_gmmu_stat.wprot++; g_gmmu_stat.last_bad_la = la;
            *dfar = GMMU_OPENBUS_VA | (la & 0xFFFu);
            return GMMU_ABT_CONTINUE;
        }
        if (w.tt) { g_gmmu_stat.unsupported++; g_gmmu_stat.last_bad_la = la; *dfar = w.pa; return GMMU_ABT_CONTINUE; }
        if (!install_page(la, desc)) return GMMU_ABT_RETRY;
        if (w.page8k) {
            uint32_t la2 = la ^ 0x1000u, pa2 = w.pa ^ 0x1000u, d2;
            uint32_t *e2 = l2_slot(la2);
            if ((la2 >> 20) == (la >> 20) && e2 && (*e2 & 2u) && phys_desc(pa2, 0, &d2, &bro) && !bro)
                (void)install_page(la2, d2);
        }
        g_gmmu_stat.m_upgrades++;
        return GMMU_ABT_RETRY;
    }
    /* anything else (an external abort from the seam, a read permission fault): the physical address */
    gwalk_t w;
    if (gmmu_walk(la, 0, gmmu_walk_super, &w)) { g_gmmu_stat.passthru++; *dfar = w.pa; ptc_put(la, w.pa, w.wp, w.m); }
    return GMMU_ABT_CONTINUE;
}

extern uint32_t *g_gmmu_xl_base;
extern uint32_t  g_gmmu_xl_max, g_gmmu_unit_lo, g_gmmu_unit_hi;
extern int       CpuModel;
const struct gmmu_ftab *gmmu_xl_live(void);
void M68K_InvalidateAllUnits(void);
void emu68_dabt_read_banked(uint32_t *out);
void emu68_dabt_write_banked(const uint32_t *in);

int gmmu_probe(uint32_t la)
{
    if (sec_reserved(la >> 20)) return 1;
    gwalk_t w;
    cur_space_now();
    return gmmu_walk(la, 0, gmmu_walk_super, &w);
}
int gmmu_page_same(uint32_t la)
{
    if (!gmmu_split || sec_reserved(la >> 20)) return 1;
    gwalk_t s, u;
    int super = gmmu_walk_super;
    int ok = gmmu_walk(la, 0, 1, &s) && gmmu_walk(la, 0, 0, &u)
          && s.tt == u.tt && (s.pa >> 12) == (u.pa >> 12) && !((s.desc | u.desc) & 0x80u);
    gmmu_walk_super = super;
    return ok;
}

static const struct gmmu_ftab *find_tab(uint32_t pc, const uint32_t **code)
{
    uint32_t b = (uint32_t)(uintptr_t)g_gmmu_xl_base;
    if (b && pc >= b && pc < b + g_gmmu_xl_max) {          /* the temporary buffer (M68K_TranslateNoCache) */
        const struct gmmu_ftab *t = gmmu_xl_live();
        if (t->magic != GMMU_FTAB_MAGIC || !t->n) return 0;
        *code = g_gmmu_xl_base;
        return t;
    }
    if (pc < g_gmmu_unit_lo || pc >= g_gmmu_unit_hi) return 0;
    const uint32_t hdr = __builtin_offsetof(struct M68KTranslationUnit, mt_ARMCode);
    uint32_t h = (pc - hdr) & ~31u;
    for (uint32_t k = 0; k <= g_gmmu_xl_max / 32u + 8u && h >= g_gmmu_unit_lo; k++, h -= 32u) {
        const struct M68KTranslationUnit *u = (const struct M68KTranslationUnit *)(uintptr_t)h;
        if (u->mt_ARMEntryPoint != (const void *)&u->mt_ARMCode[0]) continue;
        uint32_t words = u->mt_ARMInsnCnt + 1u;
        const struct gmmu_ftab *t = (const struct gmmu_ftab *)u->mt_LocalState;
        if (pc >= (uint32_t)(uintptr_t)&u->mt_ARMCode[words]) return 0;       /* the header below is another unit's */
        if ((const void *)t != (const void *)&u->mt_ARMCode[words] || t->magic != GMMU_FTAB_MAGIC) return 0;
        *code = u->mt_ARMCode;
        return t;
    }
    return 0;
}

static int rec_at(const struct gmmu_ftab *t, uint32_t f)
{
    for (int i = (int)t->n - 1; i >= 0; i--)
        if (t->r[i].arm_off <= f) return i;
    return -1;
}

/* ---- the scan ---- */
#define RS_ORIG 0u      /* still holds its value from the instruction's start, plus delta     */
#define RS_SLOT 1u      /* holds context slot `slot` as it was at the start, plus delta       */
#define RS_UNK  2u
#define SLOT_SR 16u
typedef struct { uint8_t kind, slot; int32_t delta; } rst_t;
typedef struct {
    rst_t    r[16];
    int32_t  sp;          /* bytes the instruction has pushed (SP below its starting value)    */
    int32_t  msp;         /* the same, in a block that may not have run                        */
    uint32_t sp_bad;
    uint8_t  st[17];      /* context slot (D0-A7, SR) stored: 0 no, 1 from src[], 2 unknown    */
    rst_t    src[17];
    uint8_t  src_reg[17];
    uint8_t  fpmod, fpst; /* d8-d15 written / stored to their FP slot before being written    */
} scan_t;

static void s_unk(scan_t *s, uint32_t rd)
{
    if (rd == 13u) s->sp_bad = 1;
    else if (rd < 16u) s->r[rd].kind = RS_UNK;
}
static void s_call(scan_t *s)
{
    s_unk(s, 0); s_unk(s, 1); s_unk(s, 2); s_unk(s, 3); s_unk(s, 12); s_unk(s, 14);
}
/* rd += d; c = the write may not have run */
static void s_add(scan_t *s, uint32_t rd, int32_t d, int c, int maybe, uint32_t cond)
{
    if (rd == 13u) {
        if (cond != 0xEu) s->sp_bad = 1;
        else if (maybe) s->msp -= d;
        else s->sp -= d;
        return;
    }
    if (c) { s_unk(s, rd); return; }
    if (s->r[rd].kind != RS_UNK) s->r[rd].delta += d;
}
static void s_ctxstore(scan_t *s, uint32_t rt, uint32_t slot, int c)
{
    if (c || rt > 12u) { s->st[slot] = 2; return; }
    s->st[slot] = 1; s->src[slot] = s->r[rt]; s->src_reg[slot] = (uint8_t)rt;
}
static void s_ctxload(scan_t *s, uint32_t rt, uint32_t slot, int c)
{
    if (c || s->st[slot] != 0 || rt > 12u) { s_unk(s, rt); return; }
    s->r[rt].kind = RS_SLOT; s->r[rt].slot = (uint8_t)slot; s->r[rt].delta = 0;
}
static void s_fpmod(scan_t *s, uint32_t d, uint32_t n)
{
    for (uint32_t k = d; k < d + n; k++)
        if (k >= 8u && k < 16u) s->fpmod |= (uint8_t)(1u << (k - 8u));
}
static inline uint32_t ror_imm(uint32_t w)
{
    uint32_t v = w & 0xFFu, r = ((w >> 8) & 0xFu) * 2u;
    return r ? ((v >> r) | (v << (32u - r))) : v;
}

#define OFF_SR   ((uint32_t)__builtin_offsetof(struct M68KState, SR))
#define OFF_FP0  ((uint32_t)__builtin_offsetof(struct M68KState, FP))

static void scan_word(scan_t *s, uint32_t w, int maybe)
{
    uint32_t cond = w >> 28;
    uint32_t op1 = (w >> 25) & 7u, rn = (w >> 16) & 0xFu, rd = (w >> 12) & 0xFu;
    if (cond == 0xFu) {
        if ((w & 0xFE000000u) == 0xF2000000u)                          /* Advanced SIMD data processing */
            s_fpmod(s, ((w >> 18) & 0x10u) | rd, (w & 0x40u) ? 2u : 1u);
        else if ((w & 0xFF100000u) == 0xF4000000u) {                   /* VLDn/VSTn (element / structure) */
            if (w & 0x00200000u) s_fpmod(s, ((w >> 18) & 0x10u) | rd, 4u);
            if ((w & 0xFu) != 0xFu) s_unk(s, rn);
        }
        return;                                                         /* setend, barriers, pld: nothing */
    }
    int c = cond != 0xEu || maybe;
    switch (op1) {
    case 0: case 1:
        if (op1 == 0u && (w & 0x90u) == 0x90u && (w & 0x60u)) {        /* extra load/store */
            uint32_t P = (w >> 24) & 1u, U = (w >> 23) & 1u, I = (w >> 22) & 1u, W = (w >> 21) & 1u;
            uint32_t L = (w >> 20) & 1u, op2 = (w >> 5) & 3u;
            uint32_t imm = ((w >> 4) & 0xF0u) | (w & 0xFu);
            int ctxh = op2 == 1u && rn == 11u && P && !W && I && U && imm == OFF_SR;
            if (L || op2 == 2u) {                                       /* LDRH/LDRSB/LDRSH, LDRD */
                if (L && ctxh) s_ctxload(s, rd, SLOT_SR, c);
                else { s_unk(s, rd); if (!L) s_unk(s, rd + 1u); }
            } else if (ctxh) s_ctxstore(s, rd, SLOT_SR, c);             /* STRH r10 -> SR */
            if (!P || W) {
                if (I) s_add(s, rn, U ? (int32_t)imm : -(int32_t)imm, c, maybe, cond);
                else s_unk(s, rn);
            }
            return;
        }
        if (op1 == 0u && (w & 0x0F0000F0u) == 0x00000090u) {          /* MUL/MLA */
            s_unk(s, rn); return;
        }
        if (op1 == 0u && (w & 0x0F8000F0u) == 0x00800090u) {          /* long multiply */
            s_unk(s, rn); s_unk(s, rd); return;
        }
        if ((w & 0x0FBF0FFFu) == 0x010F0000u) { s_unk(s, rd); return; }    /* MRS */
        if ((w & 0x0DB0F000u) == 0x0120F000u) return;                       /* MSR, hints */
        if ((w & 0x0FB00000u) == 0x03000000u) { s_unk(s, rd); return; }    /* MOVW/MOVT */
        if (op1 == 0u && (w & 0x01900000u) == 0x01000000u) {           /* CLZ, saturating, halfword multiply */
            s_unk(s, rd); s_unk(s, rn); return;
        }
        {
            uint32_t opc = (w >> 21) & 0xFu;
            if (opc >= 8u && opc <= 11u) return;                        /* TST TEQ CMP CMN */
            if (op1 == 1u && rn == rd && (opc == 2u || opc == 4u)) {    /* ADD/SUB Rd,Rd,#imm: tracked */
                int32_t v = (int32_t)ror_imm(w);
                s_add(s, rd, opc == 4u ? v : -v, c, maybe, cond);
                return;
            }
            s_unk(s, rd);
        }
        return;
    case 2: case 3:
        if (op1 == 3u && (w & 0x10u)) {                                 /* media */
            if ((w & 0x0FF000F0u) == 0x07F000F0u) return;               /* UDF */
            if (((w >> 23) & 0x1Fu) == 0x0Eu) s_unk(s, rn); else s_unk(s, rd);
            return;
        }
        {
            uint32_t P = (w >> 24) & 1u, U = (w >> 23) & 1u, B = (w >> 22) & 1u, W = (w >> 21) & 1u;
            uint32_t L = (w >> 20) & 1u, imm = w & 0xFFFu;
            int ctxw = op1 == 2u && rn == 11u && P && !W && U && !B && imm < 0x40u && !(imm & 3u);
            if (L) {
                if (ctxw) s_ctxload(s, rd, imm >> 2, c);
                else s_unk(s, rd);
            } else if (ctxw) s_ctxstore(s, rd, imm >> 2, c);
            if (!P || W) {
                if (op1 == 2u) s_add(s, rn, U ? (int32_t)imm : -(int32_t)imm, c, maybe, cond);
                else s_unk(s, rn);
            }
        }
        return;
    case 4: {                                                           /* LDM/STM */
        uint32_t list = w & 0xFFFFu, n = 0;
        for (uint32_t k = 0; k < 16u; k++) n += (list >> k) & 1u;
        uint32_t U = (w >> 23) & 1u, W = (w >> 21) & 1u, L = (w >> 20) & 1u;
        if (L)
            for (uint32_t k = 0; k < 15u; k++)
                if (list & (1u << k)) s_unk(s, k);
        if (W) s_add(s, rn, U ? (int32_t)(4u * n) : -(int32_t)(4u * n), c, maybe, cond);
        return;
    }
    case 6:
        if ((w & 0x0FE00FD0u) == 0x0C400B10u) {                         /* VMOV r,r <-> d */
            if (w & 0x00100000u) { s_unk(s, rd); s_unk(s, rn); }
            else s_fpmod(s, ((w >> 1) & 0x10u) | (w & 0xFu), 1u);
            return;
        }
        if ((w & 0x0E000E00u) == 0x0C000A00u) {                         /* VLDR/VSTR/VLDM/VSTM */
            uint32_t P = (w >> 24) & 1u, U = (w >> 23) & 1u, W = (w >> 21) & 1u, L = (w >> 20) & 1u;
            uint32_t dbl = (w >> 8) & 1u, imm8 = w & 0xFFu;
            uint32_t d = dbl ? (((w >> 18) & 0x10u) | rd) : (rd >> 1);
            uint32_t cnt = (P && !W) ? 1u : (dbl ? imm8 / 2u : (imm8 + 1u) / 2u);
            if (L) s_fpmod(s, d, cnt);
            else if (P && !W && dbl && U && rn == 11u && !c) {
                uint32_t off = imm8 * 4u;
                if (off >= OFF_FP0 && off < OFF_FP0 + 64u && !((off - OFF_FP0) & 7u)) {
                    uint32_t k = (off - OFF_FP0) / 8u;
                    if (d == 8u + k && !(s->fpmod & (1u << k))) s->fpst |= (uint8_t)(1u << k);
                }
            }
            if (W) s_add(s, rn, U ? (int32_t)(imm8 * 4u) : -(int32_t)(imm8 * 4u), c, maybe, cond);
            return;
        }
        s_unk(s, rd); s_unk(s, rn);                                     /* MCRR/MRRC */
        return;
    case 7:
        if (w & 0x01000000u) return;                                    /* SVC: never emitted */
        if (w & 0x10u) {                                                /* MRC, VMOV r<-s, VMRS */
            if ((w & 0x00100000u) && rd != 15u) s_unk(s, rd);
            return;
        }
        if ((w & 0x0E00u) == 0x0A00u)                                   /* VFP data processing */
            s_fpmod(s, (w & 0x100u) ? (((w >> 18) & 0x10u) | rd) : (rd >> 1), 1u);
        return;
    }
}

static int is_exit(uint32_t w)
{
    if ((w >> 28) != 0xEu) return 0;
    return (w & 0x0FFF8000u) == 0x08BD8000u || (w & 0x0FFFFFFFu) == 0x012FFF1Eu;   /* pop {..,pc} / bx lr */
}

static void scan_range(scan_t *s, const uint32_t *code, uint32_t from, uint32_t to)
{
    for (uint32_t k = 0; k < 16u; k++) { s->r[k].kind = RS_ORIG; s->r[k].slot = 0; s->r[k].delta = 0; }
    for (uint32_t k = 0; k < 17u; k++) s->st[k] = 0;
    s->sp = s->msp = 0; s->sp_bad = 0; s->fpmod = s->fpst = 0;
    uint32_t i = from, guard = 0;
    while (i < to && guard++ < 8192u) {
        uint32_t w = LE32(code[i]), cond = w >> 28;
        if ((w & 0x0E000000u) == 0x0A000000u && cond != 0xFu) {       /* B / BL */
            if (w & 0x01000000u) { s_call(s); i++; continue; }
            uint32_t t = i + 2u + (uint32_t)((int32_t)(w << 8) >> 8);
            if (cond == 0xEu) {
                if (t > i && t <= to) { i = t; continue; }              /* the words it skips never ran */
                s->sp_bad = 1; return;                                  /* a loop, or past the fault */
            }
            if (t > i && t <= to) {                                     /* a conditional skip below the fault */
                int out = 0;
                for (uint32_t k = i + 1u; k < t && !out; k++) out = is_exit(LE32(code[k]));
                if (!out) {                                             /* it may have run */
                    s->msp = 0;
                    for (uint32_t k = i + 1u; k < t; k++) scan_word(s, LE32(code[k]), 1);
                    if (s->msp) s->sp_bad = 1;
                }
                i = t; continue;
            }
            if (t <= i && t >= from) {                                  /* a loop inside the instruction */
                s->msp = 0;
                for (uint32_t k = t; k <= i; k++) scan_word(s, LE32(code[k]), 1);
                if (s->msp) s->sp_bad = 1;
            }
            i++; continue;
        }
        if (cond == 0xFu && (w & 0xFE000000u) == 0xFA000000u) { s_call(s); i++; continue; }  /* BLX imm */
        if ((w & 0x0FFFFFF0u) == 0x012FFF30u) { s_call(s); i++; continue; }                   /* BLX reg */
        if ((w & 0x0FFFFFF0u) == 0x012FFF10u) {                         /* BX */
            if (cond == 0xEu) { s->sp_bad = 1; return; }
            i++; continue;
        }
        scan_word(s, w, 0);
        i++;
    }
    if (i < to) s->sp_bad = 1;
}

static int rebuild(const scan_t *s, uint8_t m, const uint32_t *regs, uint32_t slot, uint32_t ctxval, uint32_t *out)
{
    if (GMMU_NEG_MAP) { *out = ctxval; return 1; }
    if (GMMU_NEG_DELTA && m != 0xffu) { *out = regs[m & 15u]; return 1; }
    int clean_ctx = (m == 0xffu) || !(m & 0x80u);       /* the context held the start value */
    if (m != 0xffu && s->r[m & 15u].kind == RS_ORIG) { *out = regs[m & 15u] - (uint32_t)s->r[m & 15u].delta; return 1; }
    if (clean_ctx && s->st[slot] == 0)
        for (uint32_t x = 0; x < 13u; x++)
            if (s->r[x].kind == RS_SLOT && s->r[x].slot == slot) { *out = regs[x] - (uint32_t)s->r[x].delta; return 1; }
    if (s->st[slot] == 0) {
        if (clean_ctx) { *out = ctxval; return 1; }
    } else if (s->st[slot] == 1) {
        const rst_t *src = &s->src[slot];
        if (src->kind == RS_ORIG && m != 0xffu && (m & 15u) == s->src_reg[slot]) { *out = ctxval - (uint32_t)src->delta; return 1; }
        if (src->kind == RS_SLOT && src->slot == slot && clean_ctx) { *out = ctxval - (uint32_t)src->delta; return 1; }
    }
    *out = (m != 0xffu && (m & 0x80u)) ? regs[m & 15u] : ctxval;
    return 0;
}

/* d8+k -> the context's FP[k], stored the way the JIT's fstd stores it (the units' big-endian data) */
static void fp_to_ctx(uint32_t k, volatile void *dst)
{
#if !(EMU68_HOST_BIG_ENDIAN) && EMU68_HAS_SETEND
#define GMMU_FPS(n) case (n - 8): asm volatile(".fpu vfpv3\n\tsetend be\n\tvstr d" #n ", [%0]\n\tsetend le" \
                                         :: "r"(dst) : "memory"); break;
#else
#define GMMU_FPS(n) case (n - 8): asm volatile(".fpu vfpv3\n\tvstr d" #n ", [%0]" :: "r"(dst) : "memory"); break;
#endif
    switch (k) { GMMU_FPS(8) GMMU_FPS(9) GMMU_FPS(10) GMMU_FPS(11) GMMU_FPS(12) GMMU_FPS(13) GMMU_FPS(14) GMMU_FPS(15) }
#undef GMMU_FPS
}

/* ---- the guest's supervisor data space, for the frame (big-endian, through the walk) ---- */
#ifdef CHIPSET_BACKEND
extern void ps_write_16(unsigned int address, unsigned int data);
extern unsigned int ps_read_16(unsigned int address);
#endif
static int gput16(uint32_t la, uint32_t v)
{
    gwalk_t w;
    if (!gmmu_walk(la, 1, 1, &w) || w.wp) return 0;
    uint32_t b = mmu_table[w.pa >> 20];
    if (!is_section(b) || sec_ro(b)) {
#ifdef CHIPSET_BACKEND
        ps_write_16(w.pa, v & 0xFFFFu);
        return 1;
#else
        return 0;
#endif
    }
    volatile uint32_t *p;
    if (!gphys_ptr(w.pa, &p)) return 0;
    volatile uint8_t *q = (volatile uint8_t *)p + (w.pa & 3u);
    q[0] = (uint8_t)(v >> 8);
    q[1] = (uint8_t)v;
    return 1;
}
static int gget16(uint32_t la, uint32_t *v)
{
    gwalk_t w;
    if (!gmmu_walk(la, 0, 1, &w)) return 0;
    uint32_t b = mmu_table[w.pa >> 20];
    if (!is_section(b)) {
#ifdef CHIPSET_BACKEND
        *v = ps_read_16(w.pa) & 0xFFFFu;
        return 1;
#else
        return 0;
#endif
    }
    volatile uint32_t *p;
    if (!gphys_ptr(w.pa, &p)) return 0;
    volatile uint8_t *q = (volatile uint8_t *)p + (w.pa & 3u);
    *v = ((uint32_t)q[0] << 8) | q[1];
    return 1;
}
static int gput32(uint32_t la, uint32_t v) { return gput16(la, v >> 16) & gput16(la + 2u, v); }
static int gget32(uint32_t la, uint32_t *v)
{
    uint32_t hi, lo;
    if (!gget16(la, &hi) || !gget16(la + 2u, &lo)) return 0;
    *v = (hi << 16) | lo;
    return 1;
}

/* bytes of the faulting ARM access: 1, 2, 4 or 8 */
static uint32_t acc_size(uint32_t w)
{
    uint32_t op1 = (w >> 25) & 7u;
    if (op1 == 0u && (w & 0x90u) == 0x90u && (w & 0x60u)) {
        uint32_t op2 = (w >> 5) & 3u, L = (w >> 20) & 1u;
        if (op2 == 1u) return 2u;
        if (op2 == 2u) return L ? 1u : 8u;
        return L ? 2u : 8u;
    }
    if (op1 == 2u || op1 == 3u) return (w & 0x00400000u) ? 1u : 4u;
    if (op1 == 6u && (w & 0x0E00u) == 0x0A00u) return (w & 0x100u) ? 8u : 4u;
    return 4u;
}

static void push_access_frame(struct M68KState *m, uint32_t sr, uint32_t pc68, uint32_t fa, uint32_t size, uint32_t wr, int ifetch)
{
    uint32_t sup = (sr & SR_S) != 0u;
    if (!sup) {
        m->USP.u32 = m->A[7].u32;
        m->A[7].u32 = (sr & SR_M) ? m->MSP.u32 : m->ISP.u32;
    }
    uint32_t sp = BE32(m->A[7].u32), handler = 0;
    uint32_t tm = ifetch ? (sup ? 6u : 2u) : (sup ? 5u : 1u);
    uint32_t sizc = size == 1u ? 1u : size == 2u ? 2u : size == 4u ? 0u : 3u;
    int ok = gget32(BE32(m->VBR) + 8u, &handler);
    if (CPUMODEL_IS_060(CpuModel)) {
        uint32_t fslw = (wr ? 0x00800000u : 0x01000000u) | (sizc << 21) | (tm << 16)
                      | (ifetch ? 0x8000u : 0u) | (refuse_kind == REFUSE_WP ? 0x80u : 0x200u)
                      | (refuse_tt ? 0x8u : 0u);
        sp -= 16u;
        ok &= gput16(sp, sr) & gput32(sp + 2u, pc68) & gput16(sp + 6u, 0x4008u)
            & gput32(sp + 8u, fa) & gput32(sp + 12u, fslw);
    } else {
        uint32_t ssw = (wr ? 0u : 0x100u) | 0x400u | (sizc << 5) | tm;
        sp -= 60u;
        ok &= gput16(sp, sr) & gput32(sp + 2u, pc68) & gput16(sp + 6u, 0x7008u)
            & gput32(sp + 8u, fa) & gput16(sp + 12u, ssw);
        for (uint32_t o = 14u; o < 20u; o += 2u) ok &= gput16(sp + o, 0u);
        ok &= gput32(sp + 20u, fa);
        for (uint32_t o = 24u; o < 60u; o += 4u) ok &= gput32(sp + o, 0u);
    }
    if (!ok) g_gmmu_stat.dbl_fault++;
    m->A[7].u32 = BE32(sp);
    m->SR = BE16((uint16_t)((sr | SR_S) & ~(SR_T0 | SR_T1)));
    m->PC = BE32(handler);
}

static int gmmu_deliver(uint32_t *regs, int is_write)
{
    uint32_t pc_arm = regs[13] - 4u;
    const uint32_t *code;
    const struct gmmu_ftab *t = find_tab(pc_arm, &code);
    if (!t) {
        uint32_t b = (uint32_t)(uintptr_t)g_gmmu_xl_base;
        if ((pc_arm >= g_gmmu_unit_lo && pc_arm < g_gmmu_unit_hi) || (b && pc_arm >= b && pc_arm < b + g_gmmu_xl_max))
            g_gmmu_stat.no_record++;
        else
            g_gmmu_stat.c_side++;
        return 0;
    }
    uint32_t f = (pc_arm - (uint32_t)(uintptr_t)code) >> 2;
    int ri = rec_at(t, f);
    uint32_t w0 = LE32(code[0]);
    if (w0 == GMMU_XL_CHECK0) w0 = LE32(code[GMMU_XL_CHECK_WORDS]);   /* phase 3: the space check comes first */
    if (w0 == 0xE320F000u) w0 = 0xE92D0000u;            /* the translator's NOP for an empty prologue push */
    if (ri < 0 || (w0 & 0xFFFF0000u) != 0xE92D0000u) { g_gmmu_stat.no_record++;
        return 0; }
    const struct gmmu_frec *R = &t->r[ri];

    scan_t sc;
    scan_range(&sc, code, R->arm_off, f);
    if (sc.sp_bad) { g_gmmu_stat.no_record++;
        return 0; }

    /* ---- the state at the instruction's start ---- */
    struct M68KState *m = (struct M68KState *)(uintptr_t)regs[11];
    int precise = 1;
    uint32_t val[16];
    for (uint32_t r = 0; r < 16u; r++) {
        uint32_t cv = r < 8u ? BE32(m->D[r].u32) : BE32(m->A[r - 8u].u32);
        precise &= rebuild(&sc, R->map[r], regs, r, cv, &val[r]);
    }
    uint32_t sr;
    {
        uint8_t mcc = (R->cc & 1u) ? (uint8_t)(REG_SR | ((R->cc & 2u) ? 0x80u : 0u)) : 0xffu;
        precise &= rebuild(&sc, mcc, regs, SLOT_SR, BE16(m->SR), &sr);
        sr &= 0xFFFFu;
    }
    for (uint32_t k = 0; k < 8u; k++) {
        if (!(R->fpd & (1u << k))) continue;
        if (!(sc.fpmod & (1u << k))) fp_to_ctx(k, &m->FP[k]);
        else if (!(sc.fpst & (1u << k))) precise = 0;
    }
    if (R->fpcr != 0xffu && (R->fpcr & 0x80u)) {
        uint32_t a = R->fpcr & 15u;
        if (sc.r[a].kind == RS_ORIG && !sc.r[a].delta) m->FPCR = BE16((uint16_t)regs[a]); else precise = 0;
    }
    if (R->fpsr != 0xffu && (R->fpsr & 0x80u)) {
        uint32_t a = R->fpsr & 15u;
        if (sc.r[a].kind == RS_ORIG && !sc.r[a].delta) m->FPSR = BE32(regs[a]); else precise = 0;
    }
    if (R->ommx) precise = 0;           /* E8-E23 cached in d16-d31: not reachable from here (the NEON bank rule) */

    /* ---- leave the unit: pop what its prologue pushed, back to the dispatcher in little-endian ---- */
    uint32_t bk[2];
    emu68_dabt_read_banked(bk);
    uint32_t sp_pro = bk[0] + (uint32_t)sc.sp;
    const uint32_t *saved = (const uint32_t *)(uintptr_t)sp_pro;
    uint32_t mask = w0 & 0xFFFFu, idx = 0, ret = bk[1];
    for (uint32_t k = 0; k < 16u; k++) {
        if (!(mask & (1u << k))) continue;
        uint32_t v = saved[idx++];
        if (k <= 12u) regs[k] = v;
        else if (k == 14u) ret = v;
    }
    bk[0] = sp_pro + 4u * idx;
    bk[1] = ret;
    emu68_dabt_write_banked(bk);
    regs[13] = ret;
    {
        uint32_t spsr, cpsr;
        asm volatile("mrs %0, spsr" : "=r"(spsr));
        asm volatile("mrs %0, cpsr" : "=r"(cpsr));
        spsr = (spsr & ~(1u << 9)) | (cpsr & (1u << 9));
        asm volatile("msr spsr_fsxc, %0" :: "r"(spsr) : "memory");
    }

    /* ---- the 68k exception ---- */
    for (uint32_t r = 0; r < 8u; r++) { m->D[r].u32 = BE32(val[r]); m->A[r].u32 = BE32(val[r + 8u]); }
    int ifetch = (R->flags & GMMU_FREC_IFETCH) != 0u;
    uint32_t fa = refuse_la, pc68 = R->pc, size = ifetch ? 2u : acc_size(LE32(code[f]));
    push_access_frame(m, sr, pc68, fa, size, is_write && !ifetch, ifetch);

    if (ifetch) g_gmmu_stat.ifaults++; else g_gmmu_stat.faults++;
    g_gmmu_stat.last_fault_pc = pc68;
    g_gmmu_stat.last_fault_la = fa;
    if (!precise) { g_gmmu_stat.imprecise++; g_gmmu_stat.last_imprecise = pc68; }
    return 1;
}

int gmmu_abort(uint32_t *dfar, uint32_t dfsr, int is_write, uint32_t *regs)
{
    if (!g_gmmu_active) return GMMU_ABT_CONTINUE;
    GPERF(0);
    refuse_kind = REFUSE_NONE;
    cur_space_now();
    int r = gmmu_abort_fill(dfar, dfsr, is_write);
    gmmu_fwv_pa = *dfar;
    if (r == GMMU_ABT_CONTINUE && refuse_kind != REFUSE_NONE && gmmu_deliver(regs, is_write)) {
        gmmu_space_super();                    /* the handler runs in the supervisor space */
        return GMMU_ABT_DONE;
    }
    return r;
}

static uint32_t gmmu_code64k[65536u / 32u];
void gmmu_code_mark(uint32_t la) { gmmu_code64k[la >> 21] |= 1u << ((la >> 16) & 31u); }
static inline int code_in(uint32_t la) { return (gmmu_code64k[la >> 21] >> ((la >> 16) & 31u)) & 1u; }

/* one logical page out of the shadow (both halves of an 8 KB page); a TT section is not the ATC's */
static void shadow_drop_page(uint32_t la)
{
    ptc_flush();
    uint32_t n = (gmmu_regs.tc & 0x4000u) ? 2u : 1u, base = la & (n == 2u ? 0xFFFFE000u : 0xFFFFF000u);
    for (uint32_t k = 0; k < n; k++) {
        uint32_t *e = l2_slot(base + (k << 12));
        if (e && *e) { *e = 0u; desc_sync(e, 4u); tlb_va(base + (k << 12)); }
    }
}

static uint32_t mmusr_of(int ok, const gwalk_t *w)
{
    if (!ok) return 0u;
    if (w->tt) return 0x3u | (w->wp << 2);
    return (w->pa & 0xFFFFF000u) | (w->desc & 0x7E0u) | (w->m << 4) | (w->wp << 2) | 1u;
}

/* returns 1 when the JIT's units were marked or the PC moved (an access fault) */
static int gmmu_op(struct M68KState *m, uint32_t op)
{
    uint32_t an = BE32(m->A[op & 7u].u32);
    int super = (m->DFC & 4u) != 0u;           /* PTEST, PFLUSH (An) and PLPA name their space with the DFC */
    gwalk_t w;
    if (g_gmmu_active) cur_space(gmmu_split && !super ? 1u : 0u, super);
    if ((op & 0xFFD8u) == 0xF548u) {           /* PTESTW $F548 / PTESTR $F568 (An) */
        int ok = g_gmmu_active && !GMMU_NEG_PTEST && gmmu_walk(an, !(op & 0x20u), super, &w);
        m->MMUSR = BE32(mmusr_of(ok, &w));
        g_gmmu_stat.ptest++;
        return 0;
    }
    if ((op & 0xFFF0u) == 0xF500u) {
        if (!g_gmmu_active) return 0;
        shadow_drop_page(an);
        g_gmmu_stat.pflush_page++;
        if (code_in(an) && !GMMU_NEG_CODE) { jit_flush_all_guest(); g_gmmu_stat.code_flush++; return 1; }
        return 0;
    }
    if ((op & 0xFFB8u) == 0xF588u) {           /* PLPAW $F588 / PLPAR $F5C8 (An): the physical address, or a fault */
        int wr = !(op & 0x40u);
        g_gmmu_stat.plpa++;
        if (!g_gmmu_active) return 0;
        if (gmmu_walk(an, wr, super, &w) && !(wr && w.wp)) {
            m->A[op & 7u].u32 = BE32(w.pa);
            return 0;
        }
        refuse_kind = REFUSE_NONE;
        refuse(gmmu_walk(an, 0, super, &w) ? REFUSE_WP : REFUSE_PF, an, w.tt);
        uint32_t pc = BE32(m->PC) - 2u;        /* the emitter advanced past it: the restart PC is the PLPA */
        push_access_frame(m, BE16(m->SR), pc, an, 4u, (uint32_t)wr, 0);
        g_gmmu_stat.faults++;
        g_gmmu_stat.last_fault_pc = pc; g_gmmu_stat.last_fault_la = an;
        return 1;
    }
    return 0;
}

static inline int memcmp4(const uint32_t *a, const uint32_t *b, uint32_t n)
{
    for (uint32_t k = 0; k < n; k++) if (a[k] != b[k]) return 1;
    return 0;
}

/* phase 4: the counters where the board's tools can read them (amiga_memmap.h GMMU_STATS_OFFSET) */
#include "amiga_memmap.h"
void gmmu_publish(void)
{
    static uint32_t tick;
    if ((++tick & 0xFFu) != 1u) return;
    volatile uint32_t *b = (volatile uint32_t *)(LAUNCH_HEALTH_MIRROR_VA + GMMU_STATS_OFFSET);
    const struct gmmu_stat *t = &g_gmmu_stat;
    b[1] = (g_gmmu_lever ? 1u : 0u) | (g_gmmu_active ? 2u : 0u) | (gmmu_split ? 4u : 0u) | (gmmu_resv_alias ? 16u : 0u);
    b[2] = t->fills;   b[3] = t->faults;     b[4] = t->ifaults;  b[5] = t->imprecise;
    b[6] = t->no_record; b[7] = t->c_side;   b[8] = t->resets;   b[9] = t->space_miss;
    b[10] = t->space_sw; b[11] = t->dbl_fault; b[12] = t->last_fault_pc; b[13] = t->last_fault_la;
    { extern uint32_t g_gmmu_cm_fallbacks; b[14] = g_gmmu_cm_fallbacks; }
    b[15] = walk_fail.d;
    b[16] = t->unsupported; b[17] = t->ctl_reqs; b[18] = walk_fail.why; b[19] = walk_fail.root; b[20] = walk_fail.rd;
    b[21] = walk_fail.pd;
    { extern uint32_t g_gmmu_n1[5]; b[15] = g_gmmu_n1[0]; b[18] = g_gmmu_n1[1]; b[19] = g_gmmu_n1[2]; b[20] = g_gmmu_n1[3]; b[21] = g_gmmu_pg_kept; b[20] = g_gmmu_resv_refresh; b[19] = g_gmmu_fwv_n; }
    asm volatile("dsb" ::: "memory");
    b[0] = GMMU_STATS_MAGIC;
    arm_flush_cache((uintptr_t)b, 88u);
}

/* m68k reset: the 68040 comes out of reset with TC.E clear */
void gmmu_reset(struct M68KState *m)
{
    int was = g_gmmu_active;
    gmmu_off();
    gmmu_regs.tc = gmmu_regs.urp = gmmu_regs.srp = 0u;
    gmmu_regs.itt0 = gmmu_regs.itt1 = gmmu_regs.dtt0 = gmmu_regs.dtt1 = 0u;
    if (m) { m->TCR = 0; m->ITT0 = m->ITT1 = m->DTT0 = m->DTT1 = 0; }
    if (was) M68K_InvalidateAllUnits();
}

int gmmu_service(struct M68KState *m68k, uint32_t rq)
{
    gmmu_ctx = m68k;
    int dropped = 0;
    if (rq & GMMU_REQ_SPACE) {                     /* a unit of the other space at this PC: translate it for this one */
        M68K_DropUnitAt((uint16_t *)(uintptr_t)BE32(m68k->PC));
        g_gmmu_stat.space_miss++;
        dropped = 1;
        if (!(rq & (GMMU_REQ_CTL | GMMU_REQ_PFLUSH | GMMU_REQ_OP | GMMU_REQ_REFETCH))) return dropped;
    }
    if (rq & GMMU_REQ_REFETCH) {
        M68K_DropUnitAt((uint16_t *)(uintptr_t)BE32(m68k->PC));
        g_gmmu_stat.refetch++;
        dropped = 1;
        if (!(rq & (GMMU_REQ_CTL | GMMU_REQ_PFLUSH | GMMU_REQ_OP))) return dropped;
    }
    if (rq & GMMU_REQ_OP) {
        if (gmmu_op(m68k, rq >> 16)) dropped = 1;
        if (!(rq & (GMMU_REQ_CTL | GMMU_REQ_PFLUSH))) return dropped;
    }
    if (!g_gmmu_lever) {
        m68k->TCR = BE16(BE16(m68k->TCR) & 0x4000u);
        gmmu_off();
        return dropped;
    }
    if (!gmmu_ready) gmmu_init();
    uint32_t tc = BE16(m68k->TCR) & 0xC000u;
    int changed = tc != gmmu_regs.tc
               || BE32(m68k->URP) != gmmu_regs.urp || BE32(m68k->SRP) != gmmu_regs.srp
               || BE32(m68k->ITT0) != gmmu_regs.itt0 || BE32(m68k->ITT1) != gmmu_regs.itt1
               || BE32(m68k->DTT0) != gmmu_regs.dtt0 || BE32(m68k->DTT1) != gmmu_regs.dtt1;
    uint32_t otc = gmmu_regs.tc, ourp = gmmu_regs.urp, osrp = gmmu_regs.srp;
    uint32_t ott[4] = { gmmu_regs.itt0, gmmu_regs.itt1, gmmu_regs.dtt0, gmmu_regs.dtt1 };
    g_gmmu_stat.ctl_reqs++;
    g_gmmu_stat.last_tc = BE16(m68k->TCR); g_gmmu_stat.last_urp = BE32(m68k->URP); g_gmmu_stat.last_srp = BE32(m68k->SRP);
    gmmu_regs.tc = tc;
    gmmu_regs.urp = BE32(m68k->URP);   gmmu_regs.srp = BE32(m68k->SRP);
    gmmu_regs.itt0 = BE32(m68k->ITT0); gmmu_regs.itt1 = BE32(m68k->ITT1);
    gmmu_regs.dtt0 = BE32(m68k->DTT0); gmmu_regs.dtt1 = BE32(m68k->DTT1);

    uint32_t split = gmmu_regs.urp != gmmu_regs.srp && !GMMU_NEG_SPLIT;
    if (tc & 0x8000u) {
        if (!g_gmmu_active) {
            if (!gmmu_tables()) return dropped;   /* no heap for the shadow: the MMU stays off (counted) */
            gmmu_split = split;
            shadow_wipe();
            for (uint32_t k = 0; k < 65536u / 32u; k++) gmmu_code64k[k] = 0u;   /* every unit is dropped below */
            g_gmmu_active = 1;
            g_jit_levers_dirty = 1;
            sw_setup(1);
            set_space(0u);
            set_ttbr0(g_gmmu_sw[0].ttbr);         /* + TLBIALL */
            gmmu_space_sync(m68k);
            M68K_InvalidateAllUnits();
            return 1;
        } else if (split != gmmu_split) {
            gmmu_split = split;
            shadow_wipe();
            sw_setup(1);
            set_space(0u);
            gmmu_space_sync(m68k);
            M68K_InvalidateAllUnits();
            return 1;
        } else if (split && !(rq & GMMU_REQ_PFLUSH) && tc == otc && gmmu_regs.srp == osrp
                   && !memcmp4(&gmmu_regs.itt0, ott, 4)) {
            /* a new user root (a Unix context switch): only the user space is stale */
            if (gmmu_regs.urp == ourp) return dropped;
            shadow_wipe_sp(1u);
            g_gmmu_stat.user_wipes++;
        } else if (changed || (rq & GMMU_REQ_PFLUSH & ~GMMU_NEG_PFLUSH)) {
            shadow_wipe();
        } else {
            return dropped;
        }
    } else {
        if (!g_gmmu_active) return dropped;
        gmmu_off();
        M68K_InvalidateAllUnits();
        return 1;
    }
    /* the JIT's units are keyed by logical PC: a new mapping may put other code behind the same address */
    jit_flush_all_guest();
    return 1;
}

#endif /* EMU68_GUEST_MMU */
