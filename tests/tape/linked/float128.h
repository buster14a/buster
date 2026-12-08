// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4246: __float128 across calls, each side compiled by either compiler.

typedef __float128 Q;

typedef Q (*Late)(double a, double b, double c, double d, double e, double f, double g, double h, Q x, int k);

// The callee's.
Q add(Q a, Q b);
Q mix(int n, double d, Q a, long double e, Q b);
Q late(double a, double b, double c, double d, double e, double f, double g, double h, Q x, int k);
Q odd(double a, double b, double c, double d, double e, double f, double g, double h, double i, Q x, long k);
Q many(Q a, Q b, Q c, Q d, Q e, Q f, Q g, Q h, Q i, Q j);
Q sum(int n, ...);
Q after_doubles(int n, ...);
Q apply(Late f, Q x);
int operate(int n);

// The caller's, which the callee calls back.
Q caller_late(double a, double b, double c, double d, double e, double f, double g, double h, Q x, int k);
