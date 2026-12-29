// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

#include "one.h"
// Raises each of the header's.
extern int al_x ALIGNED(64);
extern int al_y ALIGNED(128);
extern int al_z ALIGNED(64);
_Static_assert(_Alignof(al_x) == 64 && _Alignof(al_y) == 128 && _Alignof(al_z) == 64, "aligns wrong");
int f(void)
{
    return al_header();
}
const char al_text[] = "aligns right";
