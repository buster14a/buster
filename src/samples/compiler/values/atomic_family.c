// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Remaining GNU __atomic_* builtins (#5565): {and,or,xor,nand}_fetch, fetch_nand, generic load/store/exchange/
// compare_exchange (1..8B inline, 3/5/12/16/24B via libatomic), thread_fence, signal_fence, test_and_set, clear,
// always_lock_free, is_lock_free, __has_builtin, and __GCC_ATOMIC_TEST_AND_SET_TRUEVAL.

#include <stdint.h>
#include <stddef.h>

#if !defined(__GCC_ATOMIC_TEST_AND_SET_TRUEVAL) || __GCC_ATOMIC_TEST_AND_SET_TRUEVAL != 1
#error missing or wrong __GCC_ATOMIC_TEST_AND_SET_TRUEVAL
#endif

#if !__has_builtin(__atomic_load_n) || !__has_builtin(__atomic_store_n) || !__has_builtin(__atomic_exchange_n) || \
    !__has_builtin(__atomic_compare_exchange_n) || !__has_builtin(__atomic_add_fetch) || !__has_builtin(__atomic_sub_fetch) || \
    !__has_builtin(__atomic_fetch_add) || !__has_builtin(__atomic_fetch_sub) || !__has_builtin(__atomic_fetch_or) || \
    !__has_builtin(__atomic_fetch_and) || !__has_builtin(__atomic_fetch_xor) || !__has_builtin(__atomic_and_fetch) || \
    !__has_builtin(__atomic_or_fetch) || !__has_builtin(__atomic_xor_fetch) || !__has_builtin(__atomic_nand_fetch) || \
    !__has_builtin(__atomic_fetch_nand) || !__has_builtin(__atomic_load) || !__has_builtin(__atomic_store) || \
    !__has_builtin(__atomic_exchange) || !__has_builtin(__atomic_compare_exchange) || !__has_builtin(__atomic_thread_fence) || \
    !__has_builtin(__atomic_signal_fence) || !__has_builtin(__atomic_test_and_set) || !__has_builtin(__atomic_clear) || \
    !__has_builtin(__atomic_always_lock_free) || !__has_builtin(__atomic_is_lock_free)
#error missing __has_builtin for __atomic_*
#endif

#if __has_builtin(__atomic_nonsense)
#error bogus __has_builtin(__atomic_nonsense)
#endif

_Static_assert(__atomic_always_lock_free(1, 0), "1B lock free");
_Static_assert(__atomic_always_lock_free(2, 0), "2B lock free");
_Static_assert(!__atomic_always_lock_free(3, 0), "3B not lock free");
_Static_assert(__atomic_always_lock_free(4, 0), "4B lock free");
_Static_assert(__atomic_always_lock_free(8, 0), "8B lock free");
_Static_assert(!__atomic_always_lock_free(16, 0), "16B not always lock free on baseline x86-64");
_Static_assert(sizeof(__atomic_always_lock_free(4, 0)) == sizeof(_Bool), "always_lock_free returns _Bool");
_Static_assert(sizeof(__atomic_is_lock_free(4, 0)) == sizeof(_Bool), "is_lock_free returns _Bool");

int af_glob_int = __atomic_always_lock_free(4, 0);
double af_glob_dbl = __atomic_always_lock_free(8, 0);
enum
{
    AF_ENUM_1 = __atomic_always_lock_free(1, 0),
    AF_ENUM_3 = __atomic_always_lock_free(3, 0),
    AF_ENUM_4 = __atomic_always_lock_free(4, 0),
    AF_ENUM_16 = __atomic_always_lock_free(16, 0),
};
int af_enum_sum(void)
{
    return AF_ENUM_1 * 1000 + AF_ENUM_3 * 100 + AF_ENUM_4 * 10 + AF_ENUM_16;
}

typedef struct
{
    unsigned char b[3];
} AfS3;

typedef struct
{
    unsigned char b[5];
} AfS5;

typedef struct
{
    uint32_t a;
    uint32_t b;
    uint32_t c;
} AfS12;

