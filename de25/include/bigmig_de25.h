/*
    Copyright © 2026 Ruben Aparicio (@raparici)

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

/* DE25-Nano: the shared-memory contract between this firmware, the Main and the launcher module. */

#ifndef BIGMIG_DE25_H
#define BIGMIG_DE25_H

#define BM25_MAINFB_SIZE        0x02000000UL    /* Main's framebuffer block, 32 MB                 */
#define BM25_OWN_PA             0x9D800000UL    /* what the module maps and starts into           */
#define BM25_OWN_SIZE           0x22800000UL    /* 552 MB, to the end of the HPS DDR              */
#define BM25_MAINFB_PA          (BM25_OWN_PA - BM25_MAINFB_SIZE)   /* 0x9B800000, right below OWN */
#define BM25_CARVE_PA           BM25_MAINFB_PA  /* the two DT reservations, together: 584 MB       */
#define BM25_CARVE_SIZE         (BM25_MAINFB_SIZE + BM25_OWN_SIZE)

#define BM25_CONTRACT_PA        BM25_OWN_PA     /* 1 MB, Normal non-cacheable everywhere         */
#define BM25_CONTRACT_SIZE      0x00100000UL

#define BM25_STAGE_PA           (BM25_OWN_PA + 0x00100000UL)   /* staging area written by Main, read by Emu68 */
#define BM25_STAGE_ROM_PA       (BM25_OWN_PA + 0x00100000UL)   /* 512 KB: m68k $F80000-$FFFFFF                */
#define BM25_STAGE_ROM_SIZE     0x00080000UL
#define BM25_STAGE_EXTROM_PA    (BM25_OWN_PA + 0x00180000UL)   /* 512 KB: m68k $E00000-$E7FFFF (1 MB ROMs)    */
#define BM25_STAGE_EXTROM_SIZE  0x00080000UL
#define BM25_STAGE_DTB_PA       (BM25_OWN_PA + 0x00200000UL)   /* the synthetic DTB handed to Emu68 in x0     */
#define BM25_STAGE_DTB_SIZE     0x00010000UL
#define BM25_STAGE_END          (BM25_OWN_PA + 0x00300000UL)   /* the loader washes STAGE_PA .. STAGE_END      */

#define BM25_EMU68_MEM_PA       (BM25_OWN_PA + 0x00400000UL)    /* 0x9DC00000: after OWN's first 4 MB */
#define BM25_EMU68_MEM_SIZE     (BM25_OWN_SIZE - 0x00400000UL)
#define BM25_EMU68_TEXT_OFFSET  0x00080000UL
#define BM25_EMU68_IMAGE_PA     (BM25_EMU68_MEM_PA + BM25_EMU68_TEXT_OFFSET)
#define BM25_EMU68_IMAGE_MAX    0x01000000UL    /* 16 MB; today's image is ~4 MB                 */
#define BM25_EMU68_ENTRY_PA     BM25_EMU68_IMAGE_PA

#define BM25_FAST_Z3_PA         BM25_EMU68_MEM_PA                          /* 0x9DC00000: the node's bottom */
#define BM25_FAST_Z3_SIZE       0x10000000UL    /* 256 MB                                        */
#define BM25_FAST_Z3_M68K       0x40000000UL    /* the boot pre-map: the first Zorro III slot    */
#define BM25_FAST_Z3B_PA        (BM25_FAST_Z3_PA + BM25_FAST_Z3_SIZE)       /* 0xADC00000: right above #1   */
#define BM25_FAST_Z3B_SIZE      0x04000000UL

#define BM25_A3D_PA             (BM25_FAST_Z3B_PA + BM25_FAST_Z3B_SIZE)     /* 0xB1C00000                     */
#define BM25_A3D_SIZE           0x04000000UL    /* 64 MB                                         */

#define BM25_HDFBOX_PA          (BM25_OWN_PA + 0x00300000UL)   /* 0x9DB00000, = BM25_STAGE_END */
#define BM25_HDFBOX_SIZE        0x00001000UL
#define BM25_HDFBOX_MAGIC       0x424D4844u     /* 'BMHD', the DE10's value                      */

#define BM25_SHARE_PA           (BM25_OWN_PA + 0x00310000UL)   /* 0x9DB10000 */
#define BM25_SHARE_SIZE         0x00002000UL
#define BM25_SHARE_M68K         0x00DD4000UL

#define BM25_ZZ9000_VRAM_PA     (BM25_A3D_PA + BM25_A3D_SIZE)
#define BM25_ZZ9000_VRAM_SIZE   0x04000000UL    /* 64 MB: the ZZ9000.card driver's own layout needs it all */

#define BM25_ZZNET_PA           (BM25_OWN_PA + 0x00320000UL)   /* 0x9DB20000 */
#define BM25_ZZNET_SIZE         0x00011000UL    /* two rings of 16 x 2 KB, then the 4 KB control page */

