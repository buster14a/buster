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

typedef struct __attribute__((aligned(4)))
{
    uint16_t lo;
    uint16_t hi;
} AfS4A;

typedef struct __attribute__((aligned(8)))
{
    uint32_t lo;
    uint32_t hi;
} AfS8A;

typedef struct
{
    char c[8];
} AfC8;

typedef AfC8 AfC8A __attribute__((aligned(8)));

typedef struct __attribute__((packed))
{
    char pad;
    int32_t x;
    uint64_t y;
} AfPackedMem;

typedef int16_t af_s16_1 __attribute__((aligned(1)));
typedef int32_t af_s32_1 __attribute__((aligned(1)));
typedef uint32_t af_u32_1 __attribute__((aligned(1)));
typedef uint32_t af_u32_2 __attribute__((aligned(2)));
typedef uint64_t af_u64_4 __attribute__((aligned(4)));
typedef unsigned __int128 af_u128_8 __attribute__((aligned(8)));
typedef int* af_p64_1 __attribute__((aligned(1)));

extern AfC8 af_ext_c8;
extern AfC8A af_ext_c8a;
extern AfS4 af_ext_s4;
extern AfS4A af_ext_s4a;
extern AfS8 af_ext_s8;
extern AfS8A af_ext_s8a;
extern af_u32_1 af_ext_u32_1;
extern af_u32_2 af_ext_u32_2;
extern af_u64_4 af_ext_u64_4;

_Static_assert(!__atomic_always_lock_free(8, &af_ext_c8), "under-aligned C8 is not always lock free");
_Static_assert(__atomic_always_lock_free(8, &af_ext_c8a), "8B-aligned C8A is always lock free");
_Static_assert(!__atomic_always_lock_free(4, &af_ext_s4), "2B-aligned 4B struct is not always lock free");
_Static_assert(__atomic_always_lock_free(4, &af_ext_s4a), "4B-aligned 4B struct is always lock free");
_Static_assert(!__atomic_always_lock_free(8, &af_ext_s8), "4B-aligned 8B struct is not always lock free");
_Static_assert(__atomic_always_lock_free(8, &af_ext_s8a), "8B-aligned 8B struct is always lock free");
_Static_assert(!__atomic_always_lock_free(4, &af_ext_u32_1), "align-1 int typedef is not always lock free");
_Static_assert(!__atomic_always_lock_free(4, &af_ext_u32_2), "align-2 int typedef is not always lock free");
_Static_assert(!__atomic_always_lock_free(8, &af_ext_u64_4), "align-4 long typedef is not always lock free");
_Static_assert(!__atomic_always_lock_free(0, (void*)1), "size 0 with non-null void* matches clang");
_Static_assert(__atomic_always_lock_free(1, (void*)1), "size 1 with non-null void* is always lock free");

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

