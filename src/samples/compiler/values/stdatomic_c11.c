// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// C11 __c11_atomic_* builtins and <stdatomic.h> (#5565): lock-free macros, widths 1..16 bytes,
// float/double/_Bool/pointer scaling, atomic_flag, fences, under-aligned objects, argument evaluation,
// unevaluated contexts, _Atomic structs/long double, and multithreaded contention.
#define _CLANG_DISABLE_CRT_DEPRECATION_WARNINGS 1
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

void c11_report(const char* name, uint64_t a, uint64_t b);

#ifdef __STDC_NO_ATOMICS__
#error "__STDC_NO_ATOMICS__ must be undefined when <stdatomic.h> is supported"
#endif

_Static_assert(ATOMIC_BOOL_LOCK_FREE == 2, "bool lock-free");
_Static_assert(ATOMIC_CHAR_LOCK_FREE == 2, "char lock-free");
_Static_assert(ATOMIC_CHAR16_T_LOCK_FREE == 2, "char16 lock-free");
_Static_assert(ATOMIC_CHAR32_T_LOCK_FREE == 2, "char32 lock-free");
_Static_assert(ATOMIC_WCHAR_T_LOCK_FREE == 2, "wchar lock-free");
_Static_assert(ATOMIC_SHORT_LOCK_FREE == 2, "short lock-free");
_Static_assert(ATOMIC_INT_LOCK_FREE == 2, "int lock-free");
_Static_assert(ATOMIC_LONG_LOCK_FREE == 2, "long lock-free");
_Static_assert(ATOMIC_LLONG_LOCK_FREE == 2, "llong lock-free");
_Static_assert(ATOMIC_POINTER_LOCK_FREE == 2, "pointer lock-free");

#if !__has_builtin(__c11_atomic_init) || !__has_builtin(__c11_atomic_load) || !__has_builtin(__c11_atomic_store) || \
    !__has_builtin(__c11_atomic_exchange) || !__has_builtin(__c11_atomic_compare_exchange_strong) || \
    !__has_builtin(__c11_atomic_compare_exchange_weak) || !__has_builtin(__c11_atomic_fetch_add) || \
    !__has_builtin(__c11_atomic_fetch_sub) || !__has_builtin(__c11_atomic_fetch_or) || \
    !__has_builtin(__c11_atomic_fetch_xor) || !__has_builtin(__c11_atomic_fetch_and) || \
    !__has_builtin(__c11_atomic_fetch_nand) || !__has_builtin(__c11_atomic_thread_fence) || \
    !__has_builtin(__c11_atomic_signal_fence) || !__has_builtin(__c11_atomic_is_lock_free)
#error "all 15 __c11_atomic_* builtins must report true in __has_builtin"
#endif

#if __has_builtin(__c11_nonsense)
#error "unknown __c11_* name must report false in __has_builtin"
#endif

_Static_assert(__c11_atomic_is_lock_free(0) == 1, "lf 0");
_Static_assert(__c11_atomic_is_lock_free(1) == 1, "lf 1");
_Static_assert(__c11_atomic_is_lock_free(2) == 1, "lf 2");
_Static_assert(__c11_atomic_is_lock_free(4) == 1, "lf 4");
_Static_assert(__c11_atomic_is_lock_free(8) == 1, "lf 8");

typedef struct C11Pair
{
    int a;
    int b;
    int c;
} C11Pair;

typedef struct C11S3
{
    unsigned char b[3];
} C11S3;

typedef struct C11S4
{
    unsigned short x;
    unsigned short y;
} C11S4;

typedef struct C11S12
{
    uint32_t x;
    uint32_t y;
    uint32_t z;
} C11S12;

typedef struct C11S24
{
    uint64_t a;
    uint64_t b;
    uint64_t c;
} C11S24;

struct __attribute__((packed)) C11Packed
{
    unsigned char pad;
    _Atomic(unsigned short) u16;
    _Atomic(unsigned int) u32;
    _Atomic(unsigned long long) u64;
    _Atomic(unsigned __int128) u128;
    _Atomic(int*) ptr;
};

typedef unsigned __int128 c11_u128_8 __attribute__((aligned(8)));

