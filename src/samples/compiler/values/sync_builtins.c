// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Legacy GNU __sync_* builtins across 1, 2, 4 and 8-byte signed/unsigned integers, _Bool and pointers (#5565):
// fetch_and_{add,sub,or,and,xor,nand}, {add,sub,or,and,xor,nand}_and_fetch, {bool,val}_compare_and_swap,
// lock_test_and_set, lock_release, __sync_synchronize, operand conversions, optional trailing fence-list
// arguments (unevaluated), used and unused results, __has_builtin, __GCC_HAVE_SYNC_COMPARE_AND_SWAP_{1,2,4,8},
// sizeof/_Generic typing, and 4-thread contention (including a test-and-set/release spinlock).
#include <stdint.h>

void sb_report(const char* what, uint64_t a, uint64_t b);

#define FN __attribute__((noinline))

static int sb_side_count;
static int sb_eval_count;

FN int sb_side(int x)
{
    sb_side_count += 1;
    return x + 1;
}

FN int sb_eval(int x)
{
    sb_eval_count += 1;
    return x;
}

FN void sb_test_predefs_and_types(void)
{
    uint64_t mask = 0u;
#if defined(__GCC_HAVE_SYNC_COMPARE_AND_SWAP_1) && __GCC_HAVE_SYNC_COMPARE_AND_SWAP_1 == 1
    mask |= 1ULL << 0;
#endif
#if defined(__GCC_HAVE_SYNC_COMPARE_AND_SWAP_2) && __GCC_HAVE_SYNC_COMPARE_AND_SWAP_2 == 1
    mask |= 1ULL << 1;
#endif
#if defined(__GCC_HAVE_SYNC_COMPARE_AND_SWAP_4) && __GCC_HAVE_SYNC_COMPARE_AND_SWAP_4 == 1
    mask |= 1ULL << 2;
#endif
#if defined(__GCC_HAVE_SYNC_COMPARE_AND_SWAP_8) && __GCC_HAVE_SYNC_COMPARE_AND_SWAP_8 == 1
    mask |= 1ULL << 3;
#endif
#if __has_builtin(__sync_synchronize)
    mask |= 1ULL << 4;
#endif
#if __has_builtin(__sync_fetch_and_add)
    mask |= 1ULL << 5;
#endif
#if __has_builtin(__sync_fetch_and_sub)
    mask |= 1ULL << 6;
#endif
#if __has_builtin(__sync_fetch_and_or)
    mask |= 1ULL << 7;
#endif
#if __has_builtin(__sync_fetch_and_and)
    mask |= 1ULL << 8;
#endif
#if __has_builtin(__sync_fetch_and_xor)
    mask |= 1ULL << 9;
#endif
#if __has_builtin(__sync_fetch_and_nand)
    mask |= 1ULL << 10;
#endif
#if __has_builtin(__sync_add_and_fetch)
    mask |= 1ULL << 11;
#endif
#if __has_builtin(__sync_sub_and_fetch)
    mask |= 1ULL << 12;
#endif
#if __has_builtin(__sync_or_and_fetch)
    mask |= 1ULL << 13;
#endif
#if __has_builtin(__sync_and_and_fetch)
    mask |= 1ULL << 14;
#endif
#if __has_builtin(__sync_xor_and_fetch)
    mask |= 1ULL << 15;
#endif
#if __has_builtin(__sync_nand_and_fetch)
    mask |= 1ULL << 16;
#endif
#if __has_builtin(__sync_bool_compare_and_swap)
    mask |= 1ULL << 17;
#endif
#if __has_builtin(__sync_val_compare_and_swap)
    mask |= 1ULL << 18;
#endif
#if __has_builtin(__sync_lock_test_and_set)
    mask |= 1ULL << 19;
#endif
#if __has_builtin(__sync_lock_release)
    mask |= 1ULL << 20;
#endif
#if !__has_builtin(__sync_nonsense)
    mask |= 1ULL << 21;
#endif

    uint8_t u8 = 0u;
    int16_t s16 = 0;
    uint32_t u32 = 0u;
    uint64_t u64 = 0u;
    int* p = (int*)0;
    uint64_t tinfo = 0u;
    tinfo |= (uint64_t)sizeof(__sync_fetch_and_add(&u8, 1)) << 0;
    tinfo |= (uint64_t)sizeof(__sync_val_compare_and_swap(&s16, 0, 1)) << 4;
    tinfo |= (uint64_t)sizeof(__sync_nand_and_fetch(&u32, 1u)) << 8;
    tinfo |= (uint64_t)sizeof(__sync_lock_test_and_set(&u64, 1u)) << 12;
    tinfo |= (uint64_t)sizeof(__sync_bool_compare_and_swap(&u64, 0u, 1u)) << 16;
    tinfo |= (uint64_t)sizeof(__sync_fetch_and_add(&p, (int*)(uintptr_t)8)) << 20;
    tinfo |= (uint64_t)_Generic(__sync_bool_compare_and_swap(&u64, 0u, 1u), _Bool: 1u, default: 0u) << 24;
    tinfo |= (uint64_t)_Generic(__sync_fetch_and_add(&s16, 1), int16_t: 1u, default: 0u) << 25;
    tinfo |= (uint64_t)_Generic(__sync_lock_test_and_set(&p, (int*)0), int*: 1u, default: 0u) << 26;
    sb_report("predef_types", mask, tinfo);
}

