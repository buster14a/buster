// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// A u8 literal converted to a pointer to char (#4591): silent before C23; clang's -Wpointer-sign in C23, whose literal
// is an array of unsigned char, so there the tape path leaves the unit to the full pipeline, which says it.
static const char* p = u8"x";

long run(long x)
{
    return x + p[0];
}
