// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

int g(int* p) __attribute__((nonnull));

int g(int* p)
{
    return p == 0;
}
