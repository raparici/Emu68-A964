/*
    Copyright © 2026 Ruben Aparicio (@raparici)

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

/* DE25-Nano: the C library calls a64/'s capstone needs in a freestanding image. */

#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include "support.h"

void putc_s(void *data, char c);                 /* a64/src/support.c */
void __attribute__((noreturn)) __assert_fail();  /* a64/src/support.c */

static void putc_sn(void *data, char c)
{
    if (c == 0) {
        **(char **)data = 0;
        return;
    }
    putc_s(data, c);
}

int snprintf(char *buf, size_t n, const char *format, ...)
{
    (void)n;
    char *p = buf;
    va_list v;
    va_start(v, format);
    vkprintf_raw(putc_sn, &p, format, v);
    va_end(v);
    return (int)(p - buf);
}

int fprintf(void *stream, const char *format, ...)
{
    (void)stream;
    va_list v;
    va_start(v, format);
    vkprintf(format, v);
    va_end(v);
    return 0;
}

int atoi(const char *s)
{
    int sign = 1, v = 0;
    while (*s == ' ' || *s == '\t') s++;
    if (*s == '-' || *s == '+') { if (*s == '-') sign = -1; s++; }
    while (*s >= '0' && *s <= '9') v = v * 10 + (*s++ - '0');
    return sign * v;
}

void __attribute__((noreturn)) __assert_func(const char *file, int line, const char *func, const char *expr)
{
    kprintf("[DE25] capstone assert: %s:%d %s: %s\n", file, line, func ? func : "", expr);
    __assert_fail();
}
