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

#define GMMU_ALIAS_SEC     0xDFFu         /* the walk's window onto guest physical memory (firmware-private) */
#define GMMU_ALIAS_VA      (GMMU_ALIAS_SEC << 20)
#define GMMU_OPENBUS_VA    0xBFFFF000u    /* a fault handed on with this address is open bus in every map    */
#define GMMU_POOL          256u           /* L2 tables (1 KB each, 1 MB of logical space each)               */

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

static inline void tlb_all(void)
{
    asm volatile("dsb\n\tmcr p15,0,%0,c8,c7,0\n\tdsb\n\tisb" :: "r"(0) : "memory");
}
static inline void tlb_va(uint32_t va)
{
    asm volatile("dsb\n\tmcr p15,0,%0,c8,c7,3\n\tdsb\n\tisb" :: "r"(va & 0xFFFFF000u) : "memory");  /* TLBIMVAA */
}
static inline void set_ttbr0(uint32_t v)
{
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
    return gmmu_fw_sec(s) || (gmmu_resv[s >> 5] & (1u << (s & 31)));
}
static inline int la_reserved(uint32_t la) { return sec_reserved(la >> 20) && !GMMU_TOP_FREE(la); }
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
    if ((b & 3u) == 1u) {
        const volatile uint32_t *l2 = (const volatile uint32_t *)(uintptr_t)((b & 0xFFFFFC00u) - gmmu_l2_delta);
        uint32_t d = l2[(pa >> 12) & 0xFFu];
        if (d & 2u) {
            *boot_ro = ((d >> 9) & 1u) || ((d >> 4) & 3u) != 3u;
            if (ro) d |= (1u << 9) | (3u << 4);
            *desc = d | (1u << 11);        /* nG */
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
    *dfar = (ptc[i].pa & 0xFFFFF000u) | (la & 0xFFFu);
    return 1;
}
#ifdef GMMU_ROOM
GMMU_ROOM(gmmu_room_ptc, 5, section(".ptc_tail_text"))
#endif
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

void top_build(void);
void top_wipe(uint32_t sp);
#define TOP_L2(sp)  (gmmu_l2[GMMU_POOL + (sp)])
#define TOP_OF(sp)  ((uint16_t)(GMMU_POOL + (sp) + 1u))
B192_LATE void top_build(void)
{
    if (!GMMU_TOP_FREE(0xFFFFFFFFu)) return;
    const uint32_t b = mmu_table[GMMU_TOP_SEC];
    for (uint32_t sp = 0; sp < 2u; sp++) {
        for (uint32_t k = 0; k < 256u; k++) {
            uint32_t d = 0, la = (GMMU_TOP_SEC << 20) | (k << 12);
            if (GMMU_TOP_FREE(la)) d = 0u;
            else if (!is_section(b)) d = ((const volatile uint32_t *)(uintptr_t)((b & 0xFFFFFC00u) - gmmu_l2_delta))[k] | (1u << 11);
            else {
                d = small_from_sec(b, sec_pa(b, la), 0);
                if (k < 240u) d = (d & 0xFFFF0E3Cu) | ((d & 1u) << 15) | (((d >> 6) & 7u) << 12) | 1u;   /* a 64 KB large page: 16 equal entries */
            }
            TOP_L2(sp)[k] = d;
        }
        desc_sync(TOP_L2(sp), 1024u);
    }
}
B192_LATE void top_wipe(uint32_t sp)
{
    if (!GMMU_TOP_FREE(0xFFFFFFFFu)) return;
    uint32_t *t = &TOP_L2(sp)[248], *e = &gmmu_l1s[sp][GMMU_TOP_SEC], any = 0;
    const uint32_t b = mmu_table[GMMU_TOP_SEC];
    const uint32_t want = ((uint32_t)mmu_virt2phys((uintptr_t)TOP_L2(sp)) & 0xFFFFFC00u) | (is_section(b) && !(b & (1u << 18)) ? (b & 0x1E0u) : 0u) | 1u;
    for (uint32_t k = 0; k < 8u; k++) { any |= t[k]; t[k] = 0u; }
    if (any) desc_sync(t, 32u);
    if (*e != want) { *e = want; desc_sync(e, 4u); }
    gmmu_l2of_tab[sp][GMMU_TOP_SEC] = TOP_OF(sp);
}
/* one space emptied (its L2 tables are not reused until the pool is wiped whole) */
static void shadow_wipe_sp(uint32_t sp)
{
    uint32_t *l1 = gmmu_l1s[sp];
    uint16_t *of = gmmu_l2of_tab[sp];
    ptc_flush();
    for (uint32_t s = 0; s < 4096u; s++) {
        l1[s] = sec_reserved(s) ? mmu_table[s] : 0u;
        of[s] = 0;
    }
    top_wipe(sp);
    if (gmmu_alias_of != 0xFFFFFFFFu) l1[GMMU_ALIAS_SEC] = gmmu_l1s[sp ^ 1u][GMMU_ALIAS_SEC];
    desc_sync(l1, 16384u);
    if (g_gmmu_active) tlb_all();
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
    if (space_now() != want) { set_space(want); }
}
void gmmu_space_super(void)
{
    if (g_gmmu_active && gmmu_split && space_now() != 0u) { set_space(0u); }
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
    void *b = tlsf_malloc(tlsf, GMMU_POOL * 1024u + 3072u);   /* + section 0xFFF's two tables + the alignment */
    if ((!a || !b) && jit_tlsf == tlsf) {
        if (a) tlsf_free(tlsf, a);
        if (b) tlsf_free(tlsf, b);
        M68K_InvalidateAllUnits();
        a = tlsf_malloc(tlsf, 16384u + GMMU_L1_BYTES);
        b = tlsf_malloc(tlsf, GMMU_POOL * 1024u + 3072u);
    }
    if (!a || !b) {
        if (a) tlsf_free(tlsf, a);
        if (b) tlsf_free(tlsf, b);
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
    top_build();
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
void gmmu_boot_pages_changed(void)
{
    ptc_flush();
    if (!g_gmmu_active) return;
    if (gmmu_resv_alias) { gmmu_boot_changed(); return; }
}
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
}
void gmmu_boot_changed(void)
{
    ptc_flush();
    if (!g_gmmu_active) return;
    top_build();                                       /* (l2c1.c changes the attributes of the firmware's sections) */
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

static int gmmu_walk(uint32_t la, int write, int super, gwalk_t *w)
{
    w->tt = 0; w->wp = 0; w->m = 1; w->desc = 0; w->page8k = (gmmu_regs.tc & 0x4000u) != 0u;
    for (int k = 0; k < 2; k++) {
        uint32_t tt = k ? gmmu_regs.dtt1 : gmmu_regs.dtt0;
        if (tt_match(tt, la, super)) { w->tt = 1; w->pa = la; w->wp = (tt >> 2) & 1u; return 1; }
    }
    uint32_t root = (super ? gmmu_regs.srp : gmmu_regs.urp) & 0xFFFFFE00u;
    uint32_t ra = root + ((la >> 25) << 2), rd = 0, pa_, pd = 0, da, d = 0;
    if (!gread(ra, &rd)) { goto itt; }
    if (!(rd & 2u)) { goto itt; }
    w->wp |= (rd >> 2) & 1u;
    pa_ = (rd & 0xFFFFFE00u) + (((la >> 18) & 0x7Fu) << 2);
    if (!gread(pa_, &pd)) { goto itt; }
    if (!(pd & 2u)) { goto itt; }
    w->wp |= (pd >> 2) & 1u;
    if (w->page8k) da = (pd & 0xFFFFFF80u) + (((la >> 13) & 0x1Fu) << 2);
    else           da = (pd & 0xFFFFFF00u) + (((la >> 12) & 0x3Fu) << 2);
    if (!gread(da, &d)) { goto itt; }
    if ((d & 3u) == 2u) {                          /* indirect: the descriptor points at the page descriptor */
        da = d & 0xFFFFFFFCu;
        if (!gread(da, &d)) { goto itt; }
    }
    if ((d & 3u) == 0u || (d & 3u) == 2u) { goto itt; }
    if (gmmu_split && !super && (d & 0x80u)) { return 0; }   /* a supervisor-only page */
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
        *dfar = GMMU_OPENBUS_VA | (la & 0xFFFu);
        return GMMU_ABT_CONTINUE;
    }
    if (w.tt) {
        uint32_t s = la >> 20, b = mmu_table[s];
        if (fill_in_window(la)) gmmu_resv_alias = 1;              /* a section or page copy of a window */
        if (write && w.wp) { refuse(REFUSE_WP, la, 1); *dfar = GMMU_OPENBUS_VA | (la & 0xFFFu); }
        if (is_section(b) && gmmu_l1[s] == 0u) {
            /* the whole megabyte, as the boot table has it (write-protected if the TT says so) */
            gmmu_l1[s] = (w.wp ? ((b & ~(3u << 10)) | (1u << 15) | (3u << 10)) : b) | (1u << 17);   /* nG */
            desc_sync(&gmmu_l1[s], 4u);
            asm volatile("isb" ::: "memory");
        } else {
            int bro;
            uint32_t desc;
            if (!phys_desc(la, w.wp, &desc, &bro)) {
                *dfar = la;
                if (!(write && w.wp)) ptc_put(la, la, w.wp, 1u);
                return GMMU_ABT_CONTINUE;
            }
            if (!install_page(la, desc)) return GMMU_ABT_RETRY;
        }
        return (write && w.wp) ? GMMU_ABT_CONTINUE : GMMU_ABT_RETRY;
    }
    int ro = w.wp || (!w.m), bro;
    uint32_t desc;
    if (fill_in_window(w.pa)) gmmu_resv_alias = 1;            /* a copy the page flips would not reach */
    if (!phys_desc(w.pa, ro, &desc, &bro)) {
        *dfar = w.pa;
        ptc_put(la, w.pa, w.wp, w.m);
        return GMMU_ABT_CONTINUE;
    }
    if (!install_page(la, desc)) return GMMU_ABT_RETRY;            /* pool wiped: the retry walks again */
    if (w.page8k) {                                                /* the other 4 KB half of the 8 KB page */
        uint32_t la2 = la ^ 0x1000u, pa2 = w.pa ^ 0x1000u, d2;
        if ((la2 >> 20) == (la >> 20) && phys_desc(pa2, ro, &d2, &bro))
            (void)install_page(la2, d2);
    }
    if (write && w.wp) {                       /* the page is mapped for reads; the write is refused */
        refuse(REFUSE_WP, la, 0);
        *dfar = GMMU_OPENBUS_VA | (la & 0xFFFu);
        return GMMU_ABT_CONTINUE;
    }
    return GMMU_ABT_RETRY;
}

static int gmmu_abort_fill(uint32_t *dfar, uint32_t dfsr, int is_write)
{
    uint32_t la = *dfar;
    if (la_reserved(la)) return GMMU_ABT_CONTINUE;
    if (ptc_hit(la, is_write, dfar)) return GMMU_ABT_CONTINUE;   /* a page that only passes through (the chipset, the CIAs) */
    uint32_t fs = (dfsr & 0xFu) | ((dfsr >> 6) & 0x10u);

    if (fs == 0x05u || fs == 0x07u || fs == 0x01u) {
        uint32_t *e = l2_slot(la);
        if (e && (*e & 2u)) {
            /* this page is in: an access that crosses into the next one (DFAR names its start) */
            uint32_t nx = (la & 0xFFFFF000u) + 0x1000u;
            uint32_t *e2 = l2_slot(nx);
            if (!la_reserved(nx) && !(e2 && (*e2 & 2u))) {
                uint32_t d2 = nx;
                int r = gmmu_fill(nx, is_write, &d2);
                if (r == GMMU_ABT_RETRY) return r;
            }
            /* the shadow already holds a page here: the fault is about the PHYSICAL side */
        } else if (gmmu_l1[la >> 20] == 0u || (gmmu_l1[la >> 20] & 3u) == 1u) {
            return gmmu_fill(la, is_write, dfar);
        }
        gwalk_t w;
        if (gmmu_walk(la, 0, gmmu_walk_super, &w)) { *dfar = w.pa; ptc_put(la, w.pa, w.wp, w.m); }
        return GMMU_ABT_CONTINUE;
    }
    if ((fs == 0x0Du || fs == 0x0Fu) && is_write) {
        gwalk_t w;
        if (!gmmu_walk(la, 1, gmmu_walk_super, &w)) {
            refuse(REFUSE_PF, la, 0);
            *dfar = GMMU_OPENBUS_VA | (la & 0xFFFu);
            return GMMU_ABT_CONTINUE;
        }
        uint32_t desc; int bro;
        if (fill_in_window(w.pa)) gmmu_resv_alias = 1;
        if (!phys_desc(w.pa, 0, &desc, &bro) || bro) {   /* ROM, the chip window */
            *dfar = w.pa;
            if (!w.wp) ptc_put(la, w.pa, 0u, 1u);           /* this walk was a write: M is set */
            return GMMU_ABT_CONTINUE;
        }
        if (w.wp) {
            refuse(REFUSE_WP, la, w.tt);
            *dfar = GMMU_OPENBUS_VA | (la & 0xFFFu);
            return GMMU_ABT_CONTINUE;
        }
        if (w.tt) { *dfar = w.pa; return GMMU_ABT_CONTINUE; }
        if (!install_page(la, desc)) return GMMU_ABT_RETRY;
        if (w.page8k) {
            uint32_t la2 = la ^ 0x1000u, pa2 = w.pa ^ 0x1000u, d2;
            uint32_t *e2 = l2_slot(la2);
            if ((la2 >> 20) == (la >> 20) && e2 && (*e2 & 2u) && phys_desc(pa2, 0, &d2, &bro) && !bro)
                (void)install_page(la2, d2);
        }
        return GMMU_ABT_RETRY;
    }
    /* anything else (an external abort from the seam, a read permission fault): the physical address */
    gwalk_t w;
    if (gmmu_walk(la, 0, gmmu_walk_super, &w)) { *dfar = w.pa; ptc_put(la, w.pa, w.wp, w.m); }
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
    if (la_reserved(la)) return 1;
    gwalk_t w;
    cur_space_now();
    return gmmu_walk(la, 0, gmmu_walk_super, &w);
}
int gmmu_page_same(uint32_t la)
{
    if (!gmmu_split || la_reserved(la)) return 1;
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
        if ((w & 0x0FBE0E50u) == 0x0EB40A40u) return;                   /* VCMP{E} Dd,Dm / Dd,#0 */
        if ((w & 0x0E00u) == 0x0A00u)                                   /* VFP data processing */
            s_fpmod(s, (w & 0x100u) ? (((w >> 18) & 0x10u) | rd) : (rd >> 1), 1u);
        return;
    }
}

#define SCAN_WORD scan_word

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
                    for (uint32_t k = i + 1u; k < t; k++) SCAN_WORD(s, LE32(code[k]), 1);
                    if (s->msp) s->sp_bad = 1;
                }
                i = t; continue;
            }
            if (t <= i && t >= from) {                                  /* a loop inside the instruction */
                s->msp = 0;
                for (uint32_t k = t; k <= i; k++) SCAN_WORD(s, LE32(code[k]), 1);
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
        SCAN_WORD(s, w, 0);
        i++;
    }
    if (i < to) s->sp_bad = 1;
}

