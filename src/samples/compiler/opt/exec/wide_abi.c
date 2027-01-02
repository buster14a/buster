// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// System V x86-64's calling convention for vectors wider than 16 bytes with an AVX target (#5849, #7194). Like abi.c, this file
// is compiled twice, once with -DSIDE=a -DOTHER=b and once the other way round, by any two compilers with an explicit width
// selector (-DWIDE=32 for x86-64-v3, -DWIDE=64 for x86-64-v4) so both sides always select the same interface regardless of
// compiler predefined macros, and abi_main.c links the two. Each side passes the other vectors, and structs and unions that hold
// one, in and out of ymm and zmm registers, past the eighth register, unnamed, without a prototype and through a pointer.
// With -DPSABI it also passes what clang alone passes in another way than the psABI says, for a pair without clang, and with
// -DCLEAN it asks its own compiler for clear upper halves wherever it calls something without such a vector. With -DWIDE_PROBE,
// each side also exports probe entry points that abi_main.c's SysV assembly stubs call to observe exact passing locations.
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#if !defined(WIDE) || (WIDE != 32 && WIDE != 64)
#error "wide_abi.c requires -DWIDE=32 or -DWIDE=64"
#endif

#define CAT2(a, b) a##b
#define CAT(a, b) CAT2(a, b)
#define MINE(name) CAT(name##_, SIDE)
#define THEIRS(name) CAT(name##_, OTHER)

typedef int V16 __attribute__((vector_size(16)));
typedef int V32 __attribute__((vector_size(32)));
typedef int V64 __attribute__((vector_size(64)));
typedef char Byte32 __attribute__((vector_size(32)));
typedef float Float8 __attribute__((vector_size(8)));
typedef float Float32 __attribute__((vector_size(32)));
typedef double Double1 __attribute__((vector_size(8)));
typedef double Double32 __attribute__((vector_size(32)));
typedef double Double64 __attribute__((vector_size(64)));
typedef __int128 Int128x2 __attribute__((vector_size(32)));

struct Nothing { };

// WRAPS(P) puts struct P0 in 40 more structures: more than the classifier's own stack of 32 holds (#6956).
#define WRAP(P, N, M) struct P##N { struct P##M in; };
#define WRAP8(P, A, B, C, D, E, F, G, H, I) \
    WRAP(P, B, A) WRAP(P, C, B) WRAP(P, D, C) WRAP(P, E, D) WRAP(P, F, E) WRAP(P, G, F) WRAP(P, H, G) WRAP(P, I, H)
#define WRAPS(P) \
    WRAP8(P, 0, 1, 2, 3, 4, 5, 6, 7, 8) WRAP8(P, 8, 9, 10, 11, 12, 13, 14, 15, 16) WRAP8(P, 16, 17, 18, 19, 20, 21, 22, 23, 24) \
    WRAP8(P, 24, 25, 26, 27, 28, 29, 30, 31, 32) WRAP8(P, 32, 33, 34, 35, 36, 37, 38, 39, 40)
struct Vector0 { V32 v; };
struct Vectors0 { V64 v[1]; };
struct Float0 { float f; };
struct Int0 { int i; };
WRAPS(Vector)
WRAPS(Vectors)
WRAPS(Float)
WRAPS(Int)

// In one register, by every compiler. The 64-byte ones are in memory for x86-64-v3.
typedef struct { V32 v; } One32;
typedef struct { struct { Float32 v; } in; } Nested32;
typedef struct { V32 v[1]; } Array32;
typedef struct { V32 v; int : 0; } ZeroBits32;
typedef struct __attribute__((packed)) { Double32 v; } Packed32;
typedef union { V32 v; float f; } WithFloat;
typedef union { V32 v; double d; } WithDouble;
typedef union { V32 v; float f[2]; } WithTwoFloats;
typedef union { V32 v; struct { float a, b; } s; } WithFloats;
typedef union { V32 v; V16 half; } WithHalf;
typedef union { V32 v; Float8 f; } WithFloat8;
typedef union { V32 v; float _Complex c; } WithComplex;
typedef union { V32 v; Float32 f; } Two32;
typedef union { V32 v; int none[0]; } WithNone;
typedef struct { V64 v; } One64;
typedef struct { Double64 v[1]; } Array64;
typedef union { V64 v; V32 half; } WithHalf64;
typedef struct Vector40 Deep32;
// The first arm reaches Vector0 after the visited set is live. The second arm still needs it to fill its wrapper.
typedef union { struct Vector40 a; struct { struct Vector0 v; } b; } SharedDeep32;
typedef union { V32 v; struct { float a; struct Float40 b; } f; } WithDeepFloats;
typedef struct Vectors40 Deep64;