#define BM25_UAESND_PA          (BM25_OWN_PA + 0x00340000UL)   /* 0x9DB40000 */
#define BM25_UAESND_SIZE        0x00011000UL    /* the ring, then the 4 KB control page                */
#define BM25_MHI_PA             (BM25_OWN_PA + 0x00360000UL)   /* 0x9DB60000 */
#define BM25_MHI_SIZE           0x00030000UL    /* control page, SRC ring, PCM ring: 64 KB apart       */

#define BM25_EMU68_MPIDR        0x200UL

#define BM25_SPI_DB_HD          81u     /* bigmigHD: a command submitted (seq_req moved)            */
#define BM25_SPI_DB_SHARE       82u     /* the MiSTer Share: the guest wrote the request flag word   */
#define BM25_SPI_DB_ZZNET       83u     /* ZZ9000Net: a TX frame handed to the ring (tick-granular) */
#define BM25_SPI_DB_UAESND      84u     /* reserved: bigmigAHI's pump is rate-driven, nothing rings */
#define BM25_SPI_DB_MHI         85u     /* reserved: MHI's decoder is rate-driven, nothing rings    */

#define BM25_SEAM_PA_DEFAULT    0x40000000UL
#define BM25_SEAM_SIZE          0x02000000UL    /* the seam's 25-bit offset map                  */

#define BM25_HEALTH_OFF         0x0000          /* 4 KB: written by Emu68 only                   */
#define BM25_LAUNCH_OFF         0x1000          /* 4 KB: written by Main only                    */
#define BM25_LOG_OFF            0x2000          /* the rest: Emu68's serial log ring             */
#define BM25_LOG_SIZE           (BM25_CONTRACT_SIZE - BM25_LOG_OFF)

/* HEALTH page, 32-bit big-endian words at byte offsets: */
#define BM25_H_HEALTH           0x00
#define BM25_H_HEARTBEAT        0x04    /* free-running, bumped by the running JIT: liveness     */
#define BM25_H_MAGIC            0x08    /* BM25_FW_MAGIC once the page is valid                  */
#define BM25_H_VERSION          0x0C    /* contract version, BM25_CONTRACT_VERSION               */
#define BM25_H_BUILD            0x10    /* 32 bytes, ASCII, NUL-padded: the image's build id     */
#define BM25_H_ENTRIES          0x30    /* times this image has been entered since the stage     */
#define BM25_H_MPIDR            0x34    /* MPIDR_EL1 of the core that runs it (low 32 bits)      */
#define BM25_H_MIDR             0x38    /* MIDR_EL1                                              */
#define BM25_H_CORE_MHZ         0x3C
#define BM25_H_CNTFRQ           0x40    /* CNTFRQ_EL0                                            */
#define BM25_H_EL               0x44    /* exception level at entry (1, 2)                       */
#define BM25_H_SEAM_GIVEUPS     0x48
#define BM25_H_SERRORS          0x4C
#define BM25_H_SERROR_ESR       0x50    /* ESR_EL1 of the last one                               */
#define BM25_H_EXT_RESETS       0x54
#define BM25_H_HD_RINGS         0x58    /* doorbell writes accepted as a command                 */
#define BM25_H_HD_REJECTS       0x5C
#define BM25_H_HD_MAXPOLLS      0x60    /* most polls one command took                           */
#define BM25_H_HD_ABANDONED     0x64    /* rings while the previous command was still pending    */
#define BM25_H_INT7             0x68    /* level-7 interrupts delivered (the cart's int7, edge; one IACK cycle each) */
#define BM25_H_IPL_IRQS         0x6C    /* IPL changes taken as a GIC SPI on this core (bigmig,ipl-spi in the DTB)  */
#define BM25_H_PARK            0x70    /* the park beacon, 8 words:                             */
#define BM25_H_PARK_WORDS       8
#define BM25_H_A3D              0x90    /* 4 words:                                              */
#define BM25_H_A3D_WORDS        6
#define BM25_A3D_MAGIC          0x41334431u     /* 'A3D1', the DE10's value                      */
#define BM25_H_JIT              0xC0    /* 8 words:                                              */
#define BM25_H_JIT_WORDS        8
#define BM25_JIT_MAGIC          0x4A4C5631u     /* 'JLV1'                                        */
#define BM25_JF_GUEST_OVERRIDE  0x1u    /* a field the OSD owns differs from what it asked: the guest */
                                        /* wrote JITCTRL / JITCTRL2 (EmuControl, under Accept)   */
#define BM25_JF_CACHE_OFF       0x2u    /* the guest has CACR.IE clear: upstream's uncached,     */
                                        /* CRC-verified dispatch (the DE10's "Verify (Guest)")   */
#define BM25_JF_TEMP_DEPTH      0x4u    /* the NOCACHE window's depth is in force (Guest Req:    */
#define BM25_JF_GUEST_IGNORE    0x8u
#define BM25_JF_LIVE            0x10u   /* this image applies BM25_L_JIT_* while the guest runs  */
#define BM25_JF_VERIFY          0x20u
                                        /* "Verify (NoCache)", or the guest's MMU below)         */