static int rebuild(const scan_t *s, uint8_t m, const uint32_t *regs, uint32_t slot, uint32_t ctxval, uint32_t *out)
{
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

static void push_access_frame(struct M68KState *m, uint32_t sr, uint32_t pc68, uint32_t fa, uint32_t size, uint32_t wr, int ifetch,
                              int fc)
{
    uint32_t sup = (sr & SR_S) != 0u;
    if (!sup) {
        m->USP.u32 = m->A[7].u32;
        m->A[7].u32 = (sr & SR_M) ? m->MSP.u32 : m->ISP.u32;
    }
    uint32_t sp = BE32(m->A[7].u32), handler = 0;
    uint32_t tm = ifetch ? (sup ? 6u : 2u) : (fc >= 0) ? ((uint32_t)fc & 7u) : (sup ? 5u : 1u);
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
        return 0;
    }
    uint32_t f = (pc_arm - (uint32_t)(uintptr_t)code) >> 2;
    int ri = rec_at(t, f);
    uint32_t w0 = LE32(code[0]);
    if (w0 == GMMU_XL_CHECK0) w0 = LE32(code[GMMU_XL_CHECK_WORDS]);   /* phase 3: the space check comes first */
    if (w0 == 0xE320F000u) w0 = 0xE92D0000u;            /* the translator's NOP for an empty prologue push */
    if (ri < 0 || (w0 & 0xFFFF0000u) != 0xE92D0000u) {
        return 0; }
    const struct gmmu_frec *R = &t->r[ri];

    scan_t sc;
    scan_range(&sc, code, R->arm_off, f);
    if (sc.sp_bad) {
        return 0; }

    /* ---- the state at the instruction's start ---- */
    struct M68KState *m = (struct M68KState *)(uintptr_t)regs[11];
    int precise = 1;
    uint32_t val[16];
    for (uint32_t r = 0; r < 16u; r++) {
        uint32_t cv = r < 8u ? BE32(m->D[r].u32) : BE32(m->A[r - 8u].u32);
        int ok = rebuild(&sc, R->map[r], regs, r, cv, &val[r]);
        precise &= ok;
    }
    uint32_t sr;
    {
        uint8_t mcc = (R->cc & 1u) ? (uint8_t)(REG_SR | ((R->cc & 2u) ? 0x80u : 0u)) : 0xffu;
        int ok = rebuild(&sc, mcc, regs, SLOT_SR, BE16(m->SR), &sr);
        precise &= ok;
        sr &= 0xFFFFu;
    }
    for (uint32_t k = 0; k < 8u; k++) {
        if (!(R->fpd & (1u << k))) continue;
        if (!(sc.fpmod & (1u << k))) fp_to_ctx(k, &m->FP[k]);
        else if (!(sc.fpst & (1u << k))) { precise = 0; }
    }
    if (R->fpcr != 0xffu && (R->fpcr & 0x80u)) {
        uint32_t a = R->fpcr & 15u;
        if (sc.r[a].kind == RS_ORIG && !sc.r[a].delta) m->FPCR = BE16((uint16_t)regs[a]); else { precise = 0; }
    }
    if (R->fpsr != 0xffu && (R->fpsr & 0x80u)) {
        uint32_t a = R->fpsr & 15u;
        if (sc.r[a].kind == RS_ORIG && !sc.r[a].delta) m->FPSR = BE32(regs[a]); else { precise = 0; }
    }
    if (R->ommx) { precise = 0; }   /* E8-E23 cached in d16-d31: not reachable from here (the NEON bank rule) */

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
    int fc = (!ifetch && (R->flags & GMMU_FREC_MOVES)) ? (int)(is_write ? m->DFC : m->SFC) : -1;
    push_access_frame(m, sr, pc68, fa, size, is_write && !ifetch, ifetch, fc);

    return 1;
}

