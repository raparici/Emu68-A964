/*
    Copyright © 2026 Ruben Aparicio (@raparici)

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

/* DE25-Nano: the timer tick on Emu68's own core, the IPL poll and the doorbells to the Main. */

#include <stdint.h>
#include "A64.h"
#include "config.h"
#include "support.h"
#include "M68k.h"
#include "bigmig_de25.h"
#include "de25_ppcdiag.h"

#define GICR_CTLR           0x0000u
#define GICR_WAKER          0x0014u
#define GICR_SGI_BASE       0x10000u
#define GICR_IGROUPR0       (GICR_SGI_BASE + 0x080u)
#define GICR_ISENABLER0     (GICR_SGI_BASE + 0x100u)
#define GICR_ICENABLER0     (GICR_SGI_BASE + 0x180u)
#define GICR_ICPENDR0       (GICR_SGI_BASE + 0x280u)
#define GICR_IPRIORITYR     (GICR_SGI_BASE + 0x400u)
#define GICD_CTLR           0x0000u
#define GICD_SETSPI_NSR     0x0040u     /* message-signalled SPIs: write the INTID (GICD_TYPER.MBIS) */
#define GICD_IGROUPR        0x0080u     /* + (n/32)*4, bit n%32  (NS writes are WI when DS=0: BL31 did it) */
#define GICD_ISENABLER      0x0100u
#define GICD_ICENABLER      0x0180u
#define GICD_ICPENDR        0x0280u
#define GICD_ICACTIVER      0x0380u
#define GICD_IPRIORITYR     0x0400u     /* + n, one byte each                                    */
#define GICD_ICFGR          0x0C00u     /* + (n/16)*4, two bits each: bit 1 of the pair = edge   */
#define GICD_IROUTER        0x6000u

#define TICK_PPI            30u         /* EL1 physical timer                                    */
#define TICK_HZ             5000u
#define TICKS_PER_MS        (TICK_HZ / 1000u)

const uint32_t bm25_ticks_per_ms = TICKS_PER_MS;

/* ICC_* system registers by encoding: the assembler needs no GIC extension this way. */
#define ICC_SRE_EL1         "S3_0_C12_C12_5"
#define ICC_PMR_EL1         "S3_0_C4_C6_0"
#define ICC_IGRPEN1_EL1     "S3_0_C12_C12_7"
#define ICC_IAR1_EL1        "S3_0_C12_C12_0"
#define ICC_EOIR1_EL1       "S3_0_C12_C12_1"
#define ICC_CTLR_EL1        "S3_0_C12_C12_4"

uintptr_t bm25_gicr_va;         /* 0 = no gicr in the DTB: no tick (de25_board.c maps it)       */
uintptr_t bm25_gicd_va;
int       bm25_gicd_init;       /* QEMU only (gicd-init in the DTB): nobody else enabled it      */
uint32_t  bm25_ipl_spi;

void bm25_heartbeat(void);
void bm25_stop_if_requested(void);
void bm25_tick_poll(void);
void bm25_ipl_irq(void);
void bm25_zz9000_tick(void);
void bm25_uaesnd_tick(void);
void bm25_dtree_live_tick(void);
void bm25_irq_entry(void);
void bm25_serror_entry(void);
uint32_t bm25_count(unsigned off);
void bm25_health_word(unsigned off, uint32_t v);
void bm25_park(uint32_t kind, uint32_t a, uint32_t b, uint32_t c, uint32_t d);

static uint32_t g_tick_period;
static uint32_t g_ticks, g_ms_phase, g_sec_phase;
static int g_tick_on;

__attribute__((weak)) void bm25_a3d_sec_tick(uint32_t ms) { (void)ms; }
void bm25_chipmirror_sec(void);         /* de25_seam.c: the chip-RAM mirror's health, once a second (core r40+) */

static inline void gicr_wr(uint32_t off, uint32_t v) { wr32le(bm25_gicr_va + off, v); }
static inline uint32_t gicr_rd(uint32_t off) { return rd32le(bm25_gicr_va + off); }
static inline void gicd_wr(uint32_t off, uint32_t v) { wr32le(bm25_gicd_va + off, v); }
static inline uint32_t gicd_rd(uint32_t off) { return rd32le(bm25_gicd_va + off); }

#define SPI_INTID(spi) ((spi) + 32u)

