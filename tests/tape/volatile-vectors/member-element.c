// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// An element written in a volatile vector member (#4722): clang reads, inserts and stores the vector whole, which the
// full pipeline refuses ("unsupported: element access through volatile vectors"), so the unit leaves the tape path.
typedef float V4 __attribute__((vector_size(16)));
struct S
{
    volatile V4 v;
};
struct S s;
void run(float x)
{
    s.v[1] = x;
}
