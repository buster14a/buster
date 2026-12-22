// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// System V x86-64's calling convention between two compilers (#5829): this file is compiled twice, once with -DSIDE=a
// -DOTHER=b and once the other way round, by any two compilers. Each side calls the other's functions with every class of
// aggregate, narrow integers, __int128, long double, variable arguments and no prototype, and checks what comes back.
// abi_main.c links the two and returns 1 when either side found a wrong value.
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#define CAT2(a, b) a##b
#define CAT(a, b) CAT2(a, b)
#define MINE(name) CAT(name##_, SIDE)
#define THEIRS(name) CAT(name##_, OTHER)

typedef __int128 Wide;

struct Int1 { char a; };
struct Int3 { char a[3]; };
struct Int4 { int a; };
struct Int7 { char a[7]; };
struct Int8 { long a; };
struct IntInt12 { int a[3]; };
struct IntInt16 { long a, b; };
struct Sse4 { float a; };
struct Sse8 { float a, b; };
struct SseSse12 { float a, b, c; };
struct SseSse16 { double a, b; };
struct IntSse { long a; double b; };
struct SseInt { double a; long b; };
struct Mixed { int a; float b; }; // one INTEGER eightbyte
struct Int128 { Wide a; };
struct Memory24 { long a, b, c; };
struct Memory72 { char a[72]; };
struct X87 { long double a; };
struct Memory32 { long double a; int b; }; // aligned to 16

// The type, and how many of its bytes are its value and not padding.
#define EACH_TYPE(X)                                                                                                         \
    X(Int1, 1) X(Int3, 3) X(Int4, 4) X(Int7, 7) X(Int8, 8) X(IntInt12, 12) X(IntInt16, 16) X(Sse4, 4) X(Sse8, 8)              \
    X(SseSse12, 12) X(SseSse16, 16) X(IntSse, 16) X(SseInt, 16) X(Mixed, 8) X(Int128, 16) X(Memory24, 24) X(Memory72, 72)     \
    X(X87, 10) X(Memory32, 10)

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

// One of two aggregates, by the arguments around them.
#define DECLARE_PICK(T, bytes) struct T THEIRS(pick##T)(int x, struct T v, double d, struct T w);
EACH_TYPE(DECLARE_PICK)

