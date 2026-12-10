// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// GNU's spelling of maybe_unused is an attribute clang doesn't know (-Wunknown-attributes, #4673): the path leaves.
int maybe_unused_spelling(void)
{
    __attribute__((maybe_unused)) int maybe = 0;
    return maybe;
}
