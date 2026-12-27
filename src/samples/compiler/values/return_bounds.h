// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The types of return_bounds.c and return_bounds_main.c (#6257): what a function returns in rax and rdx, whole or in part.

#pragma once

// 1 to 16 bytes in general registers.
#define RB_CHARS(N) \
    typedef struct RbChars##N RbChars##N; \
    struct RbChars##N \
    { \
        unsigned char bytes[N]; \
    };

// 1 to 7 bytes in rax after a double in xmm0.
#define RB_DOUBLE(N) \
    typedef struct RbDouble##N RbDouble##N; \
    struct __attribute__((packed)) RbDouble##N \
    { \
        double first; \
        unsigned char bytes[N]; \
    };

// 1 to 7 bytes in rax after an eightbyte that holds nothing, and so is in no register.
#define RB_HOLE(N) \
    typedef struct RbHole##N RbHole##N; \
    struct __attribute__((packed)) RbHole##N \
    { \
        long : 64; \
        unsigned char bytes[N]; \
    };

RB_CHARS(1)
RB_CHARS(2)
RB_CHARS(3)
RB_CHARS(4)
RB_CHARS(5)
RB_CHARS(6)
RB_CHARS(7)
RB_CHARS(8)
RB_CHARS(9)
RB_CHARS(10)
RB_CHARS(11)
RB_CHARS(12)
RB_CHARS(13)
RB_CHARS(14)
RB_CHARS(15)
RB_CHARS(16)
RB_DOUBLE(1)
RB_DOUBLE(2)
RB_DOUBLE(3)
RB_DOUBLE(4)
RB_DOUBLE(5)
RB_DOUBLE(6)
RB_DOUBLE(7)
RB_HOLE(1)
RB_HOLE(2)
RB_HOLE(3)
RB_HOLE(4)
RB_HOLE(5)
RB_HOLE(6)
RB_HOLE(7)

typedef struct RbInts RbInts;
struct RbInts
{
    int values[3];
};

typedef struct RbShorts RbShorts;
struct RbShorts
{
    short values[5];
};

typedef struct RbMixed RbMixed;
struct __attribute__((packed)) RbMixed
{
    float x;
    int y;
    char z;
};

// A float after the general register, whose load has the right width by its own.
typedef struct RbTail RbTail;
struct __attribute__((packed)) RbTail
{
    long first;
    float last;
};

typedef union RbUnion RbUnion;
union __attribute__((packed)) RbUnion
{
    unsigned char bytes[7];
    int value;
};

typedef struct RbBits RbBits;
struct __attribute__((packed)) RbBits
{
    unsigned a : 11;
    unsigned b : 13;
};

typedef unsigned char RbVector2 __attribute__((vector_size(2)));
typedef unsigned char RbVector4 __attribute__((vector_size(4)));

// Each type, and how many bytes at its start hold nothing.
#define RB_CASES(X) \
    X(RbChars1, 0) X(RbChars2, 0) X(RbChars3, 0) X(RbChars4, 0) X(RbChars5, 0) X(RbChars6, 0) X(RbChars7, 0) X(RbChars8, 0) \
    X(RbChars9, 0) X(RbChars10, 0) X(RbChars11, 0) X(RbChars12, 0) X(RbChars13, 0) X(RbChars14, 0) X(RbChars15, 0) X(RbChars16, 0) \
    X(RbDouble1, 0) X(RbDouble2, 0) X(RbDouble3, 0) X(RbDouble4, 0) X(RbDouble5, 0) X(RbDouble6, 0) X(RbDouble7, 0) \
    X(RbHole1, 8) X(RbHole2, 8) X(RbHole3, 8) X(RbHole4, 8) X(RbHole5, 8) X(RbHole6, 8) X(RbHole7, 8) \
    X(RbInts, 0) X(RbShorts, 0) X(RbMixed, 0) X(RbTail, 0) X(RbUnion, 0) X(RbBits, 0) \
    X(RbVector2, 0) X(RbVector4, 0)

// Those that an _Atomic object holds in one access, in 1, 2, 4 or 8 bytes.
#define RB_ATOMIC_CASES(X) \
    X(RbChars1, 0) X(RbChars2, 0) X(RbChars3, 0) X(RbChars4, 0) X(RbChars5, 0) X(RbChars6, 0) X(RbChars7, 0) X(RbChars8, 0) \
    X(RbUnion, 0) X(RbBits, 0)

// The value as a member that ends its structure, and one passed in memory.
#define RB_HOLDERS(T, SKIP) \
    typedef struct T##Member T##Member; \
    struct __attribute__((packed)) T##Member \
    { \
        unsigned char lead[5]; \
        T value; \
    }; \
    typedef struct T##Holder T##Holder; \
    struct __attribute__((packed)) T##Holder \
    { \
        unsigned char lead[21]; \
        T value; \
    };
RB_CASES(RB_HOLDERS)
#undef RB_HOLDERS
