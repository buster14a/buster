// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Local aggregate initializer regression suite (#5275):
// - {0} / {} / {0L} / {0u} / {'\0'} / {0.0} / {NULL} on nested structs, unions, arrays, compound literals, plus -0.0 preservation
// - Brace-elision struct-type probing: direct struct calls, scalar calls, parenthesized calls, trailing operators
//   (f(...) + 1, f(...).x, f(...) ? a : b, 1 ? a : b), compound literals, member accesses, and function-pointer calls
// - Flat single-level designated initializers: overrides, exact side-effect order, .field = 0 override, unmentioned-field zeroing,
//   struct-call values, anonymous union/struct members, and mid-initializer bailouts to positional/nested/braced/bitfield/array items
// - Qword/dword/word/byte-packed local char[N] = "..." across lengths 0..65, exact-fit without NUL, truncated, padded,
//   embedded NULs (including designated override), adjacent string concatenation, high-bit bytes (0x80..0xff), and braced/member/2D arrays.

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct LiVec2
{
    int32_t x;
    int32_t y;
} LiVec2;

typedef struct LiRect
{
    LiVec2 lo;
    LiVec2 hi;
} LiRect;

typedef struct LiNested
{
    LiRect r;
    double d;
    void* ptr;
    int64_t big;
    uint8_t tail[5];
} LiNested;

typedef union LiUnion
{
    uint64_t raw;
    double dbl;
    LiVec2 vec;
} LiUnion;

typedef struct LiFlat
{
    int32_t a;
    int64_t b;
    float c;
    double d;
    void* p;
    bool flag;
    uint16_t s;
    uint8_t u;
    LiVec2 pos;
    int32_t z;
} LiFlat;

typedef struct LiMixed
{
    int32_t a;
    int32_t b;
    LiVec2 inner;
    uint32_t bf0 : 5;
    uint32_t bf1 : 7;
    int32_t arr[3];
    char name[12];
    int32_t tail;
} LiMixed;

typedef struct LiAnon
{
    union
    {
        int32_t u_i;
        float u_f;
    };
    int32_t after;
    struct
    {
        int16_t ax;
        int16_t ay;
    };
    int32_t end;
} LiAnon;

typedef struct LiStrCanary
{
    uint8_t pre;
    char s[11];
    uint8_t post;
} LiStrCanary;

typedef struct LiStrOverride
{
    uint8_t pre;
    char s[16];
    uint8_t post;
} LiStrOverride;

static volatile uint64_t li_sink = 0u;
static uint64_t li_log_acc = 0u;
static uint32_t li_log_cnt = 0u;

static uint64_t li_mix(uint64_t h, uint64_t v)
{
    return (h ^ v) * UINT64_C(1099511628211);
}

static uint64_t li_bytes_hash(uint64_t h, const void* p, size_t n)
{
    const unsigned char* const b = (const unsigned char*)p;
    for (size_t i = 0u; i < n; i += 1u)
    {
        h = li_mix(h, b[i]);
    }
    return li_mix(h, n);
}

static int32_t li_bump(int32_t tag)
{
    li_log_cnt += 1u;
    li_log_acc = li_mix(li_log_acc, (uint64_t)(uint32_t)tag + ((uint64_t)li_log_cnt << 16));
    return tag * 10 + (int32_t)li_log_cnt;
}

static LiVec2 li_make_vec2(int32_t x, int32_t y)
{
    LiVec2 v = { x, y };
    return v;
}

static LiVec2 li_zero_vec2(void)
{
    LiVec2 v = { 0 };
    return v;
}

static LiRect li_make_rect(LiVec2 a, LiVec2 b)
{
    LiRect r = { a, b };
    return r;
}

static int32_t li_make_int(int32_t x)
{
    return x * 3 + 1;
}

void li_dirty_stack(void)
{
    volatile unsigned char poison[8192];
    for (size_t i = 0u; i < sizeof(poison); i += 1u)
    {
        poison[i] = 0xa5u;
    }
    li_sink ^= poison[0] ^ poison[sizeof(poison) - 1u];
}

