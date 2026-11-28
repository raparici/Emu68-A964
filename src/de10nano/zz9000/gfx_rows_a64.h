/*
    Copyright © 2026 Ruben Aparicio (@raparici)

    SPDX-License-Identifier: GPL-3.0-or-later
*/

/* ZZ9000: row copies with general registers only, for AArch64. */

#ifndef GFX_ROWS_A64_H
#define GFX_ROWS_A64_H

#include <stdint.h>

typedef uint64_t zzr_u64 __attribute__((aligned(1), may_alias));
typedef uint32_t zzr_u32 __attribute__((aligned(1), may_alias));
typedef uint16_t zzr_u16 __attribute__((aligned(1), may_alias));

#define ZZR_LD64(p, i)      (((const zzr_u64 *)(const void *)(p))[i])
#define ZZR_ST64(p, i, v)   (((zzr_u64 *)(void *)(p))[i] = (v))

static inline void zzrow_copy(void *dst, const void *src, uint32_t nbytes)
{
	uint8_t *d = (uint8_t *)dst;
	const uint8_t *s = (const uint8_t *)src;
	uintptr_t n = nbytes;
	const uintptr_t gap = (uintptr_t)d - (uintptr_t)s;

	if (n < 16 || (gap != 0 && gap < n)) {
		while (n--)
			*d++ = *s++;
		return;
	}
	{
		const uintptr_t h = (uintptr_t)(-(uintptr_t)d) & 15u;
		n -= h;
		if (h & 1u) {
			*d = *s;
			d += 1;
			s += 1;
		}
		if (h & 2u) {
			*(zzr_u16 *)(void *)d = *(const zzr_u16 *)(const void *)s;
			d += 2;
			s += 2;
		}
		if (h & 4u) {
			*(zzr_u32 *)(void *)d = *(const zzr_u32 *)(const void *)s;
			d += 4;
			s += 4;
		}
		if (h & 8u) {
			ZZR_ST64(d, 0, ZZR_LD64(s, 0));
			d += 8;
			s += 8;
		}
	}
	while (n >= 64u) {
		const uint64_t a0 = ZZR_LD64(s, 0), a1 = ZZR_LD64(s, 1), a2 = ZZR_LD64(s, 2), a3 = ZZR_LD64(s, 3);
		const uint64_t a4 = ZZR_LD64(s, 4), a5 = ZZR_LD64(s, 5), a6 = ZZR_LD64(s, 6), a7 = ZZR_LD64(s, 7);
		ZZR_ST64(d, 0, a0);
		ZZR_ST64(d, 1, a1);
		ZZR_ST64(d, 2, a2);
		ZZR_ST64(d, 3, a3);
		ZZR_ST64(d, 4, a4);
		ZZR_ST64(d, 5, a5);
		ZZR_ST64(d, 6, a6);
		ZZR_ST64(d, 7, a7);
		d += 64;
		s += 64;
		n -= 64;
	}
	if (n & 32u) {
		const uint64_t a0 = ZZR_LD64(s, 0), a1 = ZZR_LD64(s, 1), a2 = ZZR_LD64(s, 2), a3 = ZZR_LD64(s, 3);
		ZZR_ST64(d, 0, a0);
		ZZR_ST64(d, 1, a1);
		ZZR_ST64(d, 2, a2);
		ZZR_ST64(d, 3, a3);
		d += 32;
		s += 32;
	}
	if (n & 16u) {
		const uint64_t a0 = ZZR_LD64(s, 0), a1 = ZZR_LD64(s, 1);
		ZZR_ST64(d, 0, a0);
		ZZR_ST64(d, 1, a1);
		d += 16;
		s += 16;
	}
	if (n & 8u) {
		ZZR_ST64(d, 0, ZZR_LD64(s, 0));
		d += 8;
		s += 8;
	}
	if (n & 4u) {
		*(zzr_u32 *)(void *)d = *(const zzr_u32 *)(const void *)s;
		d += 4;
		s += 4;
	}
	if (n & 2u) {
		*(zzr_u16 *)(void *)d = *(const zzr_u16 *)(const void *)s;
		d += 2;
		s += 2;
	}
	if (n & 1u)
		*d = *s;
}