// In memory.
typedef struct { int k; V32 v; } After;
typedef struct { V32 v; int k; } Before;
typedef struct { V32 a, b; } Pair32;
typedef struct { _Alignas(64) V32 v; } Aligned64;
typedef struct { V16 a, b; } Pair16;
typedef struct { _Alignas(32) double d[4]; } Doubles;
typedef struct { Int128x2 v; } Int128s;
typedef union { V32 v; long l; } WithLong;
typedef union { V32 v; int b : 3; } WithBits;
typedef union { V32 v; void* p; } WithPointer;
typedef union { V32 v; long double x; } WithX87;
typedef union { V32 v; double _Complex c; } WithDoubles;
typedef union { V32 v; float f[3]; } WithThreeFloats;
typedef union { V32 v; Double1 d; } WithDouble1;
typedef union { V32 v; Pair16 p; } WithPair16;
typedef union { V32 v; struct Int40 i; } WithDeepInt;
typedef union { V32 v; struct { float a, b; struct Float40 c; } f; } WithThreeDeepFloats;

// The psABI's class comes from every eightbyte of every member. Clang leaves an array of more than 16 bytes in a union out of
// it, which gives a register and not memory, and a vector beside an empty member is in memory for it and not in a register.
typedef union { V32 v; int i[8]; } WithInts;
typedef union { V32 v; V16 half[2]; } WithHalves;
typedef union { V64 v; V32 half[2]; } WithHalves64;
typedef struct { V32 v; struct Nothing n; } WithNothing;
typedef struct { int none[0]; V32 v; } NoneFirst;

// The type, and which of its bytes are its value and not padding.
#define EACH_REGISTER_TYPE(X)                                                                                                \
    X(V32, 0, 32) X(Byte32, 0, 32) X(Float32, 0, 32) X(Double32, 0, 32) X(One32, 0, 32) X(Nested32, 0, 32) X(Array32, 0, 32) \
    X(ZeroBits32, 0, 32) X(Packed32, 0, 32) X(WithDouble, 0, 32) X(WithTwoFloats, 0, 32) X(WithFloats, 0, 32)                \
    X(WithHalf, 0, 32) X(WithFloat8, 0, 32) X(WithComplex, 0, 32) X(Two32, 0, 32) X(WithNone, 0, 32)                \
    X(Deep32, 0, 32) X(SharedDeep32, 0, 32) X(WithDeepFloats, 0, 32)
#define EACH_64_TYPE(X) X(V64, 0, 64) X(Double64, 0, 64) X(One64, 0, 64) X(Array64, 0, 64) X(WithHalf64, 0, 64) X(Deep64, 0, 64)
#define EACH_MEMORY_TYPE(X)                                                                                                  \
    X(After, 32, 64) X(Before, 0, 36) X(Pair32, 0, 64) X(Aligned64, 0, 32) X(Pair16, 0, 32) X(Doubles, 0, 32)                \
    X(Int128x2, 0, 32) X(Int128s, 0, 32) X(WithLong, 0, 32) X(WithBits, 0, 32) X(WithPointer, 0, 32) X(WithX87, 0, 32)       \
    X(WithDoubles, 0, 32) X(WithThreeFloats, 0, 32) X(WithDouble1, 0, 32) X(WithPair16, 0, 32)                      \
    X(WithDeepInt, 0, 32) X(WithThreeDeepFloats, 0, 32)
#ifdef PSABI
#define EACH_SPLIT_TYPE(X) X(WithNothing, 0, 32) X(NoneFirst, 0, 32)
#define EACH_SPLIT_MEMORY_TYPE(X) X(WithInts, 0, 32) X(WithHalves, 0, 32) X(WithHalves64, 0, 64)
#else
#define EACH_SPLIT_TYPE(X)
#define EACH_SPLIT_MEMORY_TYPE(X)
#endif

