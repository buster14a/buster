// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Ordinary floating-point and x86-64 target predefines (#5611): <float.h>'s DECIMAL_DIG macros use the compiler
// predefines, and target/atomic/width macros match the x86-64 baseline. predefines_main.c prints every value for
// comparison with clang -O0.
#include <float.h>

#if !defined(__FLT_DECIMAL_DIG__) || !defined(__DBL_DECIMAL_DIG__) || !defined(__LDBL_DECIMAL_DIG__)
#error missing floating-point DECIMAL_DIG predefines
#endif
#if !defined(__FLT16_MANT_DIG__) || !defined(__FLT16_DIG__) || !defined(__FLT16_MIN_EXP__) || \
    !defined(__FLT16_MIN_10_EXP__) || !defined(__FLT16_MAX_EXP__) || !defined(__FLT16_MAX_10_EXP__) || \
    !defined(__FLT16_DECIMAL_DIG__) || !defined(__FLT16_HAS_DENORM__) || !defined(__FLT16_HAS_INFINITY__) || \
    !defined(__FLT16_HAS_QUIET_NAN__)
#error missing __FLT16_* predefines
#endif
#if !defined(__SSE__) || !defined(__SSE2__) || !defined(__MMX__) || !defined(__SSE_MATH__) || \
    !defined(__SSE2_MATH__) || !defined(__FXSR__) || !defined(__k8__) || !defined(__k8)
#error missing x86-64 baseline predefines
#endif
#if !defined(__GCC_HAVE_SYNC_COMPARE_AND_SWAP_1) || !defined(__GCC_HAVE_SYNC_COMPARE_AND_SWAP_2) || \
    !defined(__GCC_HAVE_SYNC_COMPARE_AND_SWAP_4) || !defined(__GCC_HAVE_SYNC_COMPARE_AND_SWAP_8) || \
    !defined(__GCC_ATOMIC_CHAR16_T_LOCK_FREE) || !defined(__GCC_ATOMIC_CHAR32_T_LOCK_FREE) || \
    !defined(__GCC_ATOMIC_WCHAR_T_LOCK_FREE) || !defined(__GCC_ATOMIC_TEST_AND_SET_TRUEVAL)
#error missing atomic predefines
#endif
#if !defined(__INT_LEAST8_WIDTH__) || !defined(__INT_LEAST16_WIDTH__) || !defined(__INT_LEAST32_WIDTH__) || \
    !defined(__INT_LEAST64_WIDTH__) || !defined(__INT_FAST8_WIDTH__) || !defined(__INT_FAST64_WIDTH__)
#error missing integer width predefines
#endif
#if !defined(__CHAR32_TYPE__) || !defined(__SIG_ATOMIC_MIN__) || !defined(__code_model_small__) || \
    !defined(__SEG_FS) || !defined(__SEG_GS) || !defined(__GCC_ASM_FLAG_OUTPUTS__) || \
    !defined(__GCC_CONSTRUCTIVE_SIZE) || !defined(__GCC_DESTRUCTIVE_SIZE) || !defined(__GCC_HAVE_DWARF2_CFI_ASM) || \
    !defined(__PRAGMA_REDEFINE_EXTNAME) || !defined(__STDC_EMBED_NOT_FOUND__) || !defined(__STDC_EMBED_FOUND__) || \
    !defined(__STDC_EMBED_EMPTY__)
#error missing target or compiler predefines
#endif
#if __FLT_DECIMAL_DIG__ != 9 || __DBL_DECIMAL_DIG__ != 17 || __LDBL_DECIMAL_DIG__ != 21 || \
    FLT_DECIMAL_DIG != 9 || DBL_DECIMAL_DIG != 17 || LDBL_DECIMAL_DIG != 21
#error wrong floating-point DECIMAL_DIG predefines
#endif
#if __FLT16_MANT_DIG__ != 11 || __FLT16_DIG__ != 3 || __FLT16_MIN_EXP__ != -13 || __FLT16_MIN_10_EXP__ != -4 || \
    __FLT16_MAX_EXP__ != 16 || __FLT16_MAX_10_EXP__ != 4 || __FLT16_DECIMAL_DIG__ != 5 || \
    __FLT16_HAS_DENORM__ != 1 || __FLT16_HAS_INFINITY__ != 1 || __FLT16_HAS_QUIET_NAN__ != 1
