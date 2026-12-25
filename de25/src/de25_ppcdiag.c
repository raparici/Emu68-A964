/*
    Copyright © 2026 Ruben Aparicio (@raparici)

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

/* DE25-Nano: an empty unit (the build lists it). */

#include <stdint.h>
#include <stddef.h>
#include "M68k.h"
#include "spinlock.h"
#include "bigmig_de25.h"        /* the LAUNCH page offsets */
#include "de25_ppcdiag.h"

typedef int bm25_ppcdiag_off;           /* BM25_PPCDIAG 0: an empty unit (ISO C wants a declaration) */
