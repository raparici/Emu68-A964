/*
    Copyright © 2026 Ruben Aparicio (@raparici)

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

/* DE25-Nano: the Zorro III board that delivers devicetree.resource. */

#include <stdint.h>
#include "A64.h"
#include "config.h"
#include "support.h"
#include "mmu.h"
#include "boards.h"
#include "version.h"
#include "bigmig_de25.h"
#ifndef BM25_PPC
#define BM25_PPC 0                      /* the PPC */
#endif

__attribute__((aligned(4096)))
#include "devicetree_rom.h"
#if BM25_PPC && defined(BM25_PPC3D) && BM25_PPC3D
#include "de25_ppc3d.h"
#endif

const char *bm25_bootargs(void);                                    /* de25_board.c */
uint32_t    bm25_launch_word(unsigned off);                         /* de25_board.c */
void        bm25_launch_bytes(unsigned off, char *dst, unsigned n); /* de25_board.c */

static uint8_t live[4096] __attribute__((aligned(4096)));
static uint32_t live_seconds;

#define FDT_BEGIN_NODE 1u
#define FDT_END_NODE   2u
#define FDT_PROP       3u
#define FDT_END        9u

static uint8_t fdt[4096] __attribute__((aligned(4096)));
static uint32_t fdt_size;
static uint32_t rom_base;                   /* where AmigaOS put the board; 0 until map() */

static uint32_t *fw;                        /* struct-area cursor  */
static uint8_t *fs, *fs_base;               /* strings-area cursor */

static uint32_t addstr(const char *s)
{
    uint8_t *p = fs_base;
    while (p < fs) {
        const char *a = (const char *)p, *b = s;
        while (*a && *a == *b) { a++; b++; }
        if (*a == *b) return (uint32_t)(p - fs_base);
        while (*p) p++;
        p++;
    }
    uint32_t off = (uint32_t)(fs - fs_base);
    while ((*fs++ = (uint8_t)*s++)) ;
    return off;
}

static void node(const char *name)
{
    *fw++ = FDT_BEGIN_NODE;
    uint8_t *d = (uint8_t *)fw;
    while ((*d++ = (uint8_t)*name++)) ;
    while (((uintptr_t)d) & 3) *d++ = 0;
    fw = (uint32_t *)d;
}

static void prop_bytes(const char *name, const char *val, uint32_t len)
{
    *fw++ = FDT_PROP; *fw++ = len; *fw++ = addstr(name);
    uint8_t *d = (uint8_t *)fw;
    for (uint32_t i = 0; i < len; i++) d[i] = (uint8_t)val[i];
    d += len; while (((uintptr_t)d) & 3) *d++ = 0;
    fw = (uint32_t *)d;
}

static void prop_str(const char *name, const char *val)
{
    uint32_t len = 0; while (val[len]) len++;
    prop_bytes(name, val, len + 1);         /* with the NUL */
}

static void prop_u32(const char *name, uint32_t v)
{
    *fw++ = FDT_PROP; *fw++ = 4; *fw++ = addstr(name); *fw++ = v;
}

/* This core's clock: cycles over 10 ms of the generic timer. 0 if the counter does not run. */
static uint32_t cpu_hz(void)
{
    uint64_t frq, t0, t1, c0, c1;
    __asm__ volatile("mrs %0, CNTFRQ_EL0" : "=r"(frq));
    __asm__ volatile("isb; mrs %0, CNTPCT_EL0; mrs %1, PMCCNTR_EL0" : "=r"(t0), "=r"(c0));
    do {
        __asm__ volatile("isb; mrs %0, CNTPCT_EL0" : "=r"(t1));
    } while (t1 - t0 < frq / 100);
    __asm__ volatile("mrs %0, PMCCNTR_EL0" : "=r"(c1));
    if (!frq || c1 <= c0)
        return 0;
    return (uint32_t)((c1 - c0) * frq / (t1 - t0));
}