// What has a register is returned too. A result in memory is aligned_results_caller.c's subject.
#if WIDE == 64
#define EACH_RETURNED_TYPE(X) EACH_REGISTER_TYPE(X) EACH_SPLIT_TYPE(X) EACH_64_TYPE(X)
#define EACH_ARGUMENT_TYPE(X) EACH_MEMORY_TYPE(X) EACH_SPLIT_MEMORY_TYPE(X)
#else
#define EACH_RETURNED_TYPE(X) EACH_REGISTER_TYPE(X) EACH_SPLIT_TYPE(X)
#define EACH_ARGUMENT_TYPE(X) EACH_MEMORY_TYPE(X) EACH_SPLIT_MEMORY_TYPE(X) EACH_64_TYPE(X)
#endif
#define EACH_TYPE(X) EACH_RETURNED_TYPE(X) EACH_ARGUMENT_TYPE(X)

static int wrong;
#define CHECK(condition)                                                                                                     \
    do                                                                                                                       \
    {                                                                                                                        \
        if (!(condition))                                                                                                    \
        {                                                                                                                    \
            printf("%s: %s\n", __func__, #condition);                                                                        \
            wrong = 1;                                                                                                       \
        }                                                                                                                    \
    } while (0)

static void fill(void* p, unsigned long bytes, int seed)
{
    for (unsigned long i = 0; i < bytes; i++)
    {
        ((unsigned char*)p)[i] = (unsigned char)(seed * 31 + i * 7 + 1);
    }
}

static int holds(const void* p, unsigned long from, unsigned long to, int seed)
{
    int same = 1;
    for (unsigned long i = from; i < to; i++)
    {
        same &= ((const unsigned char*)p)[i] == (unsigned char)(seed * 31 + i * 7 + 1);
    }
    return same;
}

#define DEFINE_MAKE(T, from, to)                                                                                             \
    static T make##T(int seed)                                                                                               \
    {                                                                                                                        \
        T v;                                                                                                                 \
        fill(&v, sizeof(v), seed);                                                                                           \
        return v;                                                                                                            \
    }
EACH_TYPE(DEFINE_MAKE)

// Between other arguments, more of them than there are registers, unnamed and without a prototype. Two parameters have their
// address taken, which has to be a multiple of the type's alignment wherever they came.
#define DECLARE_TAKE(T, from, to)                                                                                            \
    int THEIRS(take##T)(int x, T v, double d, T w, long l);                                                                  \
    int THEIRS(many##T)(T a, T b, T c, float x, T d, T e, T f, T g, T h, T i, T j, double y, int k);                         \
    int THEIRS(unnamed##T)(int count, ...);                                                                                  \
    int THEIRS(old##T)();
EACH_TYPE(DECLARE_TAKE)

#define DEFINE_TAKE(T, from, to)                                                                                             \
    int MINE(take##T)(int x, T v, double d, T w, long l)                                                                     \
    {                                                                                                                        \
        CHECK((unsigned long)&v % _Alignof(T) == 0 && (unsigned long)&w % _Alignof(T) == 0);                                 \
        CHECK(holds(&v, from, to, 1));                                                                                       \
        CHECK(holds(&w, from, to, 2));                                                                                       \
        CHECK(x == 5 && d == 2.5 && l == 9);                                                                                 \
        return 1;                                                                                                            \
    }                                                                                                                        \
    int MINE(many##T)(T a, T b, T c, float x, T d, T e, T f, T g, T h, T i, T j, double y, int k)                            \
    {                                                                                                                        \
        CHECK(holds(&a, from, to, 1) && holds(&b, from, to, 2) && holds(&c, from, to, 3) && holds(&d, from, to, 4));         \
        CHECK(holds(&e, from, to, 5) && holds(&f, from, to, 6) && holds(&g, from, to, 7) && holds(&h, from, to, 8));         \
        CHECK(holds(&i, from, to, 9) && holds(&j, from, to, 10));                                                            \
        CHECK((unsigned long)&i % _Alignof(T) == 0 && (unsigned long)&a % _Alignof(T) == 0);                                 \
        CHECK(x == 1.25f && y == 3.5 && k == 77);                                                                            \
        return 1;                                                                                                            \
    }                                                                                                                        \
    int MINE(old##T)(v, d, i) T v; double d; int i;                                                                          \
    {                                                                                                                        \
        CHECK(holds(&v, from, to, 6));                                                                                       \
        CHECK(d == 6.5 && i == 6);                                                                                           \
        return 1;                                                                                                            \
    }                                                                                                                        \
    static void checkTake##T(void)                                                                                           \
    {                                                                                                                        \
        int (*volatile pointer)(int, T, double, T, long) = THEIRS(take##T);                                                  \
        CHECK(THEIRS(take##T)(5, make##T(1), 2.5, make##T(2), 9) == 1);                                                      \
        CHECK(pointer(5, make##T(1), 2.5, make##T(2), 9) == 1);                                                              \
        CHECK(THEIRS(many##T)(make##T(1), make##T(2), make##T(3), 1.25f, make##T(4), make##T(5), make##T(6), make##T(7),     \
                              make##T(8), make##T(9), make##T(10), 3.5, 77) == 1);                                           \
        CHECK(THEIRS(old##T)(make##T(6), 6.5, 6) == 1);                                                                      \
    }
EACH_TYPE(DEFINE_TAKE)

// gcc 13 passes an unnamed union in a register, and its own va_arg of one ends in an internal error.
#define EACH_UNNAMED_TYPE(X)                                                                                                 \
    X(V32, 0, 32) X(Float32, 0, 32) X(One32, 0, 32) X(Nested32, 0, 32) X(Array32, 0, 32) X(V64, 0, 64) X(One64, 0, 64)       \
    X(After, 32, 64) X(Before, 0, 36) X(Aligned64, 0, 32) X(Int128x2, 0, 32)
#define DEFINE_UNNAMED(T, from, to)                                                                                          \
    static void read##T(int count, va_list list)                                                                             \
    {                                                                                                                        \
        for (int i = 0; i < count; i++)                                                                                      \
        {                                                                                                                    \
            T v = va_arg(list, T);                                                                                           \
            CHECK(holds(&v, from, to, 20 + i));                                                                              \
            CHECK(va_arg(list, double) == i + 0.5);                                                                          \
            CHECK(va_arg(list, int) == i);                                                                                   \
        }                                                                                                                    \
    }                                                                                                                        \
    int MINE(unnamed##T)(int count, ...)                                                                                     \
    {                                                                                                                        \
        va_list list;                                                                                                        \
        va_start(list, count);                                                                                               \
        read##T(count, list);                                                                                                \
        va_end(list);                                                                                                        \
        return count;                                                                                                        \
    }                                                                                                                        \
    static void checkUnnamed##T(void)                                                                                        \
    {                                                                                                                        \
        CHECK(THEIRS(unnamed##T)(3, make##T(20), 0.5, 0, make##T(21), 1.5, 1, make##T(22), 2.5, 2) == 3);                    \
    }
EACH_UNNAMED_TYPE(DEFINE_UNNAMED)

// Returned, directly and through a pointer.
#define DECLARE_PICK(T, from, to) T THEIRS(pick##T)(int x, T v, double d, T w);
EACH_RETURNED_TYPE(DECLARE_PICK)
#define DEFINE_PICK(T, from, to)                                                                                             \
    T MINE(pick##T)(int x, T v, double d, T w)                                                                               \
    {                                                                                                                        \
        return x + d > 0 ? v : w;                                                                                            \
    }                                                                                                                        \
    static void checkPick##T(void)                                                                                           \
    {                                                                                                                        \
        T (*volatile pointer)(int, T, double, T) = THEIRS(pick##T);                                                          \
        T got = THEIRS(pick##T)(1, make##T(1), 2.0, make##T(2));                                                             \
        CHECK(holds(&got, from, to, 1));                                                                                     \
        got = pointer(-5, make##T(1), 2.0, THEIRS(pick##T)(1, make##T(3), 0.0, make##T(4)));                                 \
        CHECK(holds(&got, from, to, 3));                                                                                     \
    }
EACH_RETURNED_TYPE(DEFINE_PICK)

#ifdef PSABI
// A variadic function's named vector is in a register for the psABI and gcc, and in memory for clang.
#define EACH_NAMED_TYPE(X) X(V32, 0, 32) X(One32, 0, 32) X(WithDouble, 0, 32) X(V64, 0, 64) X(One64, 0, 64)
#define DEFINE_NAMED(T, from, to)                                                                                            \
    int THEIRS(named##T)(T v, double d, T w, ...);                                                                           \
    static void readNamed##T(T v, T w, va_list list)                                                                         \
    {                                                                                                                        \
        CHECK(holds(&v, from, to, 1));                                                                                       \
        CHECK(holds(&w, from, to, 2));                                                                                       \
        for (int i = 0; i < 9; i++)                                                                                          \
        {                                                                                                                    \
            CHECK(va_arg(list, double) == i * 2.0);                                                                          \
        }                                                                                                                    \
        CHECK(va_arg(list, int) == 4);                                                                                       \
    }                                                                                                                        \
    int MINE(named##T)(T v, double d, T w, ...)                                                                              \
    {                                                                                                                        \
        va_list list;                                                                                                        \
        va_start(list, w);                                                                                                   \
        CHECK(d == 1.5);                                                                                                     \
        readNamed##T(v, w, list);                                                                                            \
        va_end(list);                                                                                                        \
        return 1;                                                                                                            \
    }                                                                                                                        \
    static void checkNamed##T(void)                                                                                          \
    {                                                                                                                        \
        CHECK(THEIRS(named##T)(make##T(1), 1.5, make##T(2), 0.0, 2.0, 4.0, 6.0, 8.0, 10.0, 12.0, 14.0, 16.0, 4) == 1);       \
    }
EACH_NAMED_TYPE(DEFINE_NAMED)
#endif

// The address of a member that is an array needs no `&`. With w between them, v and u can't both be aligned by luck.
static int element(const V32* p, int i)
{
    CHECK((unsigned long)p % 32 == 0);
    return (*p)[i];
}

int THEIRS(decay)(Array32 v, V16 w, Array32 u, int i);
int MINE(decay)(Array32 v, V16 w, Array32 u, int i)
{
    return element(v.v, i) + w[0] - element(u.v, 0);
}

// Old-style float parameters past the last vector register use one of them to be converted.
int THEIRS(floats)();
int MINE(floats)(a, b, c, d, e, f, g, h, x, y) V32 a, b, c, d, e; float f, g, h, x; V32 y;
{
    CHECK((unsigned long)&a % 32 == 0 && (unsigned long)&y % 32 == 0);
    return a[0] + b[1] + c[2] + d[3] + e[4] + (int)(f + g + h) + (int)(x * 100) + y[7];
}

// A packed struct is at the next eightbyte on the stack, and not at a multiple of its vector's size: a double comes before it there.
int THEIRS(packed)(double a, double b, double c, double d, double e, double f, double g, double h, double j, Packed32 v, double k);
int MINE(packed)(double a, double b, double c, double d, double e, double f, double g, double h, double j, Packed32 v, double k)
{
    CHECK(holds(&v, 0, 32, 3));
    return a + b + c + d + e + f + g + h == 8 && j == 9.5 && k == 7.5;
}

int THEIRS(packed_unnamed)(int count, ...);
static void read_packed(int count, va_list list)
{
    double sum = 0;
    for (int i = 0; i < count; i++)
    {
        sum += va_arg(list, double);
    }
    const Packed32 v = va_arg(list, Packed32);
    CHECK(sum == count && holds(&v, 0, 32, 4) && va_arg(list, double) == 7.5);
}

int MINE(packed_unnamed)(int count, ...)
{
    va_list list;
    va_start(list, count);
    read_packed(count, list);
    va_end(list);
    return count;
}

// The function that ends k's scope runs after the value to return is in its register.
static void close_scope(int* k)
{
    const V32 other = { -*k, -*k, -*k, -*k, -*k, -*k, -*k, -*k };
    CHECK(THEIRS(decay)((Array32){ { other } }, (V16){ 2 }, (Array32){ { other } }, 3) == 2);
}

V32 THEIRS(scoped)(V32 v);
V32 MINE(scoped)(V32 v)
{
    __attribute__((cleanup(close_scope))) int k = 7;
    return v + k;
}

Array32 THEIRS(scoped_array)(Array32 v);
Array32 MINE(scoped_array)(Array32 v)
{
    __attribute__((cleanup(close_scope))) int k = 9;
    v.v[0] += k;
    return v;
}

static V64 local_scoped64(V64 v)
{
    __attribute__((cleanup(close_scope))) int k = 11;
    return v + k;
}

#if WIDE == 64
V64 THEIRS(scoped64)(V64 v);
V64 MINE(scoped64)(V64 v)
{
    __attribute__((cleanup(close_scope))) int k = 11;
    return v + k;
}

Array64 THEIRS(scoped_array64)(Array64 v);
Array64 MINE(scoped_array64)(Array64 v)
{
    __attribute__((cleanup(close_scope))) int k = 13;
    v.v[0] += k;
    return v;
}
#endif

// Of these functions one takes a vector in a register, one returns one, one does both and one neither (#6125). A vzeroupper before a
// call or a return that has one there would lose its upper half. Before every other call, buster-opt puts one if the function has
// used an upper half, so upper_halves(), which abi_main.c has, finds none then: from here, and from the last function at its start.
int upper_halves(void);
#ifdef CLEAN
#define IS_CLEAN 1
#else
#define IS_CLEAN 0
#endif
#define CHECK_CLEAN() CHECK(!IS_CLEAN || upper_halves() == 0)
#if WIDE == 64
#define EACH_HALVED_TYPE(X) X(V32) X(V64)
#else
#define EACH_HALVED_TYPE(X) X(V32)
#endif
int THEIRS(neither)(int i, int clean);
int MINE(neither)(int i, int clean)
{
    CHECK(!clean || upper_halves() == 0);
    return i * 3;
}
#define DEFINE_HALVES(T)                                                                                                     \
    int THEIRS(takes##T)(T v, int i);                                                                                        \
    T THEIRS(returns##T)(int i);                                                                                             \
    T THEIRS(both##T)(T v, int i);                                                                                           \
    int MINE(takes##T)(T v, int i)                                                                                           \
    {                                                                                                                        \
        CHECK_CLEAN();                                                                                                       \
        return v[i] + THEIRS(neither)(i, IS_CLEAN);                                                                          \
    }                                                                                                                        \
    T MINE(returns##T)(int i)                                                                                                \
    {                                                                                                                        \
        T v = make##T(i);                                                                                                    \
        CHECK_CLEAN();                                                                                                       \
        return v;                                                                                                            \
    }                                                                                                                        \
    T MINE(both##T)(T v, int i)                                                                                              \
    {                                                                                                                        \
        CHECK_CLEAN();                                                                                                       \
        return THEIRS(neither)(i, IS_CLEAN) == 6 ? v : make##T(9);                                                           \
    }                                                                                                                        \
    static void checkHalves##T(void)                                                                                         \
    {                                                                                                                        \
        const T first = make##T(4);                                                                                          \
        const T passed = THEIRS(both##T)(first, 2);                                                                          \
        CHECK_CLEAN();                                                                                                       \
        const T returned = THEIRS(returns##T)(7);                                                                            \
        const int plain = THEIRS(neither)(5, IS_CLEAN);                                                                      \
        CHECK(holds(&passed, 0, sizeof(T), 4) && holds(&returned, 0, sizeof(T), 7) && plain == 15);                          \
        const T again = THEIRS(both##T)(THEIRS(returns##T)(8), 2);                                                           \
        const int taken = THEIRS(takes##T)(first, 7);                                                                        \
        CHECK_CLEAN();                                                                                                       \
        CHECK(holds(&again, 0, sizeof(T), 8) && taken == first[7] + 21);                                                     \
    }
EACH_HALVED_TYPE(DEFINE_HALVES)

int CAT(run_, SIDE)(void);
int CAT(run_, SIDE)(void)
{
#define RUN_HALVES(T) checkHalves##T();
    EACH_HALVED_TYPE(RUN_HALVES)
#define RUN_TAKE(T, from, to) checkTake##T();
    EACH_TYPE(RUN_TAKE)
#define RUN_UNNAMED(T, from, to) checkUnnamed##T();
    EACH_UNNAMED_TYPE(RUN_UNNAMED)
#define RUN_PICK(T, from, to) checkPick##T();
    EACH_RETURNED_TYPE(RUN_PICK)
#ifdef PSABI
#define RUN_NAMED(T, from, to) checkNamed##T();
    EACH_NAMED_TYPE(RUN_NAMED)
#endif
    const V32 v = { 1, 2, 3, 4, 5, 6, 7, 8 };
    CHECK(THEIRS(decay)((Array32){ { v } }, (V16){ 20 }, (Array32){ { v } }, 5) == 25);
    CHECK(THEIRS(floats)(v, v, v, v, v, 1.0f, 2.0f, 3.0f, 0.25f, v) == 54);
    CHECK(THEIRS(packed)(1, 1, 1, 1, 1, 1, 1, 1, 9.5, makePacked32(3), 7.5) == 1);
    CHECK(THEIRS(packed_unnamed)(9, 1.0, 1.0, 1.0, 1.0, 1.0, 1.0, 1.0, 1.0, 1.0, makePacked32(4), 7.5) == 9);
    const V32 s = THEIRS(scoped)(v);
    CHECK(s[0] == 8 && s[7] == 15);
    const Array32 t = THEIRS(scoped_array)((Array32){ { v } });
    CHECK(t.v[0][0] == 10 && t.v[0][7] == 17);
    const V64 v64 = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16 };
    const V64 l64 = local_scoped64(v64);
    CHECK(l64[0] == 12 && l64[8] == 20 && l64[15] == 27);
#if WIDE == 64
    const V64 s64 = THEIRS(scoped64)(v64);
    CHECK(s64[0] == 12 && s64[8] == 20 && s64[15] == 27);
    const Double64 d64 = { 1.0, 2.0, 3.0, 4.0, 5.0, 6.0, 7.0, 8.0 };
    const Array64 t64 = THEIRS(scoped_array64)((Array64){ { d64 } });
    CHECK(t64.v[0][0] == 14.0 && t64.v[0][4] == 18.0 && t64.v[0][7] == 21.0);
#endif
    return wrong;
}

#ifdef WIDE_PROBE
// ABI location probe entry points (#7194). abi_main.c's SysV assembly stubs call these (callee direction) or are called by
// them (caller direction) so each compiler's actual argument and result placement is observed directly without relying on
// mixed-compiler execution or crashes. Gated by -DWIDE_PROBE so ordinary wide_abi.c builds with plain abi_main.c only need
// the explicit -DWIDE selector.
int wf_probe_classify_arg(const void* bytes, unsigned long size);
void wf_probe_fill_ret(void* out, unsigned long size);
int wf_probe_classify_caller_ret(const void* bytes, unsigned long size);

#define EACH_PROBE_TYPE(X) X(V32) X(One32) X(WithFloat) X(V64) X(One64) X(WithInts) X(WithNothing) X(NoneFirst)
#define DEFINE_PROBE_TYPE(T)                                                                                                 \
    int MINE(probe_callee_arg_##T)(T v)                                                                                      \
    {                                                                                                                        \
        return wf_probe_classify_arg(&v, sizeof(T));                                                                         \
    }                                                                                                                        \
    void MINE(probe_caller_arg_##T)(void (*stub)(long, long, long, long, long, long, long, T, long),                         \
                                    const void* p, long before, long after)                                                  \
    {                                                                                                                        \
        T v;                                                                                                                 \
        memcpy(&v, p, sizeof(v));                                                                                            \
        stub(0x101L, 0x202L, 0x303L, 0x404L, 0x505L, 0x606L, before, v, after);                                              \
    }                                                                                                                        \
    T MINE(probe_callee_ret_##T)(void)                                                                                       \
    {                                                                                                                        \
        T v;                                                                                                                 \
        wf_probe_fill_ret(&v, sizeof(T));                                                                                    \
        return v;                                                                                                            \
    }                                                                                                                        \
    int MINE(probe_caller_ret_##T)(T (*stub)(void*), void* scratch)                                                          \
    {                                                                                                                        \
        T got = stub(scratch);                                                                                               \
        return wf_probe_classify_caller_ret(&got, sizeof(T));                                                                \
    }
EACH_PROBE_TYPE(DEFINE_PROBE_TYPE)

// Reduced defined-C union shapes (#7234-#7237, #7240-#7241) and controls: each probe explicitly initializes and reads the
// full-width active vector member (no raw union memcpy and no padding reads). Under psABI 3.2.3, Clang and GCC, a nested
// aggregate exceeding 16 bytes whose upper eightbytes are not SSEUP classifies recursively as MEMORY, forcing the enclosing
// union to MEMORY; Aligned16DoubleUnion (inner size 16 <= 16) stays in ymm0 as the positive register control.
typedef unsigned char ProbeUByte16 __attribute__((vector_size(16)));
typedef unsigned long ProbeULong32 __attribute__((vector_size(32)));
typedef struct { double m1; } __attribute__((aligned(32))) ProbeOverAlignedDouble32;
typedef union { ProbeOverAlignedDouble32 m3[1]; Byte32 m4; } OverAlignedDoubleUnion;
typedef struct { ProbeUByte16 m4; } __attribute__((aligned(32))) ProbeOverAlignedVec16_32;
typedef union { ProbeOverAlignedVec16_32 m6[1]; ProbeULong32 m7; } OverAlignedVec16Union;
typedef struct { V32 v; } __attribute__((aligned(64))) ProbeOverAlignedVec32_64;
typedef union { ProbeOverAlignedVec32_64 m[1]; V64 v; } OverAlignedVec32Union64;
typedef struct { double m1; } __attribute__((aligned(16))) ProbeAligned16Double16;
typedef union { ProbeAligned16Double16 m3[1]; Byte32 m4; } Aligned16DoubleUnion;

#define DEFINE_PROBE_UNION_ACTIVE(T, MT, FIELD)                                                                              \
    int MINE(probe_callee_arg_##T)(T v)                                                                                      \
    {                                                                                                                        \
        MT active = v.FIELD;                                                                                                 \
        return wf_probe_classify_arg(&active, sizeof(active));                                                               \
    }                                                                                                                        \
    void MINE(probe_caller_arg_##T)(void (*stub)(long, long, long, long, long, long, long, T, long),                         \
                                    const void* p, long before, long after)                                                  \
    {                                                                                                                        \
        MT active;                                                                                                           \
        memcpy(&active, p, sizeof(active));                                                                                  \
        T v = { .FIELD = active };                                                                                           \
        stub(0x101L, 0x202L, 0x303L, 0x404L, 0x505L, 0x606L, before, v, after);                                              \
    }                                                                                                                        \
    T MINE(probe_callee_ret_##T)(void)                                                                                       \
    {                                                                                                                        \
        MT active;                                                                                                           \
        wf_probe_fill_ret(&active, sizeof(active));                                                                          \
        T v = { .FIELD = active };                                                                                           \
        return v;                                                                                                            \
    }                                                                                                                        \
    int MINE(probe_caller_ret_##T)(T (*stub)(void*), void* scratch)                                                          \
    {                                                                                                                        \
        T got = stub(scratch);                                                                                               \
        MT active = got.FIELD;                                                                                               \
        return wf_probe_classify_caller_ret(&active, sizeof(active));                                                        \
    }

DEFINE_PROBE_UNION_ACTIVE(OverAlignedDoubleUnion, Byte32, m4)
DEFINE_PROBE_UNION_ACTIVE(OverAlignedVec16Union, ProbeULong32, m7)
DEFINE_PROBE_UNION_ACTIVE(OverAlignedVec32Union64, V64, v)
DEFINE_PROBE_UNION_ACTIVE(Aligned16DoubleUnion, Byte32, m4)

// Documented clang exception: a variadic function's named 32-byte vector is in a register for psABI/gcc/wavefront and in memory
// for clang. Defined whenever -DWIDE_PROBE is active so both psABI and clang compilers can be probed directly.
int MINE(probe_callee_arg_NamedVarV32)(V32 v, ...)
{
    return wf_probe_classify_arg(&v, sizeof(V32));
}

void MINE(probe_caller_arg_NamedVarV32)(void (*stub)(long, long, long, long, long, long, long, V32, long, ...),
                                        const void* p, long before, long after)
{
    V32 v;
    memcpy(&v, p, sizeof(v));
    stub(0x101L, 0x202L, 0x303L, 0x404L, 0x505L, 0x606L, before, v, after, 0);
}
#endif // WIDE_PROBE
