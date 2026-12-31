// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Ordinary, long-double and x86-64 target predefines (#5611): <float.h>'s DECIMAL_DIG and long-double constants use
// the compiler predefines, and target/atomic/width macros match the x86-64 baseline. predefines_main.c prints every
// value for comparison with clang -O0. Macros of features that the engine lacks are wf_vl_features' (wf_gates_values.c).
#include <float.h>

_Static_assert(sizeof(__LDBL_MAX__) == sizeof(long double), "long double predefine size");
_Static_assert(__BOOL_WIDTH__ == 1, "C23 limits.h uses the value width of _Bool");

#if !defined(__FLT_DECIMAL_DIG__) || !defined(__DBL_DECIMAL_DIG__) || !defined(__LDBL_DECIMAL_DIG__)
#error missing floating-point DECIMAL_DIG predefines
#endif
#if !defined(__LDBL_MANT_DIG__) || !defined(__LDBL_DIG__) || !defined(__LDBL_MIN_EXP__) || \
    !defined(__LDBL_MIN_10_EXP__) || !defined(__LDBL_MAX_EXP__) || !defined(__LDBL_MAX_10_EXP__) || \
    !defined(__LDBL_MAX__) || !defined(__LDBL_NORM_MAX__) || !defined(__LDBL_MIN__) || \
    !defined(__LDBL_EPSILON__) || !defined(__LDBL_DENORM_MIN__) || !defined(__LDBL_HAS_DENORM__) || \
    !defined(__LDBL_HAS_INFINITY__) || !defined(__LDBL_HAS_QUIET_NAN__) || !defined(__DECIMAL_DIG__) || \
    !defined(__SIZEOF_FLOAT128__)
#error missing long-double predefines
#endif
#if (!defined(__STRICT_ANSI__) || (defined(__STDC_VERSION__) && __STDC_VERSION__ >= 202311L)) && !defined(LDBL_NORM_MAX)
#error missing long-double C23 <float.h> NORM_MAX
#endif
#if !defined(LDBL_MANT_DIG) || !defined(LDBL_DIG) || !defined(LDBL_MIN_EXP) || !defined(LDBL_MIN_10_EXP) || \
    !defined(LDBL_MAX_EXP) || !defined(LDBL_MAX_10_EXP) || !defined(LDBL_MAX) || !defined(LDBL_MIN) || \
    !defined(LDBL_EPSILON) || !defined(LDBL_TRUE_MIN) || !defined(LDBL_HAS_SUBNORM) || \
    !defined(LDBL_DECIMAL_DIG) || !defined(DECIMAL_DIG)
#error missing long-double <float.h> macros
#endif
#if !defined(__SSE__) || !defined(__SSE2__) || !defined(__MMX__) || !defined(__SSE_MATH__) || \
    !defined(__SSE2_MATH__) || !defined(__FXSR__) || !defined(__k8__) || !defined(__k8)
#error missing x86-64 baseline predefines
#endif
#if !defined(__GCC_ATOMIC_CHAR16_T_LOCK_FREE) || !defined(__GCC_ATOMIC_CHAR32_T_LOCK_FREE) || \
    !defined(__GCC_ATOMIC_WCHAR_T_LOCK_FREE)
#error missing atomic predefines
#endif
#if !defined(__INT_LEAST8_WIDTH__) || !defined(__INT_LEAST16_WIDTH__) || !defined(__INT_LEAST32_WIDTH__) || \
    !defined(__INT_LEAST64_WIDTH__) || !defined(__INT_FAST8_WIDTH__) || !defined(__INT_FAST64_WIDTH__)
#error missing integer width predefines
#endif
#if !defined(__CHAR32_TYPE__) || !defined(__SIG_ATOMIC_MIN__) || !defined(__code_model_small__) || \
    !defined(__GCC_CONSTRUCTIVE_SIZE) || !defined(__GCC_DESTRUCTIVE_SIZE)
#error missing target or compiler predefines
#endif
#if !defined(__CHAR16_TYPE__) || !defined(__VERSION__) || !defined(__GXX_ABI_VERSION) || \
    !defined(__FLT_NORM_MAX__) || !defined(__DBL_NORM_MAX__) || !defined(__INT_FAST16_WIDTH__) || \
    !defined(__INT_FAST32_WIDTH__)
