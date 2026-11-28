/*
    Copyright © 2026 Ruben Aparicio (@raparici)

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

/* DE25-Nano: the format macros and allocator declarations capstone and tiny-stl expect under newlib. */

#include <stdlib.h>
#include <stdint.h>
#include <inttypes.h>
#ifndef PRIx64
#define PRId64 "lld"
#define PRIi64 "lli"
#define PRIu64 "llu"
#define PRIo64 "llo"
#define PRIx64 "llx"
#define PRIX64 "llX"
#endif
#ifndef PRIx32
#define PRId32 "d"
#define PRIu32 "u"
#define PRIx32 "x"
#define PRIX32 "X"
#endif
#ifdef __cplusplus
#include <stddef.h>
extern "C" { void *malloc(size_t); void free(void*); void *realloc(void*, size_t); void *calloc(size_t, size_t); }
#endif
#ifndef __cplusplus
#include <ctype.h>
#undef tolower
#define tolower(c) __emu68_compat_tolower(c)
static inline int __emu68_compat_tolower(int c) { return (c >= 'A' && c <= 'Z') ? c - 'A' + 'a' : c; }
#endif