void bm25_doorbell(uint32_t spi)
{
    if (!bm25_gicd_va)
        return;
    __asm__ volatile("dsb sy" ::: "memory");
    gicd_wr(GICD_SETSPI_NSR, SPI_INTID(spi));
}

static void bm25_irq_handler_body(const uint64_t *frame);
uint64_t g_bm25_irq_ticks;
void bm25_irq_handler(const uint64_t *frame)   /* frame: bm25_irq_entry's (x0-x18, x29 at [0..19], x30 [20], ELR [21]) */
{
    uint64_t t0, t1;
    __asm__ volatile("isb; mrs %0, CNTVCT_EL0" : "=r"(t0) :: "memory");
    bm25_irq_handler_body(frame);
    __asm__ volatile("isb; mrs %0, CNTVCT_EL0" : "=r"(t1) :: "memory");
    g_bm25_irq_ticks += t1 - t0;
}

static void bm25_irq_handler_body(const uint64_t *frame)
{
    uint64_t iar;
    __asm__ volatile("mrs %0, " ICC_IAR1_EL1 : "=r"(iar));
    uint32_t id = (uint32_t)iar & 0xFFFFFFu;

    if (bm25_ipl_spi && id == SPI_INTID(bm25_ipl_spi)) {
        bm25_ipl_irq();
        __asm__ volatile("msr " ICC_EOIR1_EL1 ", %0" :: "r"(iar));
        return;
    }
    if (id == TICK_PPI) {
        __asm__ volatile("msr CNTP_TVAL_EL0, %0" :: "r"((uint64_t)g_tick_period));
        __asm__ volatile("msr " ICC_EOIR1_EL1 ", %0" :: "r"(iar));
        g_ticks++;
        if (++g_ms_phase >= TICKS_PER_MS) {  /* HEARTBEAT keeps counting milliseconds             */
            g_ms_phase = 0;
            bm25_heartbeat();
            {
                extern void bm25_jitlive_tick(uint64_t elr);
                bm25_jitlive_tick(frame[21]);       /* the interrupted PC, as the entry saved it */
                extern void bm25_vbr_tick(uint64_t elr);
                bm25_vbr_tick(frame[21]);
            }
        }
        bm25_stop_if_requested();
        bm25_tick_poll();                   /* an external reset (HEALTH = RESET, CPU_OFF), or the */
        bm25_zz9000_tick();                 /* the ZZ9000 card's deferred work (de25_zz9000.c):    */
                                            /* scan-out / palette pushes, a queued-blit slice      */
        bm25_uaesnd_tick();
        if (++g_sec_phase >= TICKS_PER_MS * 1000u) {  /* once a second: the DevTree live page   */
            g_sec_phase = 0;
            bm25_dtree_live_tick();
            bm25_a3d_sec_tick(g_ticks / TICKS_PER_MS);
            bm25_chipmirror_sec();          /* the chip RAM mirror: its health check */
#if BM25_PPC3D
            extern void bm25_p3d_sec_tick(void);
            bm25_p3d_sec_tick();
#endif                                      /* while the PPC runs (de25_ppc.c)                      */
        }
        return;
    } else if (id < 1020) {
    } else {
        return;                             /* 1020-1023: spurious, nothing to acknowledge         */
    }
    __asm__ volatile("msr " ICC_EOIR1_EL1 ", %0" :: "r"(iar));
}

void bm25_irq_stop(void)
{
    __asm__ volatile("msr CNTP_CTL_EL0, %0; isb" :: "r"((uint64_t)0u));
    if (bm25_gicr_va)
        gicr_wr(GICR_ICENABLER0, 1u << TICK_PPI);
    if (bm25_gicd_va && bm25_ipl_spi) {
        uint32_t n = SPI_INTID(bm25_ipl_spi);
        gicd_wr(GICD_ICENABLER + (n / 32u) * 4u, 1u << (n % 32u));
        gicd_wr(GICD_ICPENDR + (n / 32u) * 4u, 1u << (n % 32u));
        gicd_wr(GICD_ICACTIVER + (n / 32u) * 4u, 1u << (n % 32u));
    }
    g_tick_on = 0;
}

