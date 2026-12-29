/*
    Copyright © 2026 Ruben Aparicio (@raparici)

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

/* DE25-Nano: the board layer's entry, boot arguments and Zorro board dispatch. */

#include <stdint.h>
#include <stdarg.h>
#include "A64.h"
#include "config.h"
#include "support.h"
#include "mmu.h"
#include "devicetree.h"
#include "M68k.h"
#include "bigmig_de25.h"
#include "de25_ppcdiag.h"
#ifndef BM25_PPC
#define BM25_PPC 0
#endif

#define DEV_VA                  0xffffffa000000000ULL

uintptr_t bm25_contract_va;     /* 0 until platform_init has mapped it */
uintptr_t bm25_seam_va;         /* 0 = no seam in the DTB: the backend must not touch the bridge */
uint32_t bm25_seam_size;
uintptr_t bm25_share_va;        /* the Share's 8 KB for de25_seam.c's request-page traps; 0 = no Share */
static uintptr_t uart_va;
static int uart_kind;           /* 0 none, 1 PL011 (qemu virt), 2 16550 32-bit stride */

uint16_t *framebuffer = NULL;
uint32_t pitch = 0;
uint32_t fb_width = 0;
uint32_t fb_height = 0;

static inline volatile uint32_t *h_word(uintptr_t base, unsigned off)
{
    return (volatile uint32_t *)(base + BM25_HEALTH_OFF + off);
}

void bm25_health(uint32_t stage)
{
    if (bm25_contract_va)
        *h_word(bm25_contract_va, BM25_H_HEALTH) = stage;
}

uint32_t bm25_launch_word(unsigned off)
{
    if (!bm25_contract_va)
        return 0;
    return *(volatile uint32_t *)(bm25_contract_va + BM25_LAUNCH_OFF + off);
}

void bm25_launch_bytes(unsigned off, char *dst, unsigned n)
{
    for (unsigned i = 0; i < n; i++)
        dst[i] = bm25_contract_va ? *(volatile const char *)(bm25_contract_va + BM25_LAUNCH_OFF + off + i) : 0;
    if (n) dst[n - 1] = 0;
}

void bm25_heartbeat(void)
{
    if (bm25_contract_va)
        (*h_word(bm25_contract_va, BM25_H_HEARTBEAT))++;
}

/* One of the HEALTH counters (BM25_H_SEAM_GIVEUPS ...): bumped, the new value returned. */
uint32_t bm25_count(unsigned off)
{
    if (!bm25_contract_va)
        return 0;
    return ++(*h_word(bm25_contract_va, off));
}

void bm25_health_word(unsigned off, uint32_t v)
{
    if (bm25_contract_va)
        *h_word(bm25_contract_va, off) = v;
}

void bm25_cpu_off(void)
{
    register uint64_t x0 __asm__("x0") = 0x84000002;     /* PSCI 0.2 CPU_OFF (SMC32) */
    __asm__ volatile("smc #0" : "+r"(x0) :: "memory");
}

void bm25_leave(uint32_t stage)
{
    extern void bm25_irq_stop(void);
    extern void bm25_cpu3_stop(void);
    __asm__ volatile("msr daifset, #2" ::: "memory");
    bm25_cpu3_stop();
#if BM25_PPC
    {   /* or the PPC's */
        extern void bm25_ppc_stop(void);
        bm25_ppc_stop();
    }
#endif
    bm25_irq_stop();
    bm25_health(stage);
    bm25_cpu_off();
    while (1) __asm__ volatile("wfe");
}

void bm25_stop_if_requested(void)
{
    if (bm25_launch_word(BM25_L_REQUEST) == BM25_REQ_STOP)
    {
        kprintf("[DE25] STOP requested by the launcher: PSCI CPU_OFF\n");
        bm25_leave(BM25_HS_STOPPED);
    }
}