// 1. {0} / {} / {0L} / {0u} / {'\0'} / {0.0} / {NULL} zero-init fast path + -0.0 preservation.
uint64_t li_test_zero_init(void)
{
    LiNested n0 = { 0 };
    LiNested n1 = { 0, };
    LiNested n2 = {};
    LiNested n3 = { 0L };
    LiNested n4 = { 0u };
    LiNested n5 = { '\0' };
    LiNested n6 = { 0.0 };
    LiNested n7 = { 0.0f };
    void* ptrs0[4] = { NULL };
    void* ptrs1[4] = { (void*)0 };
    void* ptrs2[4] = { ((void*)0) };
    LiUnion u0 = { 0 };
    LiUnion u1 = {};
    int32_t mat[3][4] = { 0 };
    LiVec2 arr[4] = { 0 };
    LiMixed mx = { 0 };
    LiNested cl0 = ((LiNested){ 0 });
    LiNested cl1 = ((LiNested){});
    // Negative zero must NOT be treated as all-zero bits!
    double neg_d[2] = { -0.0 };
    float neg_f[2] = { -0.0f };

    uint64_t h = UINT64_C(14695981039346656037);
    h = li_bytes_hash(h, &n0.r, sizeof(n0.r));
    h = li_mix(h, (uint64_t)(n0.d == 0.0 && n0.ptr == NULL && n0.big == 0));
    h = li_bytes_hash(h, n0.tail, sizeof(n0.tail));
    h = li_bytes_hash(h, &n1.r, sizeof(n1.r));
    h = li_bytes_hash(h, n1.tail, sizeof(n1.tail));
    h = li_bytes_hash(h, &n2.r, sizeof(n2.r));
    h = li_bytes_hash(h, n2.tail, sizeof(n2.tail));
    h = li_bytes_hash(h, &n3.r, sizeof(n3.r));
    h = li_bytes_hash(h, &n4.r, sizeof(n4.r));
    h = li_bytes_hash(h, &n5.r, sizeof(n5.r));
    h = li_bytes_hash(h, &n6.r, sizeof(n6.r));
    h = li_bytes_hash(h, &n7.r, sizeof(n7.r));
    h = li_bytes_hash(h, ptrs0, sizeof(ptrs0));
    h = li_bytes_hash(h, ptrs1, sizeof(ptrs1));
    h = li_bytes_hash(h, ptrs2, sizeof(ptrs2));
    h = li_mix(h, u0.raw);
    h = li_mix(h, u1.raw);
    h = li_bytes_hash(h, mat, sizeof(mat));
    h = li_bytes_hash(h, arr, sizeof(arr));
    h = li_mix(h, (uint64_t)(mx.a | mx.b | mx.inner.x | mx.inner.y | (int32_t)mx.bf0 | (int32_t)mx.bf1 | mx.tail));
    h = li_bytes_hash(h, mx.arr, sizeof(mx.arr));
    h = li_bytes_hash(h, mx.name, sizeof(mx.name));
    h = li_bytes_hash(h, &cl0.r, sizeof(cl0.r));
    h = li_bytes_hash(h, &cl1.r, sizeof(cl1.r));
    h = li_bytes_hash(h, neg_d, sizeof(neg_d));
    h = li_bytes_hash(h, neg_f, sizeof(neg_f));
    return h;
}