static void build_fdt(void)
{
    uint32_t *hdr = (uint32_t *)fdt;
    uint32_t *rsv = (uint32_t *)(fdt + 0x28);
    fw      = (uint32_t *)(fdt + 0x38);
    fs_base = fs = fdt + sizeof(fdt) - 512;  /* strings grow in the tail */

    rsv[0] = rsv[1] = rsv[2] = rsv[3] = 0;  /* one terminator entry */

    node("");
    prop_u32("#address-cells", 1);
    prop_u32("#size-cells", 1);
    prop_str("model", "BigMig (DE25-Nano, Emu68 AArch64)");
    prop_str("compatible", "raparici,bigmig-de25");
      node("chosen");
      {
          const char *args = bm25_bootargs();
          uint32_t len = 0;
          if (args) {
              while (args[len] && len < 255) len++;
              while (len && args[len - 1] == ' ') len--;
          }
          char line[256];
          for (uint32_t i = 0; i < len; i++) line[i] = args[i];
          line[len] = 0;
          prop_bytes("bootargs", line, len + 1);
      }
      *fw++ = FDT_END_NODE;
      node("cpus");
        node("cpu@0");
        prop_str("compatible", "arm,cortex-a76");
        {
            uint32_t hz = cpu_hz();
            if (hz)
                prop_u32("clock-frequency", hz);    /* Emu68Info prints MHz from this */
            kprintf("[DE25] DevTree: cpu clock %u Hz\n", hz);
        }
        *fw++ = FDT_END_NODE;
      *fw++ = FDT_END_NODE;
      node("emu68");
      prop_str("idstring", VERSION_STRING);
      {
          /* Emu68Info reads git-hash as its own key; carve it out of VERSION_STRING ("git:...") */
          static char githash[48];
          const char *v = VERSION_STRING, *g = 0;
          for (; *v; v++) if (v[0] == 'g' && v[1] == 'i' && v[2] == 't' && v[3] == ':') { g = v + 4; break; }
          if (g) {
              unsigned n = 0;
              while (g[n] && g[n] != ' ' && g[n] != ',' && g[n] != ')' && n < sizeof(githash) - 1) { githash[n] = g[n]; n++; }
              githash[n] = 0;
              prop_str("git-hash", githash);
          }
      }
      prop_str("variant", "bigmig");
#if BM25_PPC
      {
          extern uint32_t bm25_ppc_version(const void **val);     /* de25_ppc.c: 0 = not in PPC mode */
          const void *v;
          const uint32_t n = bm25_ppc_version(&v);
          if (n)
              prop_bytes("version", (const char *)v, n);
      }
#endif
#if BM25_PPC && defined(BM25_PPC3D) && BM25_PPC3D
      {
          extern int bm25_ppc_mode(void);
          if (bm25_ppc_mode()) {
              static const uint32_t cell[3] = { BM25_P3D_PORT, BM25_P3D_ABI, BM25_P3D_FEATURES };
              char be[12];
              for (unsigned i = 0; i < 12u; i++)
                  be[i] = (char)(cell[i >> 2] >> (24u - 8u * (i & 3u)));
              prop_bytes("bigmig,ppc3d", be, sizeof(be));
          }
      }
#endif
      {
          char name[BM25_L_HOST_NAME_LEN + 1];
          bm25_launch_bytes(BM25_L_HOST_NAME, name, sizeof(name));
          prop_str("bigmig,board", name[0] ? name : "DE25-Nano");
          prop_u32("bigmig,host-mhz", bm25_launch_word(BM25_L_HOST_MHZ));
          prop_u32("bigmig,live-page", BM25_LIVE_OFF);
      }
      *fw++ = FDT_END_NODE;
    *fw++ = FDT_END_NODE;
    *fw++ = FDT_END;

    /* compact: the strings up against the struct area */
    uint32_t struct_size = (uint32_t)((uint8_t *)fw - (fdt + 0x38));
    uint32_t str_size    = (uint32_t)(fs - fs_base);
    uint8_t *dst = (uint8_t *)fw;
    for (uint32_t i = 0; i < str_size; i++) dst[i] = fs_base[i];

    hdr[0] = 0xd00dfeedu;                     /* magic           */
    hdr[1] = 0x38u + struct_size + str_size;  /* totalsize       */
    hdr[2] = 0x38u;                           /* off_dt_struct   */
    hdr[3] = 0x38u + struct_size;             /* off_dt_strings  */
    hdr[4] = 0x28u;                           /* off_mem_rsvmap  */
    hdr[5] = 17u;                             /* version         */
    hdr[6] = 16u;                             /* last_comp       */
    hdr[7] = 0u;                              /* boot_cpuid      */
    hdr[8] = str_size;                        /* size_dt_strings */
    hdr[9] = struct_size;                     /* size_dt_struct  */
    fdt_size = hdr[1];
}

