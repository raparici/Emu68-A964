/*
    Copyright © 2026 Ruben Aparicio (@raparici)

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

/* OMMX2 on AArch64: the per-task banks of the vector register file. */

#include <stdint.h>
#include "support.h"
#include "OMMX2.h"
#include "ommx2_emit.h"

#define OMMX2_BANK_SLOTS 64

struct ommx2_bank {
    uint32_t task;              /* the guest task pointer, 0 = free */
    uint32_t age;               /* the switch count at the last use (LRU) */
    uint8_t regs[256] __attribute__((aligned(16)));
};

static struct ommx2_bank banks[OMMX2_BANK_SLOTS];
struct ommx2_bank_ctl ommx2_bank_ctl;
static uint32_t clock_;
uint32_t ommx2_bank_switches, ommx2_bank_misses;

static struct ommx2_bank *bank_find(uint32_t task)
{
    for (int i = 0; i < OMMX2_BANK_SLOTS; i++)
        if (banks[i].task == task)
            return &banks[i];
    return 0;
}

static struct ommx2_bank *bank_alloc(uint32_t task)
{
    struct ommx2_bank *victim = &banks[0];
    for (int i = 0; i < OMMX2_BANK_SLOTS; i++)
    {
        if (banks[i].task == 0)
        {
            victim = &banks[i];
            break;
        }
        if ((int32_t)(banks[i].age - victim->age) < 0)
            victim = &banks[i];
    }
    victim->task = task;
    return victim;
}

void ommx2_bank_switch(uint32_t task, uint32_t execbase)
{
    ommx2_bank_ctl.execbase = execbase;
    if (task == ommx2_bank_ctl.owner || task == 0)
        return;
    ommx2_bank_switches++;
    clock_++;
    if (ommx2_bank_ctl.owner)
    {
        struct ommx2_bank *b = bank_find(ommx2_bank_ctl.owner);
        if (!b)
            b = bank_alloc(ommx2_bank_ctl.owner);
        b->age = clock_;
        ommx2_file_save(b->regs);
    }
    struct ommx2_bank *n = bank_find(task);
    if (n)
    {
        n->age = clock_;
        ommx2_file_load(n->regs);
    }
    else
    {
        ommx2_bank_misses++;
        ommx2_file_zero();
    }
    ommx2_bank_ctl.owner = task;
}

/* a guest reset or an enable: every slot free, nobody owns the registers, ExecBase to be read again */
void ommx2_bank_forget(void)
{
    for (int i = 0; i < OMMX2_BANK_SLOTS; i++)
        banks[i].task = 0;
    ommx2_bank_ctl.owner = 0;
    ommx2_bank_ctl.execbase = 0;
    clock_ = 0;
}
