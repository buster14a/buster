// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Original #1844 fixture: C23's auto declarators that deduce differently keep their initializers' warnings before the
// declaration's error, including the mismatched declarator's own warning where a later statement uses it.
int used(char c)
{
    auto d = c + "b", e = 2;
    return e;
}

int later(char c)
{
    auto d = c + "b", e = 2, f = c + "x";
    return e + (f != 0);
}

int mismatched(char c)
{
    auto e = 2, d = c + "b";
    return d != 0;
}
