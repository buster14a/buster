// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The types of atomic_objects.c and its harness, and where its functions find an object of each.
#pragma once

typedef char* Text;
typedef struct Link* Next;
typedef void* Any;
typedef int** Deep;
typedef __int128 Wide;
typedef unsigned __int128 UWide;
typedef long double Extended;
typedef _Complex float CFloat;
typedef _Complex double CDouble;
typedef _Complex long double CExtended;
typedef int Lanes __attribute__((vector_size(16)));

struct Link
{
    _Atomic(struct Link*) next;
    long value;
};
#define BYTES(n)            \
    typedef struct Bytes##n \
    {                       \
        unsigned char at[n]; \
    } Bytes##n;
BYTES(1) BYTES(2) BYTES(3) BYTES(5) BYTES(7) BYTES(8) BYTES(9) BYTES(12) BYTES(15) BYTES(16) BYTES(17) BYTES(24) BYTES(40)
typedef struct Pair
{
    int a;
    int b;
} Pair;
typedef struct Longs
{
    long a;
    long b;
} Longs;
typedef union Either
{
    double d;
    int i;
} Either;

// The pointers, the objects of up to 8 bytes that are no scalars, and the ones that only libatomic can access.
#define POINTERS(X) X(Text, text) X(Next, next) X(Any, any) X(Deep, deep)
#define SMALL(X) X(Bytes1, bytes1) X(Bytes2, bytes2) X(Bytes3, bytes3) X(Bytes5, bytes5) X(Bytes7, bytes7) X(Bytes8, bytes8) X(Pair, pair) X(Either, either) X(CFloat, cfloat)
#define INTEGERS(X) X(Wide, wide) X(UWide, uwide)
#define FLOATS(X) X(Extended, extended) X(CDouble, cdouble) X(CExtended, cextended)
#define LARGE(X) \
    INTEGERS(X) FLOATS(X) X(Bytes9, bytes9) X(Bytes12, bytes12) X(Bytes15, bytes15) X(Bytes16, bytes16) X(Bytes17, bytes17) X(Bytes24, bytes24) X(Bytes40, bytes40) X(Longs, longs) X(Lanes, lanes)
#define ALL(X) POINTERS(X) SMALL(X) LARGE(X)

// A struct with an atomic member, one in a nested and one in an anonymous struct, and an array of them, among plain ones.
#define DECLARE(T, n)          \
    struct Outer_##n           \
    {                          \
        char before;           \
        struct                 \
        {                      \
            _Atomic T m;       \
        } in;                  \
        struct                 \
        {                      \
            char between;      \
            _Atomic T hidden;  \
        };                     \
        _Atomic T list[3];     \
        char after;            \
    };                         \
    extern _Atomic T object_##n;
ALL(DECLARE)

#define ARGUMENTS(T, n) (struct Outer_##n* s, _Atomic T* p, T x, int one)
// By a name, a pointer, members, an element, an arm of `?:` and `*&`.
#define PATHS(X, T, n)                       \
    X(T, n, name, object_##n)                \
    X(T, n, pointer, *p)                     \
    X(T, n, member, s->in.m)                 \
    X(T, n, hidden, s->hidden)               \
    X(T, n, element, s->list[one])           \
    X(T, n, arm, *(one ? p : &object_##n))   \
    X(T, n, address, *&s->list[2])