typedef struct
{
    uint64_t x;
    uint64_t y;
    uint64_t z;
} AfS24;

typedef struct
{
    uint16_t lo;
    uint16_t hi;
} AfS4;

typedef struct
{
    uint32_t lo;
    uint32_t hi;
} AfS8;

static int af_side_count = 0;

static int af_mo(int m)
{
    af_side_count += 1;
    return m;
}

static _Bool af_wk(_Bool w)
{
    af_side_count += 10;
    return w;
}

static size_t af_sz(size_t n)
{
    af_side_count += 100;
    return n;
}

static void* af_ptr(void* p)
{
    af_side_count += 1000;
    return p;
}

uint64_t af_bitrmw_u8(uint8_t* p, uint8_t m1, uint8_t m2, uint8_t m3, uint8_t m4, uint8_t m5)
{
    uint64_t acc = 0u;
    uint8_t r1 = __atomic_and_fetch(p, m1, __ATOMIC_SEQ_CST);
    uint8_t r2 = __atomic_or_fetch(p, m2, __ATOMIC_ACQ_REL);
    uint8_t r3 = __atomic_xor_fetch(p, m3, __ATOMIC_RELEASE);
    uint8_t r4 = __atomic_fetch_nand(p, m4, __ATOMIC_ACQUIRE);
    uint8_t r5 = __atomic_nand_fetch(p, m5, __ATOMIC_RELAXED);
    __atomic_and_fetch(p, (uint8_t)0xffu, __ATOMIC_RELAXED);
    __atomic_or_fetch(p, (uint8_t)0x00u, __ATOMIC_RELAXED);
    __atomic_xor_fetch(p, (uint8_t)0x00u, __ATOMIC_RELAXED);
    __atomic_fetch_nand(p, (uint8_t)0xffu, __ATOMIC_SEQ_CST);
    __atomic_nand_fetch(p, (uint8_t)0xffu, __ATOMIC_SEQ_CST);
    acc = (uint64_t)r1 | ((uint64_t)r2 << 8) | ((uint64_t)r3 << 16) | ((uint64_t)r4 << 24) |
          ((uint64_t)r5 << 32) | ((uint64_t)*p << 40);
    return acc;
}

int64_t af_bitrmw_s8(int8_t* p)
{
    int8_t r1 = __atomic_and_fetch(p, (int8_t)0x7f, __ATOMIC_SEQ_CST);
    int8_t r2 = __atomic_or_fetch(p, (int8_t)-128, __ATOMIC_SEQ_CST);
    int8_t r3 = __atomic_xor_fetch(p, (int8_t)0x55, __ATOMIC_SEQ_CST);
    int8_t r4 = __atomic_fetch_nand(p, (int8_t)0x0f, __ATOMIC_SEQ_CST);
    int8_t r5 = __atomic_nand_fetch(p, (int8_t)0x33, __ATOMIC_SEQ_CST);
    return (int64_t)r1 * 100000000LL + (int64_t)r2 * 1000000LL + (int64_t)r3 * 10000LL +
           (int64_t)r4 * 100LL + (int64_t)r5 + (int64_t)*p * 7LL;
}

uint64_t af_bitrmw_u16(uint16_t* p)
{
    uint16_t r1 = __atomic_and_fetch(p, (uint16_t)0x0ff0u, __ATOMIC_SEQ_CST);
    uint16_t r2 = __atomic_or_fetch(p, (uint16_t)0xa005u, __ATOMIC_ACQ_REL);
    uint16_t r3 = __atomic_xor_fetch(p, (uint16_t)0x1234u, __ATOMIC_RELAXED);
    uint16_t r4 = __atomic_fetch_nand(p, (uint16_t)0x55aau, __ATOMIC_SEQ_CST);
    uint16_t r5 = __atomic_nand_fetch(p, (uint16_t)0x0f0fu, __ATOMIC_SEQ_CST);
    return (uint64_t)r1 ^ ((uint64_t)r2 << 11) ^ ((uint64_t)r3 << 22) ^ ((uint64_t)r4 << 33) ^
           ((uint64_t)r5 << 44) ^ ((uint64_t)*p << 48);
}

