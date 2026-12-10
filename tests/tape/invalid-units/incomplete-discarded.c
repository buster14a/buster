// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// An object of an incomplete record type cast to void (#4720): clang says "incomplete type where a complete type is required".
struct I;
void run(struct I *p)
{
    (void)*p;
}