int gmmu_abort(uint32_t *dfar, uint32_t dfsr, int is_write, uint32_t *regs)
{
    if (!g_gmmu_active) return GMMU_ABT_CONTINUE;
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
    if (la_reserved(base)) return;                     /* (section 0xFFF's firmware pages: never the guest's to drop) */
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
        int ok = g_gmmu_active && gmmu_walk(an, !(op & 0x20u), super, &w);
        m->MMUSR = BE32(mmusr_of(ok, &w));
        return 0;
    }
    if ((op & 0xFFF0u) == 0xF500u) {
        if (!g_gmmu_active) return 0;
        shadow_drop_page(an);
        if (code_in(an)) { jit_flush_all_guest(); return 1; }
        return 0;
    }
    if ((op & 0xFFB8u) == 0xF588u) {           /* PLPAW $F588 / PLPAR $F5C8 (An): the physical address, or a fault */
        int wr = !(op & 0x40u);
        if (!g_gmmu_active) return 0;
        if (gmmu_walk(an, wr, super, &w) && !(wr && w.wp)) {
            m->A[op & 7u].u32 = BE32(w.pa);
            return 0;
        }
        refuse_kind = REFUSE_NONE;
        refuse(gmmu_walk(an, 0, super, &w) ? REFUSE_WP : REFUSE_PF, an, w.tt);
        uint32_t pc = BE32(m->PC) - 2u;        /* the emitter advanced past it: the restart PC is the PLPA */
        push_access_frame(m, BE16(m->SR), pc, an, 4u, (uint32_t)wr, 0, -1);   /* (the TM as before: the SR's) */
        return 1;
    }
    return 0;
}

static inline int memcmp4(const uint32_t *a, const uint32_t *b, uint32_t n)
{
    for (uint32_t k = 0; k < n; k++) if (a[k] != b[k]) return 1;
    return 0;
}

#include "amiga_memmap.h"

