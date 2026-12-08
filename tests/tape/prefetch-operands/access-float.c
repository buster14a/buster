// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
void run(void* p)
{
    __builtin_prefetch(p, (int)(0.5 + 0.5));
}
