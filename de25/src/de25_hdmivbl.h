/*
    Copyright © 2026 Ruben Aparicio (@raparici)

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

/* DE25-Nano: the RTG card's vertical blank, from the HDMI scan-out. */

#ifndef DE25_HDMIVBL_H
#define DE25_HDMIVBL_H

#include <stdint.h>
#include "de25_vsphase.h"               /* zv_frame_mhz: the plausible frame (4..50 ms) */

#define HV_VTOTAL       1125u
#define HV_PRE_LINES    9u              /* the window opens this many lines before E' (line ~1080)                   */
#define HV_POST_LINES   1u              /* ...and closes this many after it                                         */
#define HV_STICKY_LINES 45u

/* 1 = in blank, 0 = not, -1 = no usable phase (then the beam) */
static inline int hv_status(uint32_t since, uint32_t frame, uint32_t clk)
{
    if (!zv_frame_mhz(frame, clk))
        return -1;
    if (since > frame + frame / 2u)
        return -1;                      /* no edge for 1.5 frames: no raster to follow */
    const uint32_t l = frame / HV_VTOTAL;
    if (since < HV_POST_LINES * l)
        return 1;                       /* just after the edge: the latch is past, the window still open */
    if (since + HV_PRE_LINES * l >= frame)
        return 1;                       /* the window before the edge -- and on, while a late edge (a longer frame) comes */
    return 0;
}

static inline uint32_t hv_next(uint32_t since, uint32_t frame)
{
    const uint32_t l = frame / HV_VTOTAL, post = HV_POST_LINES * l, pre = HV_PRE_LINES * l;
    if (since < post)
        return post - since;
    if (since + pre >= frame)
        return since < frame ? frame - since + post : (post ? post : 1u);
    return frame - pre - since;
}

struct hv_seen {
    uint64_t t;                         /* when the last reading was made (the caller's counter)                     */
    uint32_t since;                     /* ...its SINCE                                                              */
    int last;                           /* ...and what it answered (-1: none yet)                                    */
    uint32_t missed;                    /* blanks reported this way */
    uint32_t rp;                        /* vsyncfix: 1 = a reported blank is being replayed (its line still "in")    */
    uint32_t rp_since;                  /* ...from the SINCE of the reading that reported it                         */
    uint32_t lost;                      /* vsyncfix diag: edges between two "out" readings too far apart to report     */
    uint64_t lost_gap;                  /* ...the longest such gap (the caller's counter)                             */
    uint32_t ones;                      /* vsyncfix: "1"s answered in a row (0 after a "0")                           */
    uint32_t sticky;                    /* ...blanks a second wait was told it still sees (the firmware prints: hvs)  */
};

static inline uint32_t hv_cut_gap(uint32_t frame)
{
    return frame - frame / 4u;
}
static inline int hv_read(struct hv_seen *h, uint32_t since, uint32_t frame, uint32_t clk, uint64_t t, uint64_t gap_max,
                          uint32_t *nx)
{
    int s = hv_status(since, frame, clk);
    if (s < 0)
        return s;
    *nx = hv_next(since, frame);
    const uint32_t post = HV_POST_LINES * (frame / HV_VTOTAL);
    if (h->rp) {
        if (since >= h->rp_since && since - h->rp_since < post) {
            s = 1;
            *nx = h->rp_since + post - since;
        } else {
            h->rp = 0;
        }
    } else if (s == 1 && since < post) {
        h->rp = 1;
        h->rp_since = since;
        *nx = post;
    }
    if (!h->rp && s == 0 && h->last == 1 && h->ones == 1u) {
        const uint32_t el = since >= h->since ? since - h->since : since + frame - h->since;
        if (el <= HV_STICKY_LINES * (frame / HV_VTOTAL)) {
            s = 1;
            h->rp = 1;
            h->rp_since = since;
            *nx = post ? post : 1u;
            h->sticky++;
        }
    }
    if (s == 0 && h->last == 0 && since < h->since && t - h->t <= gap_max) {
        s = 1;                          /* an edge between two close "out" readings: the blank a sleep crossed */
        h->missed++;
        h->rp = 1;
        h->rp_since = since;
        *nx = post ? post : 1u;
    } else if (s == 0 && h->last == 0 && since < h->since) {
        h->lost++;                      /* vsyncfix diag: a window no reading saw, the readings too far apart */
        if (t - h->t > h->lost_gap)
            h->lost_gap = t - h->t;
    }
    h->t = t;
    h->since = since;
    h->last = s;
    h->ones = s ? h->ones + 1u : 0u;
    return s;
}

#endif /* DE25_HDMIVBL_H */