static int g_c11_calls = 0;
static volatile int g_c11_vmo = memory_order_seq_cst;
static atomic_int g_c11_amo = ATOMIC_VAR_INIT(memory_order_acq_rel);

static int c11_order_fn(int mo)
{
    g_c11_calls += 1;
    return mo;
}

static size_t c11_size_fn(size_t sz)
{
    g_c11_calls += 10;
    return sz;
}

static uint64_t u128_lo(unsigned __int128 x)
{
    return (uint64_t)x;
}

static uint64_t u128_hi(unsigned __int128 x)
{
    return (uint64_t)(x >> 64);
}

static unsigned __int128 u128_mk(uint64_t hi, uint64_t lo)
{
    return (((unsigned __int128)hi) << 64) | (unsigned __int128)lo;
}

void c11_integers_1_to_8(void)
{
    atomic_schar sc = ATOMIC_VAR_INIT(-5);
    atomic_uchar uc;
    atomic_init(&uc, (unsigned char)0xA5u);
    atomic_short sh;
    atomic_init(&sh, (short)-300);
    atomic_ushort ush;
    atomic_init(&ush, (unsigned short)0xBEEFu);
    atomic_int si;
    atomic_init(&si, -100000);
    atomic_uint ui;
    atomic_init(&ui, 0x12345678u);
    atomic_llong sl;
    atomic_init(&sl, -0x123456789LL);
    atomic_ullong ul;
    atomic_init(&ul, 0xFEDCBA9876543210ULL);

    const atomic_int* csi = &si;
    const volatile atomic_uint* cvui = &ui;
    const int l_si = atomic_load(csi);
    const unsigned int l_ui = atomic_load_explicit(cvui, memory_order_acquire);

    const signed char sc0 = atomic_fetch_add(&sc, (signed char)-10);
    const signed char sc1 = atomic_fetch_sub_explicit(&sc, (signed char)5, memory_order_acq_rel);
    const signed char sc2 = __c11_atomic_fetch_nand(&sc, (signed char)0x0F, memory_order_seq_cst);
    const signed char sc3 = atomic_load(&sc);

    const unsigned char uc0 = atomic_fetch_or(&uc, (unsigned char)0x50u);
    const unsigned char uc1 = atomic_fetch_and(&uc, (unsigned char)0x0Fu);
    const unsigned char uc2 = atomic_fetch_xor(&uc, (unsigned char)0xFFu);
    const unsigned char uc3 = __c11_atomic_fetch_nand(&uc, (unsigned char)0x3Cu, memory_order_seq_cst);
    const unsigned char uc4 = atomic_exchange_explicit(&uc, (unsigned char)0x77u, memory_order_acq_rel);
    unsigned char uce = 0x11u;
    const _Bool ucc0 = atomic_compare_exchange_strong(&uc, &uce, (unsigned char)0x88u);
    const _Bool ucc1 = atomic_compare_exchange_strong(&uc, &uce, (unsigned char)0x99u);
    const _Bool ucc_alias = atomic_compare_exchange_strong(&uc, (unsigned char*)&uc, (unsigned char)0xAAu);

    const short sh0 = atomic_fetch_add(&sh, (short)100);
    const short sh1 = __c11_atomic_fetch_nand(&sh, (short)0x00FF, memory_order_seq_cst);
    short she = atomic_load(&sh);
    const _Bool shc = atomic_compare_exchange_weak_explicit(&sh, &she, (short)-42, memory_order_seq_cst, memory_order_relaxed);
    (void)shc;
    atomic_store_explicit(&sh, (short)-77, memory_order_release);
    atomic_store_explicit(&ush, (unsigned short)0x1234u, memory_order_relaxed);
    const unsigned short ush0 = atomic_fetch_xor(&ush, (unsigned short)0xFFFFu);
    const unsigned short ush1 = __c11_atomic_fetch_nand(&ush, (unsigned short)0x0F0Fu, memory_order_seq_cst);

    // Unused results must still update objects.
    (void)atomic_fetch_add(&si, 250);
    (void)atomic_fetch_sub(&ui, 0x78u);
    (void)atomic_fetch_or(&ui, 0x0Fu);
    (void)atomic_fetch_and(&ui, 0x0FFFFFFFu);
    (void)__c11_atomic_fetch_nand(&ui, 0x00FF00FFu, memory_order_seq_cst);
    (void)atomic_exchange(&si, 4242);

    const long long sl0 = atomic_fetch_add(&sl, 1000LL);
    const long long sl1 = atomic_fetch_sub(&sl, 500LL);
    const unsigned long long ul0 = atomic_fetch_xor(&ul, 0x0000FFFF0000FFFFULL);
    const unsigned long long ul1 = __c11_atomic_fetch_nand(&ul, 0x0F0F0F0F0F0F0F0FULL, memory_order_seq_cst);
    unsigned long long ule = atomic_load(&ul);
    const _Bool ulc = atomic_compare_exchange_strong(&ul, &ule, 0x1122334455667788ULL);

    c11_report("int_1b", ((uint64_t)(uint8_t)sc0) | (((uint64_t)(uint8_t)sc1) << 8) | (((uint64_t)(uint8_t)sc2) << 16) |
                             (((uint64_t)(uint8_t)sc3) << 24) | (((uint64_t)uc0) << 32) | (((uint64_t)uc1) << 40) |
                             (((uint64_t)uc2) << 48) | (((uint64_t)uc3) << 56),
               ((uint64_t)uc4) | (((uint64_t)uce) << 8) | (((uint64_t)ucc0) << 16) | (((uint64_t)ucc1) << 17) |
                   (((uint64_t)ucc_alias) << 18) | (((uint64_t)atomic_load(&uc)) << 24));
    c11_report("int_2b", ((uint64_t)(uint16_t)sh0) | (((uint64_t)(uint16_t)sh1) << 16) |
                             (((uint64_t)(uint16_t)atomic_load(&sh)) << 32) | (((uint64_t)ush0) << 48),
               ((uint64_t)ush1) | (((uint64_t)atomic_load(&ush)) << 16) | (((uint64_t)(uint32_t)l_si) << 32));
    c11_report("int_4b", ((uint64_t)l_ui) | (((uint64_t)(uint32_t)atomic_load(&si)) << 32), (uint64_t)atomic_load(&ui));
    c11_report("int_8b", (uint64_t)sl0 ^ (uint64_t)sl1 ^ (uint64_t)atomic_load(&sl), ul0 ^ ul1 ^ atomic_load(&ul) ^ (uint64_t)ulc);
}