#define DEFINE_PICK(T, bytes)                                                                                                \
    struct T MINE(pick##T)(int x, struct T v, double d, struct T w)                                                          \
    {                                                                                                                        \
        return x + d > 0 ? v : w;                                                                                            \
    }                                                                                                                        \
    static void check##T(void)                                                                                               \
    {                                                                                                                        \
        struct T v, w;                                                                                                       \
        for (unsigned i = 0; i < sizeof(v); i++)                                                                             \
        {                                                                                                                    \
            ((unsigned char*)&v)[i] = (unsigned char)(i * 7 + 1);                                                            \
            ((unsigned char*)&w)[i] = (unsigned char)(i * 5 + 3);                                                            \
        }                                                                                                                    \
        struct T got = THEIRS(pick##T)(1, v, 2.0, w);                                                                        \
        CHECK(memcmp(&got, &v, bytes) == 0);                                                                                 \
        got = THEIRS(pick##T)(-5, v, 2.0, w);                                                                                \
        CHECK(memcmp(&got, &w, bytes) == 0);                                                                                 \
    }
EACH_TYPE(DEFINE_PICK)

// Narrow arguments and results: clang reads 32 bits of each.
signed char THEIRS(narrow)(signed char a, unsigned char b, short c, unsigned short d, _Bool e);
signed char MINE(narrow)(signed char a, unsigned char b, short c, unsigned short d, _Bool e) { return (signed char)(a + b + c + d + e); }
unsigned char THEIRS(to_uchar)(int a);
unsigned char MINE(to_uchar)(int a) { return (unsigned char)a; }
short THEIRS(to_short)(int a);
short MINE(to_short)(int a) { return (short)a; }
unsigned short THEIRS(to_ushort)(int a);
unsigned short MINE(to_ushort)(int a) { return (unsigned short)a; }
_Bool THEIRS(to_bool)(int a);
_Bool MINE(to_bool)(int a) { return a & 2; }

// Narrow ones after aggregates in memory, which take no register.
int THEIRS(late)(struct Memory24 a, struct Memory24 b, struct Memory24 c, struct Memory24 d, struct Memory24 e, struct Memory24 f, signed char g,
                 unsigned char h, short i, Wide k, signed char l, signed char m, signed char n);
int MINE(late)(struct Memory24 a, struct Memory24 b, struct Memory24 c, struct Memory24 d, struct Memory24 e, struct Memory24 f, signed char g,
               unsigned char h, short i, Wide k, signed char l, signed char m, signed char n)
{
    return (int)(a.a + b.b + c.c + d.a + e.b + f.c) + g * 2 + h * 3 + i * 4 + (int)k + l * 5 + m * 6 + n * 7;
}

// Without a prototype: the default promotions, for an old-style definition and for one that has their types.
double THEIRS(old)();
double MINE(old)(f, c, g, s, u, d)
float f, g;
signed char c;
short s;
unsigned char u;
double d;
{
    return f + c * 2 + g * 3 + s * 4 + u * 5 + d * 6;
}
int THEIRS(promoted)();
int MINE(promoted)(double f, int c, long n) { return (int)(f * 2) + c * 3 + (int)n * 5; }

long double THEIRS(x87)(int a, long double b, double c, long double d, float e, Wide f, long g);
long double MINE(x87)(int a, long double b, double c, long double d, float e, Wide f, long g) { return a + b * c - d / e + (long double)(long)(f >> 3) + g; }

// The third __int128 finds one register left, and goes to memory whole.
Wide THEIRS(wide)(Wide a, long b, Wide c, int d, Wide e, Wide f);
Wide MINE(wide)(Wide a, long b, Wide c, int d, Wide e, Wide f) { return a * b + (c << d) - (e / (f | 1)) + e % 7; }

double THEIRS(many)(int a, double b, long c, float d, int e, double f, int g, double h, int i, double j, char k, double l, short m, double n, double o,
                    double p, double q, int r);
double MINE(many)(int a, double b, long c, float d, int e, double f, int g, double h, int i, double j, char k, double l, short m, double n, double o,
                  double p, double q, int r)
{
    return a + b * 2 + c * 3 + d * 4 + e * 5 + f * 6 + g * 7 + h * 8 + i * 9 + j * 10 + k * 11 + l * 12 + m * 13 + n * 14 + o * 15 + p * 16 + q * 17 + r * 18;
}

// N variable arguments, whose types go round in a cycle of seven.
double THEIRS(variable)(int n, ...);
double MINE(variable)(int n, ...)
{
    va_list ap, again;
    va_start(ap, n);
    double sum = 0;
    for (int i = 0; i < n; i++)
    {
        switch (i % 7)
        {
            case 0: sum += va_arg(ap, int); break;
            case 1: sum += va_arg(ap, double); break;
            case 2: sum += va_arg(ap, long); break;
            case 3:
            {
                struct IntSse v = va_arg(ap, struct IntSse);
                sum += v.a + v.b;
                break;
            }
            case 4:
            {
                struct Memory24 v = va_arg(ap, struct Memory24);
                sum += v.a + v.b * 2 + v.c * 3;
                break;
            }
            case 5:
                va_copy(again, ap);
                sum += (double)va_arg(again, long double);
                va_end(again);
                sum += (double)va_arg(ap, long double);
                break;
            default:
            {
                struct SseSse16 v = va_arg(ap, struct SseSse16);
                sum += v.a - v.b;
                break;
            }
        }
    }
    va_end(ap);
    return sum;
}

int MINE(run)(void)
{
#define CALL_CHECK(T, bytes) check##T();
    EACH_TYPE(CALL_CHECK)
    CHECK(THEIRS(narrow)(-3, 200, -300, 60000, 1) == (signed char)(-3 + 200 - 300 + 60000 + 1));
    CHECK(THEIRS(to_uchar)(0x1ff) == 255);
    CHECK(THEIRS(to_short)(0x18000) == -32768);
    CHECK(THEIRS(to_ushort)(-1) == 65535);
    CHECK(THEIRS(to_bool)(2) == 1 && THEIRS(to_bool)(1) == 0);
    const struct Memory24 m = { 1, 2, 3 };
    for (int k = -3; k < 3; k++)
    {
        const signed char c = (signed char)k;
        CHECK(THEIRS(late)(m, m, m, m, m, m, c, (unsigned char)k, (short)k, k, c, c, c) == 12 + k * 2 + (k & 255) * 3 + k * 4 + k + k * 18);
    }
    float f = 1.5f, g = -2.25f;
    signed char c = -3;
    short s = -400;
    unsigned char u = 250;
    int (*through)() = THEIRS(promoted);
    CHECK(THEIRS(old)(f, c, g, s, u, 0.5) == 1.5 - 6 - 6.75 - 1600 + 1250 + 3);
    CHECK(THEIRS(promoted)(f, c, 9L) == 3 - 9 + 45);
    CHECK(through(g, u, -9L) == -4 + 750 - 45);
    CHECK(THEIRS(x87)(1, 2.5L, 3.0, 4.0L, 2.0f, 80, 7) == 1 + 7.5L - 2 + 10 + 7);
    const Wide big = (Wide)1 << 90;
    CHECK(THEIRS(wide)((Wide)5 << 70, -3, 9, 65, -big, 12345) == ((Wide)5 << 70) * -3 + ((Wide)9 << 65) + big / 12345 - big % 7);
    CHECK(THEIRS(many)(1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18) == 2109);
    const struct IntSse p = { 3, 0.5 };
    const struct SseSse16 q = { 9, 4 };
    CHECK(THEIRS(variable)(21, 1, 2.5, 3L, p, m, 1.25L, q, 1, 2.5, 3L, p, m, 1.25L, q, 1, 2.5, 3L, p, m, 1.25L, q) == 3 * (1 + 2.5 + 3 + 3.5 + 14 + 2.5 + 5));
    return wrong;
}
