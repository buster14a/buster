// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// always_inline functions that are C17 inline definitions (6.7.4p7), shared by the units of the linkage fixture (#6080). Each
// unit has bodies of its own by AL_UNIT, so that a result says whose body ran.
#ifndef BUSTER_TEST_ALWAYS_LINKAGE_H
#define BUSTER_TEST_ALWAYS_LINKAGE_H

#define AI inline __attribute__((always_inline))

// No unit defines it.
AI int al_only(int x)
{
    int r = AL_UNIT;
    for (int i = 0; i < x; i++)
    {
        if (i == 5) return r;
        r += i * x;
    }
    return r;
}

// Its attribute is on a declaration of its own.
AI int al_declared(int x);
inline int al_declared(int x)
{
    return x < 0 ? -AL_UNIT : x * AL_UNIT;
}

// Unit b has the external definition, for its address.
AI int al_address(int x)
{
    return x * 3 + AL_UNIT;
}

// Unit a has the external definition, by a declaration behind some of its calls.
AI int al_later(int x)
{
    return x * 5 + AL_UNIT;
}

AI int al_unused(int x)
{
    return x;
}

#endif