#define BM25_JF_MMU_NC          0x40u   /* the guest's MMU / ITT marks its BaseMem code NonCach- */
#define BM25_JF_CACHE_ROW       0x80u   /* this image takes the JIT Cache row (BM25_L_JIT_B 8-9) */
#define BM25_H_JIT2             0xE0    /* 11 words:                                             */
#define BM25_H_JIT2_WORDS       11
#define BM25_JIT2_MAGIC         0x4A4C5632u     /* 'JLV2'                                        */

#define BM25_FW_MAGIC           0x45363844u     /* 'E68D'                                        */
#define BM25_CONTRACT_VERSION   0x00030000u
#define BM25_PARK_MAGIC         0x9A4CDEADu     /* the DE10's value: one meaning across boards   */

#define BM25_HS_ENTERED         0xB0070001u     /* first C code ran                              */
#define BM25_HS_MMU_ON          0xB0070002u     /* MMU and caches on                             */
#define BM25_HS_DT_OK           0xB0070003u     /* DTB parsed, contract found                    */
#define BM25_HS_M68K_START      0xB0070004u     /* about to enter the guest                      */
#define BM25_HS_DISPATCH(n)     (0xB0080000u | ((n) & 0xFFFFu))  /* JIT dispatching            */
#define BM25_HS_PARKED(kind)    (0xB00F0000u | ((kind) & 0xFFFFu))
#define BM25_HS_STOPPED         0xB00E0001u     /* left by a cooperative stop, just before CPU_OFF */
#define BM25_HS_RESET           0xB00E0002u     /* left on an EXTERNAL chipset reset (Ctrl-Amiga-   */

/* Park kinds (BM25_H_PARK[1] and the low half of a PARKED stage word). */
#define BM25_PK_SYNC_EXC        0x0001  /* unexpected synchronous exception: a=ESR b=FAR        */
                                        /* (low) c=FAR high d=ELR high; the beacon's [6] = ELR  */
#define BM25_PK_SEAM_TIMEOUT    0x0002  /* the seam did not retire a cycle: a=offset b=status   */
#define BM25_PK_NO_DTB          0x0003  /* x0 did not point at a valid DTB                      */
#define BM25_PK_ASSERT          0x0004  /* an internal check failed: a=line                     */
#define BM25_PK_NO_SEAM         0x0005  /* a chip access with no seam in the DTB: a=m68k address  */
#define BM25_PK_SERROR          0x0006
#define BM25_PK_M68K_EXC(v)     (0x0100 | ((v) & 0xFF))  /* unhandled guest vector v            */

/* LAUNCH page, written by Main (big-endian like everything else): */
#define BM25_L_MAGIC            0x00    /* BM25_LAUNCH_MAGIC: Main has filled the page          */
#define BM25_L_REQUEST          0x04    /* 0 = run; BM25_REQ_STOP = park and PSCI CPU_OFF       */
#define BM25_L_GENERATION       0x08    /* bumped by Main at every launch                       */
#define BM25_L_ROM_SIZE         0x0C    /* bytes valid at BM25_STAGE_ROM_PA (256K or 512K)      */
#define BM25_L_EXTROM_SIZE      0x10    /* bytes valid at BM25_STAGE_EXTROM_PA (0 = none)       */
#define BM25_L_FEATURES         0x14    /* reserved for the DE10's FTR1 equivalent              */
#define BM25_L_HOST_TEMP_MC     0x18    /* s32: the die temperature in milli-degrees Celsius      */
#define BM25_L_HOST_MHZ         0x1C    /* u32: the A76 clock Main believes (the Host Speed row)   */
#define BM25_L_HOST_NAME        0x20    /* 32 bytes, ASCII, NUL-padded: the board's name         */
#define BM25_L_HOST_NAME_LEN    32
#define BM25_L_JIT_SEQ          0x40    /* u32: bumped by Main after the two words, never 0       */
#define BM25_L_JIT_A            0x44    /* bits 0-8 depth 1..256 (upstream's ICNT), bits 9-17 the */
#define BM25_L_JIT_B            0x48    /* bit 0 dbf_slowdown, bit 1 blitwait, bits 4-7 the chip  */

#define BM25_LIVE_OFF           0x2000          /* after the 4 KB ROM and the 4 KB tree            */
#define BM25_LIVE_MAGIC         0x424D3235u     /* 'BM25'                                          */
#define BM25_LV_MAGIC           0x00
#define BM25_LV_TEMP_MC         0x04            /* s32, from BM25_L_HOST_TEMP_MC                   */
#define BM25_LV_HOST_MHZ        0x08            /* u32, from BM25_L_HOST_MHZ                       */
#define BM25_LV_UPTIME_S        0x0C            /* u32, seconds since this image was entered      */
#define BM25_LV_NAME            0x10            /* 32 bytes, from BM25_L_HOST_NAME                 */
#define BM25_LV_SIZE            0x30

#define BM25_LAUNCH_MAGIC       0x424D4C41u     /* 'BMLA'                                        */
#define BM25_REQ_STOP           0x53544F50u     /* 'STOP'                                        */

#define BM25_LOG_MAGIC          0x424D4C47u     /* 'BMLG'                                        */
#define BM25_LOG_HDR            16

#endif /* BIGMIG_DE25_H */