#error missing common predefines
#endif
#if __FLT_DECIMAL_DIG__ != 9 || __DBL_DECIMAL_DIG__ != 17 || __LDBL_DECIMAL_DIG__ != 21 || \
    FLT_DECIMAL_DIG != 9 || DBL_DECIMAL_DIG != 17 || LDBL_DECIMAL_DIG != 21
#error wrong floating-point DECIMAL_DIG predefines
#endif
#if __LDBL_MANT_DIG__ != 64 || __LDBL_DIG__ != 18 || __LDBL_MIN_EXP__ != -16381 || \
    __LDBL_MIN_10_EXP__ != -4931 || __LDBL_MAX_EXP__ != 16384 || __LDBL_MAX_10_EXP__ != 4932 || \
    __LDBL_HAS_DENORM__ != 1 || __LDBL_HAS_INFINITY__ != 1 || __LDBL_HAS_QUIET_NAN__ != 1 || \
    __LDBL_DECIMAL_DIG__ != 21 || __DECIMAL_DIG__ != 21 || __SIZEOF_FLOAT128__ != 16 || \
    LDBL_MANT_DIG != 64 || LDBL_DIG != 18 || LDBL_MIN_EXP != -16381 || LDBL_MIN_10_EXP != -4931 || \
    LDBL_MAX_EXP != 16384 || LDBL_MAX_10_EXP != 4932 || LDBL_HAS_SUBNORM != 1 || \
    LDBL_DECIMAL_DIG != 21 || DECIMAL_DIG != 21 || __FLT_RADIX__ != 2 || __FLT_EVAL_METHOD__ != 0 || \
    __SIZEOF_LONG_DOUBLE__ != 16
#error wrong long-double predefines
#endif
#if __SSE__ != 1 || __SSE2__ != 1 || __MMX__ != 1 || __SSE_MATH__ != 1 || __SSE2_MATH__ != 1 || __FXSR__ != 1 || \
    __k8__ != 1 || __k8 != 1 || __GCC_ATOMIC_CHAR16_T_LOCK_FREE != 2 || \
    __GCC_ATOMIC_CHAR32_T_LOCK_FREE != 2 || __GCC_ATOMIC_WCHAR_T_LOCK_FREE != 2 || \
    __INT_LEAST8_WIDTH__ != 8 || __INT_LEAST16_WIDTH__ != 16 || \
    __INT_LEAST32_WIDTH__ != 32 || __INT_LEAST64_WIDTH__ != 64 || __INT_FAST8_WIDTH__ != 8 || \
    __INT_FAST64_WIDTH__ != 64
#error wrong x86-64 target predefines
#endif

