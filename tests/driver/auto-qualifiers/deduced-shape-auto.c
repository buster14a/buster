// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Original #1844 fixture: C23's auto through a declarator its initializer doesn't fit, clang's incompatible-initializer
// error naming the placeholder `auto`; and a variable of no initializer, whose error names its qualified placeholder
// (`const auto`, `restrict auto`, `auto *`) as clang's does. The reader goes on past each.
int x;

int shaped(void)
{
    auto *p = 1;
    const auto **q = &x;
    const auto m;
    volatile auto n;
    auto restrict r;
    auto *s;
    auto ok = 2;
    int k = 1 << 40;
    return *p + **q + m + n + r + *s + ok + k;
}