static inline void zzrow_copy_rev(void *dst, const void *src, uint32_t nbytes)
{
	uint8_t *d = (uint8_t *)dst + nbytes;
	const uint8_t *s = (const uint8_t *)src + nbytes;
	uintptr_t n = nbytes;
	const uintptr_t gap = (uintptr_t)src - (uintptr_t)dst;

	if (n < 16 || (gap != 0 && gap < n)) {
		while (n--)
			*--d = *--s;
		return;
	}
	{
		const uintptr_t h = (uintptr_t)d & 15u;
		n -= h;
		if (h & 1u) {
			d -= 1;
			s -= 1;
			*d = *s;
		}
		if (h & 2u) {
			d -= 2;
			s -= 2;
			*(zzr_u16 *)(void *)d = *(const zzr_u16 *)(const void *)s;
		}
		if (h & 4u) {
			d -= 4;
			s -= 4;
			*(zzr_u32 *)(void *)d = *(const zzr_u32 *)(const void *)s;
		}
		if (h & 8u) {
			d -= 8;
			s -= 8;
			ZZR_ST64(d, 0, ZZR_LD64(s, 0));
		}
	}
	while (n >= 64u) {
		d -= 64;
		s -= 64;
		n -= 64;
		const uint64_t a0 = ZZR_LD64(s, 0), a1 = ZZR_LD64(s, 1), a2 = ZZR_LD64(s, 2), a3 = ZZR_LD64(s, 3);
		const uint64_t a4 = ZZR_LD64(s, 4), a5 = ZZR_LD64(s, 5), a6 = ZZR_LD64(s, 6), a7 = ZZR_LD64(s, 7);
		ZZR_ST64(d, 0, a0);
		ZZR_ST64(d, 1, a1);
		ZZR_ST64(d, 2, a2);
		ZZR_ST64(d, 3, a3);
		ZZR_ST64(d, 4, a4);
		ZZR_ST64(d, 5, a5);
		ZZR_ST64(d, 6, a6);
		ZZR_ST64(d, 7, a7);
	}
	if (n & 32u) {
		d -= 32;
		s -= 32;
		const uint64_t a0 = ZZR_LD64(s, 0), a1 = ZZR_LD64(s, 1), a2 = ZZR_LD64(s, 2), a3 = ZZR_LD64(s, 3);
		ZZR_ST64(d, 0, a0);
		ZZR_ST64(d, 1, a1);
		ZZR_ST64(d, 2, a2);
		ZZR_ST64(d, 3, a3);
	}
	if (n & 16u) {
		d -= 16;
		s -= 16;
		const uint64_t a0 = ZZR_LD64(s, 0), a1 = ZZR_LD64(s, 1);
		ZZR_ST64(d, 0, a0);
		ZZR_ST64(d, 1, a1);
	}
	if (n & 8u) {
		d -= 8;
		s -= 8;
		ZZR_ST64(d, 0, ZZR_LD64(s, 0));
	}
	if (n & 4u) {
		d -= 4;
		s -= 4;
		*(zzr_u32 *)(void *)d = *(const zzr_u32 *)(const void *)s;
	}
	if (n & 2u) {
		d -= 2;
		s -= 2;
		*(zzr_u16 *)(void *)d = *(const zzr_u16 *)(const void *)s;
	}
	if (n & 1u) {
		d -= 1;
		s -= 1;
		*d = *s;
	}
}

static inline void zzrow_move(void *dst, const void *src, uint32_t nbytes)
{
	/* Exact memmove direction rule (support.c): descending iff dst > src. */
	if ((uintptr_t)dst > (uintptr_t)src)
		zzrow_copy_rev(dst, src, nbytes);
	else
		zzrow_copy(dst, src, nbytes);
}

static inline void zzrow_fill8(void *dst, uint8_t val, uint32_t count)
{
	zzrow_fill8_scalar(dst, val, count);
}

static inline void zzrow_fill16(uint16_t *dst, uint16_t val, uint32_t count)
{
	zzrow_fill16_scalar(dst, val, count);
}

static inline void zzrow_fill32(uint32_t *dst, uint32_t val, uint32_t count)
{
	zzrow_fill32_scalar(dst, val, count);
}

static inline void zzrow_fill8_masked(uint8_t *dst, uint8_t fg, uint32_t count, uint8_t mask)
{
	zzrow_fill8_masked_scalar(dst, fg, count, mask);
}

static inline void zzrow_copy_masked(uint8_t *dst, const uint8_t *src, uint32_t count, uint8_t mask)
{
	zzrow_copy_masked_scalar(dst, src, count, mask);
}

static inline void zzrow_copy_masked_rev(uint8_t *dst, const uint8_t *src, uint32_t count, uint8_t mask)
{
	zzrow_copy_masked_rev_scalar(dst, src, count, mask);
}

static inline void zzrow_blit_keyed(uint8_t *dst, const uint8_t *src, uint32_t count, uint8_t key)
{
	zzrow_blit_keyed_scalar(dst, src, count, key);
}

#undef ZZR_LD64
#undef ZZR_ST64

#endif /* GFX_ROWS_A64_H */
