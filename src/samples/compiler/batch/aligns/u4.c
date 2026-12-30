// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

#include "one.h"
int own;
_Static_assert(_Alignof(own) == 4 && _Alignof(al_x) == 4 && _Alignof(al_y) == 32, "aligns wrong");
extern int own ALIGNED(64);
_Static_assert(_Alignof(own) == 64, "aligns wrong");
int f(void)
{
    return al_header();
}
const char al_text[] = "aligns right";
