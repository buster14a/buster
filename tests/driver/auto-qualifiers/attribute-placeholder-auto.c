// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Original #1844 fixture: C23's auto with a function type's or a pointer type's attribute, which clang ignores with its
// warning naming the undeduced placeholder `auto` with its qualifiers and declarator.
int x;

int ignored(void)
{
    auto __attribute__((ms_abi)) a = 1;
    const auto __attribute__((cdecl)) b = 2;
    auto __attribute__((ms_abi)) *c = &x;
    auto __attribute__((objc_gc(weak))) d = 3;
    return a + b + *c + d;
}
