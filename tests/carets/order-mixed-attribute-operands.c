// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

typedef int CounterType;
extern int operand;

#if __STDC_VERSION__ >= 202311L
int a __attribute__((mode(sizeof printf), mode((const CountreType)operand)));
#endif
int b __attribute__((mode((const CounterType)operand), mode(sizeof scanf)));
int c [[gnu::mode((const CounterType)operand), gnu::mode(sizeof snprintf)]];
int d __attribute__((mode(-1), mode(sizeof unknown_operand)));
int e [[gnu::mode(-1), gnu::mode(sizeof __builtin_popcount)]];

int keep __attribute__((mode(QI), unused));
_Static_assert(sizeof keep == 1, "mode still applies");
int next = missing;