// Under-aligned generic objects (struct C8, packed structs), aligned C8A, cross-aligned pairs,
// and under-aligned value-builtin typedefs at genuinely unaligned odd addresses (#5565).
uint64_t af_underaligned_all(void)
{
    uint64_t h = 0u;
    unsigned char buf[128];
    for (int i = 0; i < 128; i += 1)
    {
        buf[i] = (unsigned char)(i * 7 + 3);
    }

    // Generic ops on under-aligned AfC8 (size 8, align 1) at odd offset.
    AfC8* c8p = (AfC8*)(buf + 1);
    AfC8 c8v = { { 11, 22, 33, 44, 55, 66, 77, 88 } };
    AfC8 c8r = { { 0 } };
    AfC8 c8e = { { 1, 2, 3, 4, 5, 6, 7, 8 } };
    AfC8 c8d = { { 91, 92, 93, 94, 95, 96, 97, 98 } };
    __atomic_store(c8p, &c8v, __ATOMIC_RELEASE);
    __atomic_load(c8p, &c8r, __ATOMIC_ACQUIRE);
    _Bool ok_c8f = __atomic_compare_exchange(c8p, &c8e, &c8d, 0, __ATOMIC_SEQ_CST, __ATOMIC_RELAXED);
    _Bool ok_c8s = __atomic_compare_exchange(c8p, &c8e, &c8d, 1, __ATOMIC_SEQ_CST, __ATOMIC_RELAXED);
    __atomic_exchange(c8p, &c8v, &c8r, __ATOMIC_SEQ_CST);
    for (int i = 0; i < 8; i += 1)
    {
        h = (h * 131u) ^ (unsigned char)c8r.c[i] ^ ((unsigned char)c8p->c[i] << 8);
    }
    h ^= ((uint64_t)ok_c8f << 1) | ((uint64_t)ok_c8s << 2);

    // Aligned AfC8A (size 8, align 8) + cross-aligned with AfC8 (align 1).
    AfC8A c8a = { { 10, 20, 30, 40, 50, 60, 70, 80 } };
    AfC8A c8a_v = { { 21, 22, 23, 24, 25, 26, 27, 28 } };
    AfC8A c8a_r = { { 0 } };
    __atomic_exchange(&c8a, &c8a_v, &c8a_r, __ATOMIC_SEQ_CST);
    __atomic_load(&c8a, c8p, __ATOMIC_ACQUIRE);   // inline atomic on C8A, align-1 store to C8
    __atomic_store(&c8a, c8p, __ATOMIC_RELEASE);  // align-1 load from C8, inline atomic on C8A
    _Bool ok_cross = __atomic_compare_exchange(&c8a, c8p, &c8a_r, 0, __ATOMIC_SEQ_CST, __ATOMIC_RELAXED);
    for (int i = 0; i < 8; i += 1)
    {
        h = (h * 131u) ^ (unsigned char)c8a.c[i] ^ ((unsigned char)c8p->c[i] << 4);
    }
    h ^= ((uint64_t)ok_cross << 3);

    // Under-aligned 2B signed typedef at odd offset (buf + 17).
    af_s16_1* p16 = (af_s16_1*)(buf + 17);
    __atomic_store_n(p16, (int16_t)-1000, __ATOMIC_SEQ_CST);
    int16_t l16 = __atomic_load_n(p16, __ATOMIC_ACQUIRE);
    int16_t x16 = __atomic_exchange_n(p16, (int16_t)0x1234, __ATOMIC_ACQ_REL);
    int16_t fa16 = __atomic_fetch_add(p16, (int16_t)10, __ATOMIC_SEQ_CST);
    int16_t af16 = __atomic_sub_fetch(p16, (int16_t)4, __ATOMIC_SEQ_CST);
    int16_t nf16 = __atomic_nand_fetch(p16, (int16_t)0x0f0f, __ATOMIC_SEQ_CST);
    int16_t exp16 = 0;
    _Bool cx16f = __atomic_compare_exchange_n(p16, &exp16, (int16_t)77, 0, __ATOMIC_SEQ_CST, __ATOMIC_RELAXED);
    _Bool cx16s = __atomic_compare_exchange_n(p16, &exp16, (int16_t)77, 0, __ATOMIC_SEQ_CST, __ATOMIC_RELAXED);
    h ^= (uint64_t)(uint16_t)l16 ^ ((uint64_t)(uint16_t)x16 << 16) ^ ((uint64_t)(uint16_t)fa16 << 32) ^
         ((uint64_t)(uint16_t)af16 << 48) ^ (uint64_t)(uint16_t)nf16 ^ ((uint64_t)cx16f << 4) ^ ((uint64_t)cx16s << 5) ^
         ((uint64_t)(uint16_t)__atomic_load_n(p16, __ATOMIC_RELAXED) << 6);

    // Under-aligned 4B typedef (align 1 at buf + 25, align 2 at buf + 34).
    af_u32_1* p32 = (af_u32_1*)(buf + 25);
    __atomic_store_n(p32, 0x12345678u, __ATOMIC_RELEASE);
    uint32_t l32 = __atomic_load_n(p32, __ATOMIC_ACQUIRE);
    uint32_t a32 = __atomic_add_fetch(p32, 0x100u, __ATOMIC_SEQ_CST);
    uint32_t o32 = __atomic_fetch_or(p32, 0xf0000000u, __ATOMIC_SEQ_CST);
    uint32_t n32 = __atomic_and_fetch(p32, 0xffff00ffu, __ATOMIC_SEQ_CST);
    uint32_t fn32 = __atomic_fetch_nand(p32, 0x00ff00ffu, __ATOMIC_SEQ_CST);
    uint32_t xr32 = __atomic_xor_fetch(p32, 0x55aa55aau, __ATOMIC_SEQ_CST);
    uint32_t e32 = xr32;
    _Bool cx32 = __atomic_compare_exchange_n(p32, &e32, 0xdeadbeefu, 0, __ATOMIC_SEQ_CST, __ATOMIC_RELAXED);
    // Unused results on under-aligned RMWs.
    __atomic_fetch_add(p32, 1u, __ATOMIC_RELAXED);
    __atomic_or_fetch(p32, 2u, __ATOMIC_RELAXED);
    af_u32_2* p32_2 = (af_u32_2*)(buf + 34);
    __atomic_store_n(p32_2, 0xabcdef01u, __ATOMIC_SEQ_CST);
    uint32_t l32_2 = __atomic_exchange_n(p32_2, 0x10203040u, __ATOMIC_SEQ_CST);
    h = (h * 31u) ^ l32 ^ a32 ^ o32 ^ n32 ^ fn32 ^ xr32 ^ ((uint64_t)cx32 << 7) ^ __atomic_load_n(p32, __ATOMIC_RELAXED) ^
        l32_2 ^ __atomic_load_n(p32_2, __ATOMIC_RELAXED);

    // Under-aligned 8B typedef (align 4 at buf + 44) and pointer typedef (align 1 at buf + 53).
    af_u64_4* p64 = (af_u64_4*)(buf + 44);
    __atomic_store_n(p64, UINT64_C(0x0102030405060708), __ATOMIC_SEQ_CST);
    uint64_t r64 = __atomic_fetch_sub(p64, UINT64_C(0x0001000200030004), __ATOMIC_SEQ_CST);
    uint64_t s64 = __atomic_or_fetch(p64, UINT64_C(0x8000000000000001), __ATOMIC_SEQ_CST);
    h = (h * 31u) ^ r64 ^ s64 ^ __atomic_load_n(p64, __ATOMIC_ACQUIRE);

    int arr[4] = { 10, 20, 30, 40 };
    af_p64_1* pp = (af_p64_1*)(buf + 53);
    __atomic_store_n(pp, arr, __ATOMIC_SEQ_CST);
    int* oldp = __atomic_fetch_add(pp, (intptr_t)(2 * sizeof(int)), __ATOMIC_SEQ_CST);
    int* newp = __atomic_load_n(pp, __ATOMIC_ACQUIRE);
    h = (h * 31u) ^ (uint64_t)(newp - oldp) ^ (uint64_t)*newp;

    // Under-aligned 16B __int128 typedef at 8-byte aligned (NOT 16-byte aligned!) address (buf + 72).
    af_u128_8* p128 = (af_u128_8*)(buf + (((uintptr_t)buf & 15u) == 0u ? 72u : 64u));
    unsigned __int128 v128 = ((unsigned __int128)UINT64_C(0x1122334455667788) << 64) | UINT64_C(0x99aabbccddeeff01);
    unsigned __int128 d128 = ((unsigned __int128)UINT64_C(0x0102030405060708) << 64) | UINT64_C(0x090a0b0c0d0e0f10);
    __atomic_store_n(p128, v128, __ATOMIC_SEQ_CST);
    unsigned __int128 l128 = __atomic_load_n(p128, __ATOMIC_ACQUIRE);
    unsigned __int128 a128 = __atomic_fetch_add(p128, d128, __ATOMIC_SEQ_CST);
    unsigned __int128 x128 = __atomic_xor_fetch(p128, v128, __ATOMIC_SEQ_CST);
    unsigned __int128 e128 = 0u;
    _Bool cx128f = __atomic_compare_exchange_n(p128, &e128, d128, 0, __ATOMIC_SEQ_CST, __ATOMIC_RELAXED);
    _Bool cx128s = __atomic_compare_exchange_n(p128, &e128, d128, 0, __ATOMIC_SEQ_CST, __ATOMIC_RELAXED);
    unsigned __int128 fin128 = __atomic_exchange_n(p128, v128, __ATOMIC_SEQ_CST);
    h ^= (uint64_t)l128 ^ (uint64_t)(l128 >> 64) ^ (uint64_t)a128 ^ (uint64_t)(a128 >> 64) ^
         (uint64_t)x128 ^ (uint64_t)(x128 >> 64) ^ (uint64_t)fin128 ^ (uint64_t)(fin128 >> 64) ^
         ((uint64_t)cx128f << 8) ^ ((uint64_t)cx128s << 9);

    // Packed struct direct member address (&pm.x, &pm.y).
    AfPackedMem pm = { 1, 100, UINT64_C(0x1000000020000000) };
    int32_t pm_old = __atomic_fetch_add(&pm.x, 50, __ATOMIC_SEQ_CST);
    uint64_t pm_y = __atomic_or_fetch(&pm.y, UINT64_C(0x55), __ATOMIC_SEQ_CST);
    h = (h * 31u) ^ (uint64_t)(uint32_t)pm_old ^ (uint64_t)(uint32_t)__atomic_load_n(&pm.x, __ATOMIC_ACQUIRE) ^ pm_y;

    // Volatile and _Atomic trailing arguments across all named builtins (#6750).
    volatile int vmo = __ATOMIC_SEQ_CST;
    volatile _Bool vwk = 0;
    _Atomic int amo = __ATOMIC_ACQUIRE;
    AfS4A va4 = { 10u, 20u }, vb4 = { 30u, 40u }, vc4 = { 0u, 0u };
    __atomic_load(&va4, &vc4, vmo);
    __atomic_store(&va4, &vb4, amo);
    __atomic_exchange(&va4, &vc4, &vb4, vmo);
    _Bool ok_v4 = __atomic_compare_exchange(&va4, &vc4, &vb4, vwk, vmo, amo);
    __atomic_thread_fence(vmo);
    __atomic_signal_fence(amo);
    unsigned char flg = 0u;
    _Bool ft = __atomic_test_and_set(&flg, vmo);
    __atomic_clear(&flg, amo);
    h ^= ((uint64_t)ok_v4 << 10) ^ ((uint64_t)ft << 11) ^ ((uint64_t)flg << 12) ^ va4.lo ^ vb4.hi;
    return h;
}

