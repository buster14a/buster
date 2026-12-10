// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4701: the C frame a C++ throw passes through (cleanup_exceptions_thrower.cpp): its cleanup variable's
// function runs at the landing pad before the catch. Built with -fexceptions by the full pipeline and by
// clang; outputs compared.

int printf(const char* format, ...);

static void cleanup(int* value)
{
    printf("cleanup %d\n", *value);
}

void boom(void);

int run(void)
{
    int value __attribute__((cleanup(cleanup))) = 7;
    boom();
    return value;
}