static void map(struct ExpansionBoard *b)
{
    mmu_map(mmu_virt2phys((uintptr_t)devicetree_bin), b->map_base, sizeof(devicetree_bin),
            MMU_ACCESS | MMU_ISHARE | MMU_ALLOW_EL0 | MMU_READ_ONLY | MMU_ATTR_CACHED, 0);
    mmu_map(mmu_virt2phys((uintptr_t)fdt), b->map_base + sizeof(devicetree_bin), sizeof(fdt),
            MMU_ACCESS | MMU_ISHARE | MMU_ALLOW_EL0 | MMU_READ_ONLY | MMU_ATTR_CACHED, 0);
    _Static_assert(BM25_LIVE_OFF == 4096 + 4096, "the live page follows the ROM and the tree");
    mmu_map(mmu_virt2phys((uintptr_t)live), b->map_base + BM25_LIVE_OFF, sizeof(live),
            MMU_ACCESS | MMU_ISHARE | MMU_ALLOW_EL0 | MMU_READ_ONLY | MMU_ATTR_CACHED, 0);
    rom_base = b->map_base;
    kprintf("[DE25] DevTree: devicetree.resource at $%08x, tree (%u bytes) at $%08x, live page at $%08x\n",
            rom_base, fdt_size, rom_base + (uint32_t)sizeof(devicetree_bin), rom_base + BM25_LIVE_OFF);
}

void bm25_dtree_live_tick(void)
{
    uint32_t *w = (uint32_t *)live;
    live_seconds++;
    w[BM25_LV_TEMP_MC / 4]  = bm25_launch_word(BM25_L_HOST_TEMP_MC);
    w[BM25_LV_HOST_MHZ / 4] = bm25_launch_word(BM25_L_HOST_MHZ);
    w[BM25_LV_UPTIME_S / 4] = live_seconds;
    bm25_launch_bytes(BM25_L_HOST_NAME, (char *)(live + BM25_LV_NAME), BM25_L_HOST_NAME_LEN);
    w[BM25_LV_MAGIC / 4]    = BM25_LIVE_MAGIC;      /* last: a reader that sees the magic sees the rest */
}

static struct ExpansionBoard board = {
    devicetree_bin,             /* served unpatched: Z3, 64 KB                                 */
    sizeof(devicetree_bin),
    0,                          /* map_base, filled in by the autoconfig responder            */
    1,                          /* is_z3                                                      */
    0,                          /* enabled by bm25_dtree_init() when the OSD asked             */
    map
};

/* After bigmigHD's board (link order, de25.cmake). */
static void * __attribute__((used, section(".boards.z3"))) _board = &board;

void bm25_dtree_init(int on)
{
    _Static_assert(sizeof(devicetree_bin) == 4096, "devicetree.resource ROM must be 4 KB");
    if (!on) {
        kprintf("[DE25] DevTree: off (the OSD's Emu68 DevTree row) -- board absent\n");
        return;
    }
    /* the two bytes the layout relies on, checked rather than assumed */
    if (devicetree_bin[0] != 0x90u || devicetree_bin[2] != 0x10u) {
        kprintf("[DE25] DevTree: ROM header unexpected (%02x %02x) -- board absent\n",
                devicetree_bin[0], devicetree_bin[2]);
        return;
    }
    build_fdt();
    board.enabled = 1;
    kprintf("[DE25] DevTree: board on, tree %u bytes\n", fdt_size);
}

void bm25_dtree_reset(void)
{
    if (rom_base) {
        mmu_map(rom_base, rom_base, sizeof(devicetree_bin) + sizeof(fdt) + sizeof(live), 0, 0);
        kprintf("[DE25] reset: DevTree window at $%08x torn down\n", rom_base);
    }
    rom_base = 0;
    board.map_base = 0;
}
