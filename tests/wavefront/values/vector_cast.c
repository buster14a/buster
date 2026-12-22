// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// GNU C casts between a vector and an integer of its size, and vectors of 16-byte lanes (#6038). A cast keeps the bits,
// whether the operand is an object, a value in a register, a constant or a call's result; `+`, `-`, unary `-`, a scalar
// broadcast and every subscript of __int128, long double and __float128 lanes. vector_cast_main.c prints each value.
void vc_report(const char* text, const void* value, int size);
void* memcpy(void* to, const void* from, unsigned long size);

typedef unsigned char u8;
typedef unsigned long long u64;
typedef __int128 i128;
typedef unsigned __int128 u128;

typedef signed char V1c __attribute__((vector_size(1)));
typedef char V2c __attribute__((vector_size(2)));
typedef short V1s __attribute__((vector_size(2)));
typedef unsigned char V4uc __attribute__((vector_size(4)));
typedef short V2s __attribute__((vector_size(4)));
typedef int V1i __attribute__((vector_size(4)));
typedef float V1f __attribute__((vector_size(4)));
typedef char V8c __attribute__((vector_size(8)));
typedef unsigned short V4us __attribute__((vector_size(8)));
typedef int V2i __attribute__((vector_size(8)));
typedef float V2f __attribute__((vector_size(8)));
typedef long long V1l __attribute__((vector_size(8)));
typedef double V1d __attribute__((vector_size(8)));
typedef char V16c __attribute__((vector_size(16)));
typedef short V8s __attribute__((vector_size(16)));
typedef int V4i __attribute__((vector_size(16)));
typedef float V4f __attribute__((vector_size(16)));
typedef long long V2l __attribute__((vector_size(16)));
typedef double V2d __attribute__((vector_size(16)));
typedef i128 V1q __attribute__((vector_size(16)));

typedef i128 V2q __attribute__((vector_size(32)));
typedef u128 V4uq __attribute__((vector_size(64)));
typedef long double V1x __attribute__((vector_size(16)));
typedef long double V2x __attribute__((vector_size(32)));
typedef __float128 V2t __attribute__((vector_size(32)));

static const u8 vc_raw[16] = { 0x81, 0x92, 0xa3, 0x34, 0xc5, 0x56, 0xe7, 0x18, 0x99, 0x2a, 0xbb, 0x4c, 0xdd, 0x6e, 0x7f, 0x90 };
static int vc_calls;

#define VC_SHOW(text, value) vc_report(text, &(value), (int)sizeof(value))

