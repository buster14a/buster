// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The volatile operands and the pages the harness protects belong to one object.

#ifndef BUSTER_TEST_EMPTY_ASM_H
#define BUSTER_TEST_EMPTY_ASM_H

#include <stddef.h>

typedef struct EaPages EaPages;
struct EaPages
{
    _Alignas(4096) volatile int i;
    _Alignas(4096) volatile __int128 wide;
    _Alignas(4096) volatile double d;
};

_Static_assert(_Alignof(EaPages) == 4096 && sizeof(EaPages) == 3 * 4096, "three whole pages");
_Static_assert(offsetof(EaPages, i) == 0 && offsetof(EaPages, wide) == 4096 && offsetof(EaPages, d) == 8192,
               "one operand per page");

extern EaPages ea_pages;

#endif