/* m68k reset: the 68040 comes out of reset with TC.E clear */
#ifdef EMU68_DSET_MMUOFF
int w28_engage(void);
#ifdef EMU68_ROM_EXEMPT
void w38_reset(void);
#endif
#ifdef DE10NANO
#ifdef EMU68_ROM_EXEMPT
#define W31_RESET_PAD "57"
#else
#define W31_RESET_PAD "58"
#endif
#endif
__attribute__((optimize("Os")))
#endif
void gmmu_reset(struct M68KState *m)
{
#ifdef W31_RESET_PAD
    asm volatile("b 1f\n\t.rept " W31_RESET_PAD "\n\tnop\n\t.endr\n1:");
#endif
    int was = g_gmmu_active;
    gmmu_off();
    gmmu_regs.tc = gmmu_regs.urp = gmmu_regs.srp = 0u;
    gmmu_regs.itt0 = gmmu_regs.itt1 = gmmu_regs.dtt0 = gmmu_regs.dtt1 = 0u;
    if (m) { m->TCR = 0; m->ITT0 = m->ITT1 = m->DTT0 = m->DTT1 = 0; }
    if (was) M68K_InvalidateAllUnits();
#if defined(EMU68_DSET_MMUOFF)
    (void)w28_engage();
#endif
#ifdef EMU68_ROM_EXEMPT
    w38_reset();
#endif
}