// V a vector type and I an integer type of its size, in every place an operand or a result can be.
#define VC_PAIR(V, I) \
    static V vc_global_##V##_##I; \
    static I vc_global_##I##_##V; \
    static struct { char before; V member; char after; } vc_struct_##V##_##I; \
    static __attribute__((noinline)) V vc_to_##V##_##I(I x) { vc_calls += 1; return (V)x; } \
    static __attribute__((noinline)) I vc_from_##V##_##I(V x) { vc_calls += 1; return (I)x; } \
    static void vc_pair_##V##_##I(void) \
    { \
        I x; \
        V v; \
        volatile I volatile_x; \
        int one = vc_raw[0] >> 7; \
        memcpy(&x, vc_raw, sizeof(x)); \
        memcpy(&v, vc_raw, sizeof(v)); \
        volatile_x = x; \
        I* px = &x; \
        V* pv = &v; \
        I from_object = (I)v; \
        VC_SHOW(#I " from " #V " object", from_object); \
        I from_pointer; \
        from_pointer = (I)*pv; \
        VC_SHOW(#I " from " #V " pointer", from_pointer); \
        I from_call = (I)vc_to_##V##_##I(x); \
        VC_SHOW(#I " from " #V " call", from_call); \
        I from_both = (I)((I)v & (I)(V)(I)(x + 1)); \
        VC_SHOW(#I " from two " #V, from_both); \
        vc_global_##I##_##V = (I)vc_from_##V##_##I((V)(I)(x + 1)); \
        VC_SHOW(#I " global from " #V, vc_global_##I##_##V); \
        int truth = ((I)v ? 3 : 4) + !(I)v + ((I)v == x) * 8; \
        VC_SHOW(#V " truth", truth); \
        V to_object = (V)x; \
        VC_SHOW(#V " from " #I " object", to_object); \
        V to_pointer; \
        to_pointer = (V)*px; \
        VC_SHOW(#V " from " #I " pointer", to_pointer); \
        V to_volatile = (V)volatile_x; \
        VC_SHOW(#V " from " #I " volatile", to_volatile); \
        V to_register = (V)(I)(x + 1); \
        VC_SHOW(#V " from " #I " register", to_register); \
        V to_call = (V)vc_from_##V##_##I(v); \
        VC_SHOW(#V " from " #I " call", to_call); \
        V to_two = (V)(I)(x + 9) - (V)x; \
        VC_SHOW(#V " from two " #I, to_two); \
        V to_constant = (V)(I)0x1234567; \
        VC_SHOW(#V " from " #I " constant", to_constant); \
        V to_negative = (V)(I)-3; \
        VC_SHOW(#V " from " #I " negative constant", to_negative); \
        V to_choice = one ? (V)x : (V)(I)0; \
        VC_SHOW(#V " from " #I " choice", to_choice); \
        V to_array[2] = { (V)(I)(x + 3), (V)x }; \
        VC_SHOW(#V " array from " #I, to_array); \
        vc_global_##V##_##I = (V)(I)(x + one); \
        VC_SHOW(#V " global from " #I, vc_global_##V##_##I); \
        vc_struct_##V##_##I.member = (V)x; \
        VC_SHOW(#V " member from " #I, vc_struct_##V##_##I); \
        __typeof__(to_object[0]) first = ((V)x)[0]; \
        VC_SHOW(#V " first lane from " #I, first); \
        __typeof__(to_object[0]) last = ((V)(I)(x + 1))[sizeof(V) / sizeof(to_object[0]) - one]; \
        VC_SHOW(#V " last lane from " #I, last); \
        long long widened = (long long)(I)v; \
        VC_SHOW(#V " widened from " #I, widened); \
    }

#define VC_PAIRS(V, S, U) VC_PAIR(V, S) VC_PAIR(V, U)

typedef signed char s8;
typedef unsigned short u16;
typedef unsigned u32;
typedef long long s64;

VC_PAIRS(V1c, s8, u8)
VC_PAIRS(V2c, short, u16)
VC_PAIRS(V1s, short, u16)
VC_PAIRS(V4uc, int, u32)
VC_PAIRS(V2s, int, u32)
VC_PAIRS(V1i, int, u32)
VC_PAIRS(V1f, int, u32)
VC_PAIRS(V8c, s64, u64)
VC_PAIRS(V4us, s64, u64)
VC_PAIRS(V2i, s64, u64)
VC_PAIRS(V2f, s64, u64)
VC_PAIRS(V1l, s64, u64)
VC_PAIRS(V1d, s64, u64)
VC_PAIRS(V16c, i128, u128)
VC_PAIRS(V8s, i128, u128)
VC_PAIRS(V4i, i128, u128)
VC_PAIRS(V4f, i128, u128)
VC_PAIRS(V2l, i128, u128)
VC_PAIRS(V2d, i128, u128)
VC_PAIRS(V1q, i128, u128)

static void vc_pairs(void)
{
#define VC_CALL(V, S, U) vc_pair_##V##_##S(); vc_pair_##V##_##U();
    VC_CALL(V1c, s8, u8)
    VC_CALL(V2c, short, u16)
    VC_CALL(V1s, short, u16)
    VC_CALL(V4uc, int, u32)
    VC_CALL(V2s, int, u32)
    VC_CALL(V1i, int, u32)
    VC_CALL(V1f, int, u32)
    VC_CALL(V8c, s64, u64)
    VC_CALL(V4us, s64, u64)
    VC_CALL(V2i, s64, u64)
    VC_CALL(V2f, s64, u64)
    VC_CALL(V1l, s64, u64)
    VC_CALL(V1d, s64, u64)
    VC_CALL(V16c, i128, u128)
    VC_CALL(V8s, i128, u128)
    VC_CALL(V4i, i128, u128)
    VC_CALL(V4f, i128, u128)
    VC_CALL(V2l, i128, u128)
    VC_CALL(V2d, i128, u128)
    VC_CALL(V1q, i128, u128)
    VC_SHOW("calls", vc_calls);
}

// Casts of other operands: a bit-field, an enumeration and a vector of the same size.
enum vc_enum { VC_ENUM = 0x50003 };

static void vc_operands(void)
{
    struct { u32 field : 32; u64 wide : 64; } bits = { 0x70005, 0x900000008ull };
    V2s from_field = (V2s)bits.field;
    VC_SHOW("V2s from a bit-field", from_field);
    V2i from_wide = (V2i)bits.wide;
    VC_SHOW("V2i from a bit-field", from_wide);
    enum vc_enum e = VC_ENUM;
    V2s from_enum = (V2s)e;
    VC_SHOW("V2s from an enumeration", from_enum);
    enum vc_enum to_enum = (enum vc_enum)from_enum;
    VC_SHOW("enumeration from V2s", to_enum);
    V4i ints = { 1, -2, 3, -4 };
    V16c chars = (V16c)(ints + ints);
    VC_SHOW("V16c from V4i", chars);
    V2l longs = (V2l)(V8s)(V4i)(((i128)5 << 64) + 3);
    VC_SHOW("V2l through V8s and V4i", longs);
}

// Static objects: an expression of a vector type gives an element or member without braces its whole value.
struct vc_member { int before; V2i vector; int after; };
static V2i vc_static = (V2i)0x200000001LL;
static V2i vc_static_paren = ((V2i)0x200000001LL);
static V2i vc_static_array[3] = { (V2i)0x200000001LL, (V2i)0x400000003LL, 5, 6 };
static V2i vc_static_literals[2] = { (V2i){ 1, 2 }, (V2i){ 3, 4 } };
static V2i vc_static_lanes[2] = { 1, 2, 3, 4 };
static V2i vc_static_designated[] = { [2] = (V2i)0x200000001LL, [0] = (V2i)(1LL << 33) };
static V2i vc_static_range[4] = { [1 ... 2] = (V2i)0x200000001LL, (V2i)7LL };
static struct vc_member vc_static_member = { 7, (V2i)0x200000001LL, 8 };
static struct vc_member vc_static_members[2] = { 1, (V2i)0x300000002LL, 4, { .after = 5, .vector = (V2i)0x700000006LL } };
static V2i vc_static_chain[] = { (V2i)(long)5, ((V2i)(((V2i)((6LL << 32))))), (V2i)(V4us)-7LL, (V2i)(s64)-8.5, (V2i)sizeof((V2i)9LL), __extension__(V2i)(1 ? ~10LL : 0) };
static struct { struct vc_member inner[2]; V2i last; } vc_static_nested = { { { 1, { 2, 3 }, 4 }, { 5, (V2i)0x700000006LL, 8 } }, (V2i)0xa00000009LL };
static V4i vc_static_128 = (V4i)(i128)-2;
static V4i vc_static_128s[2] = { (V4i)(i128)-3, 1, 2, 3, 4 };
static V2s vc_static_32[2] = { (V2s)0x20001, (V2s)-2 };
static V8c vc_static_64 = (V8c)0x0807060504030201LL;

static void vc_statics(void)
{
    VC_SHOW("static", vc_static);
    VC_SHOW("static, in parentheses", vc_static_paren);
    VC_SHOW("static array", vc_static_array);
    VC_SHOW("static array of literals", vc_static_literals);
    VC_SHOW("static array of lanes", vc_static_lanes);
    VC_SHOW("static designated array", vc_static_designated);
    VC_SHOW("static range", vc_static_range);
    VC_SHOW("static member", vc_static_member);
    VC_SHOW("static members", vc_static_members);
    VC_SHOW("static chains of casts", vc_static_chain);
    VC_SHOW("static nested members", vc_static_nested);
    static V2i in_function = (V2i)0x200000001LL;
    static struct vc_member member_in_function = { .after = 3, .vector = (V2i)(0x200000001LL + 1) };
    VC_SHOW("static in a function", in_function);
    VC_SHOW("static member in a function", member_in_function);
    VC_SHOW("static of 16 bytes", vc_static_128);
    VC_SHOW("static array of 16 bytes", vc_static_128s);
    VC_SHOW("static array of 4 bytes", vc_static_32);
    VC_SHOW("static of chars", vc_static_64);
    s64 x = 0x200000001LL;
    struct vc_member local = { 7, (V2i)x, 8 };
    VC_SHOW("local member", local);
    struct vc_member designated = { .after = 8, .vector = (V2i)(x + 1) };
    VC_SHOW("local designated member", designated.vector);
    V2i array[] = { (V2i)x, (V2i)0x400000003LL };
    VC_SHOW("local array", array);
}

// Lanes of 16 bytes: a carry crosses to a lane's high half, and a subscript steps by 16 bytes.
static __attribute__((noinline)) V4uq vc_wide_sum(V4uq a, V4uq b)
{
    return a + b;
}

static void vc_wide_int(void)
{
    V2q a = { (i128)~0ull, -5 };
    V2q b = { 1, ((i128)3 << 64) + 9 };
    V2q* p = &a;
    int zero = vc_raw[0] >> 8;
    V2q r = a + b;
    VC_SHOW("i128 sum", r);
    r = b - a;
    VC_SHOW("i128 difference", r);
    r = -b;
    VC_SHOW("i128 negation", r);
    r = ~b;
    VC_SHOW("i128 complement", r);
    r = -(a + b) - -*p;
    VC_SHOW("i128 nested", r);
    r = a + 1;
    VC_SHOW("i128 plus a constant", r);
    r = 1 - a;
    VC_SHOW("constant minus i128", r);
    r = b - (i128)a[0];
    VC_SHOW("i128 minus a lane", r);
    r = a;
    r += b;
    r -= 7;
    VC_SHOW("i128 compound", r);
    i128 lanes[4] = { a[0], a[1], a[zero], a[zero + 1] };
    VC_SHOW("i128 lanes", lanes);
    a[zero + 1] = 77;
    a[zero] += 5;
    (*p)[1] -= 78;
    VC_SHOW("i128 lanes written", a);
    i128 by_long = b[(long)zero + 1] + (&b)[zero][1u - (unsigned)zero];
    VC_SHOW("i128 lane by a long", by_long);
    V4uq wide = { ~0ull, 3, ~(u128)0, (u128)1 << 127 };
    V4uq sum = vc_wide_sum(wide, wide - 1);
    VC_SHOW("u128 sum", sum);
    u128 total = 0;
    for (unsigned i = 0; i < 4; i += 1)
    {
        total = total * 3 + sum[i];
    }
    VC_SHOW("u128 lanes in a loop", total);
}

// A long double's six padding bytes have no value, so its lanes are compared as exact integers.
#define VC_LANES(text, vector) \
    do \
    { \
        long long lanes[2] = { (long long)((vector)[0] * 8), (long long)((vector)[1] * 8) }; \
        VC_SHOW(text, lanes); \
    } while (0)

#define VC_WIDE_FLOAT(V, name, F) \
    static void vc_wide_##name(void) \
    { \
        V a = { (F)1.5, (F)-2.25 }; \
        V b = { (F)3, (F)4.125 }; \
        int one = vc_raw[0] >> 7; \
        V r = a + b; \
        VC_LANES(#name " sum", r); \
        r = a - b; \
        VC_LANES(#name " difference", r); \
        r = -a; \
        VC_LANES(#name " negation", r); \
        r = a + 1; \
        VC_LANES(#name " plus a constant", r); \
        r = (F)0.5 - b; \
        VC_LANES(#name " constant minus", r); \
        r += a; \
        r -= b; \
        VC_LANES(#name " compound", r); \
        long long lane = (long long)(b[one] * 8); \
        VC_SHOW(#name " lane", lane); \
        b[one] = a[one - 1]; \
        VC_LANES(#name " lane written", b); \
    }

VC_WIDE_FLOAT(V2x, x87, long double)
VC_WIDE_FLOAT(V2t, float128, __float128)

void vc_run(void)
{
    vc_pairs();
    vc_operands();
    vc_statics();
    vc_wide_int();
    vc_wide_x87();
    vc_wide_float128();
    V1x x = { 1.5L };
    x = -(x + x);
    int minus_three = (int)x[0];
    VC_SHOW("one x87 lane", minus_three);
}