void bm25_park(uint32_t kind, uint32_t a, uint32_t b, uint32_t c, uint32_t d)
{
    uint64_t elr;
    __asm__ volatile("mrs %0, ELR_EL1" : "=r"(elr));
    if (bm25_contract_va)
    {
        volatile uint32_t *p = h_word(bm25_contract_va, BM25_H_PARK);
        p[1] = kind; p[2] = a; p[3] = b; p[4] = c; p[5] = d;
        p[6] = (uint32_t)elr; p[7] = 0;
        p[0] = BM25_PARK_MAGIC;         /* the magic last: a reader never sees half a beacon */
        bm25_health(BM25_HS_PARKED(kind));
    }
    kprintf("[DE25] PARKED kind %04x a=%08x b=%08x c=%08x d=%08x\n", kind, a, b, c, d);
    while (1)
    {
        bm25_stop_if_requested();
        for (volatile uint32_t i = 0; i < 100000; i++) { }
    }
}

static char early_buf[4096];
static uint32_t early_len;

static uint32_t ring_total;             /* = hdr[2], the writer's own copy                                   */
static char ring_line[256];             /* the bytes not yet published                                       */
static uint32_t ring_n;

static void ring_flush(void)
{
    if (!ring_n || !bm25_contract_va)
        return;
    volatile uint32_t *hdr = (volatile uint32_t *)(bm25_contract_va + BM25_LOG_OFF);
    volatile char *data = (volatile char *)(bm25_contract_va + BM25_LOG_OFF + BM25_LOG_HDR);
    const uint32_t size = BM25_LOG_SIZE - BM25_LOG_HDR;
    uint32_t pos = ring_total % size;
    for (uint32_t i = 0; i < ring_n; i++) {
        data[pos] = ring_line[i];
        if (++pos == size)
            pos = 0;
    }
    ring_total += ring_n;
    ring_n = 0;
    __asm__ volatile("dmb ishst" ::: "memory");     /* the bytes before the index that announces them */
    hdr[2] = ring_total;
}

static void ring_put(char c)
{
    ring_line[ring_n++] = c;
    if (c == '\n' || ring_n == sizeof(ring_line))
        ring_flush();
}

static void uart_put(char c)
{
    if (uart_kind == 1) {
        while (rd32le(uart_va + 0x18) & 0x20) {}        /* PL011 FR.TXFF */
        wr32le(uart_va, (uint8_t)c);
    } else if (uart_kind == 2) {
        while (!(rd32le(uart_va + 0x14) & 0x20)) {}     /* 16550 LSR.THRE, 32-bit stride */
        wr32le(uart_va, (uint8_t)c);
    }
}

static void putByte(void *data, char c)
{
    (void)data;
    if (c == 0)
        return;
    if (bm25_contract_va)
        ring_put(c);
    else if (early_len < sizeof(early_buf))
        early_buf[early_len++] = c;
    if (uart_kind) {
        if (c == '\n')
            uart_put('\r');
        uart_put(c);
    }
}

static volatile uint8_t print_lock;
void vkprintf(const char * restrict format, va_list args)
{
    uint64_t daif;
    __asm__ volatile("mrs %0, DAIF; msr daifset, #6" : "=r"(daif) :: "memory");
    while (__atomic_test_and_set(&print_lock, __ATOMIC_ACQUIRE))
        __asm__ volatile("yield");
    vkprintf_raw(putByte, NULL, format, args);  /* the ring's lines as before v26.0, without its time stamps */
    ring_flush();                       /* a kprintf without its newline is published too */
    __atomic_clear(&print_lock, __ATOMIC_RELEASE);
    __asm__ volatile("msr DAIF, %0" :: "r"(daif) : "memory");
}
void kprintf(const char * restrict format, ...)
{
    va_list v;
    va_start(v, format);
    vkprintf(format, v);
    va_end(v);
}

/* capstone's error paths call printf; Emu68 links -nostdlib and defines none. */
int printf(const char * restrict format, ...)
{
    va_list v;
    va_start(v, format);
    vkprintf(format, v);
    va_end(v);
    return 0;
}

int bm25_bigmig_prop(const char *name, uint32_t *a, uint32_t *b)
{
    of_property_t *p = dt_find_property(dt_find_node("/bigmig"), name);
    if (!p || p->op_length < 8)
        return 0;
    *a = ((uint32_t *)p->op_value)[0];
    *b = ((uint32_t *)p->op_value)[1];
    return 1;
}

