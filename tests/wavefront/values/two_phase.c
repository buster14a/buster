// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Two-phase tile lowering (bdepth==0 FILE_SCOPE sweep -> FUNC_BODY sweep),
// ordering flush guards, lazy static inline deferral, minimal-width bitfield
// global stores, and 2D flat small-struct array initializers (#5104).

#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>

// --- 1. Forward-declared struct tag completed between queued functions ---
struct TpFwd;

static int tp_fwd_null(const struct TpFwd* p)
{
    return p == 0 ? 11 : 22;
}

struct TpFwd
{
    int a;
    long b;
};

static long tp_fwd_sum(const struct TpFwd* p)
{
    return (long)p->a + p->b + (long)sizeof(struct TpFwd);
}

// --- 2. #pragma pack between queued functions ---
#pragma pack(push, 1)
struct TpPack1
{
    uint8_t a;
    uint32_t b;
    uint16_t c;
};
#pragma pack(pop)

static unsigned tp_pack1_size(void)
{
    struct TpPack1 x = { 3u, 0x10203040u, 0x5060u };
    return (unsigned)sizeof(struct TpPack1) * 100u + x.a + (x.b & 0xffu) + (x.c & 0xffu);
}

#pragma pack(push, 4)
struct TpPack4
{
    uint8_t a;
    uint32_t b;
    uint16_t c;
};
#pragma pack(pop)

static unsigned tp_pack4_size(void)
{
    return (unsigned)sizeof(struct TpPack4);
}

// --- 3. Queued functions covering 0, 1..6, >6, float/bool/struct, variadic, weak, K&R ---
struct TpPair
{
    int x;
    int y;
};

static int tp_zero_a(void)
{
    return 17;
}

static int tp_zero_b()
{
    return 29;
}

static int tp_many_params(int a, int b, int c, int d, int e, int f, int g, int h, int i)
{
    return a + 2 * b + 3 * c + 4 * d + 5 * e + 6 * f + 7 * g + 8 * h + 9 * i;
}

static int tp_special_params(double x, float y, bool flag, struct TpPair p)
{
    int v = (int)(x * 4.0) + (int)(y * 2.0) + p.x * 3 + p.y * 5;
    return flag ? v + 1 : v - 1;
}

static int tp_variadic(int n, ...)
{
    va_list ap;
    va_start(ap, n);
    int sum = 0;
    for (int i = 0; i < n; i += 1)
    {
        sum += va_arg(ap, int) * (i + 1);
    }
    va_end(ap);
    return sum;
}

__attribute__((weak)) int tp_weak_fn(int x)
{
    return x * 3 + 7;
}

int tp_global_before_weak_var(int x)
{
    return x * 5 + 1;
}

extern __attribute__((weak)) const int tp_weak_ext[];

static int tp_kr_proto();

static int tp_call_kr(int x)
{
    return tp_kr_proto(x, x + 5);
}

static int tp_kr_proto(a, b)
int a;
int b;
{
    return a * 7 + b * 11;
}

// Global taking the address of a queued function between queued functions.
static int (*const tp_fn_ptr_global)(int) = tp_weak_fn;

// --- 4. Lazy static inline deferral (unused, direct, transitive, address-taken, recursive, trailing attr) ---
typedef struct TpPair TpPairAlias;

static inline int tp_unused_inline_a(int a, double b, const TpPairAlias* p, int c, int d, int e, int f, int g)
{
    return a + (int)b + p->x + c + d + e + f + g;
}

static inline int tp_unused_inline_void(void)
{
    return 999;
}

static inline int tp_inl_leaf(int a, int b) __attribute__((unused))
{
    return a * 13 + b * 17;
}

static inline int tp_inl_zero()
{
    return 41;
}

static inline int tp_inl_trans(int a, int b, int c, int d, int e, int f, int g, double w)
{
    return tp_inl_leaf(a + g, b + f) + c + d + e + (int)(w * 10.0) + tp_inl_zero();
}

static inline int tp_inl_rec_addr(int n, int acc)
{
    int result = acc;
    if (n > 0)
    {
        result = tp_inl_rec_addr(n - 1, acc + n * n);
    }
    return result;
}

static int tp_inl_preproto(int x, double y);

static inline int tp_inl_preproto(int x, double y)
{
    return x * 5 + (int)(y * 8.0);
}

static int (*const tp_inl_fp)(int, int) = &tp_inl_rec_addr;