int gmmu_w26_flush(uint32_t otc, const uint32_t *ott, uint32_t user_only);
int gmmu_service(struct M68KState *m68k, uint32_t rq)
{
    gmmu_ctx = m68k;
    int dropped = 0;
    if (rq & GMMU_REQ_SPACE) {                     /* a unit of the other space at this PC: translate it for this one */
        M68K_DropUnitAt((uint16_t *)(uintptr_t)BE32(m68k->PC));
        dropped = 1;
        if (!(rq & (GMMU_REQ_CTL | GMMU_REQ_PFLUSH | GMMU_REQ_OP | GMMU_REQ_REFETCH))) return dropped;
    }
    if (rq & GMMU_REQ_REFETCH) {
        M68K_DropUnitAt((uint16_t *)(uintptr_t)BE32(m68k->PC));
        dropped = 1;
        if (!(rq & (GMMU_REQ_CTL | GMMU_REQ_PFLUSH | GMMU_REQ_OP))) return dropped;
    }
    if (rq & GMMU_REQ_OP) {
        if (gmmu_op(m68k, rq >> 16)) dropped = 1;
        if (!(rq & (GMMU_REQ_CTL | GMMU_REQ_PFLUSH))) return dropped;
    }
    if (!g_gmmu_lever) {
        asm volatile("b 1f\n\t.rept 12\n\tnop\n\t.endr\n1:");     /* (keeps the next functions in place) */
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
    gmmu_regs.tc = tc;
    gmmu_regs.urp = BE32(m68k->URP);   gmmu_regs.srp = BE32(m68k->SRP);
    gmmu_regs.itt0 = BE32(m68k->ITT0); gmmu_regs.itt1 = BE32(m68k->ITT1);
    gmmu_regs.dtt0 = BE32(m68k->DTT0); gmmu_regs.dtt1 = BE32(m68k->DTT1);

    uint32_t split = gmmu_regs.urp != gmmu_regs.srp;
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
            return gmmu_w26_flush(otc, ott, 1u);
        } else if (changed || (rq & GMMU_REQ_PFLUSH)) {
            return gmmu_w26_flush(otc, ott, 0u);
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

#ifdef DE10NANO
#define PALIAS_TEXT __attribute__((noinline, noclone, section(".palias_textend")))
#else
#define PALIAS_TEXT __attribute__((noinline, noclone))
#endif
static PALIAS_TEXT uint32_t palias_entry(uint32_t gp, uint32_t top)
{
    uint32_t s = gp >> 20, b = mmu_table[s];
    if (is_section(b)) return sec_ro(b) ? 0u : sec_plain(b, s);
    if ((b & 3u) == 1u) {                  /* a coarse table: every page of the range present and writable */
        const volatile uint32_t *l2 = (const volatile uint32_t *)(uintptr_t)((b & 0xFFFFFC00u) - gmmu_l2_delta);
        for (uint32_t a = gp & ~0xFFFu; a < top; a += 0x1000u) {
            uint32_t d = l2[(a >> 12) & 0xFFu];
            if (!(d & 2u) || ((d >> 9) & 1u) || ((d >> 4) & 3u) != 3u) return 0u;
        }
        return b;
    }
    return 0u;
}
static PALIAS_TEXT void palias_put(uint32_t sec, uint32_t e)
{
    uint32_t f = e ? e : fwv_entry(mmu_table[sec]);
    if (!e) e = mmu_table[sec];
    gmmu_l1s[0][sec] = e; desc_sync(&gmmu_l1s[0][sec], 4u);
    gmmu_l1s[1][sec] = e; desc_sync(&gmmu_l1s[1][sec], 4u);
#ifdef DE10NANO
    { uint32_t *fv = gmmu_l1s[0] + 8192; fv[sec] = f; desc_sync(&fv[sec], 4u); }
#else
    (void)f;
#endif
    tlb_va(sec << 20);
}
/* map [gp, gp + len) at sec (and sec + 1 when nsec is 2 and it straddles); the VA of gp, or 0 */
static PALIAS_TEXT uintptr_t palias_map(uint32_t sec, uint32_t nsec, uint32_t gp, uint32_t len)
{
    uint32_t last = gp + len - 1u, n;
    if (!len || last < gp || (n = (last >> 20) - (gp >> 20)) >= nsec) return 0;
    for (uint32_t k = 0; k <= n; k++) {
        uint32_t lo = k ? ((gp >> 20) + k) << 20 : gp;
        uint32_t hi = (k == n) ? last + 1u : (((gp >> 20) + k + 1u) << 20);
        uint32_t e = palias_entry(lo, hi);
        if (!e) return 0;
        palias_put(sec + k, e);
    }
    return (uintptr_t)((sec << 20) | (gp & 0x000FFFFFu));
}
PALIAS_TEXT volatile uint32_t *gmmu_phys_map(uint32_t gp, uint32_t len)
{
    if (!g_gmmu_active) return (volatile uint32_t *)(uintptr_t)gp;
    uintptr_t va = palias_map(GMMU_PALIAS_SEC, 2u, gp, len);
    return (volatile uint32_t *)va;
}
PALIAS_TEXT int gmmu_phys_maint(uint32_t gp, uint32_t len, int inval_only)
{
    if (!g_gmmu_active) {
        if (inval_only) ARM_DINVAL_GUEST(gp, len); else ARM_FLUSH_GUEST(gp, len);
        return 1;
    }
    int ok = 1;
    while (len) {
        uint32_t n = 0x00100000u - (gp & 0x000FFFFFu);
        if (n > len) n = len;
        uintptr_t va = palias_map(GMMU_PMAINT_SEC, 1u, gp, n);
        if (va) { if (inval_only) arm_dcache_invalidate(va, n); else arm_flush_cache(va, n); }
        else { ok = 0; }
        gp += n; len -= n;
    }
    return ok;
}
/* the boot table's entries back wherever an alias is (no state of its own: the shadow's entry says it) */
PALIAS_TEXT void gmmu_phys_unmap(void)
{
    if (!g_gmmu_active || !gmmu_l1s[0]) return;   /* (MMU off: the tables were rebuilt from the boot table, or freed) */
    for (uint32_t sec = GMMU_PALIAS_SEC; sec <= GMMU_PMAINT_SEC; sec++)
        if (gmmu_l1s[0][sec] != mmu_table[sec]) palias_put(sec, 0u);
}

#define W26_LATE __attribute__((section(".w26_late_text"), noinline, noclone, optimize("Os")))
void w26_map(uint32_t *m, int super);
int  w26_exempt(const struct M68KTranslationUnit *u, const uint32_t *ms, const uint32_t *mu);
void w26_jit_flush(void);
void w26_wipe_sp(uint32_t sp);
int  gmmu_w26_flush(uint32_t otc, const uint32_t *ott, uint32_t user_only);
void w28_mark_all(void);
uint32_t w28_pflush(const uint32_t *ms, const uint32_t *mu, uint32_t *pex);
extern struct List LRU;
extern struct M68KState *__m68k_state;
static inline __attribute__((always_inline)) uint32_t w26_insn(uint32_t w)   /* an emitted ARM word as the CPU decodes it */
{
#ifdef __ARMEB__
    return __builtin_bswap32(w);          /* BE8: instructions are little-endian in memory */
#else
    return w;
#endif
}
W26_LATE void w26_map(uint32_t *m, int super)
{
    for (uint32_t k = 0; k < 8u; k++) m[k] = 0u;
    for (uint32_t k = 0; k < 2u; k++) {
        uint32_t tt = k ? gmmu_regs.dtt1 : gmmu_regs.dtt0, sf = (tt >> 13) & 3u;
        if (!(tt & 0x8000u) || (sf == 0u && super) || (sf == 1u && !super)) continue;
        uint32_t msk = (tt >> 16) & 0xFFu, base = (tt >> 24) & ~msk, sub = 0u;
        do { uint32_t g = base | sub; m[g >> 5] |= 1u << (g & 31u); sub = (sub - msk) & msk; } while (sub);
    }
}
W26_LATE int w26_exempt(const struct M68KTranslationUnit *u, const uint32_t *ms, const uint32_t *mu)
{
    uint32_t lo = (uint32_t)(uintptr_t)u->mt_M68kLow, hi = (uint32_t)(uintptr_t)u->mt_M68kHigh;
#ifdef EMU68_CPURAM_LOW
#endif
    if (hi <= lo) return 0;
    uint32_t g = lo >> 24, ge = (hi - 1u) >> 24;
    int cs = 1, cu = 1;                                  /* every granule of [lo, hi) covered, per privilege */
    for (;; g++) {
        uint32_t bit = 1u << (g & 31u);
        if (!(ms[g >> 5] & bit)) cs = 0;
        if (!(mu[g >> 5] & bit)) cu = 0;
        if (g == ge) break;
    }
    if (cs && cu) return 1;
    if (!cs && !cu) return 0;
    const uint32_t *c = u->mt_ARMCode;
    if (w26_insn(c[0]) != GMMU_XL_CHECK0 || (w26_insn(c[2]) >> 28) != 0u) return 0;
    return w26_insn(c[1]) == (0xE35C0000u | (cs ? GMMU_ASID_S : GMMU_ASID_U));
}
W26_LATE void w26_jit_flush(void)
{
    if (!jit_soft_flush_active() || !__m68k_state) { w28_mark_all(); return; }
    uint32_t thr = BE32(__m68k_state->JIT_SOFTFLUSH_THRESH), live = __m68k_state->JIT_UNIT_COUNT;
    if (thr == 0u) thr = EMU68_WEAK_CFLUSH_LIMIT;
    if (live >= thr) { w28_mark_all(); return; }
    uint32_t ex = 0, ms[8], mu[8];
    w26_map(ms, 1); w26_map(mu, 0);
    uint32_t n = w28_pflush(ms, mu, &ex);
    (void)ex;
}
/* one space emptied, as shadow_wipe_sp leaves it, storing and cleaning only what differs */
W26_LATE void w26_wipe_sp(uint32_t sp)
{
    uint32_t *l1 = gmmu_l1s[sp];
    uint32_t *of = (uint32_t *)(void *)gmmu_l2of_tab[sp];
    const int alias = gmmu_alias_of != 0xFFFFFFFFu;
    ptc_flush();
    for (uint32_t s = 0; s < 0xF00u; s += 8u) {         /* (0xF00-0xFFE are always the boot table's: a change there wipes with shadow_wipe) */
        uint32_t *e = &l1[s];
        uint32_t rv = (gmmu_resv[s >> 5] >> (s & 31u)) & 0xFFu, d = 0;
        if (s + 8u <= GMMU_FW_FLOOR_SEC && !rv) {       /* guest sections: 0 */
            if (!(e[0] | e[1] | e[2] | e[3] | e[4] | e[5] | e[6] | e[7])) continue;
            for (uint32_t k = 0; k < 8u; k++) e[k] = 0u;
            d = 1;
        } else {
            for (uint32_t k = 0; k < 8u; k++) {
                uint32_t t = s + k;
                uint32_t want = (t - GMMU_FW_FLOOR_SEC < (GMMU_HOLE_NSEC ? 0x100u : 0x300u) || ((rv >> k) & 1u)) ? mmu_table[t] : 0u;   /* (t < 0xF00: gmmu_fw_sec) */
                if (t == GMMU_ALIAS_SEC && alias) want = gmmu_l1s[sp ^ 1u][GMMU_ALIAS_SEC];
                if (e[k] != want) { e[k] = want; d = 1; }
            }
        }
        if (d) { arm_flush_cache((uintptr_t)e, 32u); }
    }
    for (uint32_t k = 0; k < 4096u / 2u; k++) if (of[k]) of[k] = 0u;
    top_wipe(sp);
    asm volatile("dsb" ::: "memory");
    if (g_gmmu_active) tlb_all();
}
#ifdef GMMU_ROOM
GMMU_ROOM(gmmu_room_flush, 3, section(".w26_late_text"))
#endif
W26_LATE int gmmu_w26_flush(uint32_t otc, const uint32_t *ott, uint32_t user_only)
{
    int same = gmmu_regs.tc == otc && gmmu_regs.itt0 == ott[0] && gmmu_regs.itt1 == ott[1]
            && gmmu_regs.dtt0 == ott[2] && gmmu_regs.dtt1 == ott[3];
    if (user_only) {
        w26_wipe_sp(1u);
    } else {
        gmmu_alias_of = 0xFFFFFFFFu;
        gmmu_resv_alias = 0;
        if (!same && gmmu_fwv) {                     /* (a TT / TC change: the firmware view copied, as shadow_wipe does) */
            for (uint32_t s = 0; s < 4096u; s++) gmmu_fwv[s] = fwv_entry(mmu_table[s]);
            desc_sync(gmmu_fwv, 16384u);
        }
        w26_wipe_sp(0u);
        if (gmmu_split) w26_wipe_sp(1u);
        gmmu_pool_next = 0;
    }
    /* the JIT's units are keyed by logical PC: a new mapping may put other code behind the same address */
    if (same) w26_jit_flush();
    else w28_mark_all();
    return 1;
}

#define W28_HOT  __attribute__((section(".w28_late_text"), noinline, noclone, optimize("Os")))
#define W28_COLD __attribute__((section(".w28_cold_text"), noinline, noclone, optimize("Os")))
#define W28_HOTL W28_HOT
#define W28_WALK W28_HOTL   /* (the PFLUSHA's fallback walk) */
#define W31_HOTL W28_HOT
#define W31_R2C W28_HOT
#define W31_R2F W28_HOT
#ifdef EMU68_ROM_EXEMPT
#if   defined(EMU68_CPURAM_LOW)
#define W38_HOT  W28_COLD
#define W38_COLD W28_COLD
#else
#define W38_HOT  W28_HOT
#define W38_COLD W28_COLD
#endif
void w38_mark(uint32_t cf);
void w38_cflush(void);
uint32_t w38_guard(void);
int  w38_rom(const struct M68KTranslationUnit *u, uint32_t g);
#endif
#define W28_CAP  8192u
#ifdef EMU68_DSET_MMUOFF
enum { W28_V = 0, W28_X = 1, W28_C = 2, W28_T = 3, W28_F = 4, W28_NSITE = 5 };
#else
enum { W28_V = 0, W28_X = 1, W28_C = 2, W28_NSITE = 3 };
#endif
struct w28 {
    struct M68KTranslationUnit **d;   /* D: W28_CAP entries from the firmware heap at the first engage */
    uint32_t n, cap;
    uint32_t ok;                      /* 1: D is complete (the invariant above) as of generation gen */
    uint32_t ovf;                     /* D overflowed since it was made complete */
    uint32_t gen;                     /* g_a1_gen when D was made complete */
    uint32_t on;                      /* the call sites are patched */
    uint32_t skip;                    /* the overflow back-off: walks left that do not refill D */
    uint32_t *site[W28_NSITE];        /* the patched words (W28_C may be 0: the CPUSHA site is optional) */
    uint32_t orig[W28_NSITE], put[W28_NSITE];
#ifdef EMU68_ROM_EXEMPT
    uint32_t rx;
#endif
};
struct w28 g_w28 __attribute__((section(".w28_late_data"))) = { .cap = W28_CAP };
extern volatile uint32_t g_a1_gen;
void *invalidate_instruction_cache(uintptr_t target_addr, uint16_t *pc, uint32_t *arm_pc);
struct M68KTranslationUnit *w28_verify(struct M68KTranslationUnit *u);
void *w28_xl_store(void *dst, void *unit);
void w28_flush_all(void);
int  w28_engage(void);
void w28_off(void);
#ifdef EMU68_DSET_MMUOFF
void *w31_alloc(void *h, uintptr_t size, uintptr_t align);
void w31_free(void *h, void *p);
struct w28;
void w31_engage_free(struct w28 *s);
void a1_tlsf_free(void *handle, void *ptr);
#define W31_A1FREE a1_tlsf_free
#endif
uint32_t *w28_find(uint32_t *fn, uint32_t words, uint32_t target);
void w28_put(uint32_t *a, uint32_t w);
void w28_walk_all(void);
uint32_t w28_pwalk(const uint32_t *ms, const uint32_t *mu, uint32_t *pex);
#ifdef EMU68_DSET_MMUOFF
#define W31_SLOT(u) (((uint32_t *)(uintptr_t)(u))[22])
_Static_assert(__builtin_offsetof(struct M68KTranslationUnit, mt_CRC32Full) + 4u + 8u == 22u * 4u, "the slot word after the unit's {tag, count}");
_Static_assert(__builtin_offsetof(struct M68KTranslationUnit, mt_ARMCode) == 96u, "the slot word in the header's padding");
void w31_push(struct M68KTranslationUnit *u);
#define w28_push(s, u) w31_push(u)
#else
static inline __attribute__((always_inline)) void w28_push(struct w28 *s, struct M68KTranslationUnit *u)
{
    if (!s->ok) return;
    if (s->n < s->cap) { s->d[s->n++] = u; return; }
    s->ok = 0; s->ovf = 1;
}
#endif
/* D usable for this flush?  (else the caller walks) */
static inline __attribute__((always_inline)) int w28_ready(struct w28 *s)
{
#ifdef EMU68_ROM_EXEMPT
    if (s->rx) { return 0; }
#endif
    if (s->ok && (s->gen == g_a1_gen)) return 1;
    return 0;
}
#ifdef EMU68_ROM_EXEMPT
static inline __attribute__((always_inline)) int w38_ready(struct w28 *s)
{
    if (s->ok && (s->gen == g_a1_gen)) return 1;
    return 0;
}
#endif
static inline __attribute__((always_inline)) void w28_reset(struct w28 *s)
{
    s->n = 0; s->ovf = 0; s->gen = g_a1_gen;
#ifdef EMU68_ROM_EXEMPT
    s->rx = 0;
#endif
    s->ok = (uint32_t)w28_engage();
}

W28_HOTL void *w28_xl_store(void *dst, void *unit)
{
    void *r = gmmu_xl_store(dst, unit);
    w28_push(&g_w28, (struct M68KTranslationUnit *)unit);
    return r;
}
/* (2) + (3): M68K_GetTranslationUnit's `bl jit_soft_verify` (a marked unit met by the lookup) */
W28_HOTL struct M68KTranslationUnit *w28_verify(struct M68KTranslationUnit *u)
{
    struct M68KTranslationUnit *r = jit_soft_verify(u);
#ifdef EMU68_DSET_MMUOFF
#else
    if (!g_gmmu_active) { w28_off(); return r; }
#endif
    if (r) {
        if (r == u) { w28_push(&g_w28, r); }   /* the CRC matched: unmarked */
        else        { w28_push(&g_w28, r); }
    }
    return r;
}
#ifdef EMU68_ROM_EXEMPT
W38_HOT void w38_mark(uint32_t cf)
#else
W28_HOT void w28_mark_all(void)
#endif
{
    struct w28 *s = &g_w28;
    if (jit_soft_flush_active() && __m68k_state) {
        uint32_t thr = BE32(__m68k_state->JIT_SOFTFLUSH_THRESH), live = __m68k_state->JIT_UNIT_COUNT;
        if (thr == 0u) thr = EMU68_WEAK_CFLUSH_LIMIT;
#ifdef EMU68_ROM_EXEMPT
        const uint32_t g = cf ? w38_guard() : 0u;        /* (no precondition: no exemption, D must be complete) */
        if (live < thr && (g ? w38_ready(s) : w28_ready(s))) {
            uint32_t k = 0, m = s->n, x = 0, j = 0;
            for (uint32_t i = 0; i < m; i++) {
                struct M68KTranslationUnit *u = s->d[i];
                if (jit_unit_marked(u)) continue;
                if (g && w38_rom(u, g)) {                    /* exempt: not marked */
                    x++;
                    if (g_gmmu_active) { W31_SLOT(u) = j; s->d[j++] = u; }   /* MMU on: kept in D */
                    continue;                                /* MMU off: out of D */
                }
                jit_unit_mark(u); k++;
            }
            s->n = j;
            if (x && !j) s->rx = 1u;
#else
        if (live < thr && w28_ready(s)) {
            uint32_t k = 0, m = s->n;
            for (uint32_t i = 0; i < m; i++) {
                struct M68KTranslationUnit *u = s->d[i];
                if (!jit_unit_marked(u)) { jit_unit_mark(u); k++; }
            }
            s->n = 0;
#endif
            return;
        }
    }
    w28_walk_all();
}
#ifdef EMU68_ROM_EXEMPT
W28_HOT void w28_mark_all(void) { w38_mark(0u); }
W38_HOT void w38_cflush(void) { w38_mark(1u); }
#endif
/* CPUSHA / CINVA "All": invalidate_instruction_cache's `bl jit_flush_all_guest` */
W28_HOTL void w28_flush_all(void)
{
#ifdef EMU68_DSET_MMUOFF
#else
    if (!g_gmmu_active) { w28_off(); jit_flush_all_guest(); return; }
#endif
#ifdef EMU68_ROM_EXEMPT
    w38_cflush();
#else
    w28_mark_all();
#endif
}
#ifdef EMU68_DSET_MMUOFF
W31_HOTL void *w31_alloc(void *h, uintptr_t size, uintptr_t align)
{
    void *u = tlsf_malloc_aligned(h, size, align);
    if (u && !gmmu_xl_size()) { w28_push(&g_w28, (struct M68KTranslationUnit *)u); }
    return u;
}
W31_R2C void w31_push(struct M68KTranslationUnit *u)
{
    struct w28 *s = &g_w28;
    if (!s->ok) return;
    uint32_t w = W31_SLOT(u), n = s->n;
    if (w < n && (s->d[w] == u)) return;
    if (n < s->cap) { W31_SLOT(u) = n; s->d[n] = u; s->n = n + 1u; return; }
    s->ok = 0; s->ovf = 1;
}
W31_R2F void w31_free(void *h, void *p)
{
    struct w28 *s = &g_w28;
    if (s->ok) {
        struct M68KTranslationUnit *u = p, *l;
        uint32_t w = W31_SLOT(u), n = s->n;
        if (w < n && s->d[w] == u) {
            l = s->d[--n];
            s->d[w] = l;
            W31_SLOT(l) = w;
            s->n = n;
        }
        if (s->gen + 1u == g_a1_gen) { s->gen = g_a1_gen; }
    }
    tlsf_free(h, p);
}
W31_R2C void w31_engage_free(struct w28 *s)
{
    uint32_t *a = w28_find((uint32_t *)(uintptr_t)&W31_A1FREE, 8u, (uint32_t)(uintptr_t)&tlsf_free);
    s->site[W28_F] = a;
    if (!a) return;
    uint32_t w = w26_insn(*a);
    s->orig[W28_F] = w;
    s->put[W28_F] = (w & 0xFF000000u) | ((((uint32_t)(uintptr_t)&w31_free - ((uint32_t)(uintptr_t)a + 8u)) >> 2) & 0x00FFFFFFu);
    w28_put(a, s->put[W28_F]);
}
#endif
W28_HOT uint32_t w28_pflush(const uint32_t *ms, const uint32_t *mu, uint32_t *pex)
{
    struct w28 *s = &g_w28;
    uint32_t n = 0, ex = 0;
    if (w28_ready(s)) {
        uint32_t j = 0, m = s->n;
        for (uint32_t i = 0; i < m; i++) {
            struct M68KTranslationUnit *u = s->d[i];
            if (jit_unit_marked(u)) continue;            /* (marked since: by a line/page flush -- out of D) */
            if (w26_exempt(u, ms, mu)) {
#ifdef EMU68_DSET_MMUOFF
                W31_SLOT(u) = j;
#endif
                s->d[j++] = u; ex++; continue;
            }
            jit_unit_mark(u);
            n++;
        }
        s->n = j;
        *pex = ex;
        return n;
    }
    return w28_pwalk(ms, mu, pex);
}

#if defined(EMU68_DSET_MMUOFF)
void jit_flush_all_walk(void);
#endif
W28_COLD void w28_walk_all(void)
{
#if defined(EMU68_DSET_MMUOFF)
    jit_flush_all_walk();
#else
    jit_flush_all_guest();
#endif
    w28_reset(&g_w28);
}
W28_WALK uint32_t w28_pwalk(const uint32_t *ms, const uint32_t *mu, uint32_t *pex)
{
    struct w28 *s = &g_w28;
    uint32_t n = 0, ex = 0;
    struct Node *nd;
    w28_reset(s);
    if (s->skip) { s->skip--; s->ok = 0; }           /* back-off: the last refill overflowed -- no pushes, D stays incomplete */
    ForeachNode(&LRU, nd) {
        struct M68KTranslationUnit *u =
            (struct M68KTranslationUnit *)((intptr_t)nd - __builtin_offsetof(struct M68KTranslationUnit, mt_LRUNode));
        if (jit_unit_marked(u)) continue;                 /* (a parked version, or marked by a CPUSHA since) */
#ifdef EMU68_DSET_MMUOFF
        if (w26_exempt(u, ms, mu)) { ex++; if (s->ok) w28_push(s, u); continue; }
#else
        if (w26_exempt(u, ms, mu)) { ex++; w28_push(s, u); continue; }
#endif
        jit_unit_mark(u);
        n++;
    }
    if (s->ovf) s->skip = 31u;                        /* more exempt units than D holds: the next 31 walks do not try */
    *pex = ex;
    return n;
}
/* the one B / BL to `target` in fn's first `words` words (0: none, or more than one) */
W28_COLD uint32_t *w28_find(uint32_t *fn, uint32_t words, uint32_t target)
{
    uint32_t *hit = 0, k = 0;
    for (uint32_t i = 0; i < words; i++) {
        uint32_t w = w26_insn(fn[i]);
        if ((w & 0x0E000000u) != 0x0A000000u || (w >> 28) == 0xFu) continue;
        if ((uint32_t)(uintptr_t)&fn[i] + 8u + (uint32_t)((int32_t)(w << 8) >> 6) == target) { hit = &fn[i]; k++; }
    }
    return k == 1u ? hit : 0;
}
W28_COLD void w28_put(uint32_t *a, uint32_t w)
{
    *(volatile uint32_t *)a = w26_insn(w);
    arm_flush_cache((uintptr_t)a, 4u);               /* the word to the point the I-side fetches from */
    arm_icache_invalidate((uintptr_t)a, 4u);         /* ICIMVAU + BPIALL + DSB + ISB */
}
/* 1: D can be used (the sites patched); 0: it never is (no heap, or a site not found exactly once) */
W28_COLD int w28_engage(void)
{
    struct w28 *s = &g_w28;
    if (s->on) return 1;
    if (!s->d) s->d = (struct M68KTranslationUnit **)tlsf_malloc(tlsf, W28_CAP * sizeof(void *));
    uint32_t *gtu = (uint32_t *)(uintptr_t)&M68K_GetTranslationUnit;
    s->site[W28_V] = w28_find(gtu, 0x800u / 4u, (uint32_t)(uintptr_t)&jit_soft_verify);
    s->site[W28_X] = w28_find(gtu, 0x800u / 4u, (uint32_t)(uintptr_t)&gmmu_xl_store);
    s->site[W28_C] = w28_find((uint32_t *)(uintptr_t)&invalidate_instruction_cache, 0x600u / 4u, (uint32_t)(uintptr_t)&jit_flush_all_guest);
#ifdef EMU68_DSET_MMUOFF
    s->site[W28_T] = w28_find(gtu, 0x800u / 4u, (uint32_t)(uintptr_t)&tlsf_malloc_aligned);
    if (!s->d || !s->site[W28_V] || !s->site[W28_X] || !s->site[W28_T]) { return 0; }
#else
    if (!s->d || !s->site[W28_V] || !s->site[W28_X]) { return 0; }
#endif
#ifdef EMU68_DSET_MMUOFF
    for (uint32_t k = 0; k < W28_F; k++) {
#else
    for (uint32_t k = 0; k < W28_NSITE; k++) {     /* (no table of targets: it would be .rodata, in the tail) */
#endif
        uint32_t *a = s->site[k];
        if (!a) continue;
        uint32_t to = k == W28_V ? (uint32_t)(uintptr_t)&w28_verify
                    : k == W28_X ? (uint32_t)(uintptr_t)&w28_xl_store
#ifdef EMU68_DSET_MMUOFF
                    : k == W28_T ? (uint32_t)(uintptr_t)&w31_alloc
#endif
                    : (uint32_t)(uintptr_t)&w28_flush_all;
        uint32_t w = w26_insn(*a);
        s->orig[k] = w;
        s->put[k] = (w & 0xFF000000u) | (((to - ((uint32_t)(uintptr_t)a + 8u)) >> 2) & 0x00FFFFFFu);
        w28_put(a, s->put[k]);
    }
#ifdef EMU68_DSET_MMUOFF
    w31_engage_free(s);
#endif
    s->on = 1;
    return 1;
}
#if !defined(EMU68_DSET_MMUOFF)
/* the guest's MMU went off: the original words back, D unused */
W28_COLD void w28_off(void)
{
    struct w28 *s = &g_w28;
    if (s->on) {
        for (uint32_t k = 0; k < W28_NSITE; k++)
            if (s->site[k] && w26_insn(*s->site[k]) == s->put[k]) w28_put(s->site[k], s->orig[k]);
        s->on = 0;
#ifndef EMU68_DSET_MMUOFF
#endif
    }
    s->ok = 0; s->ovf = 0; s->n = 0;
}
#endif

#ifdef EMU68_ROM_EXEMPT
#define W38_ROM_LO    0x00F80000u     /* the Kickstart ROM, m68k */
#define W38_ROM_SZ    0x00080000u
#define W38_ALIAS_SEC 0x3F7u          /* the DE10's identity section of ROM_DDR_BASE (the Kickstart's alias); 0x3F6 the ext ROM's */
/* no write at any privilege: AP[2] set, AP[1:0] not 00 (AP[2:0] 101 / 110 / 111) */
static inline __attribute__((always_inline)) int w38_nowr(uint32_t e) { return (e & 0x8000u) && ((e >> 10) & 3u); }
W38_COLD uint32_t w38_guard(void)
{
    uint32_t r = mmu_table[SEC_ROM], a = mmu_table[W38_ALIAS_SEC];
    if (!is_section(r)) return 0;
    if ((!w38_nowr(r) || ((a & 3u) && !(is_section(a) && w38_nowr(a))))) return 0;
    return sec_pa(r, W38_ROM_LO) | 1u;
}
static inline __attribute__((always_inline)) uint32_t w38_shadow_pa(uint32_t sp, uint32_t la)
{
    uint32_t e = gmmu_l1s[sp][la >> 20];
    if ((e & 3u) == 2u) return (e & (1u << 18)) ? 1u : ((e & 0xFFF00000u) | (la & 0x000FFFFFu));
    if ((e & 3u) != 1u) return 1u;
    uint32_t i = gmmu_l2of_tab[sp][la >> 20];
    if (!i) return 1u;                                /* a boot-table coarse section (reserved): not a guest mapping */
    uint32_t d = gmmu_l2[i - 1u][(la >> 12) & 0xFFu];
    return (d & 2u) ? ((d & 0xFFFFF000u) | (la & 0xFFFu)) : 1u;
}
/* 1: u is a Kickstart ROM unit (above); g = w38_guard()'s answer */
W38_COLD int w38_rom(const struct M68KTranslationUnit *u, uint32_t g)
{
    uint32_t lo = (uint32_t)(uintptr_t)u->mt_M68kLow, hi = (uint32_t)(uintptr_t)u->mt_M68kHigh;
    if (lo - W38_ROM_LO >= W38_ROM_SZ || hi <= lo) return 0;
    if (hi - 1u - W38_ROM_LO >= W38_ROM_SZ) return 0;
    if (!g_gmmu_active) return 1;
    const uint32_t rpa = g & ~1u, nsp = gmmu_split ? 2u : 1u;
    for (uint32_t sp = 0; sp < nsp; sp++)
        for (uint32_t a = lo & ~0xFFFu; a < hi; a += 0x1000u) {
            if (w38_shadow_pa(sp, a) - rpa >= W38_ROM_SZ) {             /* (a page off the ROM, or not in the shadow) */
                return 0;
            }
        }
    return 1;
}
W38_COLD void w38_seal(uint32_t s)
{
    uint32_t e = mmu_table[s];
    if (!is_section(e) || w38_nowr(e)) return;
    mmu_table[s] = e | 0x8000u;
    arm_flush_cache((uintptr_t)&mmu_table[s], 4u);
    asm volatile("dsb; mcr p15,0,%0,c8,c7,0; dsb; isb" :: "r"(0) : "memory");   /* TLBIALL */
}
W38_COLD void w38_reset(void)
{
#ifdef DE10NANO
    w38_seal(W38_ALIAS_SEC - 1u);                    /* 0x3F6: the extended ROM's alias (EXTROM_DDR_BASE) */
    w38_seal(W38_ALIAS_SEC);                         /* 0x3F7: the Kickstart's (ROM_DDR_BASE) */
#endif
    if (!w38_guard()) return;
    uint32_t n = 0;
    struct Node *nd;
    ForeachNode(&LRU, nd) {
        struct M68KTranslationUnit *u =
            (struct M68KTranslationUnit *)((intptr_t)nd - __builtin_offsetof(struct M68KTranslationUnit, mt_LRUNode));
        uint32_t lo = (uint32_t)(uintptr_t)u->mt_M68kLow;
        if (jit_unit_marked(u) || lo - W38_ROM_LO >= W38_ROM_SZ) continue;
        jit_unit_mark(u);
        n++;
    }
    (void)n;
}
#endif /* EMU68_ROM_EXEMPT */

#endif /* EMU68_GUEST_MMU */
