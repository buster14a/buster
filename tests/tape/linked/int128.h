// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4246: 128-bit integers across calls, each side compiled by either compiler.

typedef __int128 i128;
typedef unsigned __int128 u128;

typedef u128 (*Late)(long a, long b, long c, long d, long e, u128 x, long f);

// The callee's.
i128 pair(i128 a, long b, u128 c);
u128 late(long a, long b, long c, long d, long e, u128 x, long f);
u128 spilled(long a, long b, long c, long d, u128 x, u128 y, i128 z, long e);
u128 odd(long a, long b, long c, long d, long e, long f, long g, u128 x, long h);
u128 sum(int n, ...);
u128 apply(Late f, u128 x);
int operate(int n);

// The caller's, which the callee calls back.
u128 caller_late(long a, long b, long c, long d, long e, u128 x, long f);