int64_t af_bitrmw_s16(int16_t* p)
{
    int16_t r1 = __atomic_or_fetch(p, (int16_t)-32768, __ATOMIC_SEQ_CST);
    int16_t r2 = __atomic_and_fetch(p, (int16_t)-16, __ATOMIC_SEQ_CST);
    int16_t r3 = __atomic_xor_fetch(p, (int16_t)0x00ff, __ATOMIC_SEQ_CST);
    int16_t r4 = __atomic_fetch_nand(p, (int16_t)0x00ff, __ATOMIC_SEQ_CST);
    int16_t r5 = __atomic_nand_fetch(p, (int16_t)-1, __ATOMIC_SEQ_CST);
    return (int64_t)r1 + (int64_t)r2 * 3 + (int64_t)r3 * 5 + (int64_t)r4 * 7 + (int64_t)r5 * 11 + (int64_t)*p * 13;
}

uint64_t af_bitrmw_u32(uint32_t* p)
{
    af_side_count = 0;
    uint32_t r1 = __atomic_and_fetch(p, 255.75f, af_mo(__ATOMIC_SEQ_CST));
    uint32_t r2 = __atomic_or_fetch(p, 0x12340000u, af_mo(__ATOMIC_ACQ_REL));
    uint32_t r3 = __atomic_xor_fetch(p, 0x0f0f0f0fu, af_mo(__ATOMIC_RELAXED));
    uint32_t r4 = __atomic_fetch_nand(p, 0xf0f0f0f0u, af_mo(__ATOMIC_SEQ_CST));
    uint32_t r5 = __atomic_nand_fetch(p, 0x00ff00ffu, af_mo(__ATOMIC_SEQ_CST));
    return (uint64_t)r1 ^ ((uint64_t)r2 << 5) ^ ((uint64_t)r3 << 10) ^ ((uint64_t)r4 << 15) ^
           ((uint64_t)r5 << 20) ^ ((uint64_t)*p << 25) ^ (uint64_t)af_side_count;
}

uint64_t af_bitrmw_u64(uint64_t* p)
{
    uint64_t r1 = __atomic_and_fetch(p, UINT64_C(0xffffffff0000ffff), __ATOMIC_SEQ_CST);
    uint64_t r2 = __atomic_or_fetch(p, UINT64_C(0x000000005a5a0000), __ATOMIC_SEQ_CST);
    uint64_t r3 = __atomic_xor_fetch(p, UINT64_C(0x1122334455667788), __ATOMIC_SEQ_CST);
    uint64_t r4 = __atomic_fetch_nand(p, UINT64_C(0xf0f0f0f00f0f0f0f), __ATOMIC_SEQ_CST);
    uint64_t r5 = __atomic_nand_fetch(p, UINT64_C(0x00ff00ffff00ff00), __ATOMIC_SEQ_CST);
    return r1 ^ (r2 * 3u) ^ (r3 * 5u) ^ (r4 * 7u) ^ (r5 * 11u) ^ (*p * 13u);
}