// 2. Brace-elision struct-type probing at c_wavefront_lower.c:11590.
uint64_t li_test_brace_elision(int32_t seed)
{
    LiVec2 existing = { seed + 1, seed + 2 };
    LiRect src_rect = { { seed + 10, seed + 20 }, { seed + 30, seed + 40 } };
    const LiRect* const rp = &src_rect;
    LiVec2 (*fn_vec)(int32_t, int32_t) = li_make_vec2;
    int32_t (*fn_int)(int32_t) = li_make_int;

    // Direct struct-returning calls, nested calls, 0-arg call, parenthesized calls, single ident.
    LiRect r0 = { li_make_vec2(seed, seed + 5), li_zero_vec2() };
    LiRect r1 = { (li_make_vec2(seed + 7, seed + 8)), ((li_make_vec2(seed + 9, seed + 10))) };
    LiRect r2 = { existing, (existing) };
    // Scalar-returning calls (must brace-elide into lo.x, lo.y, hi.x, hi.y!).
    LiRect r3 = { li_make_int(seed), (li_make_int(seed + 1)), -5, +6 };
    // Trailing operators where `)` is NOT at `pe - 1`!
    LiRect r4 = { li_make_int(seed) + 1, li_make_vec2(seed + 2, seed + 3).x, li_make_vec2(seed + 4, seed + 5).y + 2, seed - 1 };
    // Member access returning struct (direct and after call) + pointer arrow member.
    LiRect r5 = { src_rect.lo, rp->hi };
    LiRect r6 = { li_make_rect(existing, li_make_vec2(11, 22)).hi, li_make_rect(li_make_vec2(33, 44), existing).lo };
    // Ternary expressions (including leading INT literal `1 ? s1 : s2` and leading call `li_make_int(0) ? ...`).
    LiRect r7 = { 1 ? li_make_vec2(seed + 11, seed + 12) : existing, (seed & 1) ? existing : li_make_vec2(seed + 13, seed + 14) };
    LiRect r8 = { li_make_int(seed) ? li_make_vec2(100, 200) : existing, (1 ? existing : li_zero_vec2()) };
    // Function-pointer calls (returning struct vs scalar).
    LiRect r9 = { fn_vec(seed + 21, seed + 22), fn_int(seed + 23), fn_int(seed + 24) };
    // Compound literals: matching, parenthesized, non-matching scalar `(int){...}`, and non-matching + ternary!
    LiRect r10 = { (LiVec2){ seed + 31, seed + 32 }, ((LiVec2){ seed + 33, seed + 34 }) };
    LiRect r11 = { (int32_t){ seed + 41 }, (int32_t){ seed + 42 }, (int32_t){ 1 } ? li_make_vec2(seed + 43, seed + 44) : existing };
    // Nested compound literal inside call arguments.
    LiRect r12 = { li_make_rect((LiVec2){ seed + 51, seed + 52 }, (LiVec2){ seed + 53, seed + 54 }).lo, li_make_vec2(seed + 55, seed + 56) };
    // Postfix chains: `(&p->a)->b`, `arr[idx].f`, `(*p).f`, `*ptr`, `(&x)[0].f`, and trailing-op guard.
    struct LiBoxHolder
    {
        LiRect box;
    } holder = { src_rect };
    const struct LiBoxHolder* const hp = &holder;
    LiRect r_arr[2] = { src_rect, { { seed + 61, seed + 62 }, { seed + 63, seed + 64 } } };
    const LiVec2* const vp = &existing;
    LiRect r13 = { (&hp->box)->lo, r_arr[(seed & 1) ? 1 : 0].hi };
    LiRect r14 = { (*rp).hi, *vp };
    LiRect r15 = { (&hp->box)->lo.x + 1, (&src_rect)[0].lo.y + 2, r_arr[0].hi.x, r_arr[1].lo.y };

    uint64_t h = UINT64_C(14695981039346656037);
    h = li_bytes_hash(h, &r0, sizeof(r0));
    h = li_bytes_hash(h, &r1, sizeof(r1));
    h = li_bytes_hash(h, &r2, sizeof(r2));
    h = li_bytes_hash(h, &r3, sizeof(r3));
    h = li_bytes_hash(h, &r4, sizeof(r4));
    h = li_bytes_hash(h, &r5, sizeof(r5));
    h = li_bytes_hash(h, &r6, sizeof(r6));
    h = li_bytes_hash(h, &r7, sizeof(r7));
    h = li_bytes_hash(h, &r8, sizeof(r8));
    h = li_bytes_hash(h, &r9, sizeof(r9));
    h = li_bytes_hash(h, &r10, sizeof(r10));
    h = li_bytes_hash(h, &r11, sizeof(r11));
    h = li_bytes_hash(h, &r12, sizeof(r12));
    h = li_bytes_hash(h, &r13, sizeof(r13));
    h = li_bytes_hash(h, &r14, sizeof(r14));
    h = li_bytes_hash(h, &r15, sizeof(r15));
    return h;
}

