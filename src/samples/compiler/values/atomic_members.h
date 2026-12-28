// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The structs of atomic_members.c and its harness: X(a, b, c) for 320 numbers, and struct Mabc with the size of its first member by them.
#pragma once

#define TENS(X, a, b) X(a, b, 0) X(a, b, 1) X(a, b, 2) X(a, b, 3) X(a, b, 4) X(a, b, 5) X(a, b, 6) X(a, b, 7) X(a, b, 8) X(a, b, 9)
#define HUNDREDS(X, a) TENS(X, a, 0) TENS(X, a, 1) TENS(X, a, 2) TENS(X, a, 3) TENS(X, a, 4) TENS(X, a, 5) TENS(X, a, 6) TENS(X, a, 7) TENS(X, a, 8) TENS(X, a, 9)
#define EACH(X) HUNDREDS(X, 1) HUNDREDS(X, 2) HUNDREDS(X, 3) TENS(X, 4, 0) TENS(X, 4, 1)

#define DECLARE(a, b, c)            \
    struct M##a##b##c               \
    {                               \
        char pad[a##b##c % 7 + 1];  \
        int m0;                     \
        short m1, m2;               \
        long m3;                    \
        char gap[a##b##c % 13 + 1]; \
        short m7;                   \
        int m8, m9, m10, m11;       \
        struct                      \
        {                           \
            char before;            \
            int n;                  \
        } in;                       \
        long m12;                   \
        char m13, m14;              \
        int m15;                    \
    };
EACH(DECLARE)