static _Bool af_bool_val(_Bool v)
{
    af_side_count += 100;
    return v;
}

uint64_t af_bool_and_const_reads(void)
{
    uint64_t h = 0u;
    af_side_count = 0;
    for (int init = 0; init <= 1; init += 1)
    {
        for (int v = 0; v <= 1; v += 1)
        {
            _Bool b1 = init != 0;
            _Bool r1 = __atomic_nand_fetch(&b1, af_bool_val(v != 0), af_mo(__ATOMIC_SEQ_CST));
            _Bool b2 = init != 0;
            _Bool r2 = __atomic_fetch_nand(&b2, af_bool_val(v != 0), af_mo(__ATOMIC_ACQ_REL));
            _Bool b3 = init != 0;
            _Bool r3 = __atomic_and_fetch(&b3, v != 0, __ATOMIC_SEQ_CST);
            _Bool b4 = init != 0;
            _Bool r4 = __atomic_or_fetch(&b4, v != 0, __ATOMIC_SEQ_CST);
            _Bool b5 = init != 0;
            _Bool r5 = __atomic_xor_fetch(&b5, v != 0, __ATOMIC_SEQ_CST);
            h = (h * 131u) ^ ((uint64_t)(unsigned char)r1) ^ ((uint64_t)(unsigned char)b1 << 8) ^
                ((uint64_t)(unsigned char)r2 << 16) ^ ((uint64_t)(unsigned char)b2 << 24) ^
                ((uint64_t)(unsigned char)r3 << 32) ^ ((uint64_t)(unsigned char)b3 << 36) ^
                ((uint64_t)(unsigned char)r4 << 40) ^ ((uint64_t)(unsigned char)b4 << 44) ^
                ((uint64_t)(unsigned char)r5 << 48) ^ ((uint64_t)(unsigned char)b5 << 52);
        }
    }
    // Unused _Bool nand_fetch/fetch_nand results still store canonical 1.
    _Bool bu = 0;
    __atomic_nand_fetch(&bu, 1, __ATOMIC_SEQ_CST);
    _Bool bu2 = 1;
    __atomic_fetch_nand(&bu2, 1, __ATOMIC_SEQ_CST);

    // const-qualified read-only sources, const-qualified pointer variables (non-const pointee), and void * aux pointers.
    const int ci = 0x12345678;
    int dst = 0;
    int* const cp = &dst;
    int li = __atomic_load_n(&ci, __ATOMIC_ACQUIRE);
    __atomic_load(&ci, cp, __ATOMIC_SEQ_CST);
    int vout = 0;
    void* vp = &vout;
    __atomic_load(&ci, vp, __ATOMIC_RELAXED);
    int sv = 0x22334455;
    int oldv = 0;
    __atomic_store(cp, &sv, __ATOMIC_RELEASE);
    int exv = ci;
    __atomic_exchange(cp, &exv, &oldv, __ATOMIC_SEQ_CST);
    int expv = ci;
    int des = 0x33445566;
    _Bool cxok = __atomic_compare_exchange(cp, &expv, &des, 0, __ATOMIC_SEQ_CST, __ATOMIC_RELAXED);
    int lf_c = __atomic_is_lock_free(4u, &ci) + __atomic_always_lock_free(4u, &ci) * 2;
    h ^= (uint64_t)af_side_count ^ ((uint64_t)(unsigned char)bu << 2) ^ ((uint64_t)(unsigned char)bu2 << 3) ^
         (uint64_t)(uint32_t)li ^ ((uint64_t)(uint32_t)vout << 11) ^ ((uint64_t)(uint32_t)oldv << 19) ^
         ((uint64_t)(uint32_t)dst << 27) ^ ((uint64_t)cxok << 58) ^ ((uint64_t)lf_c << 59);
    return h;
}