#error wrong __FLT16_* predefines
#endif
#if __SSE__ != 1 || __SSE2__ != 1 || __MMX__ != 1 || __SSE_MATH__ != 1 || __SSE2_MATH__ != 1 || __FXSR__ != 1 || \
    __k8__ != 1 || __k8 != 1 || __GCC_HAVE_SYNC_COMPARE_AND_SWAP_1 != 1 || \
    __GCC_HAVE_SYNC_COMPARE_AND_SWAP_2 != 1 || __GCC_HAVE_SYNC_COMPARE_AND_SWAP_4 != 1 || \
    __GCC_HAVE_SYNC_COMPARE_AND_SWAP_8 != 1 || __GCC_ATOMIC_CHAR16_T_LOCK_FREE != 2 || \
    __GCC_ATOMIC_CHAR32_T_LOCK_FREE != 2 || __GCC_ATOMIC_WCHAR_T_LOCK_FREE != 2 || \
    __GCC_ATOMIC_TEST_AND_SET_TRUEVAL != 1 || __INT_LEAST8_WIDTH__ != 8 || __INT_LEAST16_WIDTH__ != 16 || \
    __INT_LEAST32_WIDTH__ != 32 || __INT_LEAST64_WIDTH__ != 64 || __INT_FAST8_WIDTH__ != 8 || \
    __INT_FAST64_WIDTH__ != 64
#error wrong x86-64 target predefines
#endif

const int pd_values[] = {
    __FLT_DECIMAL_DIG__,
    __DBL_DECIMAL_DIG__,
    __LDBL_DECIMAL_DIG__,
    __FLT16_MANT_DIG__,
    __FLT16_DIG__,
    __FLT16_MIN_EXP__,
    __FLT16_MIN_10_EXP__,
    __FLT16_MAX_EXP__,
    __FLT16_MAX_10_EXP__,
    __FLT16_DECIMAL_DIG__,
    __FLT16_HAS_DENORM__,
    __FLT16_HAS_INFINITY__,
    __FLT16_HAS_QUIET_NAN__,
    __SSE__,
    __SSE2__,
    __MMX__,
    __SSE_MATH__,
    __SSE2_MATH__,
    __FXSR__,
    __k8__,
    __k8,
    __GCC_HAVE_SYNC_COMPARE_AND_SWAP_1,
    __GCC_HAVE_SYNC_COMPARE_AND_SWAP_2,
    __GCC_HAVE_SYNC_COMPARE_AND_SWAP_4,
    __GCC_HAVE_SYNC_COMPARE_AND_SWAP_8,
    __GCC_ATOMIC_CHAR16_T_LOCK_FREE,
    __GCC_ATOMIC_CHAR32_T_LOCK_FREE,
    __GCC_ATOMIC_WCHAR_T_LOCK_FREE,
    __GCC_ATOMIC_TEST_AND_SET_TRUEVAL,
    __INT_LEAST8_WIDTH__,
    __INT_LEAST16_WIDTH__,
    __INT_LEAST32_WIDTH__,
    __INT_LEAST64_WIDTH__,
    __INT_FAST8_WIDTH__,
    __INT_FAST64_WIDTH__,
    __SIG_ATOMIC_MIN__,
    __code_model_small__,
    __SEG_FS,
    __SEG_GS,
    __GCC_ASM_FLAG_OUTPUTS__,
    __GCC_CONSTRUCTIVE_SIZE,
    __GCC_DESTRUCTIVE_SIZE,
    __GCC_HAVE_DWARF2_CFI_ASM,
    __PRAGMA_REDEFINE_EXTNAME,
    __STDC_EMBED_NOT_FOUND__,
    __STDC_EMBED_FOUND__,
    __STDC_EMBED_EMPTY__,
};
const unsigned pd_value_count = sizeof(pd_values) / sizeof(pd_values[0]);
const int pd_float_h_values[] = { FLT_DECIMAL_DIG, DBL_DECIMAL_DIG, LDBL_DECIMAL_DIG };
const unsigned pd_float_h_count = sizeof(pd_float_h_values) / sizeof(pd_float_h_values[0]);

unsigned long pd_char32_size(void) { return sizeof(__CHAR32_TYPE__); }
int pd_char32_is_unsigned_int(void)
{
    return _Generic((__CHAR32_TYPE__)0, unsigned int: 1, default: 0);
}
double pd_point_one_plus_point_two(void) { return 0.1 + 0.2; }
const char* pd_target(void)
{
#if defined(__SSE2__) && defined(__SSE__) && defined(__MMX__)
    return "sse2";
#else
    return "no sse2";
#endif
}
