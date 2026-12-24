// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Structures that go straight to where they are needed (#6086): a parameter and a call's result to a variable, a variable to a call's
// arguments and to a return. Each kind of structure by size and class does the same things, in ways that would show a copy left out
// where one is needed, a store or a load past the structure's end, and one that comes too early or too late. clang's output is the
// answer. No padding is ever looked at.
#define _GNU_SOURCE
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>

#define NOINLINE __attribute__((noinline))

typedef unsigned long U64;

static U64 total;
static char* page_end; // of a page before one that isn't mapped

NOINLINE static void show(const char* what, U64 a, U64 b)
{
    printf(" %s %lx %lx", what, a, b);
    total = total * 31 + a * 7 + b;
}

NOINLINE static U64 mix(U64 h, const void* bytes, U64 count)
{
    const unsigned char* const p = bytes;
    for (U64 i = 0; i < count; i += 1)
    {
        h = (h ^ p[i]) * 0x100000001B3ul;
    }
    return h;
}

// A structure T whose first member FIRST can be added to. HASH mixes the bytes of its members into h.
#define KIND(T, FIRST, SET, HASH)                                                                                      \
    NOINLINE static T T##_make(int k)                                                                                  \
    {                                                                                                                  \
        T t;                                                                                                           \
        T* const p = &t;                                                                                               \
        SET;                                                                                                           \
        return t;                                                                                                      \
    }                                                                                                                  \
    NOINLINE static U64 T##_hash(const T* p)                                                                           \
    {                                                                                                                  \
        U64 h = 0xCBF29CE484222325ul;                                                                                  \
        HASH;                                                                                                          \
        return h;                                                                                                      \
    }                                                                                                                  \
    /* The parameter's variable changes, and the caller's stays. */                                                    \
    NOINLINE static T T##_change(T s, int k)                                                                           \
    {                                                                                                                  \
        s.FIRST += k;                                                                                                  \
        return s;                                                                                                      \
    }                                                                                                                  \
    NOINLINE static T T##_second(T a, T b)                                                                             \
    {                                                                                                                  \
        a.FIRST += 1;                                                                                                  \
        b.FIRST += 2;                                                                                                  \
        return a.FIRST == b.FIRST ? a : b;                                                                             \
    }                                                                                                                  \
    /* Returns what *P was, and changes it. */                                                                         \
    NOINLINE static T T##_touch(T* p)                                                                                  \
    {                                                                                                                  \
        const T old = *p;                                                                                              \
        p->FIRST += 5;                                                                                                 \
        return old;                                                                                                    \
    }                                                                                                                  \
    NOINLINE static T T##_get(const T* p)                                                                              \
    {                                                                                                                  \
        return *p;                                                                                                     \
    }                                                                                                                  \
    static T* T##_kept;                                                                                                \
    NOINLINE static void T##_bump(void)                                                                                \
    {                                                                                                                  \
        T##_kept->FIRST += 9;                                                                                          \
    }                                                                                                                  \
    /* A parameter whose address gets out. */                                                                          \
    NOINLINE static T T##_escape(T s)                                                                                  \
    {                                                                                                                  \
        T##_kept = &s;                                                                                                 \
        T##_bump();                                                                                                    \
        return s;                                                                                                      \
    }                                                                                                                  \
    /* No register is left for all of S, but one for what follows it. */                                               \
    NOINLINE static U64 T##_late(long a, long b, long c, long d, long e, double f, double g, double h, double i, double j, double k, double l, T s, long m, double n, T t) \
    {                                                                                                                  \
        s.FIRST += (int)(a + b * 2 + c * 3 + d * 4 + e * 5) + (int)(f + g + h + i + j + k + l);                        \
        t.FIRST += (int)m + (int)n;                                                                                    \
        return T##_hash(&s) * 3 + T##_hash(&t);                                                                        \
    }                                                                                                                  \
    NOINLINE static U64 T##_unnamed(int count, ...)                                                                    \
    {                                                                                                                  \
        va_list ap;                                                                                                    \
        U64 h = 0;                                                                                                     \
        va_start(ap, count);                                                                                           \
        for (int q = 0; q < count; q += 1)                                                                             \
        {                                                                                                              \
            T s = va_arg(ap, T);                                                                                       \
            s.FIRST += q;                                                                                              \
            h = h * 5 + T##_hash(&s) + (U64)va_arg(ap, int);                                                           \
        }                                                                                                              \
        va_end(ap);                                                                                                    \
        return h;                                                                                                      \
    }                                                                                                                  \
    NOINLINE static void T##_all(int one)                                                                              \
    {                                                                                                                  \
        printf("%s %d:", #T, (int)sizeof(T));                                                                          \
        T x = T##_make(one);                                                                                           \
        T y = T##_make(one + 1);                                                                                       \
        T r = T##_change(x, 3);                                                                                        \
        show("caller", T##_hash(&x), T##_hash(&r));                                                                    \
        x = T##_change(x, 5);                                                                                          \
        show("own", T##_hash(&x), T##_hash(&y));                                                                       \
        x = T##_touch(&x);                                                                                             \
        show("old", T##_hash(&x), 0);                                                                                  \
        const T before = x;                                                                                            \
        x = T##_second(y, x);                                                                                          \
        show("two", T##_hash(&x), T##_hash(&before));                                                                  \
        y = r = T##_second(r, y);                                                                                      \
        show("chain", T##_hash(&r), T##_hash(&y));                                                                     \
        struct                                                                                                         \
        {                                                                                                              \
            char c;                                                                                                    \
            T m;                                                                                                       \
            char d;                                                                                                    \
        } s = { 1, x, 2 };                                                                                             \
        s.m = T##_change(s.m, 7);                                                                                      \
        show("member", T##_hash(&s.m), (U64)(s.c + s.d * 16));                                                         \
        T z[3] = { x, y, r };                                                                                          \
        z[0] = T##_change(z[1], 1);                                                                                    \
        z[1] = T##_change(z[one], 2);                                                                                  \
        z[one + 1] = T##_change(z[2], 4);                                                                              \
        show("elements", T##_hash(&z[0]) + 3 * T##_hash(&z[1]), T##_hash(&z[2]));                                      \
        const T w = one ? T##_change(z[0], 1) : x;                                                                     \
        const T v = one > 1 ? y : z[2];                                                                                \
        show("choice", T##_hash(&w), T##_hash(&v));                                                                    \
        r = T##_escape(x);                                                                                             \
        show("escape", T##_hash(&r), T##_hash(&x));                                                                    \
        for (int q = 0; q < 5; q += 1)                                                                                 \
        {                                                                                                              \
            r = T##_change(r, q);                                                                                      \
            T swap = x;                                                                                                \
            x = r;                                                                                                     \
            r = swap;                                                                                                  \
        }                                                                                                              \
        show("loop", T##_hash(&r), T##_hash(&x));                                                                      \
        /* Whichever of the two arguments is evaluated first. */                                                       \
        const T first = T##_second(x, x);                                                                              \
        T changed = x;                                                                                                 \
        changed.FIRST += 5;                                                                                            \
        const T other = T##_second(changed, x);                                                                        \
        const T got = T##_second(x, T##_touch(&x));                                                                    \
        const U64 g = T##_hash(&got);                                                                                  \
        show("either", g == T##_hash(&first) || g == T##_hash(&other), T##_hash(&x));                                  \
        show("late", T##_late(1, 2, 3, 4, 5, 1, 2, 3, 4, 5, 6, 7, x, 8, 9, y), T##_unnamed(3, x, 1, y, 2, r, 3));      \
        /* At the end of the last page: no byte behind it may be read. */                                              \
        T* const last = (T*)(void*)(page_end - sizeof(T));                                                             \
        memcpy(last, &y, sizeof(T));                                                                                   \
        const T a = T##_change(*last, 1);                                                                              \
        const T b = T##_get(last);                                                                                     \
        *last = T##_change(b, 6);                                                                                      \
        const T c = *last;                                                                                             \
        show("page", T##_hash(&a) + T##_hash(&b), T##_hash(&c) + T##_late(1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, *last, 2, 2, *last)); \
        printf("\n");                                                                                                  \
    }

// COUNT members of one type, and two of two types.
#define ARRAY(T, M, COUNT)                                                                                             \
    typedef struct                                                                                                     \
    {                                                                                                                  \
        M m[COUNT];                                                                                                    \
    } T;                                                                                                               \
    KIND(T, m[0],                                                                                                      \
         for (int i = 0; i < COUNT; i += 1) { p->m[i] = (M)(k * 17 + i * 5 + 3); },                                    \
         for (int i = 0; i < COUNT; i += 1) { const M e = p->m[i]; h = mix(h, &e, sizeof(M) == 16 ? 10 : sizeof(M)); })
#define PAIR(T, A, B)                                                                                                  \
    typedef struct                                                                                                     \
    {                                                                                                                  \
        A a;                                                                                                           \
        B b;                                                                                                           \
    } T;                                                                                                               \
    KIND(T, a, p->a = (A)(k * 11 + 2); p->b = (B)(k * 13 + 5), h = mix(h, &p->a, sizeof(A)); h = mix(h, &p->b, sizeof(B)))

ARRAY(Char1, signed char, 1)
ARRAY(Char3, signed char, 3)
ARRAY(Char5, signed char, 5)
ARRAY(Char7, signed char, 7)
ARRAY(Char9, signed char, 9)
ARRAY(Char16, signed char, 16)
ARRAY(Char17, signed char, 17)
ARRAY(Short2, short, 2)
ARRAY(Int1, int, 1)
ARRAY(Int2, int, 2)
ARRAY(Int3, int, 3)
ARRAY(Int4, int, 4)
ARRAY(Int7, int, 7)
ARRAY(Long1, long, 1)
ARRAY(Long2, long, 2)
ARRAY(Long3, long, 3)
ARRAY(Long4, long, 4)
ARRAY(Long5, long, 5)
ARRAY(Long8, long, 8)
ARRAY(Long9, long, 9)
ARRAY(Float1, float, 1)
ARRAY(Float2, float, 2)
ARRAY(Float3, float, 3)
ARRAY(Double1, double, 1)
ARRAY(Double2, double, 2)
ARRAY(Double3, double, 3)
ARRAY(Extended, long double, 1)
PAIR(String8, long, U64)
PAIR(LongInt, long, int)
PAIR(LongDouble, long, double)
PAIR(DoubleLong, double, long)
PAIR(DoubleChar, double, signed char)
PAIR(FloatInt, float, int)
PAIR(CharDouble, signed char, double)

// An eightbyte that is only padding.
typedef struct
{
    long a;
} __attribute__((aligned(16))) Padded;
KIND(Padded, a, p->a = k * 11 + 2, h = mix(h, &p->a, 8))

// #6086's own function, and structures that are put together where they are passed.
NOINLINE static U64 read_at(String8 string, U64 off)
{
    return off < string.b ? ((const unsigned char*)string.a)[off] : 0;
}

NOINLINE static String8 skip(String8 string, U64 n)
{
    String8 r = { string.a + (long)n, string.b - n };
    return r;
}

// Two results in one variable, which is each call's argument as well.
NOINLINE static U64 through(String8 string)
{
    string = skip(string, 1);
    string = skip(string, 2);
    return string.b + (U64)string.a;
}

// A result that goes to memory comes by way of the frame, in the two halves that it was stored in.
NOINLINE static void put(String8* to, String8 string)
{
    *to = skip(string, 3);
}

// Vectors in memory, read and written 16 bytes at a time: a copy in halves on the way would make each of these loads wait. The
// first copy is of a type that is aligned to one byte, so its alignment doesn't show that it is a vector.
typedef long Wide __attribute__((vector_size(32)));
typedef long Loose __attribute__((vector_size(32), aligned(1)));
static inline __attribute__((always_inline)) Wide loose(const Loose* p) { return *p; }
static inline __attribute__((always_inline)) Wide both(Wide a, Wide b) { return a ^ (b + a); }

NOINLINE static void whole(Loose* to, const Loose* from)
{
    *to = both(loose(from), loose(from + 1));
}

static void strings(void)
{
    static const unsigned char text[] = "structures that go straight to where they are needed";
    String8 s = { (long)text, sizeof(text) };
    U64 sum = 0;
    for (U64 i = 0; i < 40; i += 1)
    {
        s = i % 3 == 0 ? skip(s, 1) : s;
        sum = sum * 7 + read_at(s, i) + read_at(skip((String8){ (long)text, i }, i / 2), i / 4) + read_at((String8){ (long)text + 1, 9 }, i);
    }
    show("strings", sum, s.b);
    show("through", through((String8){ 40, 50 }), through(s) - (U64)s.a);
    put(&s, (String8){ 70, 80 });
    show("put", (U64)s.a, s.b);
    long lanes[13] = { 3, 1, 4, 1, 5, 9, 2, 6, 5, 3, 5, 8, 9 };
    whole((Loose*)((char*)lanes + 1), (const Loose*)((char*)lanes + 3));
    show("whole", mix(1, lanes, sizeof(lanes)), 0);
    printf("\n");
}

int main(int argc, char** argv)
{
    char* const pages = mmap(NULL, 8192, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    page_end = pages + 4096;
    if (pages == MAP_FAILED || mprotect(page_end, 4096, PROT_NONE) != 0)
    {
        return 1;
    }
    (void)argv;
    Char1_all(argc);
    Char3_all(argc);
    Char5_all(argc);
    Char7_all(argc);
    Char9_all(argc);
    Char16_all(argc);
    Char17_all(argc);
    Short2_all(argc);
    Int1_all(argc);
    Int2_all(argc);
    Int3_all(argc);
    Int4_all(argc);
    Int7_all(argc);
    Long1_all(argc);
    Long2_all(argc);
    Long3_all(argc);
    Long4_all(argc);
    Long5_all(argc);
    Long8_all(argc);
    Long9_all(argc);
    Float1_all(argc);
    Float2_all(argc);
    Float3_all(argc);
    Double1_all(argc);
    Double2_all(argc);
    Double3_all(argc);
    Extended_all(argc);
    String8_all(argc);
    LongInt_all(argc);
    LongDouble_all(argc);
    DoubleLong_all(argc);
    DoubleChar_all(argc);
    FloatInt_all(argc);
    CharDouble_all(argc);
    Padded_all(argc);
    strings();
    printf("%lx\n", total);
    return 0;
}
