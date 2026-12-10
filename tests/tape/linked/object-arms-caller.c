// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4252: this caller is cross-linked with the other compiler's callee (object-arms-callee.c): the conditionals' values
// are clang 23's, at -O0 and at -O2.

long object_arms_run(long x);

int main(void)
{
    const int first = object_arms_run(1) != -2580858666968159285L;
    const int second = object_arms_run(-7) != 5452858975197094613L;
    return first | second << 1;
}
