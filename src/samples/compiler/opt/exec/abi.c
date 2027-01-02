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

// GNU C's vectors: up to 4 bytes as an integer, 8 in half a vector register and 16 in a whole one, as is a structure of one.
typedef signed char Char1x1 __attribute__((vector_size(1)));
typedef signed char Char1x2 __attribute__((vector_size(2)));
typedef short Short2x2 __attribute__((vector_size(4)));
typedef signed char Char1x8 __attribute__((vector_size(8)));
typedef short Short2x4 __attribute__((vector_size(8)));
typedef float Real4x2 __attribute__((vector_size(8)));
typedef signed char Char1x16 __attribute__((vector_size(16)));
typedef int Int4x4 __attribute__((vector_size(16)));
typedef double Real8x2 __attribute__((vector_size(16)));
#define EACH_VECTOR(X)                                                                                                       \
    X(Char1x1, 1) X(Char1x2, 2) X(Short2x2, 4) X(Char1x8, 8) X(Short2x4, 8) X(Real4x2, 8) X(Char1x16, 16) X(Int4x4, 16) X(Real8x2, 16)
struct Vector16 { Int4x4 a; };
// Wider ones are arguments in memory, at a multiple of their own size, as is a structure that asks for that. Compilers differ
// about where they are returned.
typedef int Int4x8 __attribute__((vector_size(32)));
typedef int Int4x16 __attribute__((vector_size(64)));
typedef int Loose4x8 __attribute__((vector_size(32), aligned(4)));
struct Aligned32 { int a; __attribute__((aligned(32))) int b; };
struct Vector8Int { Real4x2 a; int b; };

// Nested <=16-byte aggregates (#7255): System V psABI 3.2.3 step 5 runs post-merger cleanup on each nested record before merging
// into its parent, so a nested union with INTEGER in the low eightbyte and X87UP in the high eightbyte becomes MEMORY even when
// an outer union also has a 16-byte integer array. Positive controls stay in registers.
enum NestedAbiEnum { NESTED_ABI_E0 = 0, NESTED_ABI_E1 = 1 };
struct PackedCharPair { signed char a; unsigned char b; } __attribute__((packed));
union InnerX87Mem { struct PackedCharPair a[3]; long double b; _Bool c; };
union NestedX87Mem { union InnerX87Mem a; enum NestedAbiEnum b[4] __attribute__((aligned(16))); } __attribute__((packed));
union InnerX87Bit { long double a; unsigned long b : 64; };
struct WrapX87Arr { union InnerX87Bit a[1]; };
union NestedX87Deep { struct WrapX87Arr a; long b[2]; };
struct DagLeaf { char a; };
union DagL1 { struct DagLeaf a; struct DagLeaf b; };
union DagL2 { union DagL1 a; union DagL1 b; };
union DagL3 { union DagL2 a; union DagL2 b; };
union DagL4 { union DagL3 a; union DagL3 b; };
union DagL5 { union DagL4 a; union DagL4 b; };
union DagL6 { union DagL5 a; union DagL5 b; };
union DagL7 { union DagL6 a; union DagL6 b; };
union DagWarm { union DagL7 d; long a[2]; };
union DagPoison { union DagL7 d; long double a; };
union NestedX87Dag { union DagWarm a; union DagPoison b; long c[2]; };
union FlatX87Int { long double a; long b[2]; };
struct WrapX87Only { long double a; };
union NestedX87Wrap { struct WrapX87Only a; long b[2]; };
union InnerX87Both { long double a; int b[3]; };
union NestedX87Both { union InnerX87Both a; long b[2]; };
struct PackUnalShort { char a; short b; } __attribute__((packed));
struct RealignShort { char p; struct PackUnalShort u; } __attribute__((packed));

#define EACH_NESTED_UNION(X)                                                                                                 \
    X(NestedX87Mem, 16) X(NestedX87Deep, 16) X(NestedX87Dag, 16) X(FlatX87Int, 16) X(NestedX87Wrap, 16) X(NestedX87Both, 16)