void c11_integers_16(_Atomic(__int128)* s128, _Atomic(unsigned __int128)* u128)
{
    atomic_init(s128, -((__int128)1 << 70) + 17);
    atomic_init(u128, u128_mk(0x0123456789ABCDEFULL, 0xFEDCBA9876543210ULL));

    const __int128 s0 = atomic_load(s128);
    const __int128 s1 = atomic_fetch_add(s128, (__int128)1000);
    const __int128 s2 = atomic_fetch_sub(s128, (__int128)250);
    const __int128 s3 = atomic_load(s128);

    const unsigned __int128 u0 = atomic_fetch_or(u128, u128_mk(0xF000000000000000ULL, 0x000000000000000FULL));
    const unsigned __int128 u1 = atomic_fetch_and(u128, u128_mk(0xFFFFFFFF0000FFFFULL, 0xFFFF0000FFFFFFFFULL));
    const unsigned __int128 u2 = atomic_fetch_xor(u128, u128_mk(0x00FF00FF00FF00FFULL, 0xFF00FF00FF00FF00ULL));
    const unsigned __int128 u3 = __c11_atomic_fetch_nand(u128, u128_mk(0x0F0F0F0F0F0F0F0FULL, 0xF0F0F0F0F0F0F0F0ULL), memory_order_seq_cst);
    const unsigned __int128 u4 = atomic_exchange(u128, u128_mk(0xAAAA555511112222ULL, 0x3333444466667777ULL));

    // Compare-exchange with under-aligned expected pointer (align 8 vs 16).
    struct
    {
        uint64_t pad;
        c11_u128_8 exp;
    } box = { 0u, u128_mk(0x1ULL, 0x2ULL) };
    const _Bool c0 = atomic_compare_exchange_strong(u128, &box.exp, u128_mk(0x9999ULL, 0x8888ULL));
    const _Bool c1 = atomic_compare_exchange_strong(u128, &box.exp, u128_mk(0xCAFEBABE12345678ULL, 0x9ABCDEF013579BDFULL));
    const unsigned __int128 u5 = atomic_load(u128);

    // Unused 16-byte results.
    atomic_store_explicit(s128, (__int128)u128_mk(0x1111ULL, 0x2222ULL), memory_order_release);
    (void)atomic_fetch_add(s128, (__int128)7);
    const __int128 s4 = atomic_load(s128);

    c11_report("i128_s", u128_hi((unsigned __int128)s0) ^ u128_hi((unsigned __int128)s1) ^ u128_hi((unsigned __int128)s3),
               u128_lo((unsigned __int128)s2) ^ u128_lo((unsigned __int128)s4));
    c11_report("i128_u", u128_hi(u0) ^ u128_hi(u1) ^ u128_hi(u2) ^ u128_hi(u3) ^ u128_hi(u4) ^ u128_hi(u5),
               u128_lo(u0) ^ u128_lo(u1) ^ u128_lo(u2) ^ u128_lo(u3) ^ u128_lo(u4) ^ u128_lo(u5) ^
                   (((uint64_t)c0) << 62) ^ (((uint64_t)c1) << 63));
}