const int pd_values[] = {
    __FLT_DECIMAL_DIG__,
    __DBL_DECIMAL_DIG__,
    __LDBL_DECIMAL_DIG__,
    __SSE__,
    __SSE2__,
    __MMX__,
    __SSE_MATH__,
    __SSE2_MATH__,
    __FXSR__,
    __k8__,
    __k8,
    __GCC_ATOMIC_CHAR16_T_LOCK_FREE,
    __GCC_ATOMIC_CHAR32_T_LOCK_FREE,
    __GCC_ATOMIC_WCHAR_T_LOCK_FREE,
    __INT_LEAST8_WIDTH__,
    __INT_LEAST16_WIDTH__,
    __INT_LEAST32_WIDTH__,
    __INT_LEAST64_WIDTH__,
    __INT_FAST8_WIDTH__,
    __INT_FAST16_WIDTH__,
    __INT_FAST32_WIDTH__,
    __GXX_ABI_VERSION,
    __INT_FAST64_WIDTH__,
    __SIG_ATOMIC_MIN__,
    __code_model_small__,
    __GCC_CONSTRUCTIVE_SIZE,
    __GCC_DESTRUCTIVE_SIZE,
};
const unsigned pd_value_count = sizeof(pd_values) / sizeof(pd_values[0]);
const int pd_float_h_values[] = { FLT_DECIMAL_DIG, DBL_DECIMAL_DIG, LDBL_DECIMAL_DIG };
const unsigned pd_float_h_count = sizeof(pd_float_h_values) / sizeof(pd_float_h_values[0]);
const long double pd_ldbl_values[] = {
    __LDBL_MAX__,
    __LDBL_NORM_MAX__,
    __LDBL_MIN__,
    __LDBL_EPSILON__,
    __LDBL_DENORM_MIN__,
};
const unsigned pd_ldbl_value_count = sizeof(pd_ldbl_values) / sizeof(pd_ldbl_values[0]);
const long double pd_ldbl_float_h_values[] = {
    LDBL_MAX,
#if defined(LDBL_NORM_MAX)
    LDBL_NORM_MAX,
#endif
    LDBL_MIN,
    LDBL_EPSILON,
    LDBL_TRUE_MIN,
};
const unsigned pd_ldbl_float_h_count = sizeof(pd_ldbl_float_h_values) / sizeof(pd_ldbl_float_h_values[0]);
#define pd_str1(x) #x
#define pd_str(x) pd_str1(x)
// Each compiler has its own __VERSION__: a string literal that joins its neighbours.
_Static_assert(sizeof("[" __VERSION__ "]") == sizeof(__VERSION__) + 2 && sizeof(__VERSION__) > 1, "__VERSION__");
_Static_assert(sizeof(__CHAR16_TYPE__) == 2 && (__CHAR16_TYPE__)-1 > 0, "__CHAR16_TYPE__");
_Static_assert(_Generic(__FLT_NORM_MAX__, float: 1, default: 0) && _Generic(__DBL_NORM_MAX__, double: 1, default: 0), "NORM_MAX types");
_Static_assert(__FLT_NORM_MAX__ == __FLT_MAX__ && __DBL_NORM_MAX__ == __DBL_MAX__, "NORM_MAX values");
const char* const pd_ldbl_spellings[] = {
    pd_str(__FLT_MAX__),
    pd_str(__FLT_NORM_MAX__),
    pd_str(__FLT_MIN__),
    pd_str(__FLT_EPSILON__),
    pd_str(__FLT_DENORM_MIN__),
    pd_str(__DBL_MAX__),
    pd_str(__DBL_NORM_MAX__),
    pd_str(__DBL_MIN__),
    pd_str(__DBL_EPSILON__),
    pd_str(__DBL_DENORM_MIN__),
    pd_str(__CHAR16_TYPE__),
    pd_str(__LONG_MAX__),
    pd_str(__LONG_LONG_MAX__),
    pd_str(__INT64_MAX__),
    pd_str(__UINT64_MAX__),
    pd_str(__UINT32_MAX__),
    pd_str(__INT64_C(5)),
    pd_str(__LDBL_MAX__),
    pd_str(__LDBL_NORM_MAX__),
    pd_str(__LDBL_MIN__),
    pd_str(__LDBL_EPSILON__),
    pd_str(__LDBL_DENORM_MIN__),
    pd_str(LDBL_MAX),
#if defined(LDBL_NORM_MAX)
    pd_str(LDBL_NORM_MAX),
#endif
    pd_str(LDBL_MIN),
    pd_str(LDBL_EPSILON),
    pd_str(LDBL_TRUE_MIN),
    pd_str(__LDBL_DECIMAL_DIG__),
    pd_str(__DECIMAL_DIG__),
    pd_str(LDBL_DECIMAL_DIG),
};
const unsigned pd_ldbl_spelling_count = sizeof(pd_ldbl_spellings) / sizeof(pd_ldbl_spellings[0]);

unsigned long pd_char32_size(void) { return sizeof(__CHAR32_TYPE__); }
int pd_char32_is_unsigned_int(void)
{
    return _Generic((__CHAR32_TYPE__)0, unsigned int: 1, default: 0);
}
double pd_point_one_plus_point_two(void) { return 0.1 + 0.2; }
int pd_ldbl_type(void)
{
    int result = _Generic(__LDBL_MAX__, long double: 1, default: 0) +
                 _Generic(__LDBL_NORM_MAX__, long double: 1, default: 0) +
                 _Generic(__LDBL_MIN__, long double: 1, default: 0) +
                 _Generic(__LDBL_EPSILON__, long double: 1, default: 0) +
                 _Generic(__LDBL_DENORM_MIN__, long double: 1, default: 0) +
                 _Generic(LDBL_MAX, long double: 1, default: 0) +
                 _Generic(LDBL_MIN, long double: 1, default: 0) +
                 _Generic(LDBL_EPSILON, long double: 1, default: 0) +
                 _Generic(LDBL_TRUE_MIN, long double: 1, default: 0);
#if defined(LDBL_NORM_MAX)
    result += _Generic(LDBL_NORM_MAX, long double: 1, default: 0);
#endif
    return result;
}
const char* pd_target(void)
{
#if defined(__SSE2__) && defined(__SSE__) && defined(__MMX__)
    return "sse2";
#else
    return "no sse2";
#endif
}