int bm25_bigmig_u32(const char *name, uint32_t *v)
{
    of_property_t *p = dt_find_property(dt_find_node("/bigmig"), name);
    if (!p)
        return 0;
    *v = p->op_length >= 4 ? ((uint32_t *)p->op_value)[0] : 0;
    return 1;
}

int bm25_guest_ignore;

const char *bm25_bootargs(void)
{
    of_property_t *p = dt_find_property(dt_find_node("/chosen"), "bootargs");
    return p ? (const char *)p->op_value : NULL;
}

int bm25_bootarg(const char *token)
{
    return find_token(bm25_bootargs(), token) != NULL;
}

static uint32_t bootarg_u32(const char *token, unsigned digits, uint32_t lo, uint32_t hi, uint32_t *v)
{
    const char *t = find_token(bm25_bootargs(), token);
    if (!t)
        return 0;
    const char *c = t + strlen(token);
    uint32_t x = 0;
    for (unsigned i = 0; i < digits && c[i] >= '0' && c[i] <= '9'; i++)
        x = x * 10 + (uint32_t)(c[i] - '0');
    *v = x < lo ? lo : x > hi ? hi : x;
    return 1;
}

static void dt_set_u32(of_node_t *n, const char *name, uint32_t v)
{
    dt_add_property(n, name, &v, 4);        /* prepended: dt_find_property() finds this one first */
}

static void bootargs_bridge(void)
{
    if (!bm25_bootargs())
        return;
    of_node_t *e = dt_find_node("/emu68");
    if (!e) {
        e = dt_make_node("emu68");
        dt_add_node(NULL, e);
    }
    of_node_t *d = dt_find_node("/emu68/defaults");
    if (!d) {
        d = dt_make_node("defaults");
        dt_set_u32(d, "insn-count", EMU68_M68K_INSN_DEPTH);
        dt_set_u32(d, "ccr-scan-depth", EMU68_CCR_SCAN_DEPTH);
        dt_set_u32(d, "branch-inline-distance", EMU68_BRANCH_INLINE_DISTANCE);
        dt_set_u32(d, "chip-slowdown-distance", 0);
        dt_add_node(e, d);
    }
    uint32_t v;
    if (bm25_bootarg("nofpu"))
        dt_add_property(e, "disable-fpu", NULL, 0);
    if (bootarg_u32("ICNT=", 4, 1, 256, &v))
        dt_set_u32(d, "insn-count", v);
    if (bootarg_u32("CCRD=", 4, 0, 31, &v))
        dt_set_u32(d, "ccr-scan-depth", v);
    if (bm25_bootarg("chip_slowdown"))
        dt_add_property(d, "chip-slowdown", NULL, 0);
    if (bootarg_u32("cs_dist=", 4, 1, 8, &v))
        dt_set_u32(d, "chip-slowdown-distance", v - 1);
    if (bm25_bootarg("dbf_slowdown"))
        dt_add_property(d, "dbf-slowdown", NULL, 0);
    if (bm25_bootarg("blitwait"))
        dt_add_property(d, "blitter-wait", NULL, 0);
}

#ifndef BM25_JIT_LEVERS_OFF
#define BM25_JIT_LEVERS_OFF 0x02u
#endif
#define BM25_JIT_LEVERS     (127u | 0x80u)

static uint32_t lever_bits(uint32_t off)
{
    return ((off & 1u) ? BM25_JC2F_NO_CHAIN : 0u) | ((off & 2u) ? BM25_JC2F_NO_BACKEDGE : 0u)
         | ((off & 4u) ? BM25_JC2F_NO_FWDSKIP : 0u) | ((off & 8u) ? BM25_JC2F_NO_NZCV : 0u)
         | ((off & 16u) ? BM25_JC2F_NO_KNOWNJMP : 0u) | ((off & 32u) ? BM25_JC2F_NO_INTFOLD : 0u)
         | ((off & 64u) ? BM25_JC2F_NO_ENBRK : 0u)
         | ((off & 0x80u) ? BM25_JC2F_NO_ITC : 0u);
}