// The type, and how many of its bytes are its value and not padding.
#define EACH_TYPE(X)                                                                                                         \
    X(Int1, 1) X(Int3, 3) X(Int4, 4) X(Int7, 7) X(Int8, 8) X(IntInt12, 12) X(IntInt16, 16) X(Sse4, 4) X(Sse8, 8)              \
    X(SseSse12, 12) X(SseSse16, 16) X(IntSse, 16) X(SseInt, 16) X(Mixed, 8) X(Int128, 16) X(Memory24, 24) X(Memory72, 72)     \
    X(X87, 10) X(Memory32, 10) X(Vector16, 16) X(Vector8Int, 12) X(RealignShort, 4)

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

// One of two values, by the arguments around them.
#define DECLARE_PICK_OF(T, Type) Type THEIRS(pick##T)(int x, Type v, double d, Type w);
#define DEFINE_PICK_OF(T, Type, bytes)                                                                                       \
    Type MINE(pick##T)(int x, Type v, double d, Type w)                                                                      \
    {                                                                                                                        \
        return x + d > 0 ? v : w;                                                                                            \
    }                                                                                                                        \
    static void check##T(void)                                                                                               \
    {                                                                                                                        \
        Type v, w;                                                                                                           \
        for (unsigned i = 0; i < sizeof(v); i++)                                                                             \
        {                                                                                                                    \
            ((unsigned char*)&v)[i] = (unsigned char)(i * 7 + 1);                                                            \
            ((unsigned char*)&w)[i] = (unsigned char)(i * 5 + 3);                                                            \
        }                                                                                                                    \
        Type got = THEIRS(pick##T)(1, v, 2.0, w);                                                                            \
        CHECK(memcmp(&got, &v, bytes) == 0);                                                                                 \
        got = THEIRS(pick##T)(-5, v, 2.0, w);                                                                                \
        CHECK(memcmp(&got, &w, bytes) == 0);                                                                                 \
    }
#define DECLARE_PICK(T, bytes) DECLARE_PICK_OF(T, struct T)
#define DEFINE_PICK(T, bytes) DEFINE_PICK_OF(T, struct T, bytes)
#define DECLARE_UNION_PICK(T, bytes) DECLARE_PICK_OF(T, union T)
#define DEFINE_UNION_PICK(T, bytes) DEFINE_PICK_OF(T, union T, bytes)
#define DECLARE_VECTOR_PICK(T, bytes) DECLARE_PICK_OF(T, T)
#define DEFINE_VECTOR_PICK(T, bytes) DEFINE_PICK_OF(T, T, bytes)
EACH_TYPE(DECLARE_PICK)
EACH_TYPE(DEFINE_PICK)
EACH_NESTED_UNION(DECLARE_UNION_PICK)
EACH_NESTED_UNION(DEFINE_UNION_PICK)
EACH_VECTOR(DECLARE_VECTOR_PICK)
EACH_VECTOR(DEFINE_VECTOR_PICK)

// A function that returns an object in memory gets the object's address before its own arguments, and returns it in rax (#6145).
// C can't see that, so abi_main.c's assembly stands in between: observeMemory24 and the others are called like the function in
// abi_target, call it with the same arguments, and note the address that came and the one that goes back.
extern void (*abi_target)(void);
extern void* abi_given;
extern void* abi_returned;
#define EACH_IN_MEMORY(X) X(Memory24, 24) X(Memory72, 72) X(Memory32, 10)
#define EACH_UNION_IN_MEMORY(X) X(NestedX87Mem, 16) X(NestedX87Deep, 16) X(NestedX87Dag, 16)
#define DECLARE_OBSERVE_OF(T, Type) Type observe##T(int which, Type v, double between, Type w);
#define DECLARE_OBSERVE(T, bytes) DECLARE_OBSERVE_OF(T, struct T)
#define DECLARE_UNION_OBSERVE(T, bytes) DECLARE_OBSERVE_OF(T, union T)
EACH_IN_MEMORY(DECLARE_OBSERVE)
EACH_UNION_IN_MEMORY(DECLARE_UNION_OBSERVE)
#define DEFINE_ADDRESS_OF(T, Type, bytes)                                                                                    \
    static void address##T(void)                                                                                             \
    {                                                                                                                        \
        Type v, w, got;                                                                                                      \
        memset(&v, 3, sizeof(v));                                                                                            \
        memset(&w, 5, sizeof(w));                                                                                            \
        abi_given = 0;                                                                                                       \
        abi_returned = 0;                                                                                                    \
        abi_target = (void (*)(void))THEIRS(pick##T);                                                                        \
        got = observe##T(1, v, 2.0, w);                                                                                      \
        CHECK(abi_given != 0);                                                                                               \
        CHECK(abi_returned == abi_given);                                                                                    \
        CHECK(memcmp(&got, &v, bytes) == 0);                                                                                 \
    }
#define DEFINE_ADDRESS(T, bytes) DEFINE_ADDRESS_OF(T, struct T, bytes)
#define DEFINE_UNION_ADDRESS(T, bytes) DEFINE_ADDRESS_OF(T, union T, bytes)
EACH_IN_MEMORY(DEFINE_ADDRESS)
EACH_UNION_IN_MEMORY(DEFINE_UNION_ADDRESS)

// More vectors than the eight that go in registers, beside a double that takes one of those and an integer that goes to the stack
// before them; and as variable arguments, past the registers too.
Int4x4 THEIRS(vectors)(Int4x4 a, Real8x2 b, double c, Char1x8 d, Int4x4 e, Real4x2 f, Int4x4 g, Char1x16 h, int i, int j, int k, int l, int m, int n, int o,
                       Int4x4 p, Short2x4 q, Int4x4 r);
Int4x4 MINE(vectors)(Int4x4 a, Real8x2 b, double c, Char1x8 d, Int4x4 e, Real4x2 f, Int4x4 g, Char1x16 h, int i, int j, int k, int l, int m, int n, int o,
                     Int4x4 p, Short2x4 q, Int4x4 r)
{
    return a + e * 2 + g * 3 + p * 5 + r * 7 + (int)b[1] + (int)c + d[7] + (int)f[1] + h[15] + i + j + k + l + m + n + o * 11 + q[3];
}
int THEIRS(aligned)(Int4x8 a, Int4x16 b, long c, Int4x8 d, struct Aligned32 e, int f, int g, int h, int i, int j, int k, long l, Int4x16 m, long n, Int4x8 p, struct Aligned32 o);
int MINE(aligned)(Int4x8 a, Int4x16 b, long c, Int4x8 d, struct Aligned32 e, int f, int g, int h, int i, int j, int k, long l, Int4x16 m, long n, Int4x8 p, struct Aligned32 o)
{
    const Int4x8 sum = a + d * 3 + p * 2;
    const Int4x16 more = b * 5 + m * 7;
    int r = (int)(c * 2 + l * 11 + n * 13) + e.a + e.b * 17 + o.a * 19 + o.b * 23 + f - g + h - i + j - k;
    for (int x = 0; x < 8; x++)
    {
        r = r * 3 + sum[x] + more[x] - more[x + 8];
    }
    return r;
}
// Qualified parameters among the vectors, in declarations that say them differently.
int THEIRS(qualified)(const int* restrict, Int4x4, const char*, Int4x8, const int* restrict, const char* const*);
int THEIRS(qualified)(const int* p, const Int4x4 v, const char* const s, const Int4x8 w, const int* restrict q, const char* const* const t);
int MINE(qualified)(const int* restrict, Int4x4, const char*, Int4x8, const int* restrict, const char* const*);
int MINE(qualified)(const int* restrict p, const Int4x4 v, const char* const s, const Int4x8 w, const int* restrict q, const char* const* t)
{
    Int4x4 r = v * *p;
    (r)[*p & 3] = s[2];
    return (int)((unsigned long)&w & 31) * 100000 + r[0] + r[1] * 3 + r[3] * 5 + (w)[*q] * 7 + w[7] * 11 + *q * 13 + t[0][3];
}
int THEIRS(variable_wide)(long n, ...);
int MINE(variable_wide)(long n, ...)
{
    va_list ap;
    va_start(ap, n);
    int r = 0;
    for (int i = 0; i < n; i++)
    {
        r = r * 3 + va_arg(ap, int);
        r = r * 3 + va_arg(ap, Int4x8)[7];
        r = r * 3 + va_arg(ap, Int4x16)[15];
        r = r * 3 + va_arg(ap, struct Aligned32).b;
    }
    va_end(ap);
    return r;
}
int THEIRS(variable_vectors)(int n, ...);
int MINE(variable_vectors)(int n, ...)
{
    va_list ap;
    va_start(ap, n);
    int sum = 0;
    for (int i = 0; i < n; i++)
    {
        sum = sum * 3 + va_arg(ap, Int4x4)[3];
        sum = sum * 3 + va_arg(ap, Short2x4)[3];
        sum = sum * 3 + va_arg(ap, int);
        sum = sum * 3 + va_arg(ap, struct Vector16).a[1];
        sum = sum * 3 + (int)va_arg(ap, Real4x2)[1];
    }
    va_end(ap);
    return sum;
}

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

// Past the registers, a structure that goes in them but is aligned to 16 takes the next multiple of 16, and a packed one of a long
// double the next eightbyte (#6284).
struct Aligned16 { __attribute__((aligned(16))) int a; };
struct PackedX87 { long double a; } __attribute__((packed));
long THEIRS(stacked)(long a, long b, long c, long d, long e, long f, long g, struct Int128 h, long i, struct Aligned16 j, long k, struct PackedX87 l, struct Aligned16 m);
long MINE(stacked)(long a, long b, long c, long d, long e, long f, long g, struct Int128 h, long i, struct Aligned16 j, long k, struct PackedX87 l, struct Aligned16 m)
{
    return a + b * 2 + c * 3 + d * 4 + e * 5 + f * 6 + g * 7 + (long)h.a * 8 + (long)(h.a >> 64) * 9 + i * 10 + j.a * 11 + k * 12 + (long)l.a * 13 + m.a * 14;
}
int THEIRS(variable_stacked)(int n, ...);
int MINE(variable_stacked)(int n, ...)
{
    va_list ap;
    va_start(ap, n);
    int r = 0;
    for (int i = 0; i < n; i++)
    {
        r = r * 3 + va_arg(ap, int);
        r = r * 3 + (int)va_arg(ap, struct Int128).a;
        r = r * 3 + va_arg(ap, struct Aligned16).a;
        r = r * 3 + (int)va_arg(ap, struct PackedX87).a;
    }
    va_end(ap);
    return r;
}

// GNU C's empty structure takes no room. The functions called here need its address, and so many more that it waits in the frame.
struct Empty { };
struct Aligned96 { __attribute__((aligned(32))) int a; long b[8]; };
int THEIRS(touch)(const void* a, long b);
int MINE(touch)(const void* a, long b) { return a != 0 ? (int)b : 0; }
int THEIRS(empty)(struct Aligned96 a, long b, long c, long d, long f, struct Empty e);
int MINE(empty)(struct Aligned96 a, long b, long c, long d, long f, struct Empty e)
{
    int r = THEIRS(touch)(&a, a.b[1]);
    memset(&a, 0, sizeof(a));
    r += THEIRS(touch)(&b, b);
    memset(&b, 0, sizeof(b));
    r += THEIRS(touch)(&c, c);
    memset(&c, 0, sizeof(c));
    r += THEIRS(touch)(&d, d);
    memset(&d, 0, sizeof(d));
    r += THEIRS(touch)(&f, f);
    memset(&f, 0, sizeof(f));
    r += THEIRS(touch)(&e, 100);
    memset(&e, 90, sizeof(e));
    return r;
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

// Variadic call with a fixed 16-byte nested-X87UP union in memory followed by long double, longs, doubles, and a variadic union (#7255).
long THEIRS(variable_nested_x87)(union NestedX87Mem a1, ...);
long MINE(variable_nested_x87)(union NestedX87Mem a1, ...)
{
    va_list ap;
    va_start(ap, a1);
    const long double a2 = va_arg(ap, long double);
    const long a3 = va_arg(ap, long);
    const double a4 = va_arg(ap, double);
    const double a5 = va_arg(ap, double);
    const double a6 = va_arg(ap, double);
    const long a7 = va_arg(ap, long);
    const long a8 = va_arg(ap, long);
    const long a9 = va_arg(ap, long);
    const long a10 = va_arg(ap, long);
    const long a11 = va_arg(ap, long);
    const union NestedX87Mem a12 = va_arg(ap, union NestedX87Mem);
    va_end(ap);
    long sum = (long)a1.b[0] + (long)a1.b[1] * 2 + (long)a1.b[2] * 3 + (long)a1.b[3] * 4;
    sum += (long)a12.b[0] * 5 + (long)a12.b[3] * 7;
    sum += (long)a2 * 11 + a3 * 13 + (long)(a4 * 2 + a5 * 4 + a6 * 8) + a7 * 17 + a8 * 19 + a9 * 23 + a10 * 29 + a11 * 31;
    return sum;
}

int MINE(run)(void)
{
#define CALL_CHECK(T, bytes) check##T();
    EACH_TYPE(CALL_CHECK)
    EACH_NESTED_UNION(CALL_CHECK)
    EACH_VECTOR(CALL_CHECK)
#define CALL_ADDRESS(T, bytes) address##T();
    EACH_IN_MEMORY(CALL_ADDRESS)
    EACH_UNION_IN_MEMORY(CALL_ADDRESS)
    const Int4x4 v = { 1, 20, 300, 4000 };
    const Short2x4 h = { 1, 2, 3, 4 };
    const struct Vector16 in = { v };
    const Int4x4 sum = THEIRS(vectors)(v, (Real8x2){ 1, 2 }, 3.5, (Char1x8){ 0, 0, 0, 0, 0, 0, 0, 4 }, v + 1, (Real4x2){ 1, 5 }, v - 1, (Char1x16){ 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 6 }, 7, 8, 9, 10, 11, 12, 13,
                                       v * 2, h, (Int4x4){ 9, 8, 7, 6 });
    for (int i = 0; i < 4; i++)
    {
        CHECK(sum[i] == v[i] * 16 - 1 + (9 - i) * 7 + 2 + 3 + 4 + 5 + 6 + 57 + 143 + 4);
    }
    const Int4x8 wide = { 1, 2, 3, 4, 5, 6, 7, 8 };
    const Int4x16 wider = { 9, 8, 7, 6, 5, 4, 3, 2, 1, 10, 11, 12, 13, 14, 15, 16 };
    const struct Aligned32 far = { 5, 6 };
    struct { char c; Loose4x8 v; } loose = { 1, { 1, 2, 3, 4, 5, 6, 7, 8 } }; // at an odd multiple of 4, for a parameter that has another
    CHECK(THEIRS(aligned)(wide, wider, 3, wide * 2, far, 1, 2, 3, 4, 5, 6, 7, wider + 1, 8, wide, far) ==
          THEIRS(aligned)(loose.v, wider, 3, loose.v * 2, far, 1, 2, 3, 4, 5, 6, 7, wider + 1, 8, loose.v, far));
    int expected = (3 * 2 + 7 * 11 + 8 * 13) + 5 + 6 * 17 + 5 * 19 + 6 * 23 - 3;
    for (int x = 0; x < 8; x++)
    {
        expected = expected * 3 + wide[x] * 9 + wider[x] * 12 - wider[x + 8] * 12;
    }
    CHECK(THEIRS(aligned)(wide, wider, 3, wide * 2, far, 1, 2, 3, 4, 5, 6, 7, wider + 1, 8, wide, far) == expected);
    const char* text = "text";
    const int five = 5;
    int (*const qualified)(const int*, Int4x4, const char*, Int4x8, const int*, const char* const*) = THEIRS(qualified);
    expected = (1 * 5) + 'x' * 3 + (4 * 5) * 5 + 6 * 7 + 8 * 11 + 5 * 13 + 't';
    CHECK(THEIRS(qualified)(&five, (Int4x4){ 1, 2, 3, 4 }, text, loose.v, &five, &text) == expected);
    CHECK(qualified(&five, (Int4x4){ 1, 2, 3, 4 }, text, loose.v, &five, &text) == expected);
    CHECK(_Generic(&THEIRS(qualified), int (*)(int*, Int4x4, const char*, Int4x8, const int*, const char* const*): 0,
                   int (*)(const int*, Int4x4, const char*, Int4x8, const int*, char* const*): 0,
                   int (*)(const int*, Int4x4, const char*, Int4x8, const int*, const char* const*): 1, default: 0));
    expected = 0;
    for (int i = 0; i < 4; i++)
    {
        expected = (((expected * 3 + i) * 3 + 8) * 3 + 16) * 3 + 6;
    }
    CHECK(THEIRS(variable_wide)(4, 0, wide, wider, far, 1, wide, wider, far, 2, wide, wider, far, 3, wide, wider, far) == expected);
    expected = 0;
    for (int i = 0; i < 5; i++)
    {
        expected = ((((expected * 3 + 4000) * 3 + 4) * 3 + i) * 3 + 20) * 3 + 8;
    }
    CHECK(THEIRS(variable_vectors)(5, v, h, 0, in, (Real4x2){ 7, 8 }, v, h, 1, in, (Real4x2){ 7, 8 }, v, h, 2, in, (Real4x2){ 7, 8 }, v, h, 3, in, (Real4x2){ 7, 8 }, v, h, 4, in,
                                   (Real4x2){ 7, 8 }) == expected);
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
    const struct Int128 whole = { ((Wide)3 << 64) + 5 };
    const struct Aligned16 sixteen = { 7 };
    const struct PackedX87 packed = { 11 };
    CHECK(THEIRS(stacked)(1, 2, 3, 4, 5, 6, 7, whole, 8, sixteen, 9, packed, sixteen) == 140 + 5 * 8 + 3 * 9 + 80 + 77 + 108 + 143 + 98);
    expected = 0;
    for (int i = 0; i < 3; i++)
    {
        expected = (((expected * 3 + i) * 3 + 5) * 3 + 7) * 3 + 11;
    }
    CHECK(THEIRS(variable_stacked)(3, 0, whole, sixteen, packed, 1, whole, sixteen, packed, 2, whole, sixteen, packed) == expected);
    CHECK(THEIRS(empty)((struct Aligned96){ 5, { 5, 6 } }, 1, 2, 3, 4, (struct Empty){ }) == 6 + 10 + 100);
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
    union NestedX87Mem nx1, nx2;
    nx1.b[0] = (enum NestedAbiEnum)11;
    nx1.b[1] = (enum NestedAbiEnum)22;
    nx1.b[2] = (enum NestedAbiEnum)33;
    nx1.b[3] = (enum NestedAbiEnum)44;
    nx2.b[0] = (enum NestedAbiEnum)55;
    nx2.b[1] = (enum NestedAbiEnum)66;
    nx2.b[2] = (enum NestedAbiEnum)77;
    nx2.b[3] = (enum NestedAbiEnum)88;
    const long nx_exp = 11 + 22 * 2 + 33 * 3 + 44 * 4 + 55 * 5 + 88 * 7 + 6 * 11 + 1001L * 13 + (long)(1.5 * 2 + 2.25 * 4 + 3.125 * 8) +
                        1002L * 17 + 1003L * 19 + 1004L * 23 + 1005L * 29 + 1006L * 31;
    CHECK(THEIRS(variable_nested_x87)(nx1, 6.0L, 1001L, 1.5, 2.25, 3.125, 1002L, 1003L, 1004L, 1005L, 1006L, nx2) == nx_exp);
    return wrong;
}
