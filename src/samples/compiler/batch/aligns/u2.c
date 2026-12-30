// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

#include "one.h"
_Static_assert(_Alignof(al_x) == 4 && _Alignof(al_y) == 32 && _Alignof(al_z) == 8, "aligns wrong");
_Static_assert(_Alignof(al_s.m) == 16 && _Alignof(al_s.in) == 4, "aligns wrong");
int f(void)
{
    return al_header();
}
const char al_text[] = "aligns right";