static uint32_t bootarg_hex(const char *token, uint32_t *v)
{
    const char *t = find_token(bm25_bootargs(), token);
    if (!t)
        return 0;
    uint32_t x = 0;
    for (const char *c = t + strlen(token); ; c++) {
        uint32_t d = (*c >= '0' && *c <= '9') ? (uint32_t)(*c - '0') : (*c >= 'a' && *c <= 'f') ? (uint32_t)(*c - 'a' + 10)
                   : (*c >= 'A' && *c <= 'F') ? (uint32_t)(*c - 'A' + 10) : 16u;
        if (d > 15u)
            break;
        x = (x << 4) | d;
    }
    *v = x;
    return 1;
}

static void jit_levers(struct M68KState *ctx)
{
    uint32_t off = BM25_JIT_LEVERS_OFF, v;
    if (bm25_bigmig_u32("jit-levers-off", &v)) off |= v;
    if (bm25_bigmig_u32("jit-levers-on", &v))  off &= ~v;
    if (bootarg_hex("bm25_jit_off=", &v))      off |= v;
    if (bootarg_hex("bm25_jit_on=", &v))       off &= ~v;
    off &= BM25_JIT_LEVERS;
    ctx->JIT_CONTROL2 = (ctx->JIT_CONTROL2 & ~lever_bits(BM25_JIT_LEVERS)) | lever_bits(off);
    kprintf("[DE25] JIT levers: exit chaining %s, back-edges %s, forward skips %s, branch on NZCV %s, known jumps %s, "
            "intena fold %s, enable break %s, indirect cache %s (off mask %x, image default %x)\n",
            (off & 1u) ? "OFF" : "on", (off & 2u) ? "OFF" : "on", (off & 4u) ? "OFF" : "on", (off & 8u) ? "OFF" : "on",
            (off & 16u) ? "OFF" : "on", (off & 32u) ? "OFF" : "on", (off & 64u) ? "OFF" : "on", (off & 0x80u) ? "OFF" : "on", off,
            (uint32_t)BM25_JIT_LEVERS_OFF);
}

void bm25_start_context(struct M68KState *ctx)
{
    if (bm25_bootarg("enable_cache"))
        ctx->CACR = BE32(0x80008000);
    jit_levers(ctx);
#if BM25_PPC
    {
        extern void bm25_ppc_start(void);
        bm25_ppc_start();
    }
#endif
}

int bm25_bigmighd_z3_write(uint32_t far, uint64_t value, int size);
int bm25_bigmighd_z3_read(uint32_t far, uint64_t *value, int size);
int bm25_zz9000_z3_write(uint32_t far, uint64_t value, int size);
int bm25_zz9000_z3_read(uint32_t far, uint64_t *value, int size);

int bm25_z3_write(uint32_t far, uint64_t value, int size)
{
    extern int bm25_vbr_z3_write(uint32_t far, uint64_t value, int size);
    return bm25_bigmighd_z3_write(far, value, size) || bm25_zz9000_z3_write(far, value, size)
        || bm25_vbr_z3_write(far, value, size);
}

int bm25_z3_read(uint32_t far, uint64_t *value, int size)
{
    return bm25_bigmighd_z3_read(far, value, size) || bm25_zz9000_z3_read(far, value, size);
}