// 3. Flat single-level designated initializers, overrides, side-effect order, and mid-init bailouts.
uint64_t li_test_designated(int32_t seed)
{
    li_log_acc = UINT64_C(14695981039346656037);
    li_log_cnt = 0u;

    int32_t dummy = seed;
    LiVec2 v0 = { seed + 1, seed + 2 };

    // Pure flat designated init (out of order, partial, trailing comma, mixed scalars + struct call).
    LiFlat f0 = {
        .pos = li_make_vec2(seed + 3, seed + 4),
        .flag = (seed != 0),
        .d = (double)seed * 0.5,
        .a = seed + 17,
        .p = &dummy,
        .u = (uint8_t)(seed + 9),
    };
    // Overrides (last-write-wins, explicit zero override `.a = 0`, struct override) + non-overridden declaration-order side effects.
    LiFlat f1 = {
        .a = 111 + seed,
        .b = (int64_t)li_bump(3) * UINT64_C(1000000000),
        .a = 222 + seed,
        .c = (float)li_bump(5) + 0.25f,
        .a = 0,
        .s = (uint16_t)li_bump(6),
        .pos = v0,
        .pos = (li_make_vec2(seed + 7, seed + 8)),
    };
    // Compound literal with flat designated init (out of order; pure expressions for C17 order independence).
    LiFlat f2 = (LiFlat){ .z = seed + 70, .b = -123456789LL, .pos = li_make_vec2(9, 10) };

    // Mid-init bailouts after side effects in flat loop (declaration order, non-overridden: proves zero double evaluation!).
    // 3a: flat `.a` followed by positional element `b` (lands in `.b`, NOT `.a`!).
    LiMixed m0 = { .a = li_bump(10), li_bump(11), .tail = li_bump(12) };
    // 3b: flat `.a` followed by nested designator `.inner.y` and compound literal `.inner = ((LiVec2){...})`.
    LiMixed m1 = { .a = li_bump(13), .b = li_bump(14), .inner.y = li_bump(15) };
    LiMixed m2 = { .a = li_bump(16), .inner = ((LiVec2){ li_bump(17), li_bump(18) }), .tail = li_bump(19) };
    // 3c: flat `.a` followed by bitfields, array, and string field.
    LiMixed m3 = { .a = li_bump(20), .bf0 = 19u, .bf1 = 77u, .arr = { 101, 202, 303 }, .name = "flat_bail", .tail = li_bump(21) };
    // 3d: anonymous union/struct members and bailout with union-overlap skip.
    LiAnon an0 = { .u_i = li_bump(22), .ax = 11, .ay = 22, .end = li_bump(23) };
    LiAnon an1 = { .u_i = li_bump(24), li_bump(25), .end = li_bump(26) };

    uint64_t h = li_log_acc;
    h = li_mix(h, li_log_cnt);
    h = li_mix(h, (uint64_t)(uint32_t)f0.a);
    h = li_mix(h, (uint64_t)f0.b);
    h = li_bytes_hash(h, &f0.c, sizeof(f0.c));
    h = li_bytes_hash(h, &f0.d, sizeof(f0.d));
    h = li_mix(h, (uint64_t)(f0.p == &dummy));
    h = li_mix(h, (uint64_t)f0.flag);
    h = li_mix(h, (uint64_t)f0.s);
    h = li_mix(h, (uint64_t)f0.u);
    h = li_bytes_hash(h, &f0.pos, sizeof(f0.pos));
    h = li_mix(h, (uint64_t)(uint32_t)f0.z);

    h = li_mix(h, (uint64_t)(uint32_t)f1.a);
    h = li_mix(h, (uint64_t)f1.b);
    h = li_bytes_hash(h, &f1.c, sizeof(f1.c));
    h = li_bytes_hash(h, &f1.d, sizeof(f1.d));
    h = li_mix(h, (uint64_t)(f1.p == NULL));
    h = li_mix(h, (uint64_t)f1.flag);
    h = li_mix(h, (uint64_t)f1.s);
    h = li_mix(h, (uint64_t)f1.u);
    h = li_bytes_hash(h, &f1.pos, sizeof(f1.pos));
    h = li_mix(h, (uint64_t)(uint32_t)f1.z);

    h = li_mix(h, (uint64_t)(uint32_t)f2.a);
    h = li_mix(h, (uint64_t)f2.b);
    h = li_bytes_hash(h, &f2.pos, sizeof(f2.pos));
    h = li_mix(h, (uint64_t)(uint32_t)f2.z);

    h = li_mix(h, (uint64_t)(uint32_t)m0.a);
    h = li_mix(h, (uint64_t)(uint32_t)m0.b);
    h = li_bytes_hash(h, &m0.inner, sizeof(m0.inner));
    h = li_mix(h, (uint64_t)(uint32_t)m0.tail);

    h = li_mix(h, (uint64_t)(uint32_t)m1.a);
    h = li_mix(h, (uint64_t)(uint32_t)m1.b);
    h = li_bytes_hash(h, &m1.inner, sizeof(m1.inner));
    h = li_mix(h, (uint64_t)(uint32_t)m1.tail);

    h = li_mix(h, (uint64_t)(uint32_t)m2.a);
    h = li_mix(h, (uint64_t)(uint32_t)m2.b);
    h = li_bytes_hash(h, &m2.inner, sizeof(m2.inner));
    h = li_mix(h, (uint64_t)(uint32_t)m2.tail);

    h = li_mix(h, (uint64_t)(uint32_t)m3.a);
    h = li_mix(h, (uint64_t)(m3.bf0 | (m3.bf1 << 8)));
    h = li_bytes_hash(h, m3.arr, sizeof(m3.arr));
    h = li_bytes_hash(h, m3.name, sizeof(m3.name));
    h = li_mix(h, (uint64_t)(uint32_t)m3.tail);

    h = li_mix(h, (uint64_t)(uint32_t)an0.u_i);
    h = li_mix(h, (uint64_t)(uint32_t)an0.after);
    h = li_mix(h, (uint64_t)(uint16_t)an0.ax);
    h = li_mix(h, (uint64_t)(uint16_t)an0.ay);
    h = li_mix(h, (uint64_t)(uint32_t)an0.end);

    h = li_mix(h, (uint64_t)(uint32_t)an1.u_i);
    h = li_mix(h, (uint64_t)(uint32_t)an1.after);
    h = li_mix(h, (uint64_t)(uint32_t)an1.end);
    return h;
}