void c11_conv_float_bool_ptr(void)
{
    // Same-width float -> int and double -> long long conversions + _Bool normalization.
    atomic_int ai = ATOMIC_VAR_INIT(0);
    atomic_store(&ai, 3.75f);
    const int ai0 = atomic_load(&ai);
    const int ai1 = atomic_exchange(&ai, -9.25f);
    const int ai2 = atomic_fetch_add(&ai, 4.9f);
    int aie = atomic_load(&ai);
    void* aie_vp = &aie;
    const _Bool aic = __c11_atomic_compare_exchange_strong(&ai, aie_vp, 12.6f, memory_order_seq_cst, memory_order_relaxed);

    atomic_bool ab;
    atomic_init(&ab, (unsigned char)2u);
    unsigned char raw0 = 99u;
    memcpy(&raw0, &ab, 1u);
    atomic_store(&ab, (unsigned char)0u);
    const _Bool ab0 = atomic_exchange(&ab, 0.5f);
    unsigned char raw1 = 99u;
    memcpy(&raw1, &ab, 1u);
    _Bool abe = 1;
    const _Bool abc = atomic_compare_exchange_strong(&ab, &abe, (unsigned char)42u);
    unsigned char raw2 = 99u;
    memcpy(&raw2, &ab, 1u);

    // _Atomic(float) and _Atomic(double), including -0.0f vs +0.0f bitwise CAS.
    _Atomic(float) af;
    _Atomic(double) ad;
    atomic_init(&af, -0.0f);
    atomic_init(&ad, 1.5);
    float fe = +0.0f;
    const _Bool fc0 = atomic_compare_exchange_strong(&af, &fe, 2.5f); // fails: -0.0f != +0.0f bitwise
    const _Bool fc1 = atomic_compare_exchange_strong(&af, &fe, 2.5f); // succeeds: fe is now -0.0f
    const float fx = atomic_exchange(&af, 4.25f);
    const float fl = atomic_load(&af);
    atomic_store_explicit(&ad, -3.5, memory_order_release);
    const double dx = atomic_exchange(&ad, 7.25);
    double de = 7.25;
    const _Bool dc = atomic_compare_exchange_strong(&ad, &de, 9.5);
    const double dl = atomic_load(&ad);

    uint32_t fbits0 = 0u;
    uint32_t fbits1 = 0u;
    uint64_t dbits0 = 0u;
    uint64_t dbits1 = 0u;
    memcpy(&fbits0, &fx, 4u);
    memcpy(&fbits1, &fl, 4u);
    memcpy(&dbits0, &dx, 8u);
    memcpy(&dbits1, &dl, 8u);

    // _Atomic(T*) pointer scaling on fetch_add / fetch_sub.
    int iarr[10] = { 0 };
    C11Pair parr[6] = { { 0, 0, 0 } };
    _Atomic(int*) ap;
    _Atomic(C11Pair*) pp;
    atomic_init(&ap, &iarr[2]);
    atomic_init(&pp, &parr[1]);
    int* const ip0 = atomic_fetch_add(&ap, 5);
    int* const ip1 = atomic_fetch_sub(&ap, 3.9);
    int* const ip2 = atomic_load(&ap);
    C11Pair* const pp0 = atomic_fetch_add(&pp, 3);
    C11Pair* const pp1 = atomic_fetch_sub(&pp, 2);
    C11Pair* const pp2 = atomic_load(&pp);

    c11_report("conv_bool", ((uint64_t)(uint32_t)ai0) | (((uint64_t)(uint32_t)ai1) << 16) | (((uint64_t)(uint32_t)ai2) << 32) |
                                (((uint64_t)(uint32_t)atomic_load(&ai)) << 48),
               ((uint64_t)aic) | (((uint64_t)raw0) << 4) | (((uint64_t)ab0) << 8) | (((uint64_t)raw1) << 12) |
                   (((uint64_t)abc) << 16) | (((uint64_t)raw2) << 20));
    c11_report("float_dbl", ((uint64_t)fbits0) | (((uint64_t)fbits1) << 32),
               dbits0 ^ dbits1 ^ (((uint64_t)fc0) << 61) ^ (((uint64_t)fc1) << 62) ^ (((uint64_t)dc) << 63));
    c11_report("ptr_scale", (uint64_t)(ip0 - iarr) | ((uint64_t)(ip1 - iarr) << 8) | ((uint64_t)(ip2 - iarr) << 16),
               (uint64_t)(pp0 - parr) | ((uint64_t)(pp1 - parr) << 8) | ((uint64_t)(pp2 - parr) << 16));
}

