// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

#include "one.h"
int own ALIGNED(32);
int f(void)
{
    char al_x ALIGNED(2);
    _Static_assert(_Alignof(al_x) == 2 && _Alignof(own) == 32, "aligns wrong");
    return al_header();
}
_Static_assert(_Alignof(al_x) == 4, "aligns wrong");
const char al_text[] = "aligns right";
