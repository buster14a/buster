// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// A builtin defined (#4721): clang says "definition of builtin function".
long __builtin_expect(long a, long b)
{
    return a + b;
}
