/*
    Copyright © 2026 Ruben Aparicio (@raparici)

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

/* Polls the chipset's IPL right after a newly translated unit has run. */

#include <stdint.h>
#include "jit_levers.h"
#if defined(EMU68_BUS_BUDGET)
#include <stddef.h>
#include "M68k.h"
extern struct M68KState *__m68k_state;
extern int32_t *g_bb_budget;            /* src/xmas_intena.c: every chipset access spends one unit of the loop budget */
#define BB_ARM() (g_bb_budget = (int32_t *)&__m68k_state->LOOP_BUDGET)
#else
#define BB_ARM() ((void)0)
#endif

extern uintptr_t __real_M68K_Translate_sel(uint16_t *m68kcodeptr);

__attribute__((section(".xmas_tail_text"), noinline)) uintptr_t __wrap_M68K_Translate_sel(uint16_t *m68kcodeptr)
{
    ipl_poll_countdown = 0;
    BB_ARM();
    return __real_M68K_Translate_sel(m68kcodeptr);
}