void af_bitrmw_u128(unsigned __int128* p, uint64_t out[12])
{
    unsigned __int128 m1 = ((unsigned __int128)UINT64_C(0xff00ff00ff00ff00) << 64) | UINT64_C(0x00ff00ff00ff00ff);
    unsigned __int128 m2 = ((unsigned __int128)UINT64_C(0x00aa00aa00aa00aa) << 64) | UINT64_C(0x5500550055005500);
    unsigned __int128 m3 = ((unsigned __int128)UINT64_C(0x123456789abcdef0) << 64) | UINT64_C(0x0fedcba987654321);
    unsigned __int128 m4 = ((unsigned __int128)UINT64_C(0xf0f0f0f0f0f0f0f0) << 64) | UINT64_C(0x0f0f0f0f0f0f0f0f);
    unsigned __int128 m5 = ((unsigned __int128)UINT64_C(0x3333333333333333) << 64) | UINT64_C(0xcccccccccccccccc);
    unsigned __int128 r1 = __atomic_and_fetch(p, m1, __ATOMIC_SEQ_CST);
    unsigned __int128 r2 = __atomic_or_fetch(p, m2, __ATOMIC_ACQ_REL);
    unsigned __int128 r3 = __atomic_xor_fetch(p, m3, __ATOMIC_RELAXED);
    unsigned __int128 r4 = __atomic_fetch_nand(p, m4, __ATOMIC_SEQ_CST);
    unsigned __int128 r5 = __atomic_nand_fetch(p, m5, __ATOMIC_SEQ_CST);
    unsigned __int128 fin = *p;
    out[0] = (uint64_t)r1;
    out[1] = (uint64_t)(r1 >> 64);
    out[2] = (uint64_t)r2;
    out[3] = (uint64_t)(r2 >> 64);
    out[4] = (uint64_t)r3;
    out[5] = (uint64_t)(r3 >> 64);
    out[6] = (uint64_t)r4;
    out[7] = (uint64_t)(r4 >> 64);
    out[8] = (uint64_t)r5;
    out[9] = (uint64_t)(r5 >> 64);
    out[10] = (uint64_t)fin;
    out[11] = (uint64_t)(fin >> 64);
}

uint64_t af_generic_1_to_8(void)
{
    uint64_t h = 0u;
    // 1-byte
    uint8_t a1 = 0x11u, v1 = 0x22u, r1 = 0u, e1 = 0x99u, d1 = 0x33u;
    __atomic_load(&a1, &r1, __ATOMIC_ACQUIRE);
    __atomic_store(&a1, &v1, __ATOMIC_RELEASE);
    __atomic_exchange(&a1, &d1, &r1, __ATOMIC_SEQ_CST);
    _Bool ok1f = __atomic_compare_exchange(&a1, &e1, &v1, 0, __ATOMIC_SEQ_CST, __ATOMIC_RELAXED);
    _Bool ok1s = __atomic_compare_exchange(&a1, &e1, &v1, 1, __ATOMIC_SEQ_CST, __ATOMIC_RELAXED);
    h ^= (uint64_t)r1 | ((uint64_t)a1 << 8) | ((uint64_t)e1 << 16) | ((uint64_t)ok1f << 24) | ((uint64_t)ok1s << 25);

    // 2-byte
    uint16_t a2 = 0x1122u, v2 = 0x3344u, r2 = 0u, e2 = 0x3344u, d2 = 0x5566u;
    __atomic_store(&a2, &v2, __ATOMIC_SEQ_CST);
    __atomic_load(&a2, &r2, __ATOMIC_SEQ_CST);
    _Bool ok2 = __atomic_compare_exchange(&a2, &e2, &d2, 0, __ATOMIC_SEQ_CST, __ATOMIC_ACQUIRE);
    __atomic_exchange(&a2, &v2, &r2, __ATOMIC_ACQ_REL);
    h ^= ((uint64_t)r2 << 28) ^ ((uint64_t)a2 << 44) ^ ((uint64_t)ok2 << 60);

    // 4-byte struct + aliasing (val==ret, exp==ptr on success)
    AfS4 s4 = { 0x1234u, 0x5678u }, v4 = { 0x9abcu, 0xdef0u }, r4 = { 0u, 0u };
    __atomic_exchange(&s4, &v4, &v4, __ATOMIC_SEQ_CST); // val == ret!
    __atomic_load(&s4, &r4, __ATOMIC_RELAXED);
    AfS4 d4 = { 0x4242u, 0x2424u };
    _Bool ok4 = __atomic_compare_exchange(&s4, &s4, &d4, 0, __ATOMIC_SEQ_CST, __ATOMIC_RELAXED); // exp == ptr!
    h ^= (uint64_t)v4.lo ^ ((uint64_t)v4.hi << 16) ^ ((uint64_t)r4.lo << 32) ^ ((uint64_t)s4.lo << 48) ^ ((uint64_t)ok4 << 61);

    // 8-byte struct + double + aliasing (ptr==val, ptr==ret)
    AfS8 s8 = { 0x11112222u, 0x33334444u }, v8 = { 0x55556666u, 0x77778888u }, r8 = { 0u, 0u };
    __atomic_store(&s8, &s8, __ATOMIC_RELEASE); // ptr == val
    __atomic_load(&s8, &s8, __ATOMIC_ACQUIRE);  // ptr == ret
    __atomic_exchange(&s8, &v8, &r8, __ATOMIC_SEQ_CST);
    double dsrc = 3.25, ddst = 0.0, dexp = 3.25, ddes = -7.5;
    __atomic_store(&ddst, &dsrc, __ATOMIC_SEQ_CST);
    _Bool okd = __atomic_compare_exchange(&ddst, &dexp, &ddes, 0, __ATOMIC_SEQ_CST, __ATOMIC_RELAXED);
    uint64_t dbits = 0u;
    __atomic_load(&ddst, (double*)&dbits, __ATOMIC_SEQ_CST);
    h ^= (uint64_t)r8.lo ^ ((uint64_t)r8.hi << 32) ^ dbits ^ ((uint64_t)okd << 62);
    return h;
}

