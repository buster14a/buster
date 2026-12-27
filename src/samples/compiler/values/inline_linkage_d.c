// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// C99 6.7.4p7: an `extern inline` definition and an inline definition after an `extern inline` declaration are
// external definitions (#5605).
extern inline int il_direct(int x)
{
    return x * 11;
}

extern inline int il_predecl(int x);
inline int il_predecl(int x)
{
    return x * 13;
}

int il_direct_caller(int x)
{
    return il_direct(x) + il_predecl(x);
}