#define DEFINE_INT_SUITE(NAME, T, U, C0, C1, C2, C3, C4)                                                   \
    FN void sb_suite_##NAME(void)                                                                          \
    {                                                                                                      \
        T x = (T)(C0);                                                                                     \
        T r1 = __sync_fetch_and_add(&x, (T)(C1));                                                          \
        T r2 = __sync_add_and_fetch(&x, (T)(C2));                                                          \
        T r3 = __sync_fetch_and_sub(&x, (T)(C1));                                                          \
        T r4 = __sync_sub_and_fetch(&x, (T)(C3));                                                          \
        sb_report(#NAME "_arith_1", (uint64_t)(U)r1, (uint64_t)(U)r2);                                     \
        sb_report(#NAME "_arith_2", (uint64_t)(U)r3, (uint64_t)(U)r4);                                     \
        sb_report(#NAME "_arith_x", (uint64_t)(U)x, 0u);                                                   \
        T b1 = __sync_fetch_and_or(&x, (T)(C4));                                                           \
        T b2 = __sync_or_and_fetch(&x, (T)(C1));                                                           \
        T b3 = __sync_fetch_and_and(&x, (T)(C2));                                                          \
        T b4 = __sync_and_and_fetch(&x, (T)(C4));                                                          \
        sb_report(#NAME "_bit_1", (uint64_t)(U)b1, (uint64_t)(U)b2);                                       \
        sb_report(#NAME "_bit_2", (uint64_t)(U)b3, (uint64_t)(U)b4);                                       \
        T b5 = __sync_fetch_and_xor(&x, (T)(C3));                                                          \
        T b6 = __sync_xor_and_fetch(&x, (T)(C1));                                                          \
        T b7 = __sync_fetch_and_nand(&x, (T)(C4));                                                         \
        T b8 = __sync_nand_and_fetch(&x, (T)(C2));                                                         \
        sb_report(#NAME "_bit_3", (uint64_t)(U)b5, (uint64_t)(U)b6);                                       \
        sb_report(#NAME "_bit_4", (uint64_t)(U)b7, (uint64_t)(U)b8);                                       \
        sb_report(#NAME "_bit_x", (uint64_t)(U)x, 0u);                                                     \
        T cur = x;                                                                                         \
        T wrong = (T)((U)cur ^ (U)1u);                                                                     \
        _Bool bc_fail = __sync_bool_compare_and_swap(&x, wrong, (T)(C1));                                  \
        T after_bc_fail = x;                                                                               \
        _Bool bc_ok = __sync_bool_compare_and_swap(&x, cur, (T)(C1));                                      \
        T after_bc_ok = x;                                                                                 \
        T vc_fail = __sync_val_compare_and_swap(&x, wrong, (T)(C2));                                       \
        T vc_ok = __sync_val_compare_and_swap(&x, (T)(C1), (T)(C2));                                       \
        sb_report(#NAME "_cas_1", (uint64_t)bc_fail | ((uint64_t)bc_ok << 8), (uint64_t)(U)after_bc_fail); \
        sb_report(#NAME "_cas_2", (uint64_t)(U)after_bc_ok, (uint64_t)(U)vc_fail);                         \
        sb_report(#NAME "_cas_3", (uint64_t)(U)vc_ok, (uint64_t)(U)x);                                     \
        T ts = __sync_lock_test_and_set(&x, (T)(C3));                                                      \
        T after_ts = x;                                                                                    \
        __sync_lock_release(&x);                                                                           \
        T after_rel = x;                                                                                   \
        sb_report(#NAME "_lock", (uint64_t)(U)ts, ((uint64_t)(U)after_ts) ^ ((uint64_t)(U)after_rel));     \
        sb_report(#NAME "_rel", (uint64_t)(U)after_ts, (uint64_t)(U)after_rel);                            \
        /* Unused results and signed/unsigned extension checks */                                          \
        x = (T)(C4);                                                                                       \
        (void)__sync_fetch_and_add(&x, (T)(C1));                                                           \
        __sync_add_and_fetch(&x, (T)(C2));                                                                 \
        __sync_fetch_and_sub(&x, (T)(C3));                                                                 \
        __sync_sub_and_fetch(&x, (T)(C1));                                                                 \
        __sync_fetch_and_or(&x, (T)(C2));                                                                  \
        __sync_or_and_fetch(&x, (T)(C1));                                                                  \
        __sync_fetch_and_and(&x, (T)(C4));                                                                 \
        __sync_and_and_fetch(&x, (T)(C2));                                                                 \
        __sync_fetch_and_xor(&x, (T)(C3));                                                                 \
        __sync_xor_and_fetch(&x, (T)(C1));                                                                 \
        __sync_fetch_and_nand(&x, (T)(C4));                                                                \
        __sync_nand_and_fetch(&x, (T)(C2));                                                                \
        __sync_bool_compare_and_swap(&x, x, (T)(C3));                                                      \
        __sync_val_compare_and_swap(&x, (T)(C3), (T)(C1));                                                 \
        __sync_lock_test_and_set(&x, (T)(C2));                                                             \
        int64_t sext = (int64_t)__sync_nand_and_fetch(&x, (T)(C4));                                        \
        sb_report(#NAME "_unused", (uint64_t)(U)x, (uint64_t)sext);                                        \
    }

DEFINE_INT_SUITE(u8, uint8_t, uint8_t, 0x7eu, 0x05u, 0x33u, 0x19u, 0xa5u)
DEFINE_INT_SUITE(s8, int8_t, uint8_t, 125, 5, -17, 11, -91)
DEFINE_INT_SUITE(u16, uint16_t, uint16_t, 0x7ffcu, 0x0009u, 0x1234u, 0x0555u, 0xa55au)
DEFINE_INT_SUITE(s16, int16_t, uint16_t, 32760, 15, -400, 123, -12345)
DEFINE_INT_SUITE(u32, uint32_t, uint32_t, 0x7ffffff0u, 0x25u, 0x12345678u, 0x0f0f0f0fu, 0xa5a55a5au)
DEFINE_INT_SUITE(s32, int32_t, uint32_t, 2147483640, 20, -100000, 77777, -1059131990)
DEFINE_INT_SUITE(u64, uint64_t, uint64_t, 0x7ffffffffffffff0ULL, 0x35ULL, 0x1122334455667788ULL, 0x0f0f0f0f0f0f0f0fULL, 0xa5a55a5aa5a55a5aULL)
DEFINE_INT_SUITE(s64, int64_t, uint64_t, 9223372036854775800LL, 30LL, -9876543210LL, 123456789LL, -4242424242424242LL)

FN void sb_test_bool_and_conversions(void)
{
    _Bool b = 0;
    unsigned char five = 5u;
    unsigned char three = 3u;
    unsigned char seven = 7u;
    _Bool r1 = __sync_lock_test_and_set(&b, five);
    uint64_t b1 = (uint64_t)(unsigned char)b;
    _Bool r2 = __sync_val_compare_and_swap(&b, three, 0);
    uint64_t b2 = (uint64_t)(unsigned char)b;
    _Bool r3 = __sync_bool_compare_and_swap(&b, 0, seven);
    uint64_t b3 = (uint64_t)(unsigned char)b;
    __sync_lock_release(&b);
    uint64_t b4 = (uint64_t)(unsigned char)b;
    sb_report("bool_ops", (uint64_t)r1 | ((uint64_t)r2 << 8) | ((uint64_t)r3 << 16),
              b1 | (b2 << 8) | (b3 << 16) | (b4 << 24));

    int32_t x = 10;
    float fv = 3.7f;
    double dv = -2.9;
    int32_t f1 = __sync_fetch_and_add(&x, fv);
    int32_t f2 = __sync_add_and_fetch(&x, dv);
    int32_t f3 = __sync_val_compare_and_swap(&x, 11.9f, 42.8);
    _Bool f4 = __sync_bool_compare_and_swap(&x, 42.1f, 99.6);
    int32_t f5 = __sync_lock_test_and_set(&x, 7.9f);
    sb_report("float_conv_1", (uint64_t)(uint32_t)f1 | ((uint64_t)(uint32_t)f2 << 32),
              (uint64_t)(uint32_t)f3 | ((uint64_t)f4 << 32));
    sb_report("float_conv_2", (uint64_t)(uint32_t)f5, (uint64_t)(uint32_t)x);

    uint64_t wide = 100ULL;
    int8_t neg1 = -1;
    uint64_t w1 = __sync_fetch_and_add(&wide, neg1);
    uint64_t w2 = __sync_val_compare_and_swap(&wide, 99u, neg1);
    sb_report("width_conv", w1, w2 ^ wide);
}

FN void sb_test_pointers(void)
{
    int arr[16];
    int* p = &arr[2];
    int* old1 = __sync_fetch_and_add(&p, (int*)(uintptr_t)8);
    intptr_t d1 = (char*)p - (char*)old1;
    int* new2 = __sync_add_and_fetch(&p, (int*)(uintptr_t)4);
    intptr_t d2 = (char*)new2 - (char*)old1;
    int* old3 = __sync_fetch_and_sub(&p, (int*)(uintptr_t)4);
    int* new4 = __sync_sub_and_fetch(&p, (int*)(uintptr_t)8);
    intptr_t d3 = (char*)old3 - (char*)old1;
    intptr_t d4 = (char*)new4 - (char*)old1;
    sb_report("ptr_step_1", (uint64_t)d1, (uint64_t)d2);
    sb_report("ptr_step_2", (uint64_t)d3, (uint64_t)d4);

    _Bool ok_f = __sync_bool_compare_and_swap(&p, &arr[5], &arr[9]);
    _Bool ok_t = __sync_bool_compare_and_swap(&p, &arr[2], &arr[9]);
    int* v_old = __sync_val_compare_and_swap(&p, &arr[9], &arr[12]);
    int* t_old = __sync_lock_test_and_set(&p, &arr[14]);
    intptr_t t_idx = p - arr;
    __sync_lock_release(&p);
    sb_report("ptr_cas", (uint64_t)ok_f | ((uint64_t)ok_t << 8) | ((uint64_t)(v_old - arr) << 16),
              (uint64_t)(t_old - arr) | ((uint64_t)t_idx << 16) | ((uint64_t)(p == (int*)0) << 32));

    // Bitwise __sync_* operations on pointer targets (unscaled, matching Clang and GCC).
    char* bp = (char*)(uintptr_t)0x12340000ULL;
    char* bo1 = __sync_fetch_and_or(&bp, (char*)(uintptr_t)0x00000055ULL);
    char* bo2 = __sync_or_and_fetch(&bp, (char*)(uintptr_t)0x000000a0ULL);
    char* ba1 = __sync_fetch_and_and(&bp, (char*)(uintptr_t)0x123400ffULL);
    char* ba2 = __sync_and_and_fetch(&bp, (char*)(uintptr_t)0x123400f0ULL);
    char* bx1 = __sync_fetch_and_xor(&bp, (char*)(uintptr_t)0x0000000fULL);
    char* bx2 = __sync_xor_and_fetch(&bp, (char*)(uintptr_t)0x000000aaULL);
    char* bn1 = __sync_fetch_and_nand(&bp, (char*)(uintptr_t)0x000000ffULL);
    char* bn2 = __sync_nand_and_fetch(&bp, (char*)(uintptr_t)0xffffffffffffff00ULL);
    sb_report("ptr_bit_1", (uintptr_t)bo1 ^ ((uintptr_t)bo2 << 1), (uintptr_t)ba1 ^ ((uintptr_t)ba2 << 1));
    sb_report("ptr_bit_2", (uintptr_t)bx1 ^ ((uintptr_t)bx2 << 1), (uintptr_t)bn1 ^ ((uintptr_t)bn2 << 1) ^ (uintptr_t)bp);
}

FN void sb_test_trailing_and_live(void)
{
    sb_side_count = 0;
    sb_eval_count = 0;
    int x = 10;
    int y = 20;
    int a = 7;
    int b = 13;
    int r1 = a + __sync_fetch_and_add(&x, sb_eval(5), sb_side(1), &y) * b;
    int r2 = __sync_add_and_fetch(&x, sb_eval(3), sb_side(2), sb_side(3), sb_side(4), sb_side(5), sb_side(6), sb_side(7), sb_side(8), sb_side(9), sb_side(10));
    _Bool r3 = __sync_bool_compare_and_swap(&x, sb_eval(18), sb_eval(25), sb_side(3), sb_side(4));
    int r4 = __sync_val_compare_and_swap(&x, sb_eval(25), sb_eval(31), sb_side(5));
    int r5 = __sync_lock_test_and_set(&x, sb_eval(99), sb_side(6), &y);
    __sync_lock_release(&x, sb_side(7), sb_side(8));
    __sync_synchronize();
    // Under-aligned packed struct member (legacy __sync_* emits inline lock instructions with real alignment).
    struct __attribute__((packed))
    {
        char pad;
        int v;
    } pk = { 1, 40 };
    int pk1 = __sync_fetch_and_add(&pk.v, 7);
    int pk2 = __sync_val_compare_and_swap(&pk.v, 47, 55);
    sb_report("trailing_1", (uint64_t)(uint32_t)r1 | ((uint64_t)(uint32_t)r2 << 32),
              (uint64_t)r3 | ((uint64_t)(uint32_t)r4 << 8) | ((uint64_t)(uint32_t)r5 << 40));
    sb_report("trailing_2", (uint64_t)(uint32_t)x ^ ((uint64_t)(uint32_t)pk1 << 16) ^ ((uint64_t)(uint32_t)pk2 << 32) ^ ((uint64_t)(uint32_t)pk.v << 48),
              (uint64_t)(uint32_t)sb_side_count | ((uint64_t)(uint32_t)sb_eval_count << 32));
}

FN void sb_run_single(void)
{
    sb_test_predefs_and_types();
    sb_suite_u8();
    sb_suite_s8();
    sb_suite_u16();
    sb_suite_s16();
    sb_suite_u32();
    sb_suite_s32();
    sb_suite_u64();
    sb_suite_s64();
    sb_test_bool_and_conversions();
    sb_test_pointers();
    sb_test_trailing_and_live();
    // Unevaluated sizeof / __typeof__ / _Generic must resolve result types without evaluating operands.
    int uval = 7;
    int side = 0;
    uint64_t sz_fa = (uint64_t)sizeof(__sync_fetch_and_add((side += 1, &uval), (side += 10, 1)));
    uint64_t sz_bc = (uint64_t)sizeof(__sync_bool_compare_and_swap((side += 100, &uval), 7, 8));
    uint64_t sz_lr = (uint64_t)sizeof(__sync_lock_release((side += 1000, &uval)));
    __typeof__(__sync_val_compare_and_swap((side += 10000, &uval), 7, 8)) t_vc = 42;
    int g_bc = _Generic(__sync_bool_compare_and_swap((side += 100000, &uval), 7, 8), _Bool: 1, default: 0);
    int g_fa = _Generic(__sync_fetch_and_add((side += 1000000, &uval), 1), int: 2, default: 0);
    sb_report("uneval", sz_fa | (sz_bc << 8) | (sz_lr << 16) | ((uint64_t)(uint32_t)t_vc << 24) | ((uint64_t)g_bc << 32) | ((uint64_t)g_fa << 40),
              (uint64_t)(uint32_t)side | ((uint64_t)(uint32_t)uval << 32));
}

FN void sb_race_worker_ops(uint64_t* sum, int64_t* diff, uint64_t* xored, uint32_t* cas_cnt,
                           uint32_t* vcas_cnt, volatile int* spin, uint64_t* guarded, int rounds)
{
    for (int i = 0; i < rounds; i += 1)
    {
        (void)__sync_fetch_and_add(sum, 3ULL);
        (void)__sync_sub_and_fetch(diff, 2LL);
        (void)__sync_fetch_and_xor(xored, 0x55aa55aa55aa55aaULL);

        for (;;)
        {
            uint32_t cur = *cas_cnt;
            if (__sync_bool_compare_and_swap(cas_cnt, cur, cur + 1u))
            {
                break;
            }
        }
        uint32_t prev = *vcas_cnt;
        for (;;)
        {
            uint32_t got = __sync_val_compare_and_swap(vcas_cnt, prev, prev + 2u);
            if (got == prev)
            {
                break;
            }
            prev = got;
        }
        while (__sync_lock_test_and_set(spin, 1) != 0)
        {
        }
        *guarded += 1ULL;
        __sync_lock_release(spin);
    }
}