static void ipl_spi_start(void)
{
    /* bm25_ipl_spi is the DTS's "GIC_SPI n" (0..987); the distributor is indexed by INTID. */
    if (!bm25_gicd_va || !bm25_ipl_spi || bm25_ipl_spi >= 988u)
        return;
    uint32_t n = SPI_INTID(bm25_ipl_spi);
    uint64_t mpidr;
    __asm__ volatile("mrs %0, MPIDR_EL1" : "=r"(mpidr));
    gicd_wr(GICD_ICENABLER + (n / 32u) * 4u, 1u << (n % 32u));
    gicd_wr(GICD_ICPENDR + (n / 32u) * 4u, 1u << (n % 32u));
    gicd_wr(GICD_ICACTIVER + (n / 32u) * 4u, 1u << (n % 32u));   /* a previous instance may have left it active */
    gicd_wr(GICD_IROUTER + n * 8u, (uint32_t)(mpidr & 0x00FFFFFFu));          /* Aff2.Aff1.Aff0, IRM = 0 */
    gicd_wr(GICD_IROUTER + n * 8u + 4u, (uint32_t)((mpidr >> 32) & 0xFFu));   /* Aff3                    */
    {
        uint32_t off = GICD_ICFGR + (n / 16u) * 4u;
        gicd_wr(off, gicd_rd(off) & ~(0x2u << ((n % 16u) * 2u)));             /* level-sensitive         */
    }
    {
        uint32_t off = GICD_IPRIORITYR + (n & ~3u);
        uint32_t v = gicd_rd(off);
        v &= ~(0xFFu << ((n & 3u) * 8));
        v |= 0x80u << ((n & 3u) * 8);
        gicd_wr(off, v);
    }
    gicd_wr(GICD_IGROUPR + (n / 32u) * 4u, gicd_rd(GICD_IGROUPR + (n / 32u) * 4u) | (1u << (n % 32u)));
    gicd_wr(GICD_ISENABLER + (n / 32u) * 4u, 1u << (n % 32u));
    kprintf("[DE25] IPL: SPI %u (INTID %u) routed to MPIDR %08x, level, enabled (the tick stays as the backstop)\n",
            bm25_ipl_spi, n, (uint32_t)mpidr);
}

__asm__(
"       .section .text                  \n"
"       .macro BM25_ENTRY name, handler \n"
"       .balign 16                      \n"
"       .globl \\name                   \n"
"       .type \\name, %function         \n"
"\\name:                                \n" /* frame: [0..159] x0-x18,x29  [160] x30 [168] ELR  */
"       sub     sp, sp, #720            \n" /* [176] SPSR [184] FPCR [192] FPSR [208..719] q0-q31 */
"       stp     q0, q1, [sp, #208]      \n" /* the JIT keeps live state in NEON: save them all   */
"       stp     q2, q3, [sp, #240]      \n"
"       stp     q4, q5, [sp, #272]      \n"
"       stp     q6, q7, [sp, #304]      \n"
"       stp     q8, q9, [sp, #336]      \n"
"       stp     q10, q11, [sp, #368]    \n"
"       stp     q12, q13, [sp, #400]    \n"
"       stp     q14, q15, [sp, #432]    \n"
"       stp     q16, q17, [sp, #464]    \n"
"       stp     q18, q19, [sp, #496]    \n"
"       stp     q20, q21, [sp, #528]    \n"
"       stp     q22, q23, [sp, #560]    \n"
"       stp     q24, q25, [sp, #592]    \n"
"       stp     q26, q27, [sp, #624]    \n"
"       stp     q28, q29, [sp, #656]    \n"
"       stp     q30, q31, [sp, #688]    \n"
"       stp     x0, x1, [sp, #0]        \n"
"       stp     x2, x3, [sp, #16]       \n"
"       stp     x4, x5, [sp, #32]       \n"
"       stp     x6, x7, [sp, #48]       \n"
"       stp     x8, x9, [sp, #64]       \n"
"       stp     x10, x11, [sp, #80]     \n"
"       stp     x12, x13, [sp, #96]     \n"
"       stp     x14, x15, [sp, #112]    \n"
"       stp     x16, x17, [sp, #128]    \n"
"       stp     x18, x29, [sp, #144]    \n"
"       mrs     x0, ELR_EL1             \n"
"       mrs     x1, SPSR_EL1            \n"
"       stp     x30, x0, [sp, #160]     \n"
"       str     x1, [sp, #176]          \n"
"       mrs     x0, FPCR                \n"
"       mrs     x1, FPSR                \n"
"       stp     x0, x1, [sp, #184]      \n"
"       mov     x0, sp                  \n"
"       bl      \\handler               \n"
"       ldp     x0, x1, [sp, #184]      \n"
"       msr     FPCR, x0                \n"
"       msr     FPSR, x1                \n"
"       ldr     x1, [sp, #176]          \n"
"       msr     SPSR_EL1, x1            \n"
"       ldp     x30, x0, [sp, #160]     \n"
"       msr     ELR_EL1, x0             \n"
"       ldp     q0, q1, [sp, #208]      \n"
"       ldp     q2, q3, [sp, #240]      \n"
"       ldp     q4, q5, [sp, #272]      \n"
"       ldp     q6, q7, [sp, #304]      \n"
"       ldp     q8, q9, [sp, #336]      \n"
"       ldp     q10, q11, [sp, #368]    \n"
"       ldp     q12, q13, [sp, #400]    \n"
"       ldp     q14, q15, [sp, #432]    \n"
"       ldp     q16, q17, [sp, #464]    \n"
"       ldp     q18, q19, [sp, #496]    \n"
"       ldp     q20, q21, [sp, #528]    \n"
"       ldp     q22, q23, [sp, #560]    \n"
"       ldp     q24, q25, [sp, #592]    \n"
"       ldp     q26, q27, [sp, #624]    \n"
"       ldp     q28, q29, [sp, #656]    \n"
"       ldp     q30, q31, [sp, #688]    \n"
"       ldp     x0, x1, [sp, #0]        \n"
"       ldp     x2, x3, [sp, #16]       \n"
"       ldp     x4, x5, [sp, #32]       \n"
"       ldp     x6, x7, [sp, #48]       \n"
"       ldp     x8, x9, [sp, #64]       \n"
"       ldp     x10, x11, [sp, #80]     \n"
"       ldp     x12, x13, [sp, #96]     \n"
"       ldp     x14, x15, [sp, #112]    \n"
"       ldp     x16, x17, [sp, #128]    \n"
"       ldp     x18, x29, [sp, #144]    \n"
"       add     sp, sp, #720            \n"
"       eret                            \n"
"       .size \\name, .-\\name           \n"
"       .endm                           \n"
"       BM25_ENTRY bm25_irq_entry, bm25_irq_handler       \n"
"       BM25_ENTRY bm25_serror_entry, bm25_serror_handler \n"
"       .purgem BM25_ENTRY              \n"
);