uint64_t af_generic_large(void)
{
    uint64_t h = 0u;
    // 3-byte struct via libatomic
    AfS3 s3 = { { 1u, 2u, 3u } }, v3 = { { 4u, 5u, 6u } }, r3 = { { 0u, 0u, 0u } };
    AfS3 e3 = { { 9u, 9u, 9u } }, d3 = { { 7u, 8u, 9u } };
    __atomic_load(&s3, &r3, __ATOMIC_SEQ_CST);
    __atomic_store(&s3, &v3, __ATOMIC_RELEASE);
    _Bool ok3f = __atomic_compare_exchange(&s3, &e3, &d3, 0, __ATOMIC_SEQ_CST, __ATOMIC_RELAXED);
    _Bool ok3s = __atomic_compare_exchange(&s3, &e3, &d3, 0, __ATOMIC_SEQ_CST, __ATOMIC_RELAXED);
    __atomic_exchange(&s3, &v3, &r3, __ATOMIC_SEQ_CST);
    h ^= (uint64_t)r3.b[0] | ((uint64_t)r3.b[1] << 8) | ((uint64_t)r3.b[2] << 16) |
         ((uint64_t)s3.b[0] << 24) | ((uint64_t)ok3f << 32) | ((uint64_t)ok3s << 33);

    // 5-byte struct via libatomic
    AfS5 s5 = { { 10u, 20u, 30u, 40u, 50u } }, v5 = { { 11u, 22u, 33u, 44u, 55u } }, r5 = { { 0u } };
    __atomic_exchange(&s5, &v5, &r5, __ATOMIC_SEQ_CST);
    h ^= ((uint64_t)r5.b[4] << 34) ^ ((uint64_t)s5.b[4] << 42);

    // 12-byte struct via libatomic
    AfS12 s12 = { 100u, 200u, 300u }, v12 = { 400u, 500u, 600u }, r12 = { 0u, 0u, 0u };
    AfS12 e12 = { 400u, 500u, 600u }, d12 = { 700u, 800u, 900u };
    __atomic_store(&s12, &v12, __ATOMIC_SEQ_CST);
    _Bool ok12 = __atomic_compare_exchange(&s12, &e12, &d12, 0, __ATOMIC_SEQ_CST, __ATOMIC_RELAXED);
    __atomic_load(&s12, &r12, __ATOMIC_ACQUIRE);
    h ^= (uint64_t)r12.a ^ ((uint64_t)r12.b << 12) ^ ((uint64_t)r12.c << 24) ^ ((uint64_t)ok12 << 50);

    // 16-byte __int128 via generic pointer forms
    unsigned __int128 s16 = ((unsigned __int128)UINT64_C(0x1122334455667788) << 64) | UINT64_C(0x99aabbccddeeff00);
    unsigned __int128 v16 = ((unsigned __int128)UINT64_C(0xabcdef0123456789) << 64) | UINT64_C(0x0123456789abcdef);
    unsigned __int128 r16 = 0u, e16 = v16, d16 = s16 ^ v16;
    __atomic_exchange(&s16, &v16, &r16, __ATOMIC_SEQ_CST);
    _Bool ok16 = __atomic_compare_exchange(&s16, &e16, &d16, 1, __ATOMIC_SEQ_CST, __ATOMIC_RELAXED);
    unsigned __int128 l16 = 0u;
    __atomic_load(&s16, &l16, __ATOMIC_SEQ_CST);
    h ^= (uint64_t)r16 ^ (uint64_t)(r16 >> 64) ^ (uint64_t)l16 ^ (uint64_t)(l16 >> 64) ^ ((uint64_t)ok16 << 51);

    // 24-byte struct with side-effecting weak/succ/fail/mo
    af_side_count = 0;
    AfS24 s24 = { 1u, 2u, 3u }, v24 = { 4u, 5u, 6u }, r24 = { 0u, 0u, 0u };
    AfS24 e24 = { 4u, 5u, 6u }, d24 = { 7u, 8u, 9u };
    __atomic_store(&s24, &v24, af_mo(__ATOMIC_RELEASE));
    _Bool ok24 = __atomic_compare_exchange(&s24, &e24, &d24, af_wk(0), af_mo(__ATOMIC_SEQ_CST), af_mo(__ATOMIC_RELAXED));
    __atomic_exchange(&s24, &v24, &r24, af_mo(__ATOMIC_ACQ_REL));
    h ^= r24.x ^ (r24.y << 7) ^ (r24.z << 14) ^ ((uint64_t)ok24 << 52) ^ ((uint64_t)af_side_count << 53);
    return h;
}