// --- 5. Minimal-width bitfield global stores (8/16/32/64-bit) & 2D flat small-struct arrays ---
struct TpBitfields
{
    unsigned b1 : 3;
    unsigned b2 : 5;
    unsigned w1 : 6;
    unsigned w2 : 10;
    unsigned d1 : 11;
    unsigned d2 : 13;
    unsigned d3 : 8;
    uint64_t q1 : 20;
    uint64_t q2 : 24;
    uint64_t q3 : 20;
};

static const struct TpBitfields tp_bf_tbl[] = {
    { 5u, 27u, 45u, 913u, 1500u, 7001u, 219u, 0x54321u, 0xabcdefu, 0x98765u },
    { 7u, 31u, 63u, 1023u, 2047u, 8191u, 255u, 0xfffffu, 0xffffffu, 0xfffffu },
    { 1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u, 9u, 10u },
};

enum TpTag
{
    TP_TAG_A = 3,
    TP_TAG_B = 11,
    TP_TAG_C = 29,
};

struct TpTiny2
{
    uint8_t kind : 3;
    uint8_t flags : 5;
    int16_t val;
};

static const struct TpTiny2 tp_2d_a[][2] = {
    { { 1, 2, -10 }, { 3, 4, 20 } },
    { { TP_TAG_A, 15, 300 }, { 5, TP_TAG_B, -400 } },
    { { 7, 31, 1024 }, { 0, 0, -1 } },
    { { 2, 18, 77 }, {} },
    { {}, { 4, 9, TP_TAG_C } },
    { { 6, 12, -32768 }, { 1, 1, 32767 }, },
    { [1] = { 5, 6, 42 } },
};

struct TpTiny5
{
    uint16_t a : 4;
    uint16_t b : 12;
};

static const struct TpTiny5 tp_2d_b[][5] = {
    { { 1, 10 }, { 2, 20 }, { 3, 30 }, { 4, 40 }, { 5, 50 } },
    { { 6, 60 }, { 7, 70 }, { 8, 80 }, { 9, 90 }, { 10, 100 } },
    { { 11, 110 }, { 12, 120 }, { 13, 130 }, { 14, 140 }, { 15, 150 } },
    { { 0, 4095 }, { 15, 0 }, { 7, 2048 } },
    { { 3, 77 }, { 4, 88 }, { 5, 99 }, { 6, 111 }, { 7, 222 } },
};

// --- Entry points called by two_phase_main.c ---
int tp_check_two_phase(int seed)
{
    struct TpFwd fwd = { seed, (long)seed * 3L + 5L };
    struct TpPair pair = { seed + 1, seed + 2 };
    int r = tp_fwd_null(0) + (int)tp_fwd_sum(&fwd);
    r += (int)tp_pack1_size() + (int)tp_pack4_size();
    r += tp_zero_a() + tp_zero_b();
    r += tp_many_params(seed, 2, 3, 4, 5, 6, 7, 8, 9);
    r += tp_special_params(3.5, 2.5f, (seed & 1) != 0, pair);
    r += tp_variadic(4, seed, 10, 20, 30);
    r += tp_fn_ptr_global(seed) + tp_global_before_weak_var(seed) + tp_call_kr(seed);
    return r;
}

int tp_check_lazy_inlines(int seed)
{
    int r = tp_inl_trans(seed, 2, 3, 4, 5, 6, 7, 1.5);
    r += tp_inl_fp(5, seed);
    r += tp_inl_preproto(seed, 2.25);
    return r;
}

unsigned tp_check_data_tables(void)
{
    unsigned h = (unsigned)(sizeof(tp_bf_tbl) + sizeof(tp_2d_a) + sizeof(tp_2d_b));
    const unsigned char* p0 = (const unsigned char*)tp_bf_tbl;
    for (unsigned i = 0u; i < sizeof(tp_bf_tbl); i += 1u)
    {
        h = h * 33u + p0[i];
    }
    const unsigned char* p1 = (const unsigned char*)tp_2d_a;
    for (unsigned i = 0u; i < sizeof(tp_2d_a); i += 1u)
    {
        h = h * 33u + p1[i];
    }
    const unsigned char* p2 = (const unsigned char*)tp_2d_b;
    for (unsigned i = 0u; i < sizeof(tp_2d_b); i += 1u)
    {
        h = h * 33u + p2[i];
    }
    return h;
}
