/*
    Copyright © 2026 Ruben Aparicio (@raparici)

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

/* DE25-Nano: display declarations for a64/src/M68k_LINE4.c. */

#ifndef BM25_DISPLAY_COMPAT_H
#define BM25_DISPLAY_COMPAT_H
#ifndef RASPI
#include <stdint.h>
struct Size { uint16_t width; uint16_t height; };
struct Size get_display_size();
void init_display(struct Size dimensions, void **framebuffer, uint32_t *pitch);
#endif
#endif
