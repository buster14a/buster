// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// A pointer to a function that returns passed as a pointer to a noreturn one (#4720): clang's -Wincompatible-function-pointer-types, an error.
typedef void (*FP)(void);
void take(void (*p)(void) __attribute__((noreturn)));
void run(FP v)
{
    take(v);
}
