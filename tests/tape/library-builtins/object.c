// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// An object named as a builtin (#4744): clang says "redefinition of '__builtin_memcpy' as different kind of symbol",
// under -w too.
int __builtin_memcpy;
long run(long x)
{
    return x;
}