int af_fences_and_flags(void)
{
    af_side_count = 0;
    __atomic_thread_fence(__ATOMIC_RELAXED);
    __atomic_thread_fence(__ATOMIC_CONSUME);
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
    __atomic_thread_fence(__ATOMIC_RELEASE);
    __atomic_thread_fence(__ATOMIC_ACQ_REL);
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    __atomic_thread_fence(af_mo(__ATOMIC_SEQ_CST));
    __atomic_signal_fence(__ATOMIC_RELAXED);
    __atomic_signal_fence(__ATOMIC_ACQ_REL);
    __atomic_signal_fence(__ATOMIC_SEQ_CST);
    __atomic_signal_fence(af_mo(__ATOMIC_ACQUIRE));

    unsigned char f1 = 0u;
    _Bool t1 = __atomic_test_and_set(&f1, af_mo(__ATOMIC_ACQUIRE));
    _Bool t2 = __atomic_test_and_set(&f1, __ATOMIC_SEQ_CST);
    unsigned char after_tas = f1;
    __atomic_clear(&f1, __ATOMIC_RELEASE);
    unsigned char after_rel = f1;
    f1 = 1u;
    __atomic_clear(&f1, __ATOMIC_SEQ_CST);
    unsigned char after_sc = f1;
    f1 = 1u;
    __atomic_clear(&f1, af_mo(__ATOMIC_RELAXED));
    unsigned char after_rt = f1;

    // Unused test_and_set and void* argument
    unsigned char f2 = 0u;
    void* vp = &f2;
    __atomic_test_and_set(vp, __ATOMIC_SEQ_CST);
    unsigned char f2_set = f2;
    __atomic_clear(vp, __ATOMIC_RELEASE);

    // Non-zero byte canonicalizes to 1 as _Bool (matches clang)
    unsigned char f3 = 42u;
    _Bool t3 = __atomic_test_and_set(&f3, __ATOMIC_SEQ_CST);
    return (int)t1 + (int)t2 * 2 + (int)after_tas * 4 + (int)after_rel * 8 + (int)after_sc * 16 +
           (int)after_rt * 32 + (int)f2_set * 64 + (int)f2 * 128 + (int)t3 * 256 + (int)f3 * 512 +
           af_side_count * 10000;
}