void bm25_serror_handler(void)
{
    static uint64_t window_start;
    static uint32_t in_window;
    uint64_t esr, now, frq;
    __asm__ volatile("mrs %0, ESR_EL1; mrs %1, CNTPCT_EL0; mrs %2, CNTFRQ_EL0" : "=r"(esr), "=r"(now), "=r"(frq));
    uint32_t n = bm25_count(BM25_H_SERRORS);
    bm25_health_word(BM25_H_SERROR_ESR, (uint32_t)esr);
    if (n <= 8)
        kprintf("[DE25] SError #%u, ESR %08x: counted, not passed to the guest\n", n, (uint32_t)esr);
    if (now - window_start > frq) {
        window_start = now;
        in_window = 0;
    }
    if (++in_window > 64)
        bm25_park(BM25_PK_SERROR, (uint32_t)esr, n, 0, 0);
}

__asm__(
"       .section .text                  \n"
"       .balign 2048                    \n"
"       .globl bm25_vectors             \n"
"bm25_vectors:                          \n"
"       .macro BM25_VEC n               \n"
"       .if \\n == 5                     \n"
"       b       bm25_irq_entry          \n"
"       .elseif \\n == 7                 \n"
"       b       bm25_serror_entry       \n"
"       .else                           \n"
"       b       __vectors_start + (\\n * 0x80) \n"
"       .endif                          \n"
"       .balign 0x80                    \n"
"       .endm                           \n"
"       BM25_VEC 0                      \n"
"       BM25_VEC 1                      \n"
"       BM25_VEC 2                      \n"
"       BM25_VEC 3                      \n"
"       BM25_VEC 4                      \n"
"       BM25_VEC 5                      \n"
"       BM25_VEC 6                      \n"
"       BM25_VEC 7                      \n"
"       BM25_VEC 8                      \n"
"       BM25_VEC 9                      \n"
"       BM25_VEC 10                     \n"
"       BM25_VEC 11                     \n"
"       BM25_VEC 12                     \n"
"       BM25_VEC 13                     \n"
"       BM25_VEC 14                     \n"
"       BM25_VEC 15                     \n"
"       .purgem BM25_VEC                \n"
);
extern char bm25_vectors[];

