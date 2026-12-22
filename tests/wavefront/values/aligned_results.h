// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The types and functions of the over-aligned result fixture (#6043).

#ifndef BUSTER_TEST_ALIGNED_RESULTS_H
#define BUSTER_TEST_ALIGNED_RESULTS_H

typedef struct ArMem ArMem;
struct ArMem
{
    long v[3];
};

typedef struct ArBig ArBig;
struct ArBig
{
    long v[14];
};

typedef struct Ar32 Ar32;
struct Ar32
{
    _Alignas(32) int k;
    unsigned low : 5;
    int high : 11;
};

typedef struct ArWide ArWide;
struct ArWide
{
    _Alignas(32) double v[4];
    int k;
};

typedef struct Ar64 Ar64;
struct Ar64
{
    _Alignas(64) int k;
    signed char c[70];
};

typedef struct ArPage ArPage;
struct ArPage
{
    _Alignas(4096) int k;
};

typedef struct ArAttr ArAttr;
struct __attribute__((aligned(32))) ArAttr
{
    short k;
};

typedef struct ArNest ArNest;
struct ArNest
{
    char c;
    Ar32 in[3];
};

typedef union ArUnion ArUnion;
union ArUnion
{
    _Alignas(32) long k;
    char c[33];
};

typedef double ArVec __attribute__((vector_size(32)));

Ar32 ar_32(int n);
ArWide ar_wide(double x);
Ar64 ar_64(int n);
ArPage ar_page(int n);
ArAttr ar_attr(int n);
ArNest ar_nest(int n);
ArUnion ar_union(int n);
ArWide ar_sum(ArWide a, ArWide b);
ArWide ar_after_registers(int a, int b, int c, int d, int e, int f, int g, ArMem m, Ar64 t);
Ar64 ar_unnamed(int n, ...);
Ar32 ar_recurse(int n);
ArWide ar_old_style();
ArMem ar_mem(int n);

extern unsigned long ar_misaligned;
void ar_note(const void* object, unsigned long align);
long ar_values(const double* v);
long ar_elements(const Ar32* e, int n);

void ar_report(int n);

#endif
