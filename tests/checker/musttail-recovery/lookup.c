// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

int callee(int);

int run(int x)
{
    [[clang::musttail(missing)]] return callee(x);
}

int later(void)
{
    return missing_after;
}
