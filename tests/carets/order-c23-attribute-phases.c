// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

[[gnu::unknown, gnu::mode(BOGUS)]] int a, b;
[[gnu::mode(BOGUS)]] [[gnu::unknown]] int c;
int d [[gnu::mode(-1), gnu::unknown]];
[[gnu::unknown, gnu::mode(-1)]] int e;
[[gnu::unknown, gnu::mode(1+), gnu::mode(BOGUS)]] int f;
[[gnu::unknown, gnu::mode(BOGUS)]] int g[unknown_bound];
float v [[gnu::mode(V4SI), gnu::unknown]];
[[clang::unknown, gnu::unknown, gnu::mode(BOGUS)]] int j;
int h [[gnu::mode(1)]] __attribute__((alias("x")));
void fun(void) { int i [[gnu::mode(1)]] __attribute__((weakref("x"))); }
[[gnu::mode(QI), gnu::unused]] int keep;
_Static_assert(sizeof keep == 1, "mode still applies");
int next = missing;
