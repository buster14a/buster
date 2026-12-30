// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints the values of param_align.c (#6624) and tests bidirectional Clang <-> Buster ABI calls
// across plain prototypes and aligned-parameter definitions (ordinary, variadic, >12 stack args, old-style).

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>

typedef int PaV8i __attribute__((vector_size(32)));

int param_align_values(long* out);

// Plain matching prototypes for annotated definitions compiled in param_align.c (Clang caller -> Buster callee).
int pa_abi_buster_plain(int adj0, PaV8i p, int adj1);
int pa_abi_buster_var(int adj0, PaV8i p, int adj1, int n, ...);
int pa_abi_buster_stk14(
    long g1, long g2, long g3, long g4, long g5, long g6,
    long s1, long s2, long s3, long s4, long s5, long s6, long s7,
    long s8, long s9, long s10, long s11, long s12, long s13, long s14,
    PaV8i p, int adj1);
int pa_abi_buster_kr();

static volatile uintptr_t pa_main_sink;

__attribute__((noinline)) static uintptr_t pa_main_hide(const volatile void* p)
{
    pa_main_sink = (uintptr_t)p;
    return pa_main_sink;
}

static int pa_main_v8_eq(PaV8i v, int base)
{
    return v[0] == base && v[1] == base + 1 && v[2] == base + 2 && v[3] == base + 3 &&
           v[4] == base + 4 && v[5] == base + 5 && v[6] == base + 6 && v[7] == base + 7;
}

// Annotated definitions compiled here with Clang, called from param_align.c via plain prototypes (Buster caller -> Clang callee).
__attribute__((noinline)) int pa_abi_clang_plain(int adj0, PaV8i p __attribute__((aligned(64))), int adj1)
{
    _Alignas(128) int loc[4] = { 101, 102, 103, 104 };
    volatile int ord = adj0 * 10 + adj1;
    const int addr_ok = (pa_main_hide(&p) % 64u == 0u) && (_Alignof(p) == 64u) &&
                        (pa_main_hide(loc) % 128u == 0u) && (_Alignof(loc) == 128u);
    const int lanes_ok = pa_main_v8_eq(p, 7);
    int* const pp = (int*)&p;
    pp[0] += 100;
    p[7] += 200;
    loc[0] += 50;
    return addr_ok && lanes_ok && (p[0] == 107) && (p[7] == 214) &&
           (loc[0] == 151 && loc[3] == 104) && (ord == adj0 * 10 + adj1) && (adj0 == 19) && (adj1 == 23);
}

__attribute__((noinline)) int pa_abi_clang_var(int adj0, PaV8i p __attribute__((aligned(64))), int adj1, int n, ...)
{
    _Alignas(128) int loc[4] = { 201, 202, 203, 204 };
    volatile int ord = adj0 + adj1;
    va_list ap;
    va_start(ap, n);
    int acc = 0;
    for (int i = 0; i < n; i += 1)
    {
        acc += va_arg(ap, int);
    }
    va_end(ap);
    const int addr_ok = (pa_main_hide(&p) % 64u == 0u) && (_Alignof(p) == 64u) &&
                        (pa_main_hide(loc) % 128u == 0u) && (_Alignof(loc) == 128u);
    const int lanes_ok = pa_main_v8_eq(p, 7);
    int* const pp = (int*)&p;
    pp[2] += 300;
    p[5] += 400;
    loc[1] += 70;
    return addr_ok && lanes_ok && (acc == 60) && (p[2] == 309) && (p[5] == 412) &&
           (loc[0] == 201 && loc[1] == 272 && loc[3] == 204) && (ord == adj0 + adj1) && (adj0 == 19) && (adj1 == 23);
}

__attribute__((noinline)) int pa_abi_clang_stk14(
    long g1, long g2, long g3, long g4, long g5, long g6,
    long s1, long s2, long s3, long s4, long s5, long s6, long s7,
    long s8, long s9, long s10, long s11, long s12, long s13, long s14,
    PaV8i p __attribute__((aligned(64))), int adj1)
{
    _Alignas(128) int loc[4] = { 301, 302, 303, 304 };
    const long sum = g1 + g2 + g3 + g4 + g5 + g6 +
                     s1 + s2 + s3 + s4 + s5 + s6 + s7 + s8 + s9 + s10 + s11 + s12 + s13 + s14;
    volatile long ord = sum + adj1;
    const int addr_ok = (pa_main_hide(&p) % 64u == 0u) && (_Alignof(p) == 64u) &&
                        (pa_main_hide(loc) % 128u == 0u) && (_Alignof(loc) == 128u);
    const int lanes_ok = pa_main_v8_eq(p, 7);
    int* const pp = (int*)&p;
    pp[1] += 500;
    p[6] += 600;
    loc[2] += 80;
    return addr_ok && lanes_ok && (sum == 210L) && (adj1 == 29) && (ord == 239L) &&
           (p[1] == 508) && (p[6] == 613) && (loc[0] == 301 && loc[2] == 383 && loc[3] == 304);
}

__attribute__((noinline)) static long pa_main_cross_depth(int depth)
{
    volatile char pad[16];
    pad[0] = (char)depth;
    long ok = 1;
    if (depth > 0)
    {
        ok = pa_main_cross_depth(depth - 1);
    }
    else
    {
        PaV8i v = { 7, 8, 9, 10, 11, 12, 13, 14 };
        ok &= pa_abi_buster_plain(19, v, 23) && pa_main_v8_eq(v, 7);
        ok &= pa_abi_buster_var(19, v, 23, 3, 10, 20, 30) && pa_main_v8_eq(v, 7);
        ok &= pa_abi_buster_stk14(1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, v, 29) &&
              pa_main_v8_eq(v, 7);
        ok &= pa_abi_buster_kr(v) && pa_main_v8_eq(v, 7);
    }
    (void)pad[0];
    return ok;
}

int main(void)
{
    long values[32];
    const int n = param_align_values(values);
    for (int i = 0; i < n; i += 1)
    {
        printf("param_align %d %ld\n", i, values[i]);
    }
    long cross_ok = 1;
    for (int d = 0; d < 8; d += 1)
    {
        cross_ok &= pa_main_cross_depth(d);
    }
    printf("param_align cross %ld\n", cross_ok);
    return 0;
}