void platform_init()
{
    uint32_t pa, size;

    if (!bm25_bigmig_prop("contract", &pa, &size) || pa != BM25_CONTRACT_PA || size != BM25_CONTRACT_SIZE)
    {
        while (1)
            __asm__ volatile("wfe");
    }
    mmu_map(pa, DEV_VA + pa, size, MMU_ACCESS | MMU_ISHARE | MMU_ATTR_UNCACHED, 0);
    bm25_contract_va = DEV_VA + pa;

    if (bm25_bigmig_prop("seam", &pa, &size)) {
        mmu_map(pa, DEV_VA + pa, size, MMU_ACCESS | MMU_ATTR_DEVICE, 0);
        bm25_seam_va = DEV_VA + pa;
        bm25_seam_size = size;
        uint64_t mair;
        /* Device-nGnRnE (0x00) in MAIR slot 5: upstream's slots end at 4 (Device-GRE since v26.0) */
#define BM25_ASSERT_MAIR5 380u
        __asm__ volatile("mrs %0, MAIR_EL1" : "=r"(mair));
        if ((mair >> 40) & 0xFFu)
            bm25_park(BM25_PK_ASSERT, BM25_ASSERT_MAIR5, (uint32_t)(mair >> 32), (uint32_t)mair, 0);
        if (size >= 0x2000000)
            mmu_map(pa + 0x1000000, DEV_VA + pa + 0x1000000, 0x1000000, MMU_ACCESS | MMU_ATTR(5), 0);
    }

    if (bm25_bigmig_prop("uart", &pa, &size) && (size == 1 || size == 2)) {
        mmu_map(pa, DEV_VA + pa, 0x1000, MMU_ACCESS | MMU_ATTR_DEVICE, 0);
        uart_va = DEV_VA + pa;
        uart_kind = size;
    }

    {
        extern uintptr_t bm25_gicr_va, bm25_gicd_va;
        extern int bm25_gicd_init;
        extern uint32_t bm25_ipl_spi;
        uint32_t v;
        if (bm25_bigmig_prop("gicr", &pa, &size)) {
            mmu_map(pa, DEV_VA + pa, size, MMU_ACCESS | MMU_ATTR_DEVICE, 0);
            bm25_gicr_va = DEV_VA + pa;
        }
        if (bm25_bigmig_prop("gicd", &pa, &size)) {
            mmu_map(pa, DEV_VA + pa, size, MMU_ACCESS | MMU_ATTR_DEVICE, 0);
            bm25_gicd_va = DEV_VA + pa;
        }
        bm25_gicd_init = bm25_bigmig_u32("gicd-init", &v);
        if (bm25_bigmig_u32("bigmig,ipl-spi", &v) && v >= 1u && v < 988u)
            bm25_ipl_spi = v;
    }

    /* The log ring: header first, then the bytes kept from before it existed. */
    volatile uint32_t *hdr = (volatile uint32_t *)(bm25_contract_va + BM25_LOG_OFF);
    hdr[1] = BM25_LOG_SIZE - BM25_LOG_HDR;
    hdr[2] = 0;
    hdr[3] = 0;
    hdr[0] = BM25_LOG_MAGIC;
    ring_total = 0;
    ring_n = 0;
    for (uint32_t i = 0; i < early_len; i++)
        ring_put(early_buf[i]);
    ring_flush();

    uint64_t mpidr, midr, frq;
    __asm__ volatile("mrs %0, MPIDR_EL1" : "=r"(mpidr));
    __asm__ volatile("mrs %0, MIDR_EL1" : "=r"(midr));
    __asm__ volatile("mrs %0, CNTFRQ_EL0" : "=r"(frq));
    uintptr_t c = bm25_contract_va;
    *h_word(c, BM25_H_MPIDR) = (uint32_t)mpidr;
    *h_word(c, BM25_H_MIDR) = (uint32_t)midr;
    *h_word(c, BM25_H_CNTFRQ) = (uint32_t)frq;
    *h_word(c, BM25_H_VERSION) = BM25_CONTRACT_VERSION;
    *h_word(c, BM25_H_A3D) = 0;     /* the 3D engine's status: no engine until de25_a3d.c says otherwise */
    *h_word(c, BM25_H_MAGIC) = BM25_FW_MAGIC;
    bm25_health(BM25_HS_MMU_ON);

    kprintf("[DE25] BigMig board layer: contract %p, seam %p (%d KiB), MPIDR %08x, MIDR %08x\n",
            (void *)c, (void *)bm25_seam_va, bm25_seam_size >> 10, (uint32_t)mpidr, (uint32_t)midr);
}