static void install_vectors(void)
{
    __asm__ volatile("msr VBAR_EL1, %0; isb" :: "r"((uint64_t)(uintptr_t)bm25_vectors) : "memory");
}

/* Called at the end of platform_post_init: everything else is up, the guest is about to start. */
void bm25_irq_start(void)
{
    if (!bm25_gicr_va) {
        kprintf("[DE25] tick: no gicr in the DTB, no timer interrupt (STOP needs a seam access)\n");
        return;
    }

    install_vectors();

    if (bm25_gicd_va && bm25_gicd_init) {                   /* QEMU: nobody enabled the distributor */
        wr32le(bm25_gicd_va + GICD_CTLR, 0x12u);            /* ARE_NS | EnableGrp1NS              */
        for (int i = 0; i < 100000 && (rd32le(bm25_gicd_va + GICD_CTLR) & (1u << 31)); i++)
            ;
    }                                                       /* on the board the DTB's gicd is for   */
                                                            /* SETSPI_NSR and the IPL SPI only      */

    /* This redistributor: awake (BL31 did it on CPU_ON; make sure), PPI 30 group 1, a priority. */
    gicr_wr(GICR_WAKER, gicr_rd(GICR_WAKER) & ~(1u << 1));
    for (int i = 0; i < 100000 && (gicr_rd(GICR_WAKER) & (1u << 2)); i++)
        ;
    gicr_wr(GICR_ICENABLER0, 1u << TICK_PPI);
    gicr_wr(GICR_ICPENDR0, 1u << TICK_PPI);
    gicr_wr(GICR_IGROUPR0, gicr_rd(GICR_IGROUPR0) | (1u << TICK_PPI));
    {
        uint32_t off = GICR_IPRIORITYR + (TICK_PPI & ~3u);
        uint32_t v = gicr_rd(off);
        v &= ~(0xFFu << ((TICK_PPI & 3u) * 8));
        v |= 0x80u << ((TICK_PPI & 3u) * 8);
        gicr_wr(off, v);
    }
    gicr_wr(GICR_ISENABLER0, 1u << TICK_PPI);

    /* The CPU interface: system registers (BL31 enabled SRE for EL2 and below), all priorities. */
    uint64_t sre;
    __asm__ volatile("mrs %0, " ICC_SRE_EL1 : "=r"(sre));
    __asm__ volatile("msr " ICC_SRE_EL1 ", %0; isb" :: "r"(sre | 1u));
    __asm__ volatile("msr " ICC_PMR_EL1 ", %0" :: "r"((uint64_t)0xFFu));
    __asm__ volatile("msr " ICC_CTLR_EL1 ", %0" :: "r"((uint64_t)0u));       /* EOIR drops + deactivates */
    __asm__ volatile("msr " ICC_IGRPEN1_EL1 ", %0; isb" :: "r"((uint64_t)1u));

    /* The timer: EL1 physical (CNTHCTL_EL2 lets EL1 at it), one tick per millisecond. */
    uint64_t frq;
    __asm__ volatile("mrs %0, CNTFRQ_EL0" : "=r"(frq));
    g_tick_period = (uint32_t)(frq / TICK_HZ);
    __asm__ volatile("msr CNTP_TVAL_EL0, %0" :: "r"((uint64_t)g_tick_period));
    __asm__ volatile("msr CNTP_CTL_EL0, %0; isb" :: "r"((uint64_t)1u));     /* enable, unmasked    */

    g_tick_on = 1;
    kprintf("[DE25] tick: GICR %p, PPI %u, %u Hz (CNTFRQ %u), vectors at %p; IRQ unmasked\n",
            (void *)bm25_gicr_va, TICK_PPI, TICK_HZ, (uint32_t)frq, (void *)bm25_vectors);
    {
        /* The IPL SPI only with a seam to read: the handler's OFF_IPL read is what drops the line. */
        extern uintptr_t bm25_seam_va;
        if (bm25_ipl_spi && bm25_seam_va)
            ipl_spi_start();
    }
    __asm__ volatile("msr daifclr, #2" ::: "memory");
}

uint32_t bm25_tick_count(void) { return g_ticks; }
int bm25_tick_running(void) { return g_tick_on; }
