// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Integer operations on constants, and operations that a constant leaves without effect or makes cheaper (#5829): each at the
// edges of every width and sign, beside the same operation on values the compiler can't know. An operation without a defined
// result (a division by zero or of the least value by -1, a shift past the width) stands only where it doesn't run.
// const_fold_main.c prints cf_results and checks that each pair agrees.

typedef signed char I8;
typedef unsigned char U8;
typedef short I16;
typedef unsigned short U16;
typedef unsigned int U32;
typedef long long I64;
typedef unsigned long long U64;

extern volatile I64 cf_opaque[2];

// What the operators give for constants A and B of type T, and for the same values read from memory.
#define BOTH(T, A, B)                                                                                                        \
    {                                                                                                                        \
        const U64 folded = MIX(T, ((T)(A)), ((T)(B)));                                                                       \
        cf_opaque[0] = (I64)(T)(A);                                                                                          \
        cf_opaque[1] = (I64)(T)(B);                                                                                          \
        const T a = (T)cf_opaque[0];                                                                                         \
        const T b = (T)cf_opaque[1];                                                                                         \
        const U64 run = MIX(T, a, b);                                                                                        \
        out[n++] = folded;                                                                                                   \
        out[n++] = run;                                                                                                      \
    }

// B1 knows a literal's value and folds it on its own; what comes out of ~ is an operation, so the rest reads its operands
// through one.
#define THROUGH_NOT(a, b)                                                                                                    \
    ((U64)((a) >> ((b) & 7)) * 109u ^ (U64)((U32)(a) << ((b) & 7)) * 113u ^ (U64)((U32)(a) * (U32)(b)) * 127u ^              \
     (U64)((U32)(a) - (U32)(b)) * 131u ^ (U64)((b) != 0 && (I64)(b) != -1 ? (I64)((a) / (b)) : 9) * 137u ^                   \
     (U64)((b) != 0 && (I64)(b) != -1 ? (I64)((a) % (b)) : 9) * 139u ^ (U64)((a) < (b)) * 149u ^ (U64)((a) >= (b)) * 151u)

// Unsigned where a signed operation could overflow; the shifts stay below the width.
#define MIX(T, a, b)                                                                                                         \
    ((U64)((U64)(a) + (U64)(b)) * 3u ^ (U64)((U32)(a) - (U32)(b)) * 5u ^ (U64)((U32)(a) * (U32)(b)) * 7u ^ (U64)((a) & (b)) * 11u ^ \
     (U64)((a) | (b)) * 13u ^ (U64)((a) ^ (b)) * 17u ^ (U64)(~(a)) * 19u ^ (U64)(0u - (U64)(a)) * 23u ^ (U64)(!(a)) * 29u ^  \
     (U64)((a) < (b)) * 31u ^ (U64)((a) <= (b)) * 37u ^ (U64)((a) > (b)) * 41u ^ (U64)((a) >= (b)) * 43u ^                   \
     (U64)((a) == (b)) * 47u ^ (U64)((a) != (b)) * 53u ^ (U64)((U32)(a) << ((b) & 15)) * 59u ^ (U64)((a) >> ((b) & 15)) * 61u ^ \
     (U64)((b) != 0 && (U64)(b) != ~0ull && (I64)(b) != -1 ? (I64)((a) / (b)) : 9) * 67u ^                                   \
     (U64)((b) != 0 && (I64)(b) != -1 ? (I64)((a) % (b)) : 9) * 71u ^ (U64)(I8)(a) * 73u ^ (U64)(U8)(a) * 79u ^              \
     (U64)(I16)(b) * 83u ^ (U64)(U16)(b) * 89u ^ (U64)(int)(a) * 97u ^ (U64)(U32)(b) * 101u ^ (U64)((a) && (b)) * 103u ^      \
     (U64)((_Bool)(a)) * 107u ^ THROUGH_NOT(~(a), ~(b)))

static int pairs_i8(U64* out, int n)
{
    BOTH(I8, 0, 0)
    BOTH(I8, 1, 0)
    BOTH(I8, 0, 1)
    BOTH(I8, 7, 3)
    BOTH(I8, -7, 3)
    BOTH(I8, 7, -3)
    BOTH(I8, -1, -1)
    BOTH(I8, 127, 1)
    BOTH(I8, 127, -1)
    BOTH(I8, -128, 1)
    BOTH(I8, -128, 127)
    BOTH(I8, 127, 127)
    BOTH(I8, 100, 31)
    return n;
}

static int pairs_u8(U64* out, int n)
{
    BOTH(U8, 0, 0)
    BOTH(U8, 1, 0)
    BOTH(U8, 0, 1)
    BOTH(U8, 7, 3)
    BOTH(U8, -7, 3)
    BOTH(U8, 7, -3)
    BOTH(U8, -1, -1)
    BOTH(U8, 255, 1)
    BOTH(U8, 255, -1)
    BOTH(U8, 0, 1)
    BOTH(U8, 0, 255)
    BOTH(U8, 255, 255)
    BOTH(U8, 100, 31)
    return n;
}

