// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints every function of builtin_args.c; the values suite builds this with clang.
#define _GNU_SOURCE
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>

struct ba_bits
{
    unsigned low : 3;
    int high : 7;
};

int ba_va_end_postinc(int, ...);
int ba_va_end_index(int, ...);
int ba_va_end_call(int, ...);
int ba_va_end_comma(int, ...);
int ba_va_end_plain(int, ...);
long ba_lists(int n, ...);
int ba_expect_postinc(int);
int ba_expect_condition(int);
int ba_expect_call(int, int);
int ba_expect_deep(int, int);
int ba_expect_nested(int, int);
int ba_expect_lvalues(int*, struct ba_bits*, signed char*);
long ba_expect_wide(long, long);
int ba_expect_long(int);
int ba_expect_unevaluated(int);
int ba_expect_plain(int, int);
int ba_any_scalar(int);
int ba_any_sixteen(int);
int ba_any_vector(int);
int ba_any_fallback(int);
int ba_any_undefined(int);
int ba_any_types(int);
int ba_any_builtins(int);

struct ba_vmember
{
    volatile int v;
    volatile int bits : 5;
};

int ba_vol_name(int);
int ba_vol_name_sum(int);
int ba_vol_long_double(int);
int ba_vol_dot(int);
int ba_vol_bits(int, struct ba_vmember*);
int ba_vol_deref(int, volatile int*);
int ba_vol_subscript(int, volatile signed char*);
int ba_vol_va_end(int, ...);
int ba_vol_unread(int);

#define PAGE _Alignas(4096)
PAGE volatile int ba_vol_int = 1;
PAGE volatile int ba_vol_typedef = 2;
PAGE volatile long double ba_vol_ld = 3.0L;
PAGE struct ba_vmember ba_vol_member = { 4, 5 };
PAGE va_list* volatile ba_vol_list = (va_list*)&ba_vol_int;
PAGE char ba_vol_end[4096] = { 1 };

static volatile sig_atomic_t faults;

// The first access to a closed page counts and opens every page.
static void on_fault(int sig)
{
    faults += 1;
    if (faults > 1 || mprotect((void*)&ba_vol_int, 5 * 4096, PROT_READ | PROT_WRITE) != 0)
    {
        _Exit(sig);
    }
}

static void close_pages(void)
{
    faults = 0;
    if (mprotect((void*)&ba_vol_int, 5 * 4096, PROT_NONE) != 0)
    {
        abort();
    }
}

#define SHOW(call)                                  \
    do                                              \
    {                                               \
        close_pages();                              \
        const int value = (call);                   \
        printf(" %d/%d", value, (int)faults);       \
    } while (0)

static void show_volatile(int n, ...)
{
    va_list spare;
    va_start(spare, n);
    ba_vol_list = &spare;
    printf("volatile");
    SHOW(ba_vol_name(11));
    SHOW(ba_vol_name_sum(12));
    SHOW(ba_vol_long_double(13));
    SHOW(ba_vol_dot(14));
    SHOW(ba_vol_bits(15, &ba_vol_member));
    SHOW(ba_vol_deref(16, &ba_vol_int));
    SHOW(ba_vol_subscript(17, (volatile signed char*)&ba_vol_int));
    SHOW(ba_vol_va_end(1, 18));
    SHOW(ba_vol_unread(19));
    printf("\n");
}

int main(void)
{
    signal(SIGSEGV, on_fault);
    show_volatile(0);
    int p[2] = { 3, 4 };
    struct ba_bits s = { 5, -6 };
    signed char c[4] = { 1, 2, -3, 4 };
    printf("va_end %d %d %d %d %d\n", ba_va_end_postinc(1, 4), ba_va_end_index(1, 5), ba_va_end_call(1, 6),
           ba_va_end_comma(1, 7), ba_va_end_plain(1, 8));
    printf("lists %ld\n", ba_lists(2, 3, 4.5));
    printf("expect %d %d %d %d %d\n", ba_expect_postinc(10), ba_expect_postinc(1), ba_expect_condition(5),
           ba_expect_call(6, 7), ba_expect_deep(9, 2));
    printf("expect %d %d %ld %d %d %d\n", ba_expect_nested(8, 3), ba_expect_lvalues(p, &s, c),
           ba_expect_wide(1l << 33, 5), ba_expect_long(6), ba_expect_unevaluated(3), ba_expect_plain(4, 9));
    printf("any %d %d %d %d\n", ba_any_scalar(5), ba_any_sixteen(4), ba_any_vector(6), ba_any_fallback(7));
    printf("any %d %d %d\n", ba_any_undefined(8), ba_any_types(9), ba_any_builtins(10));
    return 0;
}
