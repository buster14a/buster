// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The types and functions of the over-aligned argument fixture (#6029).

#ifndef BUSTER_TEST_ALIGNED_ARGS_H
#define BUSTER_TEST_ALIGNED_ARGS_H

typedef struct AaMem AaMem;
struct AaMem
{
    long v[3];
};

typedef struct Aa16 Aa16;
struct Aa16
{
    _Alignas(16) long v[4];
};

typedef struct Aa32 Aa32;
struct Aa32
{
    _Alignas(32) int k;
};

typedef struct AaWide AaWide;
struct AaWide
{
    _Alignas(32) double v[4];
    int k;
};

typedef struct Aa64 Aa64;
struct Aa64
{
    _Alignas(64) int k;
    signed char c[70];
};

typedef struct AaPage AaPage;
struct AaPage
{
    _Alignas(4096) int k;
};

typedef struct AaAttr AaAttr;
struct __attribute__((aligned(32))) AaAttr
{
    short k;
};

typedef struct AaNest AaNest;
struct AaNest
{
    char c;
    Aa32 in;
};

typedef union AaUnion AaUnion;
union AaUnion
{
    _Alignas(32) long k;
    char c[33];
};

typedef struct AaBig AaBig;
struct AaBig
{
    long v[300];
};

typedef double AaVec __attribute__((vector_size(32)));

long aa_first(AaWide s, int n);
long aa_after_registers(int a, int b, int c, int d, int e, int f, int g, AaWide s, int h);
long aa_mixed(Aa16 a, AaWide s, AaMem m, Aa64 t, long l, Aa32 u);
long aa_after_memory(AaMem m, AaWide s);
long aa_after_doubles(double a, double b, double c, double d, double e, double f, double g, double h, double i, Aa32 t, double j);
long aa_page(AaMem m, AaPage s, long l);
long aa_far(AaBig b, AaMem m, Aa32 t);
long aa_kinds(AaAttr a, AaNest n, AaUnion u);
long aa_long_doubles(long double x, Aa32 t, int a, int b, int c, int d, int e, int f, long double y, int g, Aa64 s);
long aa_vector(int a, AaVec v, AaMem m);
long aa_local_above(Aa32 t, int n);
long aa_local_below(Aa64 t, int n);
long aa_locals(Aa32 t, int n);
long aa_recurse(Aa32 t, int n);
long aa_old_style();
AaMem aa_result(int a, AaWide s);
long aa_variadic(int n, ...);
long aa_variadic_named(Aa32 t, int n, ...);
long aa_variadic_local(Aa64 t, int n, ...);
long aa_variadic_far(AaBig b, int n, ...);

void aa_report(int n);

#endif