static int pairs_i16(U64* out, int n)
{
    BOTH(I16, 0, 0)
    BOTH(I16, 1, 0)
    BOTH(I16, 0, 1)
    BOTH(I16, 7, 3)
    BOTH(I16, -7, 3)
    BOTH(I16, 7, -3)
    BOTH(I16, -1, -1)
    BOTH(I16, 32767, 1)
    BOTH(I16, 32767, -1)
    BOTH(I16, -32768, 1)
    BOTH(I16, -32768, 32767)
    BOTH(I16, 32767, 32767)
    BOTH(I16, 100, 31)
    return n;
}

static int pairs_u16(U64* out, int n)
{
    BOTH(U16, 0, 0)
    BOTH(U16, 1, 0)
    BOTH(U16, 0, 1)
    BOTH(U16, 7, 3)
    BOTH(U16, -7, 3)
    BOTH(U16, 7, -3)
    BOTH(U16, -1, -1)
    BOTH(U16, 65535, 1)
    BOTH(U16, 65535, -1)
    BOTH(U16, 0, 1)
    BOTH(U16, 0, 65535)
    BOTH(U16, 65535, 65535)
    BOTH(U16, 100, 31)
    return n;
}

static int pairs_i32(U64* out, int n)
{
    BOTH(int, 0, 0)
    BOTH(int, 1, 0)
    BOTH(int, 0, 1)
    BOTH(int, 7, 3)
    BOTH(int, -7, 3)
    BOTH(int, 7, -3)
    BOTH(int, -1, -1)
    BOTH(int, 2147483647, 1)
    BOTH(int, 2147483647, -1)
    BOTH(int, -2147483647 - 1, 1)
    BOTH(int, -2147483647 - 1, 2147483647)
    BOTH(int, 2147483647, 2147483647)
    BOTH(int, 100, 31)
    return n;
}

static int pairs_u32(U64* out, int n)
{
    BOTH(U32, 0, 0)
    BOTH(U32, 1, 0)
    BOTH(U32, 0, 1)
    BOTH(U32, 7, 3)
    BOTH(U32, -7, 3)
    BOTH(U32, 7, -3)
    BOTH(U32, -1, -1)
    BOTH(U32, 4294967295u, 1)
    BOTH(U32, 4294967295u, -1)
    BOTH(U32, 0, 1)
    BOTH(U32, 0, 4294967295u)
    BOTH(U32, 4294967295u, 4294967295u)
    BOTH(U32, 100, 31)
    return n;
}

static int pairs_i64(U64* out, int n)
{
    BOTH(I64, 0, 0)
    BOTH(I64, 1, 0)
    BOTH(I64, 0, 1)
    BOTH(I64, 7, 3)
    BOTH(I64, -7, 3)
    BOTH(I64, 7, -3)
    BOTH(I64, -1, -1)
    BOTH(I64, 9223372036854775807ll, 1)
    BOTH(I64, 9223372036854775807ll, -1)
    BOTH(I64, -9223372036854775807ll - 1, 1)
    BOTH(I64, -9223372036854775807ll - 1, 9223372036854775807ll)
    BOTH(I64, 9223372036854775807ll, 9223372036854775807ll)
    BOTH(I64, 100, 31)
    return n;
}

static int pairs_u64(U64* out, int n)
{
    BOTH(U64, 0, 0)
    BOTH(U64, 1, 0)
    BOTH(U64, 0, 1)
    BOTH(U64, 7, 3)
    BOTH(U64, -7, 3)
    BOTH(U64, 7, -3)
    BOTH(U64, -1, -1)
    BOTH(U64, 18446744073709551615ull, 1)
    BOTH(U64, 18446744073709551615ull, -1)
    BOTH(U64, 0, 1)
    BOTH(U64, 0, 18446744073709551615ull)
    BOTH(U64, 18446744073709551615ull, 18446744073709551615ull)
    BOTH(U64, 100, 31)
    return n;
}

