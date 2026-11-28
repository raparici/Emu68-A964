/*
    Copyright © 2026 Ruben Aparicio (@raparici)

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

/* DE25-Nano: the Amiga memory map the shared sound sources expect. */

#ifndef BM25_AMIGA_MEMMAP_H
#define BM25_AMIGA_MEMMAP_H

#include "bigmig_de25.h"

#define BM25_DEV_VA             0xffffffa000000000ULL  /* de25_board.c's DEV_VA: device and contract pages */

#define UAESND_RING_DDR     (BM25_DEV_VA + BM25_UAESND_PA)
#define UAESND_RING_BYTES   0x10000u        /* 64 KB, power of two               */
#define UAESND_CTRL_DDR     (UAESND_RING_DDR + UAESND_RING_BYTES)
#define UAESND_CTRL_MAGIC   0x00u   /* 'BMAU', firmware writes it when armed     */
#define UAESND_CTRL_PROD    0x04u   /* fw writes: bytes produced, free-running   */
#define UAESND_CTRL_CONS    0x08u   /* Main writes: bytes consumed, free-running */
#define UAESND_CTRL_MAIN_UP 0x0Cu   /* Main heartbeats the pump here             */
#define UAESND_CTRL_UNDER   0x10u   /* fw: times the ring ran dry (diagnostic)   */
#define UAESND_CTRL_STATE   0x14u   /* fw: sticky discriminator, see uaesnd_ring.h */
#define UAESND_CTRL_TICKS   0x18u   /* fw: producer-tick counter                 */
#define UAESND_CTRL_MODE    0x1Cu
#define UAESND_MAGIC        0x424D4155u  /* 'BMAU' */

#define UAESND_STG_MAIN_CAP    0x70u  /* Main: 'B81a' = can mix from staging */
#define UAESND_STG_FW_ON       0x74u  /* fw: 1 = staging active (PCM ring off) */
#define UAESND_STG_CONS_FRAMES 0x78u  /* Main: total 48 kHz output frames written to /dev/MrAudio */
#define UAESND_STG_UNDER       0x7Cu  /* Main: mixed silence, staging ring dry */
#define UAESND_STG_MAGIC       0x42383161u  /* 'B81a' */
#define UAESND_STG_DESC_BASE   0x100u /* 8 x 32-byte per-stream descriptors */
#define UAESND_STG_DESC_STRIDE 0x20u
#define UAESND_STG_S_PROD      0x00u
#define UAESND_STG_S_CONS      0x04u  /* Main: bytes consumed, free-running   */
#define UAESND_STG_S_FMT       0x08u  /* fw: bit0 SIXTEEN, bit1 STEREO        */
#define UAESND_STG_S_STEP      0x0Cu  /* fw: resample step, 16.16 (src/48000) */
#define UAESND_STG_S_VOL       0x10u  /* fw: (volR<<16)|volL, 0..255 each     */
#define UAESND_STG_S_EPOCH     0x14u  /* fw: bumps on any param/buffer change */
#define UAESND_STG_S_EPOCH_BASE 0x18u /* fw: S_PROD at the moment of the bump */
#define UAESND_STG_S_FLAGS     0x1Cu  /* fw: bit0 ACTIVE (mix it) */
#define UAESND_STG_STRIDE      0x2000u /* 8 KB of raw source bytes per stream */

#define MHI_CTRL_DDR        (BM25_DEV_VA + BM25_MHI_PA)
#define MHI_SRC_RING_DDR    (MHI_CTRL_DDR + 0x10000u)
#define MHI_SRC_RING_BYTES  0x10000u      /* 64 KB, power of two                    */
#define MHI_PCM_RING_DDR    (MHI_CTRL_DDR + 0x20000u)
#define MHI_PCM_RING_BYTES  0x10000u      /* 64 KB = 16384 frames (~341 ms), pow2   */
#define MHI_PCM_RING_FRAMES (MHI_PCM_RING_BYTES / 4u)
#define MHI_CTRL_MAGIC      0x00u
#define MHI_CTRL_EPOCH      0x04u
#define MHI_CTRL_SRC_PROD   0x08u
#define MHI_CTRL_SRC_CONS   0x0Cu
#define MHI_CTRL_PCM_PROD   0x10u
#define MHI_CTRL_PCM_CONS   0x14u
#define MHI_CTRL_EOF        0x18u
#define MHI_CTRL_DEC_HZ     0x1Cu
#define MHI_CTRL_MAIN_UP    0x20u
#define MHI_CTRL_UNDER      0x24u
#define MHI_CTRL_GAIN       0x28u
#define MHI_CTRL_MAGIC_VAL  0x4D484932u   /* 'MHI2' */
#define MHI_CTRL_PAUSED       0x2Cu
#define MHI_CTRL_EPOCH_SRC    0x30u
#define MHI_CTRL_FW_REV       0x34u
#define MHI_CTRL_PLAYED_EPOCH 0x38u
#define MHI_CTRL_PLAYED       0x3Cu
#define MHI_CTRL_DEC_CAPS     0x40u
#define MHI_CTRL_SINK_LEAD    0x44u
#define MHI_CTRL_DEC_EPOCH    0x48u
#define MHI_CTRL_DEC_EPOCH_BASE 0x4Cu
#define MHI_CTRL_MAIN_REV     0x50u
#define MHI_CTRL_FW_REV_VAL   2u

#endif /* BM25_AMIGA_MEMMAP_H */