void c11_flag_fence_lockfree(void)
{
    atomic_flag fl = ATOMIC_FLAG_INIT;
    volatile atomic_flag* vfl = &fl;
    const _Bool f0 = atomic_flag_test_and_set(&fl);
    const _Bool f1 = atomic_flag_test_and_set_explicit(vfl, memory_order_acq_rel);
    atomic_flag_clear_explicit(vfl, memory_order_release);
    const _Bool f2 = atomic_flag_test_and_set(vfl);
    atomic_flag_clear(&fl);
    const _Bool f3 = atomic_flag_test_and_set(&fl);

    g_c11_calls = 0;
    atomic_thread_fence(memory_order_relaxed);
    atomic_thread_fence(memory_order_acquire);
    atomic_thread_fence(memory_order_release);
    atomic_thread_fence(memory_order_acq_rel);
    atomic_thread_fence(memory_order_seq_cst);
    atomic_thread_fence(c11_order_fn(memory_order_seq_cst));
    atomic_signal_fence(memory_order_relaxed);
    atomic_signal_fence(memory_order_seq_cst);
    atomic_signal_fence(c11_order_fn(memory_order_acquire));

    atomic_int ai = ATOMIC_VAR_INIT(7);
    const int kd = kill_dependency(atomic_load_explicit(&ai, memory_order_consume));
    const _Bool lf_int = atomic_is_lock_free(&ai);
    const _Bool lf_24 = __c11_atomic_is_lock_free(sizeof(C11S24));
    const _Bool lf_rt4 = __c11_atomic_is_lock_free(c11_size_fn(4u));
    const _Bool lf_rt24 = __c11_atomic_is_lock_free(c11_size_fn(24u));
    const _Bool lf_3 = __c11_atomic_is_lock_free(3u);

    c11_report("flag_lf", ((uint64_t)f0) | (((uint64_t)f1) << 1) | (((uint64_t)f2) << 2) | (((uint64_t)f3) << 3) |
                              (((uint64_t)lf_int) << 8) | (((uint64_t)lf_24) << 9) | (((uint64_t)lf_rt4) << 10) |
                              (((uint64_t)lf_rt24) << 11) | (((uint64_t)lf_3) << 12),
               ((uint64_t)(uint32_t)g_c11_calls) | (((uint64_t)(uint32_t)kd) << 32));
}