// A constant that leaves X as it is, clears it or makes the operation another one, and the ones next to it. P is T's promoted
// type without its sign: a signed product may not overflow here, and a negative value may not be shifted left, even by zero.
#define KEEPS(T, P, M)                                                                                                       \
    static U64 keeps_##T(T x)                                                                                                \
    {                                                                                                                        \
        const U64 same = (U64)(x + 0) + (U64)(x - 0) * 3u + (U64)(x | 0) * 5u + (U64)(x ^ 0) * 7u + (U64)((P)x << 0) * 11u + \
                         (U64)(x > 0 ? x << 0 : 1) * 37u + (U64)(x >> 0) * 13u + (U64)(x * 1) * 17u + (U64)(x / 1) * 19u +   \
                         (U64)(x & M) * 23u;                                                                                 \
        const U64 none = (U64)(x * 0) + (U64)(x & 0) + (U64)(x % 1) + (U64)(x & 0x7fff) + (U64)(x & 0xffffff) * 3u;          \
        const P u = (P)x;                                                                                                    \
        const U64 powers = (U64)(u * 2u) + (U64)(u * 4u) * 3u + (U64)(u * 8u) * 5u + (U64)(u * 1024u) * 7u +                 \
                           (U64)(u * 0x80000000u) * 11u + (U64)(u * 0x8000000000000000u) * 13u + (U64)(4u * u) * 17u;        \
        const U64 near = (U64)(u * 6u) + (U64)(u * 12u) * 3u + (U64)(u << 1) * 5u + (U64)(u >> 1) * 7u + (U64)(x >> 1) * 11u +\
                         (U64)(x & 0xffff) * 13u + (U64)(x & 0xffffffffu) * 17u + (U64)(u / 2u) * 19u;                       \
        return same ^ (none + 1u) * 29u ^ powers * 31u ^ near * 37u;                                                         \
    }
KEEPS(I16, U32, ~0)
KEEPS(U16, U32, 0xffffffffu)
KEEPS(int, U32, -1)
KEEPS(U32, U32, 0xffffffffu)
KEEPS(I64, U64, -1ll)
KEEPS(U64, U64, ~0ull)

// Signed products by powers of two, which have a result for every X. The least X gives the least int and the least I64.
static U64 signed_powers(I16 x)
{
    const int i = x;
    const I64 l = x;
    const U64 narrow = (U64)(i * 2) + (U64)(i * 4) * 3u + (U64)(8 * i) * 5u + (U64)(i * 65536) * 7u;
    return narrow ^ ((U64)(l * 2) + (U64)(4 * l) * 3u + (U64)(l * 2147483648ll) * 5u + (U64)(l * 281474976710656ll) * 7u) * 11u;
}

// Lua's and SQLite's kinds of masks, and an index whose scale an address holds.
#define MASK1(n, p) ((~((~(U32)0) << (n))) << (p))
#define MASK0(n, p) (~MASK1(n, p))
struct Cell { I64 value; U8 tag; };
static U64 fields(U32 i, const struct Cell* base, const int* k, const I64* w, const U16* h)
{
    const int a = (int)((i >> 7) & MASK1(8, 0));
    const int b = (int)((i >> 16) & MASK1(8, 0));
    const U32 set = (i & MASK0(8, 24)) | (((U32)a << 24) & MASK1(8, 24));
    return (U64)base[a & 3].value + base[b & 3].tag * 3u + (U64)k[a & 7] * 5u + (U64)w[b & 7] * 7u + h[a & 7] * 11u + set * 13ull;
}

// Undefined operations on constants that don't run: they may not stop the compile, or trap.
static int guarded(int zero)
{
    int r = 1;
    if (zero)
    {
        r += 5 / (int)(sizeof(int) - 4u);
        r += (-2147483647 - 1) / -1;
        r += ~2147483647 / -1;
        r += ~2147483647 % ~0;
        r += (int)(~9223372036854775807ll / ~0ll);
        r += ~5 / ~~0;
        r += ~5 % ~~0;
        r += ~5 << ~~40;
        r += 5 % 0;
        r += 1 << 40;
        r += (int)(7ll >> 64);
    }
    return r + (zero ? 1 / 0 : 2);
}

int cf_results(U64* out)
{
    static const struct Cell cells[4] = { { 11, 1 }, { 22, 2 }, { 33, 3 }, { 44, 4 } };
    static const int k[8] = { 1, -2, 3, -4, 5, -6, 7, -8 };
    static const I64 w[8] = { 1ll << 40, -5, 6, 7, 8, 9, 10, -11 };
    static const U16 h[8] = { 1, 2, 3, 4, 5, 60000, 7, 8 };
    static const I64 xs[7] = { 0, 1, -1, 12345, -32768, 2147483647, -9223372036854775807ll - 1 };
    int n = 0;
    n = pairs_i8(out, n);
    n = pairs_u8(out, n);
    n = pairs_i16(out, n);
    n = pairs_u16(out, n);
    n = pairs_i32(out, n);
    n = pairs_u32(out, n);
    n = pairs_i64(out, n);
    n = pairs_u64(out, n);
    const int pairs = n;
    for (int i = 0; i < 7; i += 1)
    {
        out[n++] = keeps_I16((I16)(xs[i] >> 3)) + keeps_U16((U16)xs[i]);
        out[n++] = keeps_int((int)(xs[i] >> 34)) + keeps_U32((U32)xs[i]);
        out[n++] = keeps_I64(xs[i] >> 2) + keeps_U64((U64)xs[i]);
        out[n++] = signed_powers((I16)xs[i]);
        out[n++] = fields((U32)xs[i] * 2654435761u, cells, k, w, h);
    }
    out[n++] = (U64)guarded(0);
    out[n++] = (U64)pairs;
    return n;
}