typedef int (*AfFnCb)(int, const char*);

static int af_cb_one(int x, const char* s)
{
    return x * 3 + (int)(unsigned char)s[0];
}

static int af_cb_two(int x, const char* s)
{
    return x * 7 + (int)(unsigned char)s[1];
}

// Function pointers (including distinct typedef vs inline struct-field spellings, as in sqlite3's xLog)
// and pointers to arrays across __atomic_*, __sync_*, and __c11_atomic_*.
uint64_t af_fnptr_and_arrptr(void)
{
    struct
    {
        int (*cb)(int, const char*);
    } holder = { af_cb_one };
    AfFnCb fn = af_cb_two;
    __atomic_store_n(&holder.cb, fn, __ATOMIC_RELEASE);
    int r1 = __atomic_load_n(&holder.cb, __ATOMIC_ACQUIRE)(5, "AB");
    AfFnCb prev = __atomic_exchange_n(&holder.cb, af_cb_one, __ATOMIC_SEQ_CST);
    int r2 = prev(4, "CD");
    AfFnCb exp = af_cb_one;
    _Bool cx = __atomic_compare_exchange_n(&holder.cb, &exp, fn, 0, __ATOMIC_SEQ_CST, __ATOMIC_RELAXED);
    int r3 = __atomic_load_n(&holder.cb, __ATOMIC_RELAXED)(3, "EF");
    AfFnCb gl = 0;
    __atomic_load(&holder.cb, &gl, __ATOMIC_ACQUIRE);
    AfFnCb gs = af_cb_one;
    __atomic_store(&holder.cb, &gs, __ATOMIC_RELEASE);
    int r4 = gl(2, "GH") + holder.cb(2, "IJ");

    AfFnCb sc = __sync_val_compare_and_swap(&holder.cb, af_cb_one, af_cb_two);
    AfFnCb st = __sync_lock_test_and_set(&holder.cb, af_cb_one);
    int r5 = sc(1, "KL") + st(1, "MN");

    _Atomic(AfFnCb) acb = 0;
    __c11_atomic_store(&acb, af_cb_two, __ATOMIC_RELEASE);
    int r6 = __c11_atomic_load(&acb, __ATOMIC_ACQUIRE)(6, "OP");

    int row0[4] = { 10, 20, 30, 40 };
    int row1[4] = { 11, 22, 33, 44 };
    int (*ap)[4] = &row0;
    __atomic_store_n(&ap, &row1, __ATOMIC_RELEASE);
    int (*ap_prev)[4] = __atomic_exchange_n(&ap, &row0, __ATOMIC_SEQ_CST);
    int (*ap_exp)[4] = &row0;
    _Bool acx = __atomic_compare_exchange_n(&ap, &ap_exp, &row1, 0, __ATOMIC_SEQ_CST, __ATOMIC_RELAXED);
    int r7 = (*ap_prev)[2] + (*__atomic_load_n(&ap, __ATOMIC_ACQUIRE))[3];

    __atomic_store_n(&holder.cb, (void*)0, __ATOMIC_RELAXED);
    int is_null = __atomic_load_n(&holder.cb, __ATOMIC_RELAXED) == 0;

    return ((uint64_t)(uint32_t)r1) ^ ((uint64_t)(uint32_t)r2 << 8) ^ ((uint64_t)(uint32_t)r3 << 16) ^
           ((uint64_t)(uint32_t)r4 << 24) ^ ((uint64_t)(uint32_t)r5 << 32) ^ ((uint64_t)(uint32_t)r6 << 40) ^
           ((uint64_t)(uint32_t)r7 << 48) ^ ((uint64_t)cx << 60) ^ ((uint64_t)acx << 61) ^ ((uint64_t)is_null << 62);
}
