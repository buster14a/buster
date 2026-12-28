// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// A complex value where a real type stands, without a cast (C17 6.3.1.7p2): its real part is converted to that type, in initializers, in
// assignments and as an argument. Calls and initializers of `int` and narrower types took the value's address or its bytes (#5573).
// complex_to_scalar_main.c prints the results.

typedef double _Complex Cd;
typedef float _Complex Cf;
typedef long double _Complex Cl;

enum CsKind
{
    CS_NONE,
    CS_SOME = 77,
};

struct CsHolder
{
    int k;
    Cd z;
};

#define CS_CALLEES(NAME, T)                                                                                                    \
    __attribute__((noinline)) double cs_only_##NAME(T x) { return (double)x; }                                                 \
    __attribute__((noinline)) double cs_second_##NAME(int k, T x) { return k + (double)x; }                                    \
    __attribute__((noinline)) double cs_mixed_##NAME(T x, double d) { return d + (double)x; }                                  \
    __attribute__((noinline)) double cs_eighth_##NAME(int a, int b, int c, int d, int e, int f, int g, T x)                    \
    {                                                                                                                          \
        return a + b + c + d + e + f + g + (double)x;                                                                          \
    }                                                                                                                          \
    static inline __attribute__((always_inline)) double cs_inline_##NAME(T x) { return (double)x; }                            \
    double (*cs_pointer_##NAME)(T) = cs_only_##NAME;

#define CS_USE(NAME, T, V)                                                                                                     \
    {                                                                                                                          \
        T first = V;                                                                                                           \
        T later;                                                                                                               \
        later = V;                                                                                                             \
        T list[3] = { 1, V, 1 };                                                                                               \
        struct { char k; T m; char l; } plain = { 1, V, 3 };                                                                   \
        struct { char k; T m; char l; } named = { .m = V, .l = 4 };                                                            \
        static T kept;                                                                                                         \
        kept = V;                                                                                                              \
        *out++ = (double)first;                                                                                                \
        *out++ = (double)later;                                                                                                \
        *out++ = (double)list[1];                                                                                              \
        *out++ = (double)plain.m + plain.l;                                                                                    \
        *out++ = (double)named.m + named.l;                                                                                    \
        *out++ = (double)kept;                                                                                                 \
        *out++ = cs_only_##NAME(V);                                                                                            \
        *out++ = cs_second_##NAME(1, V);                                                                                       \
        *out++ = cs_second_##NAME(h->k + 1, V);                                                                                \
        *out++ = cs_mixed_##NAME(V, 0.5);                                                                                      \
        *out++ = cs_eighth_##NAME(1, 2, 3, 4, 5, 6, 7, V);                                                                     \
        *out++ = cs_inline_##NAME(V);                                                                                          \
        *out++ = cs_pointer_##NAME(V);                                                                                         \
        *out++ = (double)(T)(V);                                                                                               \
    }

#define CS_TYPE(NAME, T)                                                                                                       \
    CS_CALLEES(NAME, T)                                                                                                        \
    double* cs_type_##NAME(double* out, Cd d, Cf f, Cl l, struct CsHolder* h)                                                  \
    {                                                                                                                          \
        CS_USE(NAME, T, d)                                                                                                     \
        CS_USE(NAME, T, f)                                                                                                     \
        CS_USE(NAME, T, l)                                                                                                     \
        CS_USE(NAME, T, h->z)                                                                                                  \
        CS_USE(NAME, T, d + f)                                                                                                 \
        CS_USE(NAME, T, -d * -1.0)                                                                                             \
        return out;                                                                                                            \
    }

CS_TYPE(char, char)
CS_TYPE(uchar, unsigned char)
CS_TYPE(short, short)
CS_TYPE(ushort, unsigned short)
CS_TYPE(int, int)
CS_TYPE(uint, unsigned)
CS_TYPE(long, long)
CS_TYPE(ulong, unsigned long)
CS_TYPE(bool, _Bool)
CS_TYPE(float, float)
CS_TYPE(double, double)
CS_TYPE(ldouble, long double)
CS_TYPE(int128, __int128)
CS_TYPE(enum, enum CsKind)

struct CsBits
{
    unsigned a : 5;
    int b : 9;
    _Bool c : 1;
    long d : 40;
};

double* cs_bits(double* out, Cd d)
{
    struct CsBits all = { d, d, d, d };
    struct CsBits some = { .b = d, .d = d };
    *out++ = all.a;
    *out++ = all.b;
    *out++ = all.c;
    *out++ = (double)all.d;
    *out++ = some.b;
    *out++ = (double)some.d;
    return out;
}

// Values that only the parameter's own type has, for functions with a compact signature (integers and pointers alone) and with a full one,
// and with the parameter in a register and on the stack.
#define CS_WIDE_CALLEES(NAME, T)                                                                                               \
    double cs_w1_##NAME(T x);                                                                                                  \
    double cs_w2_##NAME(T x, double d);                                                                                        \
    double cs_w8_##NAME(int a, int b, int c, int d, int e, int f, long g, T x);
#define CS_WIDE(NAME, V)                                                                                                       \
    *out++ = cs_w1_##NAME(V);                                                                                                  \
    *out++ = cs_w2_##NAME(V, 1.0);                                                                                             \
    *out++ = cs_w8_##NAME(1, 2, 3, 4, 5, 6, 7, V);

CS_WIDE_CALLEES(unsigned, unsigned)
CS_WIDE_CALLEES(long, long)
CS_WIDE_CALLEES(ulong, unsigned long)

double* cs_wide(double* out, Cd d, Cf f, Cl l)
{
    CS_WIDE(unsigned, d * 0x1.8p31)
    CS_WIDE(unsigned, f * 0x1.8p31f)
    CS_WIDE(unsigned, l * 0x1.8p31L)
    CS_WIDE(long, d * 0x1p40)
    CS_WIDE(long, f * -0x1p40f)
    CS_WIDE(long, l * 0x1p40L)
    CS_WIDE(ulong, d * 0x1.8p63)
    CS_WIDE(ulong, f * 0x1.8p63f)
    CS_WIDE(ulong, l * 0x1.8p63L)
    return out;
}