/* Called by upstream's boot() after the kernel has moved and the secondaries step has run. */
void platform_post_init()
{
    uint32_t pa, size;

    {
        const char *args = bm25_bootargs();
        kprintf("[DE25] bootargs: '%s'\n", args ? args : "(none)");
        bm25_guest_ignore = bm25_bootarg("bm25_guest_ignore");
        kprintf("[DE25] Guest Req: %s\n", bm25_guest_ignore
                ? "Ignore (CACR pinned on, JIT-lever MOVEC writes dropped)" : "Accept (upstream)");
#ifdef BM25_OMMX2
        extern void ommx2_a64_enable(int on);
        ommx2_a64_enable(!bm25_bootarg("bm25_noommx2"));
#endif
    }

    {
        extern void mmu_unmap(uintptr_t virt, uintptr_t length);   /* a64/src/aarch64/mmu.c (not in mmu.h) */
        of_property_t *vc4 = dt_find_property(dt_find_node("/emu68"), "vc4-mem");
        uint32_t *reg = vc4 && vc4->op_length >= 8 ? (uint32_t *)vc4->op_value : NULL;
        if (reg && reg[0] == 0 && reg[1] != 0) {
            uint32_t len = reg[1];
            mmu_unmap(0, len);
            reg[1] = 0;
            kprintf("[DE25] upstream's vc4-mem window (no base on this board) unmapped from the m68k space: $0-$%x\n",
                    len - 1);
        }
    }

    uint32_t rom_size = bm25_launch_word(BM25_L_ROM_SIZE);
    if (bm25_bigmig_prop("stage-rom", &pa, &size) && rom_size) {
        mmu_map(pa, 0xf80000, 0x80000, MMU_ACCESS | MMU_ISHARE | MMU_ALLOW_EL0 | MMU_READ_ONLY | MMU_ATTR_CACHED, 0);
        if (bm25_launch_word(BM25_L_EXTROM_SIZE) && bm25_bigmig_prop("stage-extrom", &pa, &size))
            mmu_map(pa, 0xe00000, 0x80000, MMU_ACCESS | MMU_ISHARE | MMU_ALLOW_EL0 | MMU_READ_ONLY | MMU_ATTR_CACHED, 0);
        else
            mmu_map(pa, 0xe00000, 0x80000, MMU_ACCESS | MMU_ISHARE | MMU_ALLOW_EL0 | MMU_READ_ONLY | MMU_ATTR_CACHED, 0);
        kprintf("[DE25] ROM (%d KiB) mapped at $F80000 from %p\n", rom_size >> 10, (void *)(uintptr_t)pa);
    } else {
        kprintf("[DE25] no ROM staged: $F80000 goes to the chipset\n");
    }

    {
        extern void bm25_cpuram_init(void);
        bm25_cpuram_init();
    }

    {
        extern void bm25_bigmighd_init(void);
        bm25_bigmighd_init();
    }

    {
        extern void bm25_zz9000_init(void);
        bm25_zz9000_init();
    }

    {
        extern void bm25_seam_mode_init(void);
        bm25_seam_mode_init();
    }

    {
        extern void bm25_a3d_init(void);
        bm25_a3d_init();
    }

    {
        extern void bm25_uaesnd_init(int on);
        bm25_uaesnd_init(!bm25_bootarg("bm25_noahi"));
    }

    if (bm25_bigmig_prop("share", &pa, &size) && size) {
        if (pa != BM25_SHARE_PA || size != BM25_SHARE_SIZE) {
            kprintf("[DE25] Share: window %08x+%x is not the contract's %08x+%x -- not mapped\n",
                    pa, size, (uint32_t)BM25_SHARE_PA, (uint32_t)BM25_SHARE_SIZE);
        } else {
            mmu_map(pa, DEV_VA + pa, size, MMU_ACCESS | MMU_ISHARE | MMU_ATTR_UNCACHED, 0);
            bm25_share_va = DEV_VA + pa;
            {
                extern void bm25_sharedb_init(uintptr_t share_va);
                bm25_sharedb_init(bm25_share_va);
            }
            mmu_map(pa + 0x1000, BM25_SHARE_M68K + 0x1000, size - 0x1000,
                    MMU_ACCESS | MMU_ISHARE | MMU_ALLOW_EL0 | MMU_ATTR_UNCACHED, 0);
            kprintf("[DE25] Share: request page $%06x trapped (ordered), data page $%06x-$%06x <- %08x "
                    "(non-cacheable)\n", (uint32_t)BM25_SHARE_M68K, (uint32_t)BM25_SHARE_M68K + 0x1000,
                    (uint32_t)(BM25_SHARE_M68K + size - 1), pa + 0x1000);
        }
    }

    /* devicetree.resource's board (de25_dtree.c): only when the OSD asked for it. */
    {
        extern void bm25_dtree_init(int on);
#if BM25_PPC
        extern int bm25_ppc_mode(void);
        bm25_dtree_init(bm25_bootarg("bm25_dtree") || bm25_ppc_mode());
#else
        bm25_dtree_init(bm25_bootarg("bm25_dtree"));
#endif
    }

    {
        extern void bm25_jitlive_init(void);
        bm25_jitlive_init();
    }

    /* The FPU math resident's board (de25_fpres.c): only when the OSD asked for it. */
    {
        extern void bm25_fpres_init(int on);
        bm25_fpres_init(bm25_bootarg("bm25_fpres"));
    }

    {
        extern void bm25_vbr_init(int bootarg_fast, int bootarg_chip);
        bm25_vbr_init(bm25_bootarg("bm25_vbrfast"), bm25_bootarg("bm25_vbrchip"));
    }

    {
        extern void bm25_chipmirror_init(void);
        bm25_chipmirror_init();
    }

    {
        extern int bm25_seam_wait_alive(uint32_t ms);
        if (!bm25_seam_wait_alive(2000)) {
            extern void bm25_leave(uint32_t stage);
            kprintf("[DE25] boot gate: the chipset is still in reset after 2 s -- leaving (HEALTH = RESET)\n");
            bm25_leave(BM25_HS_RESET);
        }
    }

    bm25_health(BM25_HS_M68K_START);

    /* Last: the tick (de25_irq.c) -- from here on this core takes a timer interrupt every ms. */
    {
        extern void bm25_irq_start(void);
        bm25_irq_start();
    }
}