void c11_packed_and_eval(void)
{
    struct C11Packed pk;
    memset(&pk, 0xCC, sizeof(pk));
    int arr[8] = { 0 };
    atomic_init(&pk.u16, (unsigned short)0x1234u);
    atomic_init(&pk.u32, 0x11223344u);
    atomic_init(&pk.u64, 0x0102030405060708ULL);
    atomic_init(&pk.u128, u128_mk(0x1111222233334444ULL, 0x5555666677778888ULL));
    atomic_init(&pk.ptr, &arr[1]);

    const unsigned short p16a = atomic_fetch_add(&pk.u16, (unsigned short)0x0102u);
    const unsigned short p16b = __c11_atomic_fetch_nand(&pk.u16, (unsigned short)0x00FFu, memory_order_seq_cst);
    const unsigned int p32a = atomic_exchange(&pk.u32, 0xAABBCCDDu);
    unsigned int e32 = 0u;
    const _Bool c32a = atomic_compare_exchange_strong(&pk.u32, &e32, 0x55667788u);
    const _Bool c32b = atomic_compare_exchange_strong(&pk.u32, &e32, 0x55667788u);
    const unsigned long long p64a = atomic_fetch_xor(&pk.u64, 0x00FF00FF00FF00FFULL);
    const unsigned __int128 p128a = atomic_fetch_add(&pk.u128, u128_mk(0u, 0x100000001ULL));
    const unsigned __int128 p128b = atomic_load(&pk.u128);
    int* const pp0 = atomic_fetch_add(&pk.ptr, 4);
    int* const pp1 = atomic_load(&pk.ptr);

    // Exact-once evaluation + live outer expression + unevaluated sizeof/typeof/_Generic.
    g_c11_calls = 0;
    atomic_int x = ATOMIC_VAR_INIT(10);
    int y = 3;
    const int lv = y + atomic_exchange_explicit(&x, 20, c11_order_fn(memory_order_acq_rel));
    atomic_store_explicit(&x, 30, c11_order_fn(g_c11_vmo));
    const int r1 = atomic_load_explicit(&x, c11_order_fn(atomic_load(&g_c11_amo)));
    int ex = 30;
    const _Bool cx = atomic_compare_exchange_strong_explicit(&x, &ex, 40, c11_order_fn(memory_order_acq_rel), c11_order_fn(memory_order_relaxed));
    const int r2 = atomic_fetch_add_explicit(&x, 5, c11_order_fn(memory_order_seq_cst));

    const size_t u_sz = sizeof(__c11_atomic_load(&x, c11_order_fn(0))) +
                        sizeof(__c11_atomic_compare_exchange_strong(&x, &ex, 1, c11_order_fn(0), c11_order_fn(0))) +
                        sizeof(__c11_atomic_is_lock_free(c11_size_fn(4u)));
    const int u_gen = _Generic(__c11_atomic_load(&x, c11_order_fn(0)), int: 11, default: 0) +
                      _Generic(__c11_atomic_is_lock_free(c11_size_fn(4u)), _Bool: 22, default: 0);

    c11_report("packed_1", ((uint64_t)p16a) | (((uint64_t)p16b) << 16) | (((uint64_t)p32a) << 32),
               ((uint64_t)atomic_load(&pk.u32)) | (((uint64_t)c32a) << 32) | (((uint64_t)c32b) << 33) |
                   (((uint64_t)(pp0 - arr)) << 40) | (((uint64_t)(pp1 - arr)) << 48));
    c11_report("packed_2", p64a ^ atomic_load(&pk.u64) ^ u128_hi(p128a) ^ u128_hi(p128b),
               u128_lo(p128a) ^ u128_lo(p128b));
    c11_report("eval_unev", ((uint64_t)(uint32_t)g_c11_calls) | (((uint64_t)(uint32_t)lv) << 16) |
                                (((uint64_t)(uint32_t)r1) << 32) | (((uint64_t)(uint32_t)r2) << 48),
               ((uint64_t)cx) | (((uint64_t)u_sz) << 8) | (((uint64_t)(uint32_t)u_gen) << 24) |
                   (((uint64_t)(uint32_t)atomic_load(&x)) << 40));
}