// 4. Qword/dword/word/byte-packed local string-array initializers across lengths 0..65 + edge cases.
uint64_t li_test_strings(void)
{
    uint64_t h = UINT64_C(14695981039346656037);

    // Every length 0..65 inclusive (all 8/4/2/1 remainder combinations).
    char s0[16] = "";
    char s1[16] = "A";
    char s2[16] = "AB";
    char s3[16] = "ABC";
    char s4[16] = "ABCD";
    char s5[16] = "ABCDE";
    char s6[16] = "ABCDEF";
    char s7[16] = "ABCDEFG";
    char s8[16] = "ABCDEFGH";
    char s9[16] = "ABCDEFGHI";
    char s10[16] = "ABCDEFGHIJ";
    char s11[16] = "ABCDEFGHIJK";
    char s12[16] = "ABCDEFGHIJKL";
    char s13[16] = "ABCDEFGHIJKLM";
    char s14[16] = "ABCDEFGHIJKLMN";
    char s15[16] = "ABCDEFGHIJKLMNO";
    char s16[24] = "0123456789abcdef";
    char s17[24] = "0123456789abcdefG";
    char s18[24] = "0123456789abcdefGH";
    char s19[24] = "0123456789abcdefGHI";
    char s20[24] = "0123456789abcdefGHIJ";
    char s21[24] = "0123456789abcdefGHIJK";
    char s22[24] = "0123456789abcdefGHIJKL";
    char s23[32] = "0123456789abcdef0123456";
    char s24[32] = "0123456789abcdef01234567";
    char s25[32] = "0123456789abcdef012345678";
    char s26[32] = "0123456789abcdef0123456789";
    char s27[32] = "0123456789abcdef0123456789a";
    char s28[32] = "0123456789abcdef0123456789ab";
    char s29[32] = "0123456789abcdef0123456789abc";
    char s30[32] = "0123456789abcdef0123456789abcd";
    char s31[40] = "0123456789abcdef0123456789abcde";
    char s32[40] = "0123456789abcdef0123456789abcdef";
    char s33[40] = "0123456789abcdef0123456789abcdef0";
    char s34[40] = "0123456789abcdef0123456789abcdef01";
    char s35[40] = "0123456789abcdef0123456789abcdef012";
    char s36[40] = "0123456789abcdef0123456789abcdef0123";
    char s37[40] = "0123456789abcdef0123456789abcdef01234";
    char s38[40] = "0123456789abcdef0123456789abcdef012345";
    char s39[48] = "0123456789abcdef0123456789abcdef0123456";
    char s40[48] = "0123456789abcdef0123456789abcdef01234567";
    char s41[48] = "0123456789abcdef0123456789abcdef012345678";
    char s42[48] = "0123456789abcdef0123456789abcdef0123456789";
    char s43[48] = "0123456789abcdef0123456789abcdef0123456789a";
    char s44[48] = "0123456789abcdef0123456789abcdef0123456789ab";
    char s45[48] = "0123456789abcdef0123456789abcdef0123456789abc";
    char s46[48] = "0123456789abcdef0123456789abcdef0123456789abcd";
    char s47[56] = "0123456789abcdef0123456789abcdef0123456789abcde";
    char s48[56] = "0123456789abcdef0123456789abcdef0123456789abcdef";
    char s49[56] = "0123456789abcdef0123456789abcdef0123456789abcdef0";
    char s50[56] = "0123456789abcdef0123456789abcdef0123456789abcdef01";
    char s51[56] = "0123456789abcdef0123456789abcdef0123456789abcdef012";
    char s52[56] = "0123456789abcdef0123456789abcdef0123456789abcdef0123";
    char s53[56] = "0123456789abcdef0123456789abcdef0123456789abcdef01234";
    char s54[56] = "0123456789abcdef0123456789abcdef0123456789abcdef012345";
    char s55[64] = "0123456789abcdef0123456789abcdef0123456789abcdef0123456";
    char s56[64] = "0123456789abcdef0123456789abcdef0123456789abcdef01234567";
    char s57[64] = "0123456789abcdef0123456789abcdef0123456789abcdef012345678";
    char s58[64] = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789";
    char s59[64] = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789a";
    char s60[64] = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789ab";
    char s61[64] = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abc";
    char s62[64] = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcd";
    char s63[72] = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcde";
    char s64[72] = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
    char s65[72] = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef!";

    // Exact fit without NUL (including adjacent canary fields inside a struct) and truncated strings.
    char exact1[1] = "Z";
    char exact7[7] = "1234567";
    char exact8[8] = "12345678";
    char exact11[11] = "hello world";
    char exact15[15] = "0123456789abcde";
    char exact65[65] = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef!";
    char trunc5[5] = "hello world";
    char trunc9[9] = "0123456789abcdef";
    LiStrCanary can = { .pre = 0x5au, .s = "hello world", .post = 0xa5u };

    // Embedded NULs (including full 8-byte zero gap in direct init AND designated override over non-zero bytes!).
    char emb[32] = "ab\0\0\0\0\0\0\0\0\0\0\0\0cd";
    LiStrOverride ovr = { .pre = 0x33u, .s = "123456789abcdef", .s = "x\0\0\0\0\0\0\0\0\0\0\0\0\0\0y", .post = 0x77u };

    // High-bit bytes (bit 31 set with upper 32 bits zero: tests zero-extending MOV_RI32 sz=2).
    char hibit[16] = "\x01\x02\x03\x80\x00\x00\x00\x00\xff\xfe\xfd\x80\x7f\x81\x82";

    // Adjacent string literal concatenation, braced string init, string-subscript char array, and 2D char array.
    char adj[32] = "hello " "world " "packed_5275";
    char braced[20] = { "braced_packed" };
    char braced_adj[20] = { "braced_" "adj", };
    char non_str[3] = { "x"[0], 'y' };
    char mat[3][17] = { "row0", "row1_exact_fit_17", { "row2_braced" } };

    h = li_bytes_hash(h, s0, sizeof(s0));
    h = li_bytes_hash(h, s1, sizeof(s1));
    h = li_bytes_hash(h, s2, sizeof(s2));
    h = li_bytes_hash(h, s3, sizeof(s3));
    h = li_bytes_hash(h, s4, sizeof(s4));
    h = li_bytes_hash(h, s5, sizeof(s5));
    h = li_bytes_hash(h, s6, sizeof(s6));
    h = li_bytes_hash(h, s7, sizeof(s7));
    h = li_bytes_hash(h, s8, sizeof(s8));
    h = li_bytes_hash(h, s9, sizeof(s9));
    h = li_bytes_hash(h, s10, sizeof(s10));
    h = li_bytes_hash(h, s11, sizeof(s11));
    h = li_bytes_hash(h, s12, sizeof(s12));
    h = li_bytes_hash(h, s13, sizeof(s13));
    h = li_bytes_hash(h, s14, sizeof(s14));
    h = li_bytes_hash(h, s15, sizeof(s15));
    h = li_bytes_hash(h, s16, sizeof(s16));
    h = li_bytes_hash(h, s17, sizeof(s17));
    h = li_bytes_hash(h, s18, sizeof(s18));
    h = li_bytes_hash(h, s19, sizeof(s19));
    h = li_bytes_hash(h, s20, sizeof(s20));
    h = li_bytes_hash(h, s21, sizeof(s21));
    h = li_bytes_hash(h, s22, sizeof(s22));
    h = li_bytes_hash(h, s23, sizeof(s23));
    h = li_bytes_hash(h, s24, sizeof(s24));
    h = li_bytes_hash(h, s25, sizeof(s25));
    h = li_bytes_hash(h, s26, sizeof(s26));
    h = li_bytes_hash(h, s27, sizeof(s27));
    h = li_bytes_hash(h, s28, sizeof(s28));
    h = li_bytes_hash(h, s29, sizeof(s29));
    h = li_bytes_hash(h, s30, sizeof(s30));
    h = li_bytes_hash(h, s31, sizeof(s31));
    h = li_bytes_hash(h, s32, sizeof(s32));
    h = li_bytes_hash(h, s33, sizeof(s33));
    h = li_bytes_hash(h, s34, sizeof(s34));
    h = li_bytes_hash(h, s35, sizeof(s35));
    h = li_bytes_hash(h, s36, sizeof(s36));
    h = li_bytes_hash(h, s37, sizeof(s37));
    h = li_bytes_hash(h, s38, sizeof(s38));
    h = li_bytes_hash(h, s39, sizeof(s39));
    h = li_bytes_hash(h, s40, sizeof(s40));
    h = li_bytes_hash(h, s41, sizeof(s41));
    h = li_bytes_hash(h, s42, sizeof(s42));
    h = li_bytes_hash(h, s43, sizeof(s43));
    h = li_bytes_hash(h, s44, sizeof(s44));
    h = li_bytes_hash(h, s45, sizeof(s45));
    h = li_bytes_hash(h, s46, sizeof(s46));
    h = li_bytes_hash(h, s47, sizeof(s47));
    h = li_bytes_hash(h, s48, sizeof(s48));
    h = li_bytes_hash(h, s49, sizeof(s49));
    h = li_bytes_hash(h, s50, sizeof(s50));
    h = li_bytes_hash(h, s51, sizeof(s51));
    h = li_bytes_hash(h, s52, sizeof(s52));
    h = li_bytes_hash(h, s53, sizeof(s53));
    h = li_bytes_hash(h, s54, sizeof(s54));
    h = li_bytes_hash(h, s55, sizeof(s55));
    h = li_bytes_hash(h, s56, sizeof(s56));
    h = li_bytes_hash(h, s57, sizeof(s57));
    h = li_bytes_hash(h, s58, sizeof(s58));
    h = li_bytes_hash(h, s59, sizeof(s59));
    h = li_bytes_hash(h, s60, sizeof(s60));
    h = li_bytes_hash(h, s61, sizeof(s61));
    h = li_bytes_hash(h, s62, sizeof(s62));
    h = li_bytes_hash(h, s63, sizeof(s63));
    h = li_bytes_hash(h, s64, sizeof(s64));
    h = li_bytes_hash(h, s65, sizeof(s65));
    h = li_bytes_hash(h, exact1, sizeof(exact1));
    h = li_bytes_hash(h, exact7, sizeof(exact7));
    h = li_bytes_hash(h, exact8, sizeof(exact8));
    h = li_bytes_hash(h, exact11, sizeof(exact11));
    h = li_bytes_hash(h, exact15, sizeof(exact15));
    h = li_bytes_hash(h, exact65, sizeof(exact65));
    h = li_bytes_hash(h, trunc5, sizeof(trunc5));
    h = li_bytes_hash(h, trunc9, sizeof(trunc9));
    h = li_bytes_hash(h, &can, sizeof(can));
    h = li_bytes_hash(h, emb, sizeof(emb));
    h = li_bytes_hash(h, &ovr, sizeof(ovr));
    h = li_bytes_hash(h, hibit, sizeof(hibit));
    h = li_bytes_hash(h, adj, sizeof(adj));
    h = li_bytes_hash(h, braced, sizeof(braced));
    h = li_bytes_hash(h, braced_adj, sizeof(braced_adj));
    h = li_bytes_hash(h, non_str, sizeof(non_str));
    h = li_bytes_hash(h, mat, sizeof(mat));
    return h;
}
