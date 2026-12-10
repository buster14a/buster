// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// va_arg of an incomplete type (#4719, #4720): clang's error.
struct I;
void run(int n, ...)
{
    __builtin_va_list ap;
    __builtin_va_start(ap, n);
    (void)__builtin_va_arg(ap, struct I);
    __builtin_va_end(ap);
}
