// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// An assignment in a static initializer (#4714): clang says "initializer element is not a compile-time constant".
int run(void)
{
    static int s = s = 3;
    return s;
}
