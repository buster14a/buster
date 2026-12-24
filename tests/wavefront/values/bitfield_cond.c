// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// A bit-field as the condition of `if`, `while`, `for` and `do` (#6260), of each width: a test of its low 32 bits alone takes
// a field for zero that isn't. The fields begin a unit, end one, or lie at bit 3 of a packed struct, where a type word holds
// the width in another form. bitfield_cond_main.c sets the fields and prints what each condition decided.

#define BC_FUNCTION(NAME, W) \
    int bc_test_##NAME(const void* memory) \
    { \
        const struct NAME* const p = memory; \
        int result = 0; \
        if (p->f) \
        { \
            result |= 1; \
        } \
        while (p->f) \
        { \
            result |= 2; \
            break; \
        } \
        for (; p->f;) \
        { \
            result |= 4; \
            break; \
        } \
        do \
        { \
            result += 8; \
            if (result >= 16) \
            { \
                break; \
            } \
        } while (p->f); \
        if (result, p->f) \
        { \
            result |= 32; \
        } \
        if (!p->f) \
        { \
            result |= 64; \
        } \
        return result; \
    }

#include "bitfield_cond.h"
