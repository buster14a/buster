// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4329: records with members of aligned(N) typedefs below their types' alignment, passed, returned and shared as
// objects between a caller and a callee each compiler builds. A member off its original type's alignment makes its
// record memory's; one at it keeps the record's register classes.

typedef __attribute__((aligned(1))) unsigned long long u;
typedef short s1 __attribute__((aligned(1)));
typedef int i2 __attribute__((aligned(2)));
typedef double d4 __attribute__((aligned(4)));
typedef float v4u __attribute__((vector_size(16), aligned(1)));

struct Off
{
    char c;
    u v;
};

struct At
{
    u v;
    char c;
};

struct Short
{
    char c;
    s1 h;
};

struct Int2
{
    short s;
    i2 i;
};

struct Dbl
{
    int i;
    d4 d;
};

struct X
{
    long a;
    char b;
};

typedef struct X S1 __attribute__((aligned(1)));

struct Vec
{
    char c;
    v4u v;
};

extern struct Off shared_off;
extern struct Dbl shared_dbl;
extern u shared_u[3];
// (A record holding a vector isn't passed by value on the path: struct Vec is shared as an object.)
extern struct Vec shared_vec;

long take_off(long before, struct Off value, long after);
long take_at(long before, struct At value, long after);
long take_short(long before, struct Short value, long after);
long take_int2(long before, struct Int2 value, long after);
long take_dbl(long before, struct Dbl value, double after);
long take_s1(long before, S1 value, long after);
u take_u(u first, s1 second, d4 third);

struct Off give_off(long seed);
struct At give_at(long seed);
struct Short give_short(long seed);
struct Int2 give_int2(long seed);
struct Dbl give_dbl(long seed);
S1 give_s1(long seed);