int af_lock_free_queries(void)
{
    char cbuf[16] = { 0 };
    int iv = 0;
    long lv = 0;
    __int128 i128 = 0;

    af_side_count = 0;
    int a_null = __atomic_always_lock_free(1, 0) + __atomic_always_lock_free(2, 0) * 2 +
                 __atomic_always_lock_free(3, 0) * 4 + __atomic_always_lock_free(4, 0) * 8 +
                 __atomic_always_lock_free(8, 0) * 16 + __atomic_always_lock_free(16, 0) * 32;
    int a_ptr = __atomic_always_lock_free(4, &iv) + __atomic_always_lock_free(4, cbuf) * 2 +
                __atomic_always_lock_free(4, cbuf + 1) * 4 + __atomic_always_lock_free(8, &iv) * 8 +
                __atomic_always_lock_free(8, &lv) * 16 + __atomic_always_lock_free(1, (void*)&iv) * 32 +
                __atomic_always_lock_free(4, (void*)&iv) * 64 + __atomic_always_lock_free(16, &i128) * 128;
    // Pointer must NOT be evaluated by always_lock_free
    int a_uneval = __atomic_always_lock_free(4, af_ptr(&iv));
    int side_after_alf = af_side_count;

    // is_lock_free folds compile-time always_lock_free cases without evaluating ptr, and calls libatomic otherwise
    int ic0 = __atomic_is_lock_free(1, af_ptr(cbuf));
    int ic1 = __atomic_is_lock_free(4, (int*)af_ptr(&iv));
    int ic2 = __atomic_is_lock_free(4, af_ptr(&iv));
    int ic3 = __atomic_is_lock_free(8, (long*)af_ptr(&lv));
    int ic4 = __atomic_is_lock_free(16, af_ptr(&i128));
    int i_ct = ic0 + ic1 * 2 + ic2 * 4 + ic3 * 8 + ic4 * 16;
    int ir0 = __atomic_is_lock_free(af_sz(1u), 0);
    int ir1 = __atomic_is_lock_free(af_sz(4u), &iv);
    int ir2 = __atomic_is_lock_free(af_sz(8u), &lv);
    int ir3 = __atomic_is_lock_free(af_sz(16u), &i128);
    int i_rt = ir0 + ir1 * 2 + ir2 * 4 + ir3 * 8;
    return a_null + a_ptr * 100 + a_uneval * 100000 + side_after_alf * 200000 +
           i_ct * 1000000 + i_rt * 10000000 + af_side_count * 17;
}

// Worker helpers for barrier-synchronized 4-thread contention (main harness creates threads).
void af_mt_spin_inc(unsigned char* lock, uint64_t* counter, int iters)
{
    for (int i = 0; i < iters; i += 1)
    {
        while (__atomic_test_and_set(lock, __ATOMIC_ACQUIRE))
        {
        }
        *counter += 1u;
        __atomic_clear(lock, __ATOMIC_RELEASE);
    }
}

void af_mt_bits(uint64_t* or_word, uint64_t* xor_word, uint64_t bit, int iters)
{
    for (int i = 0; i < iters; i += 1)
    {
        (void)__atomic_or_fetch(or_word, bit, __ATOMIC_SEQ_CST);
        (void)__atomic_xor_fetch(xor_word, bit, __ATOMIC_SEQ_CST);
    }
}

void af_mt_s24_cas_inc(AfS24* target, int iters)
{
    for (int i = 0; i < iters; i += 1)
    {
        AfS24 cur;
        __atomic_load(target, &cur, __ATOMIC_ACQUIRE);
        for (;;)
        {
            AfS24 next = { cur.x + 1u, cur.y + 2u, cur.z + 3u };
            if (__atomic_compare_exchange(target, &cur, &next, 0, __ATOMIC_SEQ_CST, __ATOMIC_ACQUIRE))
            {
                break;
            }
        }
    }
}
