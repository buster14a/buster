// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// #4329: an aligned(N) typedef below its type's alignment lowers the alignment for the typedef's name. Sizes,
// alignments and member offsets as clang lays them out.

typedef __attribute__((aligned(1))) unsigned long long u;
typedef int i2 __attribute__((aligned(2)));
typedef double d4 __attribute__((aligned(4)));
typedef float v4u __attribute__((vector_size(16), aligned(1)));
typedef float v4 __attribute__((vector_size(16)));
typedef v4 v4w __attribute__((aligned(4)));
typedef u u_again;
typedef const u cu;

struct X
{
    long a;
    char b;
};

typedef struct X S1 __attribute__((aligned(1)));
typedef __attribute__((aligned(2))) struct X S2;

struct s
{
    char c;
    u v;
};

struct many
{
    char c;
    i2 i;
    char d;
    d4 f;
    char e;
    u_again arr[2];
    char g;
    cu k;
};

struct vectors
{
    char c;
    v4u v;
    char d;
    v4w w;
};

struct records
{
    char c;
    S1 one;
    char d;
    S2 two;
};

union un
{
    char c[3];
    u v;
};

struct tail
{
    u v;
    char c;
};

#define FIELD(type, member) __builtin_offsetof(type, member)

long run(long x)
{
    typedef long __attribute__((aligned(2))) block_long;
    struct block
    {
        char c;
        block_long l;
    };
    const long values[] = {
        (long)_Alignof(u),
        (long)sizeof(u),
        (long)sizeof(struct s),
        (long)_Alignof(struct s),
        (long)FIELD(struct s, v),
        (long)_Alignof(i2),
        (long)_Alignof(d4),
        (long)_Alignof(u[3]),
        (long)sizeof(u[3]),
        (long)_Alignof(u_again),
        (long)_Alignof(cu),
        (long)sizeof(struct many),
        (long)_Alignof(struct many),
        (long)FIELD(struct many, i),
        (long)FIELD(struct many, d),
        (long)FIELD(struct many, f),
        (long)FIELD(struct many, arr),
        (long)FIELD(struct many, g),
        (long)FIELD(struct many, k),
        (long)_Alignof(v4u),
        (long)_Alignof(v4w),
        (long)sizeof(struct vectors),
        (long)_Alignof(struct vectors),
        (long)FIELD(struct vectors, v),
        (long)FIELD(struct vectors, w),
        (long)_Alignof(S1),
        (long)sizeof(S1),
        (long)_Alignof(S2),
        (long)sizeof(struct records),
        (long)FIELD(struct records, one),
        (long)FIELD(struct records, two),
        (long)sizeof(union un),
        (long)_Alignof(union un),
        (long)sizeof(struct tail),
        (long)sizeof(struct tail[2]),
        (long)_Alignof(block_long),
        (long)sizeof(struct block),
        (long)FIELD(struct block, l),
    };
    unsigned long result = (unsigned long)x;
    for (unsigned long i = 0; i < sizeof(values) / sizeof(values[0]); i += 1)
    {
        result = result * 37u + (unsigned long)values[i];
    }
    return (long)(result >> 1);
}
