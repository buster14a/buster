// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// A library printf whose declaration gives only a nonnull attribute, as glibc gives fprintf (#4382): no header.
int printf(const char*, ...) __attribute__((nonnull(1)));

long run(long x)
{
    printf("%s", 1);
    return x;
}