void c11_struct_and_wide(void)
{
    _Atomic(C11S3) a3;
    _Atomic(C11S4) a4;
    _Atomic(C11S12) a12;
    _Atomic(C11S24) a24;
    _Atomic(long double) ald;

    atomic_init(&a3, ((C11S3){ { 1u, 2u, 3u } }));
    atomic_init(&a4, ((C11S4){ 0x1122u, 0x3344u }));
    atomic_init(&a12, ((C11S12){ 10u, 20u, 30u }));
    atomic_init(&a24, ((C11S24){ 100ULL, 200ULL, 300ULL }));
    atomic_init(&ald, 1.25L);

    const C11S3 s3_0 = atomic_exchange(&a3, ((C11S3){ { 9u, 8u, 7u } }));
    C11S3 e3 = { { 9u, 8u, 7u } };
    const _Bool c3 = atomic_compare_exchange_strong(&a3, &e3, ((C11S3){ { 4u, 5u, 6u } }));
    const C11S3 s3_1 = atomic_load(&a3);

    C11S4 e4 = { 0u, 0u };
    const _Bool c4a = atomic_compare_exchange_strong(&a4, &e4, ((C11S4){ 0xAAAAu, 0xBBBBu }));
    const _Bool c4b = atomic_compare_exchange_strong(&a4, &e4, ((C11S4){ 0xAAAAu, 0xBBBBu }));
    const C11S4 s4_1 = atomic_load(&a4);

    const C11S12 s12_0 = atomic_exchange(&a12, ((C11S12){ 40u, 50u, 60u }));
    C11S12 e12 = { 40u, 50u, 60u };
    const _Bool c12 = atomic_compare_exchange_strong(&a12, &e12, ((C11S12){ 70u, 80u, 90u }));
    const C11S12 s12_1 = atomic_load(&a12);

    atomic_store(&a24, ((C11S24){ 111ULL, 222ULL, 333ULL }));
    C11S24 e24 = { 111ULL, 222ULL, 333ULL };
    const _Bool c24 = atomic_compare_exchange_strong(&a24, &e24, ((C11S24){ 444ULL, 555ULL, 666ULL }));
    const C11S24 s24_1 = atomic_load(&a24);
    const _Bool lf_a24 = atomic_is_lock_free(&a24);

    const long double ld0 = atomic_exchange(&ald, -2.5L);
    long double eld = -2.5L;
    const _Bool cld = atomic_compare_exchange_strong(&ald, &eld, 3.75L);
    const long double ld1 = atomic_load(&ald);

    c11_report("rec_3_4", ((uint64_t)s3_0.b[0]) | (((uint64_t)s3_1.b[2]) << 8) | (((uint64_t)c3) << 16) |
                              (((uint64_t)c4a) << 17) | (((uint64_t)c4b) << 18) | (((uint64_t)s4_1.x) << 24) |
                              (((uint64_t)s4_1.y) << 40),
               ((uint64_t)s12_0.x) | (((uint64_t)s12_1.z) << 16) | (((uint64_t)c12) << 32) | (((uint64_t)c24) << 33) |
                   (((uint64_t)cld) << 34) | (((uint64_t)lf_a24) << 35));
    c11_report("rec_24_ld", s24_1.a + s24_1.b * 1000ULL + s24_1.c * 1000000ULL,
               (uint64_t)(int64_t)(ld0 * 100.0L) ^ (((uint64_t)(int64_t)(ld1 * 100.0L)) << 32));
}

// Worker helpers for 4-thread contention in stdatomic_c11_main.c.
void c11_mt_step(atomic_int* cnt32, atomic_ullong* cnt64, _Atomic(unsigned __int128)* cnt128,
                 atomic_flag* lock, uint64_t* guarded, int iters)
{
    for (int i = 0; i < iters; i += 1)
    {
        (void)atomic_fetch_add_explicit(cnt32, 1, memory_order_relaxed);
        (void)atomic_fetch_add_explicit(cnt64, 3ULL, memory_order_relaxed);
        (void)atomic_fetch_add_explicit(cnt128, u128_mk(1ULL, 5ULL), memory_order_acq_rel);
        while (atomic_flag_test_and_set_explicit(lock, memory_order_acquire))
        {
        }
        *guarded += 1ULL;
        atomic_flag_clear_explicit(lock, memory_order_release);
    }
}