void setup_serial()
{
}

void platform_start_secondaries(void)
{
    kprintf("[DE25] AMP: this A76 runs the M68K; the A55s are Linux's; the other A76 is reserved (PPC / 3D card) -- none started here\n");
}

void __wrap_intc_global_init(void)
{
    kprintf("[DE25] interrupt controller: Linux owns the GIC, nothing initialised here\n");
}

void serial_writer()
{
    while (1)
        __asm__ volatile("wfe");
}

#include "bm25_display_compat.h"
struct Size get_display_size() { struct Size s = { 0, 0 }; return s; }
void init_display(struct Size dimensions, void **fb, uint32_t *p)
{
    (void)dimensions; (void)fb; (void)p;
}

#ifdef EMU68_ENABLE_DISASM
void __real_disasm_print_arm_only(uint32_t *arm_addr);
#endif
void __wrap_disasm_print_arm_only(uint32_t *arm_addr)
{
#ifdef EMU68_ENABLE_DISASM
    __real_disasm_print_arm_only(arm_addr);
#else
    (void)arm_addr;
#endif
    uint64_t esr, far, elr;
    __asm__ volatile("mrs %0, ESR_EL1; mrs %1, FAR_EL1; mrs %2, ELR_EL1" : "=r"(esr), "=r"(far), "=r"(elr));
    bm25_park(BM25_PK_SYNC_EXC, (uint32_t)esr, (uint32_t)far, (uint32_t)(far >> 32), (uint32_t)(elr >> 32));
}

of_node_t *__real_dt_parse(void *ptr);
of_node_t *__wrap_dt_parse(void *ptr)
{
    volatile uint32_t *early = (volatile uint32_t *)(uintptr_t)(BM25_CONTRACT_PA + BM25_HEALTH_OFF);
    early[BM25_H_ENTRIES / 4] = early[BM25_H_ENTRIES / 4] + 1;
    early[BM25_H_HEALTH / 4] = BM25_HS_ENTERED;

    of_node_t *root = __real_dt_parse(ptr);

    if (root)
        bootargs_bridge();
#if BM25_PPC
    if (root) {
        extern void bm25_ppc_bridge(void);
        bm25_ppc_bridge();
    }
#endif

    if (root && dt_find_node("/bigmig"))
        early[BM25_H_HEALTH / 4] = BM25_HS_DT_OK;
    else
        early[BM25_H_HEALTH / 4] = BM25_HS_PARKED(BM25_PK_NO_DTB);
    return root;
}
