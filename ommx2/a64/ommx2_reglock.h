/*
    Copyright © 2026 Ruben Aparicio (@raparici)

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

/* OMMX2 on AArch64: the vector registers reserved for the guest, force-included into every unit. */

#ifndef OMMX2_REGLOCK_H
#define OMMX2_REGLOCK_H
#if defined(__aarch64__) && defined(__ARM_NEON) && !defined(OMMX2_NO_REGLOCK)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wpedantic"     /* libdeflate builds -Wpedantic: a file-scope `register` is the GNU extension on purpose */
register __uint128_t ommx2_resident_q16 asm("q16");
register __uint128_t ommx2_resident_q17 asm("q17");
register __uint128_t ommx2_resident_q18 asm("q18");
#if __has_include("../../a64/include/RegLock.h")
#include "../../a64/include/RegLock.h"
#else
register __uint128_t ommx2_resident_q22 asm("q22");
register __uint128_t ommx2_resident_q23 asm("q23");
register __uint128_t ommx2_resident_q24 asm("q24");
register __uint128_t ommx2_resident_q25 asm("q25");
register __uint128_t ommx2_resident_q26 asm("q26");
#endif
register __uint128_t ommx2_resident_q27 asm("q27");
register __uint128_t ommx2_resident_q28 asm("q28");
register __uint128_t ommx2_resident_q29 asm("q29");
register __uint128_t ommx2_resident_q31 asm("q31");
#pragma GCC diagnostic pop
#endif
#endif
