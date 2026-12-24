// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// What builtin_convert.c and builtin_convert_main.c share: the argument types, each with the group of values that it can have.
enum { BC_TRUTH, BC_SIGNED, BC_UNSIGNED, BC_WIDE, BC_FLOATING };

#define BC_TYPES(X)                                                                                                                       \
    X(b, _Bool, BC_TRUTH) X(c, char, BC_SIGNED) X(sc, signed char, BC_SIGNED) X(uc, unsigned char, BC_UNSIGNED) X(s, short, BC_SIGNED)    \
    X(us, unsigned short, BC_UNSIGNED) X(i, int, BC_SIGNED) X(u, unsigned, BC_UNSIGNED) X(l, long, BC_WIDE) X(ul, unsigned long, BC_WIDE) \
    X(ll, long long, BC_WIDE) X(ull, unsigned long long, BC_WIDE) X(x, __int128, BC_WIDE) X(ux, unsigned __int128, BC_WIDE)               \
    X(f, float, BC_FLOATING) X(d, double, BC_FLOATING) X(ld, long double, BC_FLOATING) X(cf, _Complex float, BC_FLOATING)                 \
    X(cd, _Complex double, BC_FLOATING) X(cl, _Complex long double, BC_FLOATING)

typedef struct BcCase BcCase;
struct BcCase
{
    const char* builtin;
    const char* type;
    long long (*call)(const void* operand);
    int group;
};

typedef struct BcFields BcFields;
struct BcFields
{
    unsigned a : 3;
    int b : 5;
    _Bool c : 1;
    long d : 33;
    unsigned long e : 40;
};
