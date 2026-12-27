// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Ordinary C99 6.7.4p7 inline definitions shared by the multi-TU linkage fixture (#5605).
#ifndef BUSTER_TEST_INLINE_LINKAGE_H
#define BUSTER_TEST_INLINE_LINKAGE_H

inline int il_twice(int x)
{
    return x * 2;
}

inline int il_plus_seven(int x)
{
    return x + 7;
}

inline int il_zero(void)
{
    return 41;
}

inline int il_extern_here(int x)
{
    return x - 3;
}

inline int il_plain_extern(int x)
{
    return x * 5 + 1;
}

inline int il_unused_ext(int x)
{
    return x + 100;
}

static inline int il_static_local(int x)
{
    return x * 3;
}

#endif
