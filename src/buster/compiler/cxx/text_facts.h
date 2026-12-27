// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// What clang 23.1 answers in its C++ dialects, for buster-cxx to answer the same (#6135): the macros it predefines
// and its answers to __has_attribute, __has_builtin and the like. Generated from clang 23.1.8's output, by scripts that
// docs/commands/cxx.md points to. src/tests/compiler/cxx/check.c compares every row with the clang it is given (--facts).
//
// A row holds in the dialects of its mask: bit 0 is c++11, bit 1 gnu++11, then two bits each for 14, 17, 20, 23, 26.
#pragma once

#include <buster/base.h>

// Predefined in every dialect. __VERSION__, __clang_version__ and __clang_patchlevel__ are the pinned clang's.
static const char cxx_predefines[] =
    "#define _GNU_SOURCE 1\n"
    "#define _LP64 1\n"
    "#define __ATOMIC_ACQUIRE 2\n"
    "#define __ATOMIC_ACQ_REL 4\n"
    "#define __ATOMIC_CONSUME 1\n"
    "#define __ATOMIC_RELAXED 0\n"
    "#define __ATOMIC_RELEASE 3\n"
    "#define __ATOMIC_SEQ_CST 5\n"
    "#define __BIGGEST_ALIGNMENT__ 16\n"
    "#define __BITINT_MAXWIDTH__ 8388608\n"
    "#define __BOOL_WIDTH__ 1\n"
    "#define __BYTE_ORDER__ __ORDER_LITTLE_ENDIAN__\n"
    "#define __CHAR16_TYPE__ unsigned short\n"
    "#define __CHAR32_TYPE__ unsigned int\n"
    "#define __CHAR_BIT__ 8\n"
    "#define __CLANG_ATOMIC_BOOL_LOCK_FREE 2\n"
    "#define __CLANG_ATOMIC_CHAR16_T_LOCK_FREE 2\n"
    "#define __CLANG_ATOMIC_CHAR32_T_LOCK_FREE 2\n"
    "#define __CLANG_ATOMIC_CHAR_LOCK_FREE 2\n"
    "#define __CLANG_ATOMIC_INT_LOCK_FREE 2\n"
    "#define __CLANG_ATOMIC_LLONG_LOCK_FREE 2\n"
    "#define __CLANG_ATOMIC_LONG_LOCK_FREE 2\n"
    "#define __CLANG_ATOMIC_POINTER_LOCK_FREE 2\n"
    "#define __CLANG_ATOMIC_SHORT_LOCK_FREE 2\n"
    "#define __CLANG_ATOMIC_WCHAR_T_LOCK_FREE 2\n"
    "#define __CONSTANT_CFSTRINGS__ 1\n"
    "#define __DBL_DECIMAL_DIG__ 17\n"
    "#define __DBL_DENORM_MIN__ 4.9406564584124654e-324\n"
    "#define __DBL_DIG__ 15\n"
    "#define __DBL_EPSILON__ 2.2204460492503131e-16\n"
    "#define __DBL_HAS_DENORM__ 1\n"
    "#define __DBL_HAS_INFINITY__ 1\n"
    "#define __DBL_HAS_QUIET_NAN__ 1\n"
    "#define __DBL_MANT_DIG__ 53\n"
    "#define __DBL_MAX_10_EXP__ 308\n"
    "#define __DBL_MAX_EXP__ 1024\n"
    "#define __DBL_MAX__ 1.7976931348623157e+308\n"
    "#define __DBL_MIN_10_EXP__ (-307)\n"
    "#define __DBL_MIN_EXP__ (-1021)\n"
    "#define __DBL_MIN__ 2.2250738585072014e-308\n"
    "#define __DBL_NORM_MAX__ 1.7976931348623157e+308\n"
    "#define __DECIMAL_DIG__ __LDBL_DECIMAL_DIG__\n"
    "#define __DEPRECATED 1\n"
    "#define __ELF__ 1\n"
    "#define __EXCEPTIONS 1\n"
    "#define __FINITE_MATH_ONLY__ 0\n"
    "#define __FLOAT128__ 1\n"
    "#define __FLT16_DECIMAL_DIG__ 5\n"
    "#define __FLT16_DENORM_MIN__ 5.9604644775390625e-8F16\n"
    "#define __FLT16_DIG__ 3\n"
    "#define __FLT16_EPSILON__ 9.765625e-4F16\n"
    "#define __FLT16_HAS_DENORM__ 1\n"
    "#define __FLT16_HAS_INFINITY__ 1\n"
    "#define __FLT16_HAS_QUIET_NAN__ 1\n"
    "#define __FLT16_MANT_DIG__ 11\n"
    "#define __FLT16_MAX_10_EXP__ 4\n"
    "#define __FLT16_MAX_EXP__ 16\n"
    "#define __FLT16_MAX__ 6.5504e+4F16\n"
    "#define __FLT16_MIN_10_EXP__ (-4)\n"
    "#define __FLT16_MIN_EXP__ (-13)\n"
    "#define __FLT16_MIN__ 6.103515625e-5F16\n"
    "#define __FLT16_NORM_MAX__ 6.5504e+4F16\n"
    "#define __FLT_DECIMAL_DIG__ 9\n"
    "#define __FLT_DENORM_MIN__ 1.40129846e-45F\n"
    "#define __FLT_DIG__ 6\n"
    "#define __FLT_EPSILON__ 1.19209290e-7F\n"
    "#define __FLT_EVAL_METHOD__ 0\n"
    "#define __FLT_HAS_DENORM__ 1\n"
    "#define __FLT_HAS_INFINITY__ 1\n"
    "#define __FLT_HAS_QUIET_NAN__ 1\n"
    "#define __FLT_MANT_DIG__ 24\n"
    "#define __FLT_MAX_10_EXP__ 38\n"
    "#define __FLT_MAX_EXP__ 128\n"
    "#define __FLT_MAX__ 3.40282347e+38F\n"
    "#define __FLT_MIN_10_EXP__ (-37)\n"
    "#define __FLT_MIN_EXP__ (-125)\n"
    "#define __FLT_MIN__ 1.17549435e-38F\n"
    "#define __FLT_NORM_MAX__ 3.40282347e+38F\n"
    "#define __FLT_RADIX__ 2\n"
    "#define __FPCLASS_NEGINF 0x0004\n"
    "#define __FPCLASS_NEGNORMAL 0x0008\n"
    "#define __FPCLASS_NEGSUBNORMAL 0x0010\n"
    "#define __FPCLASS_NEGZERO 0x0020\n"
    "#define __FPCLASS_POSINF 0x0200\n"
    "#define __FPCLASS_POSNORMAL 0x0100\n"
    "#define __FPCLASS_POSSUBNORMAL 0x0080\n"
    "#define __FPCLASS_POSZERO 0x0040\n"
    "#define __FPCLASS_QNAN 0x0002\n"
    "#define __FPCLASS_SNAN 0x0001\n"
    "#define __FXSR__ 1\n"
    "#define __GCC_ASM_FLAG_OUTPUTS__ 1\n"
    "#define __GCC_ATOMIC_BOOL_LOCK_FREE 2\n"
    "#define __GCC_ATOMIC_CHAR16_T_LOCK_FREE 2\n"
    "#define __GCC_ATOMIC_CHAR32_T_LOCK_FREE 2\n"
    "#define __GCC_ATOMIC_CHAR_LOCK_FREE 2\n"
    "#define __GCC_ATOMIC_INT_LOCK_FREE 2\n"
    "#define __GCC_ATOMIC_LLONG_LOCK_FREE 2\n"
    "#define __GCC_ATOMIC_LONG_LOCK_FREE 2\n"
    "#define __GCC_ATOMIC_POINTER_LOCK_FREE 2\n"
    "#define __GCC_ATOMIC_SHORT_LOCK_FREE 2\n"
    "#define __GCC_ATOMIC_TEST_AND_SET_TRUEVAL 1\n"
    "#define __GCC_ATOMIC_WCHAR_T_LOCK_FREE 2\n"
    "#define __GCC_CONSTRUCTIVE_SIZE 64\n"
    "#define __GCC_DESTRUCTIVE_SIZE 64\n"
    "#define __GCC_HAVE_DWARF2_CFI_ASM 1\n"
    "#define __GCC_HAVE_SYNC_COMPARE_AND_SWAP_1 1\n"
    "#define __GCC_HAVE_SYNC_COMPARE_AND_SWAP_2 1\n"
    "#define __GCC_HAVE_SYNC_COMPARE_AND_SWAP_4 1\n"
    "#define __GCC_HAVE_SYNC_COMPARE_AND_SWAP_8 1\n"
    "#define __GNUC_GNU_INLINE__ 1\n"
    "#define __GNUC_MINOR__ 2\n"
    "#define __GNUC_PATCHLEVEL__ 1\n"
    "#define __GNUC__ 4\n"
    "#define __GNUG__ 4\n"
    "#define __GXX_ABI_VERSION 1002\n"
    "#define __GXX_EXPERIMENTAL_CXX0X__ 1\n"
    "#define __GXX_RTTI 1\n"
    "#define __GXX_WEAK__ 1\n"
    "#define __INT16_C(c) c\n"
    "#define __INT16_C_SUFFIX__ \n"
    "#define __INT16_FMTd__ \"hd\"\n"
    "#define __INT16_FMTi__ \"hi\"\n"
    "#define __INT16_MAX__ 32767\n"
    "#define __INT16_TYPE__ short\n"
    "#define __INT32_C(c) c\n"
    "#define __INT32_C_SUFFIX__ \n"
    "#define __INT32_FMTd__ \"d\"\n"
    "#define __INT32_FMTi__ \"i\"\n"
    "#define __INT32_MAX__ 2147483647\n"
    "#define __INT32_TYPE__ int\n"
    "#define __INT64_C(c) c##L\n"
    "#define __INT64_C_SUFFIX__ L\n"
    "#define __INT64_FMTd__ \"ld\"\n"
    "#define __INT64_FMTi__ \"li\"\n"
    "#define __INT64_MAX__ 9223372036854775807L\n"
    "#define __INT64_TYPE__ long int\n"
    "#define __INT8_C(c) c\n"
    "#define __INT8_C_SUFFIX__ \n"
    "#define __INT8_FMTd__ \"hhd\"\n"
    "#define __INT8_FMTi__ \"hhi\"\n"
    "#define __INT8_MAX__ 127\n"
    "#define __INT8_TYPE__ signed char\n"
    "#define __INTMAX_C(c) c##L\n"
    "#define __INTMAX_C_SUFFIX__ L\n"
    "#define __INTMAX_FMTd__ \"ld\"\n"
    "#define __INTMAX_FMTi__ \"li\"\n"
    "#define __INTMAX_MAX__ 9223372036854775807L\n"
    "#define __INTMAX_TYPE__ long int\n"
    "#define __INTMAX_WIDTH__ 64\n"
    "#define __INTPTR_FMTd__ \"ld\"\n"
    "#define __INTPTR_FMTi__ \"li\"\n"
    "#define __INTPTR_MAX__ 9223372036854775807L\n"
    "#define __INTPTR_TYPE__ long int\n"
    "#define __INTPTR_WIDTH__ 64\n"
    "#define __INT_FAST16_FMTd__ \"hd\"\n"
    "#define __INT_FAST16_FMTi__ \"hi\"\n"
    "#define __INT_FAST16_MAX__ 32767\n"
    "#define __INT_FAST16_TYPE__ short\n"
    "#define __INT_FAST16_WIDTH__ 16\n"
    "#define __INT_FAST32_FMTd__ \"d\"\n"
    "#define __INT_FAST32_FMTi__ \"i\"\n"
    "#define __INT_FAST32_MAX__ 2147483647\n"
    "#define __INT_FAST32_TYPE__ int\n"
    "#define __INT_FAST32_WIDTH__ 32\n"
    "#define __INT_FAST64_FMTd__ \"ld\"\n"
    "#define __INT_FAST64_FMTi__ \"li\"\n"
    "#define __INT_FAST64_MAX__ 9223372036854775807L\n"
    "#define __INT_FAST64_TYPE__ long int\n"
    "#define __INT_FAST64_WIDTH__ 64\n"
    "#define __INT_FAST8_FMTd__ \"hhd\"\n"
    "#define __INT_FAST8_FMTi__ \"hhi\"\n"
    "#define __INT_FAST8_MAX__ 127\n"
    "#define __INT_FAST8_TYPE__ signed char\n"
    "#define __INT_FAST8_WIDTH__ 8\n"
    "#define __INT_LEAST16_FMTd__ \"hd\"\n"
    "#define __INT_LEAST16_FMTi__ \"hi\"\n"
    "#define __INT_LEAST16_MAX__ 32767\n"
    "#define __INT_LEAST16_TYPE__ short\n"
    "#define __INT_LEAST16_WIDTH__ 16\n"
    "#define __INT_LEAST32_FMTd__ \"d\"\n"
    "#define __INT_LEAST32_FMTi__ \"i\"\n"
    "#define __INT_LEAST32_MAX__ 2147483647\n"
    "#define __INT_LEAST32_TYPE__ int\n"
    "#define __INT_LEAST32_WIDTH__ 32\n"
    "#define __INT_LEAST64_FMTd__ \"ld\"\n"
    "#define __INT_LEAST64_FMTi__ \"li\"\n"
    "#define __INT_LEAST64_MAX__ 9223372036854775807L\n"
    "#define __INT_LEAST64_TYPE__ long int\n"
    "#define __INT_LEAST64_WIDTH__ 64\n"
    "#define __INT_LEAST8_FMTd__ \"hhd\"\n"
    "#define __INT_LEAST8_FMTi__ \"hhi\"\n"
    "#define __INT_LEAST8_MAX__ 127\n"
    "#define __INT_LEAST8_TYPE__ signed char\n"
    "#define __INT_LEAST8_WIDTH__ 8\n"
    "#define __INT_MAX__ 2147483647\n"
    "#define __INT_WIDTH__ 32\n"
    "#define __LDBL_DECIMAL_DIG__ 21\n"
    "#define __LDBL_DENORM_MIN__ 3.64519953188247460253e-4951L\n"
    "#define __LDBL_DIG__ 18\n"
    "#define __LDBL_EPSILON__ 1.08420217248550443401e-19L\n"
    "#define __LDBL_HAS_DENORM__ 1\n"
    "#define __LDBL_HAS_INFINITY__ 1\n"
    "#define __LDBL_HAS_QUIET_NAN__ 1\n"
    "#define __LDBL_MANT_DIG__ 64\n"
    "#define __LDBL_MAX_10_EXP__ 4932\n"
    "#define __LDBL_MAX_EXP__ 16384\n"
    "#define __LDBL_MAX__ 1.18973149535723176502e+4932L\n"
    "#define __LDBL_MIN_10_EXP__ (-4931)\n"
    "#define __LDBL_MIN_EXP__ (-16381)\n"
    "#define __LDBL_MIN__ 3.36210314311209350626e-4932L\n"
    "#define __LDBL_NORM_MAX__ 1.18973149535723176502e+4932L\n"
    "#define __LITTLE_ENDIAN__ 1\n"
    "#define __LLONG_WIDTH__ 64\n"
    "#define __LONG_LONG_MAX__ 9223372036854775807LL\n"
    "#define __LONG_MAX__ 9223372036854775807L\n"
    "#define __LONG_WIDTH__ 64\n"
    "#define __LP64__ 1\n"
    "#define __MEMORY_SCOPE_CLUSTR 5\n"
    "#define __MEMORY_SCOPE_DEVICE 1\n"
    "#define __MEMORY_SCOPE_SINGLE 4\n"
    "#define __MEMORY_SCOPE_SYSTEM 0\n"
    "#define __MEMORY_SCOPE_WRKGRP 2\n"
    "#define __MEMORY_SCOPE_WVFRNT 3\n"
    "#define __MMX__ 1\n"
    "#define __NO_INLINE__ 1\n"
    "#define __NO_MATH_INLINES 1\n"
    "#define __OBJC_BOOL_IS_BOOL 0\n"
    "#define __OPENCL_MEMORY_SCOPE_ALL_SVM_DEVICES 3\n"
    "#define __OPENCL_MEMORY_SCOPE_DEVICE 2\n"
    "#define __OPENCL_MEMORY_SCOPE_SUB_GROUP 4\n"
    "#define __OPENCL_MEMORY_SCOPE_WORK_GROUP 1\n"
    "#define __OPENCL_MEMORY_SCOPE_WORK_ITEM 0\n"
    "#define __ORDER_BIG_ENDIAN__ 4321\n"
    "#define __ORDER_LITTLE_ENDIAN__ 1234\n"
    "#define __ORDER_PDP_ENDIAN__ 3412\n"
    "#define __PIC__ 2\n"
    "#define __PIE__ 2\n"
    "#define __POINTER_WIDTH__ 64\n"
    "#define __PRAGMA_REDEFINE_EXTNAME 1\n"
    "#define __PTRDIFF_FMTd__ \"ld\"\n"
    "#define __PTRDIFF_FMTi__ \"li\"\n"
    "#define __PTRDIFF_MAX__ 9223372036854775807L\n"
    "#define __PTRDIFF_TYPE__ long int\n"
    "#define __PTRDIFF_WIDTH__ 64\n"
    "#define __REGISTER_PREFIX__ \n"
    "#define __SCHAR_MAX__ 127\n"
    "#define __SEG_FS 1\n"
    "#define __SEG_GS 1\n"
    "#define __SHRT_MAX__ 32767\n"
    "#define __SHRT_WIDTH__ 16\n"
    "#define __SIG_ATOMIC_MAX__ 2147483647\n"
    "#define __SIG_ATOMIC_MIN__ (-__SIG_ATOMIC_MAX__ - 1)\n"
    "#define __SIG_ATOMIC_TYPE__ int\n"
    "#define __SIG_ATOMIC_WIDTH__ 32\n"
    "#define __SIZEOF_DOUBLE__ 8\n"
    "#define __SIZEOF_FLOAT128__ 16\n"
    "#define __SIZEOF_FLOAT__ 4\n"
    "#define __SIZEOF_INT128__ 16\n"
    "#define __SIZEOF_INT__ 4\n"
    "#define __SIZEOF_LONG_DOUBLE__ 16\n"
    "#define __SIZEOF_LONG_LONG__ 8\n"
    "#define __SIZEOF_LONG__ 8\n"
    "#define __SIZEOF_POINTER__ 8\n"
    "#define __SIZEOF_PTRDIFF_T__ 8\n"
    "#define __SIZEOF_SHORT__ 2\n"
    "#define __SIZEOF_SIZE_T__ 8\n"
    "#define __SIZEOF_WCHAR_T__ 4\n"
    "#define __SIZEOF_WINT_T__ 4\n"
    "#define __SIZE_FMTX__ \"lX\"\n"
    "#define __SIZE_FMTo__ \"lo\"\n"
    "#define __SIZE_FMTu__ \"lu\"\n"
    "#define __SIZE_FMTx__ \"lx\"\n"
    "#define __SIZE_MAX__ 18446744073709551615UL\n"
    "#define __SIZE_TYPE__ long unsigned int\n"
    "#define __SIZE_WIDTH__ 64\n"
    "#define __SSE2_MATH__ 1\n"
    "#define __SSE2__ 1\n"
    "#define __SSE_MATH__ 1\n"
    "#define __SSE__ 1\n"
    "#define __STDCPP_DEFAULT_NEW_ALIGNMENT__ 16UL\n"
    "#define __STDCPP_THREADS__ 1\n"
    "#define __STDC_EMBED_EMPTY__ 2\n"
    "#define __STDC_EMBED_FOUND__ 1\n"
    "#define __STDC_EMBED_NOT_FOUND__ 0\n"
    "#define __STDC_HOSTED__ 1\n"
    "#define __STDC_UTF_16__ 1\n"
    "#define __STDC_UTF_32__ 1\n"
    "#define __STDC__ 1\n"
    "#define __UINT16_C(c) c\n"
    "#define __UINT16_C_SUFFIX__ \n"
    "#define __UINT16_FMTX__ \"hX\"\n"
    "#define __UINT16_FMTo__ \"ho\"\n"
    "#define __UINT16_FMTu__ \"hu\"\n"
    "#define __UINT16_FMTx__ \"hx\"\n"
    "#define __UINT16_MAX__ 65535\n"
    "#define __UINT16_TYPE__ unsigned short\n"
    "#define __UINT32_C(c) c##U\n"
    "#define __UINT32_C_SUFFIX__ U\n"
    "#define __UINT32_FMTX__ \"X\"\n"
    "#define __UINT32_FMTo__ \"o\"\n"
    "#define __UINT32_FMTu__ \"u\"\n"
    "#define __UINT32_FMTx__ \"x\"\n"
    "#define __UINT32_MAX__ 4294967295U\n"
    "#define __UINT32_TYPE__ unsigned int\n"
    "#define __UINT64_C(c) c##UL\n"
    "#define __UINT64_C_SUFFIX__ UL\n"
    "#define __UINT64_FMTX__ \"lX\"\n"
    "#define __UINT64_FMTo__ \"lo\"\n"
    "#define __UINT64_FMTu__ \"lu\"\n"
    "#define __UINT64_FMTx__ \"lx\"\n"
    "#define __UINT64_MAX__ 18446744073709551615UL\n"
    "#define __UINT64_TYPE__ long unsigned int\n"
    "#define __UINT8_C(c) c\n"
    "#define __UINT8_C_SUFFIX__ \n"
    "#define __UINT8_FMTX__ \"hhX\"\n"
    "#define __UINT8_FMTo__ \"hho\"\n"
    "#define __UINT8_FMTu__ \"hhu\"\n"
    "#define __UINT8_FMTx__ \"hhx\"\n"
    "#define __UINT8_MAX__ 255\n"
    "#define __UINT8_TYPE__ unsigned char\n"
    "#define __UINTMAX_C(c) c##UL\n"
    "#define __UINTMAX_C_SUFFIX__ UL\n"
    "#define __UINTMAX_FMTX__ \"lX\"\n"
    "#define __UINTMAX_FMTo__ \"lo\"\n"
    "#define __UINTMAX_FMTu__ \"lu\"\n"
    "#define __UINTMAX_FMTx__ \"lx\"\n"
    "#define __UINTMAX_MAX__ 18446744073709551615UL\n"
    "#define __UINTMAX_TYPE__ long unsigned int\n"
    "#define __UINTMAX_WIDTH__ 64\n"
    "#define __UINTPTR_FMTX__ \"lX\"\n"
    "#define __UINTPTR_FMTo__ \"lo\"\n"
    "#define __UINTPTR_FMTu__ \"lu\"\n"
    "#define __UINTPTR_FMTx__ \"lx\"\n"
    "#define __UINTPTR_MAX__ 18446744073709551615UL\n"
    "#define __UINTPTR_TYPE__ long unsigned int\n"
    "#define __UINTPTR_WIDTH__ 64\n"
    "#define __UINT_FAST16_FMTX__ \"hX\"\n"
    "#define __UINT_FAST16_FMTo__ \"ho\"\n"
    "#define __UINT_FAST16_FMTu__ \"hu\"\n"
    "#define __UINT_FAST16_FMTx__ \"hx\"\n"
    "#define __UINT_FAST16_MAX__ 65535\n"
    "#define __UINT_FAST16_TYPE__ unsigned short\n"
    "#define __UINT_FAST32_FMTX__ \"X\"\n"
    "#define __UINT_FAST32_FMTo__ \"o\"\n"
    "#define __UINT_FAST32_FMTu__ \"u\"\n"
    "#define __UINT_FAST32_FMTx__ \"x\"\n"
    "#define __UINT_FAST32_MAX__ 4294967295U\n"
    "#define __UINT_FAST32_TYPE__ unsigned int\n"
    "#define __UINT_FAST64_FMTX__ \"lX\"\n"
    "#define __UINT_FAST64_FMTo__ \"lo\"\n"
    "#define __UINT_FAST64_FMTu__ \"lu\"\n"
    "#define __UINT_FAST64_FMTx__ \"lx\"\n"
    "#define __UINT_FAST64_MAX__ 18446744073709551615UL\n"
    "#define __UINT_FAST64_TYPE__ long unsigned int\n"
    "#define __UINT_FAST8_FMTX__ \"hhX\"\n"
    "#define __UINT_FAST8_FMTo__ \"hho\"\n"
    "#define __UINT_FAST8_FMTu__ \"hhu\"\n"
    "#define __UINT_FAST8_FMTx__ \"hhx\"\n"
    "#define __UINT_FAST8_MAX__ 255\n"
    "#define __UINT_FAST8_TYPE__ unsigned char\n"
    "#define __UINT_LEAST16_FMTX__ \"hX\"\n"
    "#define __UINT_LEAST16_FMTo__ \"ho\"\n"
    "#define __UINT_LEAST16_FMTu__ \"hu\"\n"
    "#define __UINT_LEAST16_FMTx__ \"hx\"\n"
    "#define __UINT_LEAST16_MAX__ 65535\n"
    "#define __UINT_LEAST16_TYPE__ unsigned short\n"
    "#define __UINT_LEAST32_FMTX__ \"X\"\n"
    "#define __UINT_LEAST32_FMTo__ \"o\"\n"
    "#define __UINT_LEAST32_FMTu__ \"u\"\n"
    "#define __UINT_LEAST32_FMTx__ \"x\"\n"
    "#define __UINT_LEAST32_MAX__ 4294967295U\n"
    "#define __UINT_LEAST32_TYPE__ unsigned int\n"
    "#define __UINT_LEAST64_FMTX__ \"lX\"\n"
    "#define __UINT_LEAST64_FMTo__ \"lo\"\n"
    "#define __UINT_LEAST64_FMTu__ \"lu\"\n"
    "#define __UINT_LEAST64_FMTx__ \"lx\"\n"
    "#define __UINT_LEAST64_MAX__ 18446744073709551615UL\n"
    "#define __UINT_LEAST64_TYPE__ long unsigned int\n"
    "#define __UINT_LEAST8_FMTX__ \"hhX\"\n"
    "#define __UINT_LEAST8_FMTo__ \"hho\"\n"
    "#define __UINT_LEAST8_FMTu__ \"hhu\"\n"
    "#define __UINT_LEAST8_FMTx__ \"hhx\"\n"
    "#define __UINT_LEAST8_MAX__ 255\n"
    "#define __UINT_LEAST8_TYPE__ unsigned char\n"
    "#define __USER_LABEL_PREFIX__ \n"
    "#define __VERSION__ \"Clang 23.1.4\"\n"
    "#define __WCHAR_MAX__ 2147483647\n"
    "#define __WCHAR_MIN__ (-__WCHAR_MAX__ - 1)\n"
    "#define __WCHAR_TYPE__ int\n"
    "#define __WCHAR_WIDTH__ 32\n"
    "#define __WINT_MAX__ 4294967295U\n"
    "#define __WINT_MIN__ 0U\n"
    "#define __WINT_TYPE__ unsigned int\n"
    "#define __WINT_UNSIGNED__ 1\n"
    "#define __WINT_WIDTH__ 32\n"
    "#define __amd64 1\n"
    "#define __amd64__ 1\n"
    "#define __clang__ 1\n"
    "#define __clang_literal_encoding__ \"UTF-8\"\n"
    "#define __clang_major__ 23\n"
    "#define __clang_minor__ 1\n"
    "#define __clang_patchlevel__ 4\n"
    "#define __clang_version__ \"23.1.4 \"\n"
    "#define __clang_wide_literal_encoding__ \"UTF-32\"\n"
    "#define __code_model_small__ 1\n"
    "#define __cpp_alias_templates 200704L\n"
    "#define __cpp_attributes 200809L\n"
    "#define __cpp_constexpr_in_decltype 201711L\n"
    "#define __cpp_decltype 200707L\n"
    "#define __cpp_delegating_constructors 200604L\n"
    "#define __cpp_deleted_function 202403L\n"
    "#define __cpp_exceptions 199711L\n"
    "#define __cpp_impl_destroying_delete 201806L\n"
    "#define __cpp_inheriting_constructors 201511L\n"
    "#define __cpp_initializer_lists 200806L\n"
    "#define __cpp_lambdas 200907L\n"
    "#define __cpp_named_character_escapes 202606L\n"
    "#define __cpp_nsdmi 200809L\n"
    "#define __cpp_pack_indexing 202311L\n"
    "#define __cpp_placeholder_variables 202306L\n"
    "#define __cpp_raw_strings 200710L\n"
    "#define __cpp_ref_qualifiers 200710L\n"
    "#define __cpp_rtti 199711L\n"
    "#define __cpp_rvalue_references 200610L\n"
    "#define __cpp_static_assert 202306L\n"
    "#define __cpp_static_call_operator 202207L\n"
    "#define __cpp_template_template_args 201611L\n"
    "#define __cpp_threadsafe_static_init 200806L\n"
    "#define __cpp_trivial_relocatability 202502L\n"
    "#define __cpp_unicode_characters 200704L\n"
    "#define __cpp_unicode_literals 200710L\n"
    "#define __cpp_user_defined_literals 200809L\n"
    "#define __cpp_variadic_friend 202403L\n"
    "#define __cpp_variadic_templates 200704L\n"
    "#define __gnu_linux__ 1\n"
    "#define __k8 1\n"
    "#define __k8__ 1\n"
    "#define __linux 1\n"
    "#define __linux__ 1\n"
    "#define __llvm__ 1\n"
    "#define __pic__ 2\n"
    "#define __pie__ 2\n"
    "#define __private_extern__ extern\n"
    "#define __seg_fs __attribute__((address_space(257)))\n"
    "#define __seg_gs __attribute__((address_space(256)))\n"
    "#define __tune_k8__ 1\n"
    "#define __unix 1\n"
    "#define __unix__ 1\n"
    "#define __x86_64 1\n"
    "#define __x86_64__ 1\n";

typedef struct CxxPredefine CxxPredefine;
struct CxxPredefine
{
    uint16_t dialects;
    const char* line;
};

static const CxxPredefine cxx_dialect_predefines[] = {
    { 0xfc0u, "#define __CLANG_ATOMIC_CHAR8_T_LOCK_FREE 2\n" },
    { 0xfc0u, "#define __GCC_ATOMIC_CHAR8_T_LOCK_FREE 2\n" },
    { 0xaaau, "#define __GLIBCXX_BITSIZE_INT_N_0 128\n" },
    { 0xaaau, "#define __GLIBCXX_TYPE_INT_N_0 __int128\n" },
    { 0x555u, "#define __STRICT_ANSI__ 1\n" },
    { 0x003u, "#define __cplusplus 201103L\n" },
    { 0x00cu, "#define __cplusplus 201402L\n" },
    { 0x030u, "#define __cplusplus 201703L\n" },
    { 0x0c0u, "#define __cplusplus 202002L\n" },
    { 0x300u, "#define __cplusplus 202302L\n" },
    { 0xc00u, "#define __cplusplus 202400L\n" },
    { 0xff0u, "#define __cpp_aggregate_bases 201603L\n" },
    { 0xffcu, "#define __cpp_aggregate_nsdmi 201304L\n" },
    { 0xfc0u, "#define __cpp_aggregate_paren_init 201902L\n" },
    { 0xff0u, "#define __cpp_aligned_new 201606L\n" },
    { 0xf00u, "#define __cpp_auto_cast 202110L\n" },
    { 0xffcu, "#define __cpp_binary_literals 201304L\n" },
    { 0xff0u, "#define __cpp_capture_star_this 201603L\n" },
    { 0xfc0u, "#define __cpp_char8_t 202207L\n" },
    { 0xfc0u, "#define __cpp_concepts 202002\n" },
    { 0xfc0u, "#define __cpp_conditional_explicit 201806L\n" },
    { 0xfc0u, "#define __cpp_consteval 202211L\n" },
    { 0x003u, "#define __cpp_constexpr 200704\n" },
    { 0x00cu, "#define __cpp_constexpr 201304L\n" },
    { 0x030u, "#define __cpp_constexpr 201603L\n" },
    { 0x0c0u, "#define __cpp_constexpr 202002L\n" },
    { 0x300u, "#define __cpp_constexpr 202211L\n" },
    { 0xc00u, "#define __cpp_constexpr 202406L\n" },
    { 0xfc0u, "#define __cpp_constexpr_dynamic_alloc 201907L\n" },
    { 0xfc0u, "#define __cpp_constinit 201907L\n" },
    { 0xffcu, "#define __cpp_decltype_auto 201304L\n" },
    { 0xff0u, "#define __cpp_deduction_guides 201703L\n" },
    { 0xfc0u, "#define __cpp_designated_initializers 201707L\n" },
    { 0xffcu, "#define __cpp_digit_separators 201309L\n" },
    { 0xff0u, "#define __cpp_enumerator_attributes 201411L\n" },
    { 0xf00u, "#define __cpp_explicit_this_parameter 202110L\n" },
    { 0xff0u, "#define __cpp_fold_expressions 201603L\n" },
    { 0x03cu, "#define __cpp_generic_lambdas 201304L\n" },
    { 0xfc0u, "#define __cpp_generic_lambdas 201707L\n" },
    { 0xff0u, "#define __cpp_guaranteed_copy_elision 201606L\n" },
    { 0xff0u, "#define __cpp_hex_float 201603L\n" },
    { 0xf00u, "#define __cpp_if_consteval 202106L\n" },
    { 0xff0u, "#define __cpp_if_constexpr 201606L\n" },
    { 0xfc0u, "#define __cpp_impl_coroutine 201902L\n" },
    { 0xfc0u, "#define __cpp_impl_three_way_comparison 201907L\n" },
    { 0xf00u, "#define __cpp_implicit_move 202207L\n" },
    { 0x03cu, "#define __cpp_init_captures 201304L\n" },
    { 0xfc0u, "#define __cpp_init_captures 201803L\n" },
    { 0xff0u, "#define __cpp_inline_variables 201606L\n" },
    { 0xfc0u, "#define __cpp_modules 1\n" },
    { 0xf00u, "#define __cpp_multidimensional_subscript 202211L\n" },
    { 0xff0u, "#define __cpp_namespace_attributes 201411L\n" },
    { 0xff0u, "#define __cpp_nested_namespace_definitions 201411L\n" },
    { 0xff0u, "#define __cpp_noexcept_function_type 201510L\n" },
    { 0xff0u, "#define __cpp_nontype_template_args 201411L\n" },
    { 0xff0u, "#define __cpp_nontype_template_parameter_auto 201606L\n" },
    { 0x00fu, "#define __cpp_range_based_for 200907\n" },
    { 0x0f0u, "#define __cpp_range_based_for 201603L\n" },
    { 0xf00u, "#define __cpp_range_based_for 202211L\n" },
    { 0xffcu, "#define __cpp_return_type_deduction 201304L\n" },
    { 0xf00u, "#define __cpp_size_t_suffix 202011L\n" },
    { 0xffcu, "#define __cpp_sized_deallocation 201309L\n" },
    { 0xff0u, "#define __cpp_structured_bindings 202411L\n" },
    { 0xff0u, "#define __cpp_template_auto 201606L\n" },
    { 0xfc0u, "#define __cpp_using_enum 201907L\n" },
    { 0xffcu, "#define __cpp_variable_templates 201304L\n" },
    { 0xff0u, "#define __cpp_variadic_using 201611L\n" },
    { 0xaaau, "#define linux 1\n" },
    { 0xaaau, "#define unix 1\n" },
};

// The answers that are not 0, by the query's letter (cxx_queries in compiler/cxx/text_macros.c) and its name, without the
// `__` around the name's parts except for a builtin's. __has_builtin has the keywords and every name in an #if of libstdc++
// 13 to 15, libc++ 18, LLVM and clang 23, Boost, Eigen, Abseil, range-v3 and a few smaller libraries: a yes is a promise
// to compile it. In strcmp's order.
typedef struct CxxAnswer CxxAnswer;
struct CxxAnswer
{
    const char* query;
    uint32_t value;
    uint16_t dialects;
};

static const CxxAnswer cxx_answers[] = {
    { "aNSObject", 1u, 0xfffu },
    { "a__const", 1u, 0xfffu },
    { "aaarch64_sve_pcs", 1u, 0xfffu },
    { "aaarch64_vector_pcs", 1u, 0xfffu },
    { "aabi_tag", 1u, 0xfffu },
    { "aacquire_capability", 1u, 0xfffu },
    { "aacquire_handle", 1u, 0xfffu },
    { "aacquire_shared_capability", 1u, 0xfffu },
    { "aacquired_after", 1u, 0xfffu },
    { "aacquired_before", 1u, 0xfffu },
    { "aaddress_space", 1u, 0xfffu },
    { "aalias", 1u, 0xfffu },
    { "aalign_value", 1u, 0xfffu },
    { "aaligned", 1u, 0xfffu },
    { "aalloc_align", 1u, 0xfffu },
    { "aalloc_size", 1u, 0xfffu },
    { "aallocating", 1u, 0xfffu },
    { "aalways_destroy", 1u, 0xfffu },
    { "aalways_inline", 1u, 0xfffu },
    { "aamdgpu_flat_work_group_size", 1u, 0xfffu },
    { "aamdgpu_kernel", 1u, 0xfffu },
    { "aamdgpu_max_num_work_groups", 1u, 0xfffu },
    { "aamdgpu_num_sgpr", 1u, 0xfffu },
    { "aamdgpu_num_vgpr", 1u, 0xfffu },
    { "aamdgpu_waves_per_eu", 1u, 0xfffu },
    { "aanalyzer_noreturn", 1u, 0xfffu },
    { "aannotate", 1u, 0xfffu },
    { "aargument_with_type_tag", 1u, 0xfffu },
    { "aarm_sve_vector_bits", 1u, 0xfffu },
    { "aartificial", 1u, 0xfffu },
    { "aassert_capability", 1u, 0xfffu },
    { "aassert_exclusive_lock", 1u, 0xfffu },
    { "aassert_shared_capability", 1u, 0xfffu },
    { "aassert_shared_lock", 1u, 0xfffu },
    { "aassume", 1u, 0xfffu },
    { "aassume_aligned", 1u, 0xfffu },
    { "aatomic", 1u, 0xfffu },
    { "aavailability", 1u, 0xfffu },
    { "aavailable_only_in_default_eval_method", 1u, 0xfffu },
    { "ablocking", 1u, 0xfffu },
    { "ablocks", 1u, 0xfffu },
    { "abounded", 1u, 0xfffu },
    { "abtf_decl_tag", 1u, 0xfffu },
    { "abtf_type_tag", 1u, 0xfffu },
    { "acallable_when", 1u, 0xfffu },
    { "acallback", 1u, 0xfffu },
    { "acalled_once", 1u, 0xfffu },
    { "acapability", 1u, 0xfffu },
    { "acarries_dependency", 1u, 0xfffu },
    { "acdecl", 1u, 0xfffu },
    { "acf_audited_transfer", 1u, 0xfffu },
    { "acf_consumed", 1u, 0xfffu },
    { "acf_returns_not_retained", 1u, 0xfffu },
    { "acf_returns_retained", 1u, 0xfffu },
    { "acf_unknown_transfer", 1u, 0xfffu },
    { "acfi_canonical_jump_table", 1u, 0xfffu },
    { "acfi_salt", 1u, 0xfffu },
    { "acfi_unchecked_callee", 1u, 0xfffu },
    { "aclang_builtin_alias", 1u, 0xfffu },
    { "acleanup", 1u, 0xfffu },
    { "aclspv_libclc_builtin", 1u, 0xfffu },
    { "acluster_dims", 1u, 0xfffu },
    { "acode_align", 1u, 0xfffu },
    { "acold", 1u, 0xfffu },
    { "acommon", 1u, 0xfffu },
    { "aconst", 1u, 0xfffu },
    { "aconstant", 1u, 0xfffu },
    { "aconstructor", 1u, 0xfffu },
    { "aconsumable", 1u, 0xfffu },
    { "aconsumable_auto_cast_state", 1u, 0xfffu },
    { "aconsumable_set_state_on_read", 1u, 0xfffu },
    { "aconvergent", 1u, 0xfffu },
    { "acoro_await_elidable", 1u, 0xfffu },
    { "acoro_await_elidable_argument", 1u, 0xfffu },
    { "acoro_disable_lifetimebound", 1u, 0xfffu },
    { "acoro_lifetimebound", 1u, 0xfffu },
    { "acoro_only_destroy_when_complete", 1u, 0xfffu },
    { "acoro_return_type", 1u, 0xfffu },
    { "acoro_wrapper", 1u, 0xfffu },
    { "acounted_by", 1u, 0xfffu },
    { "acounted_by_or_null", 1u, 0xfffu },
    { "acpu_dispatch", 1u, 0xfffu },
    { "acpu_specific", 1u, 0xfffu },
    { "acudart_builtin", 1u, 0xfffu },
    { "adeprecated", 1u, 0xfffu },
    { "adestructor", 1u, 0xfffu },
    { "adevice", 1u, 0xfffu },
    { "adevice_builtin", 1u, 0xfffu },
    { "adevice_builtin_surface_type", 1u, 0xfffu },
    { "adevice_builtin_texture_type", 1u, 0xfffu },
    { "adevice_kernel", 1u, 0xfffu },
    { "adiagnose_as_builtin", 1u, 0xfffu },
    { "adiagnose_if", 1u, 0xfffu },
    { "adisable_sanitizer_instrumentation", 1u, 0xfffu },
    { "adisable_tail_calls", 1u, 0xfffu },
    { "aenable_if", 1u, 0xfffu },
    { "aenforce_read_only_placement", 1u, 0xfffu },
    { "aenforce_tcb", 1u, 0xfffu },
    { "aenforce_tcb_leaf", 1u, 0xfffu },
    { "aenum_extensibility", 1u, 0xfffu },
    { "aerror", 1u, 0xfffu },
    { "aexclude_from_explicit_instantiation", 1u, 0xfffu },
    { "aexclusive_lock_function", 1u, 0xfffu },
    { "aexclusive_locks_required", 1u, 0xfffu },
    { "aexclusive_trylock_function", 1u, 0xfffu },
    { "aext_vector_type", 1u, 0xfffu },
    { "aexternal_source_symbol", 20230206u, 0xfffu },
    { "afallthrough", 1u, 0xfffu },
    { "afastcall", 1u, 0xfffu },
    { "aflag_enum", 1u, 0xfffu },
    { "aflatten", 1u, 0xfffu },
    { "aforce_align_arg_pointer", 1u, 0xfffu },
    { "aformat", 1u, 0xfffu },
    { "aformat_arg", 1u, 0xfffu },
    { "aformat_matches", 1u, 0xfffu },
    { "afunction_return", 1u, 0xfffu },
    { "agcc_struct", 1u, 0xfffu },
    { "aglobal", 1u, 0xfffu },
    { "agnu_inline", 1u, 0xfffu },
    { "agrid_constant", 1u, 0xfffu },
    { "aguarded_by", 1u, 0xfffu },
    { "aguarded_var", 1u, 0xfffu },
    { "ahost", 1u, 0xfffu },
    { "ahot", 1u, 0xfffu },
    { "aibaction", 1u, 0xfffu },
    { "aiboutlet", 1u, 0xfffu },
    { "aiboutletcollection", 1u, 0xfffu },
    { "aifunc", 1u, 0xfffu },
    { "ainit_priority", 1u, 0xfffu },
    { "aintel_ocl_bicc", 1u, 0xfffu },
    { "aintel_reqd_sub_group_size", 1u, 0xfffu },
    { "ainternal_linkage", 1u, 0xfffu },
    { "ainterrupt", 1u, 0xfffu },
    { "alaunch_bounds", 1u, 0xfffu },
    { "aleaf", 1u, 0xfffu },
    { "alifetime_capture_by", 1u, 0xfffu },
    { "alifetime_capture_by_global", 1u, 0xfffu },
    { "alifetime_capture_by_this", 1u, 0xfffu },
    { "alifetime_capture_by_unknown", 1u, 0xfffu },
    { "alifetimebound", 1u, 0xfffu },
    { "aloader_uninitialized", 1u, 0xfffu },
    { "alock_returned", 1u, 0xfffu },
    { "alockable", 1u, 0xfffu },
    { "alocks_excluded", 1u, 0xfffu },
    { "alto_visibility_public", 1u, 0xfffu },
    { "am68k_rtd", 1u, 0xfffu },
    { "amalloc", 1u, 0xfffu },
    { "amalloc_span", 1u, 0xfffu },
    { "amanaged", 1u, 0xfffu },
    { "amatrix_type", 1u, 0xfffu },
    { "amay_alias", 1u, 0xfffu },
    { "amaybe_undef", 1u, 0xfffu },
    { "amig_server_routine", 1u, 0xfffu },
    { "amin_vector_width", 1u, 0xfffu },
    { "aminsize", 1u, 0xfffu },
    { "amode", 1u, 0xfffu },
    { "amodel", 1u, 0xfffu },
    { "amodular_format", 1u, 0xfffu },
    { "ams_abi", 1u, 0xfffu },
    { "ams_struct", 1u, 0xfffu },
    { "amusttail", 1u, 0xfffu },
    { "anaked", 1u, 0xfffu },
    { "aneon_polyvector_type", 1u, 0xfffu },
    { "aneon_vector_type", 1u, 0xfffu },
    { "ano_address_safety_analysis", 1u, 0xfffu },
    { "ano_builtin", 1u, 0xfffu },
    { "ano_caller_saved_registers", 1u, 0xfffu },
    { "ano_cluster", 1u, 0xfffu },
    { "ano_destroy", 1u, 0xfffu },
    { "ano_field_protection", 1u, 0xfffu },
    { "ano_instrument_function", 1u, 0xfffu },
    { "ano_outline", 1u, 0xfffu },
    { "ano_profile_instrument_function", 1u, 0xfffu },
    { "ano_randomize_layout", 1u, 0xfffu },
    { "ano_sanitize", 1u, 0xfffu },
    { "ano_sanitize_address", 1u, 0xfffu },
    { "ano_sanitize_memory", 1u, 0xfffu },
    { "ano_sanitize_thread", 1u, 0xfffu },
    { "ano_specializations", 1u, 0xfffu },
    { "ano_speculative_load_hardening", 1u, 0xfffu },
    { "ano_split_stack", 1u, 0xfffu },
    { "ano_stack_protector", 1u, 0xfffu },
    { "ano_thread_safety_analysis", 1u, 0xfffu },
    { "anocf_check", 1u, 0xfffu },
    { "anocommon", 1u, 0xfffu },
    { "anoconvergent", 1u, 0xfffu },
    { "anodebug", 1u, 0xfffu },
    { "anoderef", 1u, 0xfffu },
    { "anoduplicate", 1u, 0xfffu },
    { "anoescape", 1u, 0xfffu },
    { "anoinline", 1u, 0xfffu },
    { "anomerge", 1u, 0xfffu },
    { "anonallocating", 1u, 0xfffu },
    { "anonblocking", 1u, 0xfffu },
    { "anonnull", 1u, 0xfffu },
    { "anonstring", 1u, 0xfffu },
    { "anoreturn", 1u, 0xfffu },
    { "anosvm", 1u, 0xfffu },
    { "anot_tail_called", 1u, 0xfffu },
    { "anothrow", 1u, 0xfffu },
    { "anouwtable", 1u, 0xfffu },
    { "ans_consumed", 1u, 0xfffu },
    { "ans_consumes_self", 1u, 0xfffu },
    { "ans_error_domain", 1u, 0xfffu },
    { "ans_returns_autoreleased", 1u, 0xfffu },
    { "ans_returns_not_retained", 1u, 0xfffu },
    { "ans_returns_retained", 1u, 0xfffu },
    { "anv_weak", 1u, 0xfffu },
    { "anvptx_kernel", 1u, 0xfffu },
    { "aobjc_arc_weak_reference_unavailable", 1u, 0xfffu },
    { "aobjc_boxable", 1u, 0xfffu },
    { "aobjc_bridge", 1u, 0xfffu },
    { "aobjc_bridge_mutable", 1u, 0xfffu },
    { "aobjc_bridge_related", 1u, 0xfffu },
    { "aobjc_class_stub", 1u, 0xfffu },
    { "aobjc_designated_initializer", 1u, 0xfffu },
    { "aobjc_direct", 1u, 0xfffu },
    { "aobjc_direct_members", 1u, 0xfffu },
    { "aobjc_exception", 1u, 0xfffu },
    { "aobjc_externally_retained", 1u, 0xfffu },
    { "aobjc_gc", 1u, 0xfffu },
    { "aobjc_independent_class", 1u, 0xfffu },
    { "aobjc_method_family", 1u, 0xfffu },
    { "aobjc_non_runtime_protocol", 1u, 0xfffu },
    { "aobjc_nonlazy_class", 1u, 0xfffu },
    { "aobjc_ownership", 1u, 0xfffu },
    { "aobjc_precise_lifetime", 1u, 0xfffu },
    { "aobjc_protocol_requires_explicit_implementation", 1u, 0xfffu },
    { "aobjc_requires_property_definitions", 1u, 0xfffu },
    { "aobjc_requires_super", 1u, 0xfffu },
    { "aobjc_returns_inner_pointer", 1u, 0xfffu },
    { "aobjc_root_class", 1u, 0xfffu },
    { "aobjc_runtime_name", 1u, 0xfffu },
    { "aobjc_runtime_visible", 1u, 0xfffu },
    { "aobjc_subclassing_restricted", 1u, 0xfffu },
    { "aopencl_constant", 1u, 0xfffu },
    { "aopencl_generic", 1u, 0xfffu },
    { "aopencl_global", 1u, 0xfffu },
    { "aopencl_global_device", 1u, 0xfffu },
    { "aopencl_global_host", 1u, 0xfffu },
    { "aopencl_local", 1u, 0xfffu },
    { "aopencl_private", 1u, 0xfffu },
    { "aopencl_unroll_hint", 1u, 0xfffu },
    { "aoptnone", 1u, 0xfffu },
    { "aos_consumed", 1u, 0xfffu },
    { "aos_consumes_this", 1u, 0xfffu },
    { "aos_returns_not_retained", 1u, 0xfffu },
    { "aos_returns_retained", 1u, 0xfffu },
    { "aos_returns_retained_on_non_zero", 1u, 0xfffu },
    { "aos_returns_retained_on_zero", 1u, 0xfffu },
    { "aoverflow_behavior", 1u, 0xfffu },
    { "aoverloadable", 1u, 0xfffu },
    { "aownership_holds", 1u, 0xfffu },
    { "aownership_returns", 1u, 0xfffu },
    { "aownership_takes", 1u, 0xfffu },
    { "apacked", 1u, 0xfffu },
    { "aparam_typestate", 1u, 0xfffu },
    { "apascal", 1u, 0xfffu },
    { "apass_dynamic_object_size", 1u, 0xfffu },
    { "apass_object_size", 1u, 0xfffu },
    { "apatchable_function_entry", 1u, 0xfffu },
    { "apcs", 1u, 0xfffu },
    { "apersonality", 1u, 0xfffu },
    { "apointer_field_protection", 1u, 0xfffu },
    { "apointer_with_type_tag", 1u, 0xfffu },
    { "apreferred_name", 1u, 0xfffu },
    { "apreferred_type", 1u, 0xfffu },
    { "apreserve_all", 1u, 0xfffu },
    { "apreserve_most", 1u, 0xfffu },
    { "apreserve_none", 1u, 0xfffu },
    { "apt_guarded_by", 1u, 0xfffu },
    { "apt_guarded_var", 1u, 0xfffu },
    { "aptrauth_vtable_pointer", 1u, 0xfffu },
    { "apure", 1u, 0xfffu },
    { "arandomize_layout", 1u, 0xfffu },
    { "areentrant_capability", 1u, 0xfffu },
    { "aregcall", 1u, 0xfffu },
    { "aregparm", 1u, 0xfffu },
    { "areinitializes", 1u, 0xfffu },
    { "arelease_capability", 1u, 0xfffu },
    { "arelease_generic_capability", 1u, 0xfffu },
    { "arelease_handle", 1u, 0xfffu },
    { "arelease_shared_capability", 1u, 0xfffu },
    { "areqd_work_group_size", 1u, 0xfffu },
    { "arequire_constant_initialization", 1u, 0xfffu },
    { "arequire_explicit_initialization", 1u, 0xfffu },
    { "arequires_capability", 1u, 0xfffu },
    { "arequires_shared_capability", 1u, 0xfffu },
    { "aretain", 1u, 0xfffu },
    { "areturn_typestate", 1u, 0xfffu },
    { "areturns_nonnull", 1u, 0xfffu },
    { "areturns_twice", 1u, 0xfffu },
    { "ariscv_rvv_vector_bits", 1u, 0xfffu },
    { "ascoped_lockable", 1u, 0xfffu },
    { "asection", 1u, 0xfffu },
    { "aselectany", 1u, 0xfffu },
    { "asentinel", 1u, 0xfffu },
    { "aset_typestate", 1u, 0xfffu },
    { "ashared", 1u, 0xfffu },
    { "ashared_capability", 1u, 0xfffu },
    { "ashared_lock_function", 1u, 0xfffu },
    { "ashared_locks_required", 1u, 0xfffu },
    { "ashared_trylock_function", 1u, 0xfffu },
    { "asized_by", 1u, 0xfffu },
    { "asized_by_or_null", 1u, 0xfffu },
    { "aspeculative_load_hardening", 1u, 0xfffu },
    { "astack_protector_ignore", 1u, 0xfffu },
    { "astandalone_debug", 1u, 0xfffu },
    { "astdcall", 1u, 0xfffu },
    { "asuppress", 1u, 0xfffu },
    { "aswift_async", 1u, 0xfffu },
    { "aswift_async_context", 1u, 0xfffu },
    { "aswift_async_error", 1u, 0xfffu },
    { "aswift_async_name", 1u, 0xfffu },
    { "aswift_attr", 1u, 0xfffu },
    { "aswift_bridge", 1u, 0xfffu },
    { "aswift_bridged_typedef", 1u, 0xfffu },
    { "aswift_context", 1u, 0xfffu },
    { "aswift_error", 1u, 0xfffu },
    { "aswift_error_result", 1u, 0xfffu },
    { "aswift_indirect_result", 1u, 0xfffu },
    { "aswift_name", 1u, 0xfffu },
    { "aswift_newtype", 1u, 0xfffu },
    { "aswift_objc_members", 1u, 0xfffu },
    { "aswift_private", 1u, 0xfffu },
    { "aswift_wrapper", 1u, 0xfffu },
    { "aswiftasynccall", 1u, 0xfffu },
    { "aswiftcall", 1u, 0xfffu },
    { "asycl_kernel", 1u, 0xfffu },
    { "asycl_special_class", 1u, 0xfffu },
    { "asysv_abi", 1u, 0xfffu },
    { "atarget", 1u, 0xfffu },
    { "atarget_clones", 1u, 0xfffu },
    { "atest_typestate", 1u, 0xfffu },
    { "athiscall", 1u, 0xfffu },
    { "atls_model", 1u, 0xfffu },
    { "atransparent_union", 1u, 0xfffu },
    { "atrivial_abi", 1u, 0xfffu },
    { "atry_acquire_capability", 1u, 0xfffu },
    { "atry_acquire_shared_capability", 1u, 0xfffu },
    { "atype_tag_for_datatype", 1u, 0xfffu },
    { "atype_visibility", 1u, 0xfffu },
    { "aunavailable", 1u, 0xfffu },
    { "auninitialized", 1u, 0xfffu },
    { "aunlock_function", 1u, 0xfffu },
    { "aunsafe_buffer_usage", 1u, 0xfffu },
    { "aunused", 1u, 0xfffu },
    { "ause_handle", 1u, 0xfffu },
    { "aused", 1u, 0xfffu },
    { "ausing_if_exists", 1u, 0xfffu },
    { "avec_type_hint", 1u, 0xfffu },
    { "avecreturn", 1u, 0xfffu },
    { "avector_size", 1u, 0xfffu },
    { "avectorcall", 1u, 0xfffu },
    { "avisibility", 1u, 0xfffu },
    { "awarn_unused", 1u, 0xfffu },
    { "awarn_unused_result", 1u, 0xfffu },
    { "awarning", 1u, 0xfffu },
    { "aweak", 1u, 0xfffu },
    { "aweak_import", 1u, 0xfffu },
    { "aweakref", 1u, 0xfffu },
    { "awork_group_size_hint", 1u, 0xfffu },
    { "axray_always_instrument", 1u, 0xfffu },
    { "axray_log_args", 1u, 0xfffu },
    { "axray_never_instrument", 1u, 0xfffu },
    { "azero_call_used_regs", 1u, 0xfffu },
    { "b__add_lvalue_reference", 1u, 0xfffu },
    { "b__add_pointer", 1u, 0xfffu },
    { "b__add_rvalue_reference", 1u, 0xfffu },
    { "b__array_extent", 1u, 0xfffu },
    { "b__array_rank", 1u, 0xfffu },
    { "b__atomic_add_fetch", 1u, 0xfffu },
    { "b__atomic_and_fetch", 1u, 0xfffu },
    { "b__atomic_clear", 1u, 0xfffu },
    { "b__atomic_compare_exchange", 1u, 0xfffu },
    { "b__atomic_compare_exchange_n", 1u, 0xfffu },
    { "b__atomic_exchange", 1u, 0xfffu },
    { "b__atomic_exchange_n", 1u, 0xfffu },
    { "b__atomic_fetch_add", 1u, 0xfffu },
    { "b__atomic_fetch_and", 1u, 0xfffu },
    { "b__atomic_fetch_fmaximum", 1u, 0xfffu },
    { "b__atomic_fetch_fmaximum_num", 1u, 0xfffu },
    { "b__atomic_fetch_fminimum", 1u, 0xfffu },
    { "b__atomic_fetch_fminimum_num", 1u, 0xfffu },
    { "b__atomic_fetch_max", 1u, 0xfffu },
    { "b__atomic_fetch_min", 1u, 0xfffu },
    { "b__atomic_fetch_nand", 1u, 0xfffu },
    { "b__atomic_fetch_or", 1u, 0xfffu },
    { "b__atomic_fetch_sub", 1u, 0xfffu },
    { "b__atomic_fetch_udec", 1u, 0xfffu },
    { "b__atomic_fetch_uinc", 1u, 0xfffu },
    { "b__atomic_fetch_xor", 1u, 0xfffu },
    { "b__atomic_load", 1u, 0xfffu },
    { "b__atomic_load_n", 1u, 0xfffu },
    { "b__atomic_max_fetch", 1u, 0xfffu },
    { "b__atomic_min_fetch", 1u, 0xfffu },
    { "b__atomic_nand_fetch", 1u, 0xfffu },
    { "b__atomic_or_fetch", 1u, 0xfffu },
    { "b__atomic_store", 1u, 0xfffu },
    { "b__atomic_store_n", 1u, 0xfffu },
    { "b__atomic_sub_fetch", 1u, 0xfffu },
    { "b__atomic_test_and_set", 1u, 0xfffu },
    { "b__atomic_xor_fetch", 1u, 0xfffu },
    { "b__builtin_COLUMN", 1u, 0xfffu },
    { "b__builtin_FILE", 1u, 0xfffu },
    { "b__builtin_FILE_NAME", 1u, 0xfffu },
    { "b__builtin_FUNCTION", 1u, 0xfffu },
    { "b__builtin_LINE", 1u, 0xfffu },
    { "b__builtin_add_overflow", 1u, 0xfffu },
    { "b__builtin_addcll", 1u, 0xfffu },
    { "b__builtin_addressof", 1u, 0xfffu },
    { "b__builtin_assume", 1u, 0xfffu },
    { "b__builtin_assume_aligned", 1u, 0xfffu },
    { "b__builtin_available", 1u, 0xfffu },
    { "b__builtin_bit_cast", 1u, 0xfffu },
    { "b__builtin_bitreverse16", 1u, 0xfffu },
    { "b__builtin_bitreverse32", 1u, 0xfffu },
    { "b__builtin_bitreverse64", 1u, 0xfffu },
    { "b__builtin_bitreverse8", 1u, 0xfffu },
    { "b__builtin_bswap16", 1u, 0xfffu },
    { "b__builtin_bswap32", 1u, 0xfffu },
    { "b__builtin_bswap64", 1u, 0xfffu },
    { "b__builtin_char_memchr", 1u, 0xfffu },
    { "b__builtin_choose_expr", 1u, 0xfffu },
    { "b__builtin_clear_padding", 1u, 0xfffu },
    { "b__builtin_clz", 1u, 0xfffu },
    { "b__builtin_clzg", 1u, 0xfffu },
    { "b__builtin_clzl", 1u, 0xfffu },
    { "b__builtin_clzll", 1u, 0xfffu },
    { "b__builtin_clzs", 1u, 0xfffu },
    { "b__builtin_constant_p", 1u, 0xfffu },
    { "b__builtin_convertvector", 1u, 0xfffu },
    { "b__builtin_coro_noop", 1u, 0xfc0u },
    { "b__builtin_ctz", 1u, 0xfffu },
    { "b__builtin_ctzg", 1u, 0xfffu },
    { "b__builtin_ctzl", 1u, 0xfffu },
    { "b__builtin_ctzll", 1u, 0xfffu },
    { "b__builtin_ctzs", 1u, 0xfffu },
    { "b__builtin_debugtrap", 1u, 0xfffu },
    { "b__builtin_dynamic_object_size", 1u, 0xfffu },
    { "b__builtin_expect", 1u, 0xfffu },
    { "b__builtin_expect_with_probability", 1u, 0xfffu },
    { "b__builtin_fmax", 1u, 0xfffu },
    { "b__builtin_fmaxf", 1u, 0xfffu },
    { "b__builtin_fmaxl", 1u, 0xfffu },
    { "b__builtin_ge_synthesizes_from_spaceship", 1u, 0xfffu },
    { "b__builtin_gt_synthesizes_from_spaceship", 1u, 0xfffu },
    { "b__builtin_ia32_addcarryx_u64", 1u, 0xfffu },
    { "b__builtin_ia32_pause", 1u, 0xfffu },
    { "b__builtin_ia32_subborrow_u64", 1u, 0xfffu },
    { "b__builtin_is_constant_evaluated", 1u, 0xfffu },
    { "b__builtin_is_cpp_trivially_relocatable", 1u, 0xfffu },
    { "b__builtin_is_implicit_lifetime", 1u, 0xfffu },
    { "b__builtin_is_virtual_base_of", 1u, 0xfffu },
    { "b__builtin_isfinite", 1u, 0xfffu },
    { "b__builtin_isinf", 1u, 0xfffu },
    { "b__builtin_isnan", 1u, 0xfffu },
    { "b__builtin_launder", 1u, 0xfffu },
    { "b__builtin_le_synthesizes_from_spaceship", 1u, 0xfffu },
    { "b__builtin_logb", 1u, 0xfffu },
    { "b__builtin_lt_synthesizes_from_spaceship", 1u, 0xfffu },
    { "b__builtin_memcmp", 1u, 0xfffu },
    { "b__builtin_memcpy", 1u, 0xfffu },
    { "b__builtin_memset", 1u, 0xfffu },
    { "b__builtin_mul_overflow", 1u, 0xfffu },
    { "b__builtin_nan", 1u, 0xfffu },
    { "b__builtin_nansf128", 1u, 0xfffu },
    { "b__builtin_offsetof", 1u, 0xfffu },
    { "b__builtin_omp_required_simd_align", 1u, 0xfffu },
    { "b__builtin_operator_delete", 201802u, 0xfffu },
    { "b__builtin_operator_new", 201802u, 0xfffu },
    { "b__builtin_popcount", 1u, 0xfffu },
    { "b__builtin_popcountg", 1u, 0xfffu },
    { "b__builtin_popcountl", 1u, 0xfffu },
    { "b__builtin_popcountll", 1u, 0xfffu },
    { "b__builtin_prefetch", 1u, 0xfffu },
    { "b__builtin_ptrauth_type_discriminator", 1u, 0xfffu },
    { "b__builtin_scalbln", 1u, 0xfffu },
    { "b__builtin_shufflevector", 1u, 0xfffu },
    { "b__builtin_source_location", 1u, 0xfffu },
    { "b__builtin_sprintf", 1u, 0xfffu },
    { "b__builtin_stdc_bit_ceil", 1u, 0xfffu },
    { "b__builtin_stdc_bit_floor", 1u, 0xfffu },
    { "b__builtin_stdc_bit_width", 1u, 0xfffu },
    { "b__builtin_stdc_count_ones", 1u, 0xfffu },
    { "b__builtin_stdc_count_zeros", 1u, 0xfffu },
    { "b__builtin_stdc_first_leading_one", 1u, 0xfffu },
    { "b__builtin_stdc_first_leading_zero", 1u, 0xfffu },
    { "b__builtin_stdc_first_trailing_one", 1u, 0xfffu },
    { "b__builtin_stdc_first_trailing_zero", 1u, 0xfffu },
    { "b__builtin_stdc_has_single_bit", 1u, 0xfffu },
    { "b__builtin_stdc_leading_ones", 1u, 0xfffu },
    { "b__builtin_stdc_leading_zeros", 1u, 0xfffu },
    { "b__builtin_stdc_trailing_ones", 1u, 0xfffu },
    { "b__builtin_stdc_trailing_zeros", 1u, 0xfffu },
    { "b__builtin_strcmp", 1u, 0xfffu },
    { "b__builtin_strlen", 1u, 0xfffu },
    { "b__builtin_structured_binding_size", 1u, 0xfffu },
    { "b__builtin_sub_overflow", 1u, 0xfffu },
    { "b__builtin_thread_pointer", 1u, 0xfffu },
    { "b__builtin_trap", 1u, 0xfffu },
    { "b__builtin_umul_overflow", 1u, 0xfffu },
    { "b__builtin_unpredictable", 1u, 0xfffu },
    { "b__builtin_unreachable", 1u, 0xfffu },
    { "b__builtin_va_arg", 1u, 0xfffu },
    { "b__builtin_va_copy", 1u, 0xfffu },
    { "b__builtin_vectorelements", 1u, 0xfffu },
    { "b__builtin_wcslen", 1u, 0xfffu },
    { "b__builtin_wmemchr", 1u, 0xfffu },
    { "b__builtin_wmemcmp", 1u, 0xfffu },
    { "b__c11_atomic_compare_exchange_strong", 1u, 0xfffu },
    { "b__c11_atomic_compare_exchange_weak", 1u, 0xfffu },
    { "b__c11_atomic_exchange", 1u, 0xfffu },
    { "b__c11_atomic_fetch_add", 1u, 0xfffu },
    { "b__c11_atomic_fetch_and", 1u, 0xfffu },
    { "b__c11_atomic_fetch_max", 1u, 0xfffu },
    { "b__c11_atomic_fetch_min", 1u, 0xfffu },
    { "b__c11_atomic_fetch_nand", 1u, 0xfffu },
    { "b__c11_atomic_fetch_or", 1u, 0xfffu },
    { "b__c11_atomic_fetch_sub", 1u, 0xfffu },
    { "b__c11_atomic_fetch_xor", 1u, 0xfffu },
    { "b__c11_atomic_init", 1u, 0xfffu },
    { "b__c11_atomic_load", 1u, 0xfffu },
    { "b__c11_atomic_store", 1u, 0xfffu },
    { "b__can_pass_in_regs", 1u, 0xfffu },
    { "b__decay", 1u, 0xfffu },
    { "b__has_nothrow_assign", 1u, 0xfffu },
    { "b__has_nothrow_constructor", 1u, 0xfffu },
    { "b__has_nothrow_copy", 1u, 0xfffu },
    { "b__has_nothrow_move_assign", 1u, 0xfffu },
    { "b__has_trivial_assign", 1u, 0xfffu },
    { "b__has_trivial_constructor", 1u, 0xfffu },
    { "b__has_trivial_copy", 1u, 0xfffu },
    { "b__has_trivial_destructor", 1u, 0xfffu },
    { "b__has_trivial_move_assign", 1u, 0xfffu },
    { "b__has_trivial_move_constructor", 1u, 0xfffu },
    { "b__has_unique_object_representations", 1u, 0xfffu },
    { "b__has_virtual_destructor", 1u, 0xfffu },
    { "b__hip_atomic_compare_exchange_strong", 1u, 0xfffu },
    { "b__hip_atomic_compare_exchange_weak", 1u, 0xfffu },
    { "b__hip_atomic_exchange", 1u, 0xfffu },
    { "b__hip_atomic_fetch_add", 1u, 0xfffu },
    { "b__hip_atomic_fetch_and", 1u, 0xfffu },
    { "b__hip_atomic_fetch_max", 1u, 0xfffu },
    { "b__hip_atomic_fetch_min", 1u, 0xfffu },
    { "b__hip_atomic_fetch_or", 1u, 0xfffu },
    { "b__hip_atomic_fetch_sub", 1u, 0xfffu },
    { "b__hip_atomic_fetch_xor", 1u, 0xfffu },
    { "b__hip_atomic_load", 1u, 0xfffu },
    { "b__hip_atomic_store", 1u, 0xfffu },
    { "b__is_abstract", 1u, 0xfffu },
    { "b__is_aggregate", 1u, 0xfffu },
    { "b__is_arithmetic", 1u, 0xfffu },
    { "b__is_array", 1u, 0xfffu },
    { "b__is_assignable", 1u, 0xfffu },
    { "b__is_base_of", 1u, 0xfffu },
    { "b__is_bitwise_cloneable", 1u, 0xfffu },
    { "b__is_bounded_array", 1u, 0xfffu },
    { "b__is_class", 1u, 0xfffu },
    { "b__is_complete_type", 1u, 0xfffu },
    { "b__is_compound", 1u, 0xfffu },
    { "b__is_const", 1u, 0xfffu },
    { "b__is_constructible", 1u, 0xfffu },
    { "b__is_convertible", 1u, 0xfffu },
    { "b__is_convertible_to", 1u, 0xfffu },
    { "b__is_destructible", 1u, 0xfffu },
    { "b__is_empty", 1u, 0xfffu },
    { "b__is_enum", 1u, 0xfffu },
    { "b__is_final", 1u, 0xfffu },
    { "b__is_floating_point", 1u, 0xfffu },
    { "b__is_function", 1u, 0xfffu },
    { "b__is_fundamental", 1u, 0xfffu },
    { "b__is_integral", 1u, 0xfffu },
    { "b__is_layout_compatible", 1u, 0xfffu },
    { "b__is_literal", 1u, 0xfffu },
    { "b__is_literal_type", 1u, 0xfffu },
    { "b__is_lvalue_expr", 1u, 0xfffu },
    { "b__is_lvalue_reference", 1u, 0xfffu },
    { "b__is_member_function_pointer", 1u, 0xfffu },
    { "b__is_member_object_pointer", 1u, 0xfffu },
    { "b__is_member_pointer", 1u, 0xfffu },
    { "b__is_nothrow_assignable", 1u, 0xfffu },
    { "b__is_nothrow_constructible", 1u, 0xfffu },
    { "b__is_nothrow_convertible", 1u, 0xfffu },
    { "b__is_nothrow_destructible", 1u, 0xfffu },
    { "b__is_object", 1u, 0xfffu },
    { "b__is_pod", 1u, 0xfffu },
    { "b__is_pointer", 1u, 0xfffu },
    { "b__is_pointer_interconvertible_base_of", 1u, 0xfffu },
    { "b__is_polymorphic", 1u, 0xfffu },
    { "b__is_reference", 1u, 0xfffu },
    { "b__is_rvalue_expr", 1u, 0xfffu },
    { "b__is_rvalue_reference", 1u, 0xfffu },
    { "b__is_same", 1u, 0xfffu },
    { "b__is_same_as", 1u, 0xfffu },
    { "b__is_scalar", 1u, 0xfffu },
    { "b__is_scoped_enum", 1u, 0xfffu },
    { "b__is_signed", 1u, 0xfffu },
    { "b__is_standard_layout", 1u, 0xfffu },
    { "b__is_trivial", 1u, 0xfffu },
    { "b__is_trivially_assignable", 1u, 0xfffu },
    { "b__is_trivially_constructible", 1u, 0xfffu },
    { "b__is_trivially_copyable", 1u, 0xfffu },
    { "b__is_trivially_destructible", 1u, 0xfffu },
    { "b__is_trivially_equality_comparable", 1u, 0xfffu },
    { "b__is_trivially_relocatable", 1u, 0xfffu },
    { "b__is_unbounded_array", 1u, 0xfffu },
    { "b__is_union", 1u, 0xfffu },
    { "b__is_unsigned", 1u, 0xfffu },
    { "b__is_void", 1u, 0xfffu },
    { "b__is_volatile", 1u, 0xfffu },
    { "b__make_integer_seq", 1u, 0xfffu },
    { "b__make_signed", 1u, 0xfffu },
    { "b__make_unsigned", 1u, 0xfffu },
    { "b__opencl_atomic_compare_exchange_strong", 1u, 0xfffu },
    { "b__opencl_atomic_compare_exchange_weak", 1u, 0xfffu },
    { "b__opencl_atomic_exchange", 1u, 0xfffu },
    { "b__opencl_atomic_fetch_add", 1u, 0xfffu },
    { "b__opencl_atomic_fetch_and", 1u, 0xfffu },
    { "b__opencl_atomic_fetch_max", 1u, 0xfffu },
    { "b__opencl_atomic_fetch_min", 1u, 0xfffu },
    { "b__opencl_atomic_fetch_or", 1u, 0xfffu },
    { "b__opencl_atomic_fetch_sub", 1u, 0xfffu },
    { "b__opencl_atomic_fetch_xor", 1u, 0xfffu },
    { "b__opencl_atomic_init", 1u, 0xfffu },
    { "b__opencl_atomic_load", 1u, 0xfffu },
    { "b__opencl_atomic_store", 1u, 0xfffu },
    { "b__reference_binds_to_temporary", 1u, 0xfffu },
    { "b__reference_constructs_from_temporary", 1u, 0xfffu },
    { "b__reference_converts_from_temporary", 1u, 0xfffu },
    { "b__remove_all_extents", 1u, 0xfffu },
    { "b__remove_const", 1u, 0xfffu },
    { "b__remove_cv", 1u, 0xfffu },
    { "b__remove_cvref", 1u, 0xfffu },
    { "b__remove_extent", 1u, 0xfffu },
    { "b__remove_pointer", 1u, 0xfffu },
    { "b__remove_reference_t", 1u, 0xfffu },
    { "b__remove_restrict", 1u, 0xfffu },
    { "b__remove_volatile", 1u, 0xfffu },
    { "b__scoped_atomic_add_fetch", 1u, 0xfffu },
    { "b__scoped_atomic_and_fetch", 1u, 0xfffu },
    { "b__scoped_atomic_compare_exchange", 1u, 0xfffu },
    { "b__scoped_atomic_compare_exchange_n", 1u, 0xfffu },
    { "b__scoped_atomic_exchange", 1u, 0xfffu },
    { "b__scoped_atomic_exchange_n", 1u, 0xfffu },
    { "b__scoped_atomic_fetch_add", 1u, 0xfffu },
    { "b__scoped_atomic_fetch_and", 1u, 0xfffu },
    { "b__scoped_atomic_fetch_fmaximum", 1u, 0xfffu },
    { "b__scoped_atomic_fetch_fmaximum_num", 1u, 0xfffu },
    { "b__scoped_atomic_fetch_fminimum", 1u, 0xfffu },
    { "b__scoped_atomic_fetch_fminimum_num", 1u, 0xfffu },
    { "b__scoped_atomic_fetch_max", 1u, 0xfffu },
    { "b__scoped_atomic_fetch_min", 1u, 0xfffu },
    { "b__scoped_atomic_fetch_nand", 1u, 0xfffu },
    { "b__scoped_atomic_fetch_or", 1u, 0xfffu },
    { "b__scoped_atomic_fetch_sub", 1u, 0xfffu },
    { "b__scoped_atomic_fetch_udec", 1u, 0xfffu },
    { "b__scoped_atomic_fetch_uinc", 1u, 0xfffu },
    { "b__scoped_atomic_fetch_xor", 1u, 0xfffu },
    { "b__scoped_atomic_load", 1u, 0xfffu },
    { "b__scoped_atomic_load_n", 1u, 0xfffu },
    { "b__scoped_atomic_max_fetch", 1u, 0xfffu },
    { "b__scoped_atomic_min_fetch", 1u, 0xfffu },
    { "b__scoped_atomic_nand_fetch", 1u, 0xfffu },
    { "b__scoped_atomic_or_fetch", 1u, 0xfffu },
    { "b__scoped_atomic_store", 1u, 0xfffu },
    { "b__scoped_atomic_store_n", 1u, 0xfffu },
    { "b__scoped_atomic_sub_fetch", 1u, 0xfffu },
    { "b__scoped_atomic_xor_fetch", 1u, 0xfffu },
    { "b__type_pack_element", 1u, 0xfffu },
    { "b__underlying_type", 1u, 0xfffu },
    { "babs", 1u, 0xfffu },
    { "bacos", 1u, 0xfffu },
    { "bacosh", 1u, 0xfffu },
    { "basin", 1u, 0xfffu },
    { "basinh", 1u, 0xfffu },
    { "batan", 1u, 0xfffu },
    { "batan2", 1u, 0xfffu },
    { "batanh", 1u, 0xfffu },
    { "bcbrt", 1u, 0xfffu },
    { "bceil", 1u, 0xfffu },
    { "bcopysign", 1u, 0xfffu },
    { "bcos", 1u, 0xfffu },
    { "bcosh", 1u, 0xfffu },
    { "berf", 1u, 0xfffu },
    { "berfc", 1u, 0xfffu },
    { "bexp", 1u, 0xfffu },
    { "bexp2", 1u, 0xfffu },
    { "bexpm1", 1u, 0xfffu },
    { "bfabs", 1u, 0xfffu },
    { "bfdim", 1u, 0xfffu },
    { "bfloor", 1u, 0xfffu },
    { "bfma", 1u, 0xfffu },
    { "bfmax", 1u, 0xfffu },
    { "bfmin", 1u, 0xfffu },
    { "bfmod", 1u, 0xfffu },
    { "bhypot", 1u, 0xfffu },
    { "bilogb", 1u, 0xfffu },
    { "bindex", 1u, 0xaaau },
    { "blgamma", 1u, 0xfffu },
    { "blog", 1u, 0xfffu },
    { "blog10", 1u, 0xfffu },
    { "blog1p", 1u, 0xfffu },
    { "blog2", 1u, 0xfffu },
    { "blogb", 1u, 0xfffu },
    { "bmalloc", 1u, 0xfffu },
    { "bnextafter", 1u, 0xfffu },
    { "bpow", 1u, 0xfffu },
    { "bprintf", 1u, 0xfffu },
    { "bremainder", 1u, 0xfffu },
    { "brint", 1u, 0xfffu },
    { "bround", 1u, 0xfffu },
    { "bsin", 1u, 0xfffu },
    { "bsinh", 1u, 0xfffu },
    { "bsqrt", 1u, 0xfffu },
    { "btan", 1u, 0xfffu },
    { "btanh", 1u, 0xfffu },
    { "btgamma", 1u, 0xfffu },
    { "btrunc", 1u, 0xfffu },
    { "c_Clang::lifetimebound", 1u, 0xfffu },
    { "cassume", 202207u, 0xfffu },
    { "ccarries_dependency", 200809u, 0xfffu },
    { "cclang::NSObject", 1u, 0xfffu },
    { "cclang::aarch64_sve_pcs", 1u, 0xfffu },
    { "cclang::aarch64_vector_pcs", 1u, 0xfffu },
    { "cclang::acquire_capability", 1u, 0xfffu },
    { "cclang::acquire_handle", 1u, 0xfffu },
    { "cclang::acquire_shared_capability", 1u, 0xfffu },
    { "cclang::address_space", 1u, 0xfffu },
    { "cclang::allocating", 1u, 0xfffu },
    { "cclang::always_destroy", 1u, 0xfffu },
    { "cclang::always_inline", 1u, 0xfffu },
    { "cclang::amdgpu_flat_work_group_size", 1u, 0xfffu },
    { "cclang::amdgpu_kernel", 1u, 0xfffu },
    { "cclang::amdgpu_max_num_work_groups", 1u, 0xfffu },
    { "cclang::amdgpu_num_sgpr", 1u, 0xfffu },
    { "cclang::amdgpu_num_vgpr", 1u, 0xfffu },
    { "cclang::amdgpu_waves_per_eu", 1u, 0xfffu },
    { "cclang::annotate", 1u, 0xfffu },
    { "cclang::annotate_type", 1u, 0xfffu },
    { "cclang::argument_with_type_tag", 1u, 0xfffu },
    { "cclang::assert_capability", 1u, 0xfffu },
    { "cclang::assert_shared_capability", 1u, 0xfffu },
    { "cclang::assume", 1u, 0xfffu },
    { "cclang::atomic", 1u, 0xfffu },
    { "cclang::availability", 1u, 0xfffu },
    { "cclang::available_only_in_default_eval_method", 1u, 0xfffu },
    { "cclang::blocking", 1u, 0xfffu },
    { "cclang::blocks", 1u, 0xfffu },
    { "cclang::btf_decl_tag", 1u, 0xfffu },
    { "cclang::btf_type_tag", 1u, 0xfffu },
    { "cclang::builtin_alias", 1u, 0xfffu },
    { "cclang::callable_when", 1u, 0xfffu },
    { "cclang::callback", 1u, 0xfffu },
    { "cclang::called_once", 1u, 0xfffu },
    { "cclang::capability", 1u, 0xfffu },
    { "cclang::cf_audited_transfer", 1u, 0xfffu },
    { "cclang::cf_consumed", 1u, 0xfffu },
    { "cclang::cf_returns_not_retained", 1u, 0xfffu },
    { "cclang::cf_returns_retained", 1u, 0xfffu },
    { "cclang::cf_unknown_transfer", 1u, 0xfffu },
    { "cclang::cfi_canonical_jump_table", 1u, 0xfffu },
    { "cclang::cfi_salt", 1u, 0xfffu },
    { "cclang::cfi_unchecked_callee", 1u, 0xfffu },
    { "cclang::clspv_libclc_builtin", 1u, 0xfffu },
    { "cclang::code_align", 1u, 0xfffu },
    { "cclang::consumable", 1u, 0xfffu },
    { "cclang::consumable_auto_cast_state", 1u, 0xfffu },
    { "cclang::consumable_set_state_on_read", 1u, 0xfffu },
    { "cclang::convergent", 1u, 0xfffu },
    { "cclang::coro_await_elidable", 1u, 0xfffu },
    { "cclang::coro_await_elidable_argument", 1u, 0xfffu },
    { "cclang::coro_disable_lifetimebound", 1u, 0xfffu },
    { "cclang::coro_lifetimebound", 1u, 0xfffu },
    { "cclang::coro_only_destroy_when_complete", 1u, 0xfffu },
    { "cclang::coro_return_type", 1u, 0xfffu },
    { "cclang::coro_wrapper", 1u, 0xfffu },
    { "cclang::counted_by", 1u, 0xfffu },
    { "cclang::counted_by_or_null", 1u, 0xfffu },
    { "cclang::cpu_dispatch", 1u, 0xfffu },
    { "cclang::cpu_specific", 1u, 0xfffu },
    { "cclang::device_kernel", 1u, 0xfffu },
    { "cclang::diagnose_as_builtin", 1u, 0xfffu },
    { "cclang::disable_sanitizer_instrumentation", 1u, 0xfffu },
    { "cclang::disable_tail_calls", 1u, 0xfffu },
    { "cclang::enforce_read_only_placement", 1u, 0xfffu },
    { "cclang::enforce_tcb", 1u, 0xfffu },
    { "cclang::enforce_tcb_leaf", 1u, 0xfffu },
    { "cclang::enum_extensibility", 1u, 0xfffu },
    { "cclang::exclude_from_explicit_instantiation", 1u, 0xfffu },
    { "cclang::exclusive_locks_required", 1u, 0xfffu },
    { "cclang::ext_vector_type", 1u, 0xfffu },
    { "cclang::external_source_symbol", 20230206u, 0xfffu },
    { "cclang::fallthrough", 1u, 0xfffu },
    { "cclang::flag_enum", 1u, 0xfffu },
    { "cclang::guarded_var", 1u, 0xfffu },
    { "cclang::ibaction", 1u, 0xfffu },
    { "cclang::iboutlet", 1u, 0xfffu },
    { "cclang::iboutletcollection", 1u, 0xfffu },
    { "cclang::intel_ocl_bicc", 1u, 0xfffu },
    { "cclang::internal_linkage", 1u, 0xfffu },
    { "cclang::lifetime_capture_by", 1u, 0xfffu },
    { "cclang::lifetime_capture_by_global", 1u, 0xfffu },
    { "cclang::lifetime_capture_by_this", 1u, 0xfffu },
    { "cclang::lifetime_capture_by_unknown", 1u, 0xfffu },
    { "cclang::lifetimebound", 1u, 0xfffu },
    { "cclang::loader_uninitialized", 1u, 0xfffu },
    { "cclang::lto_visibility_public", 1u, 0xfffu },
    { "cclang::m68k_rtd", 1u, 0xfffu },
    { "cclang::malloc_span", 1u, 0xfffu },
    { "cclang::matrix_type", 1u, 0xfffu },
    { "cclang::maybe_undef", 1u, 0xfffu },
    { "cclang::mig_server_routine", 1u, 0xfffu },
    { "cclang::min_vector_width", 1u, 0xfffu },
    { "cclang::minsize", 1u, 0xfffu },
    { "cclang::modular_format", 1u, 0xfffu },
    { "cclang::musttail", 1u, 0xfffu },
    { "cclang::neon_polyvector_type", 1u, 0xfffu },
    { "cclang::neon_vector_type", 1u, 0xfffu },
    { "cclang::no_builtin", 1u, 0xfffu },
    { "cclang::no_destroy", 1u, 0xfffu },
    { "cclang::no_field_protection", 1u, 0xfffu },
    { "cclang::no_outline", 1u, 0xfffu },
    { "cclang::no_sanitize", 1u, 0xfffu },
    { "cclang::no_sanitize_memory", 1u, 0xfffu },
    { "cclang::no_specializations", 1u, 0xfffu },
    { "cclang::no_speculative_load_hardening", 1u, 0xfffu },
    { "cclang::no_stack_protector", 1u, 0xfffu },
    { "cclang::no_thread_safety_analysis", 1u, 0xfffu },
    { "cclang::noconvergent", 1u, 0xfffu },
    { "cclang::noderef", 1u, 0xfffu },
    { "cclang::noduplicate", 1u, 0xfffu },
    { "cclang::noescape", 1u, 0xfffu },
    { "cclang::noinline", 1u, 0xfffu },
    { "cclang::nomerge", 1u, 0xfffu },
    { "cclang::nonallocating", 1u, 0xfffu },
    { "cclang::nonblocking", 1u, 0xfffu },
    { "cclang::not_tail_called", 1u, 0xfffu },
    { "cclang::nouwtable", 1u, 0xfffu },
    { "cclang::ns_consumed", 1u, 0xfffu },
    { "cclang::ns_consumes_self", 1u, 0xfffu },
    { "cclang::ns_returns_autoreleased", 1u, 0xfffu },
    { "cclang::ns_returns_not_retained", 1u, 0xfffu },
    { "cclang::ns_returns_retained", 1u, 0xfffu },
    { "cclang::nvptx_kernel", 1u, 0xfffu },
    { "cclang::objc_arc_weak_reference_unavailable", 1u, 0xfffu },
    { "cclang::objc_boxable", 1u, 0xfffu },
    { "cclang::objc_bridge", 1u, 0xfffu },
    { "cclang::objc_bridge_mutable", 1u, 0xfffu },
    { "cclang::objc_bridge_related", 1u, 0xfffu },
    { "cclang::objc_class_stub", 1u, 0xfffu },
    { "cclang::objc_designated_initializer", 1u, 0xfffu },
    { "cclang::objc_direct", 1u, 0xfffu },
    { "cclang::objc_direct_members", 1u, 0xfffu },
    { "cclang::objc_exception", 1u, 0xfffu },
    { "cclang::objc_externally_retained", 1u, 0xfffu },
    { "cclang::objc_gc", 1u, 0xfffu },
    { "cclang::objc_independent_class", 1u, 0xfffu },
    { "cclang::objc_method_family", 1u, 0xfffu },
    { "cclang::objc_non_runtime_protocol", 1u, 0xfffu },
    { "cclang::objc_nonlazy_class", 1u, 0xfffu },
    { "cclang::objc_ownership", 1u, 0xfffu },
    { "cclang::objc_precise_lifetime", 1u, 0xfffu },
    { "cclang::objc_protocol_requires_explicit_implementation", 1u, 0xfffu },
    { "cclang::objc_requires_property_definitions", 1u, 0xfffu },
    { "cclang::objc_requires_super", 1u, 0xfffu },
    { "cclang::objc_returns_inner_pointer", 1u, 0xfffu },
    { "cclang::objc_root_class", 1u, 0xfffu },
    { "cclang::objc_runtime_name", 1u, 0xfffu },
    { "cclang::objc_runtime_visible", 1u, 0xfffu },
    { "cclang::objc_subclassing_restricted", 1u, 0xfffu },
    { "cclang::opencl_constant", 1u, 0xfffu },
    { "cclang::opencl_generic", 1u, 0xfffu },
    { "cclang::opencl_global", 1u, 0xfffu },
    { "cclang::opencl_global_device", 1u, 0xfffu },
    { "cclang::opencl_global_host", 1u, 0xfffu },
    { "cclang::opencl_local", 1u, 0xfffu },
    { "cclang::opencl_private", 1u, 0xfffu },
    { "cclang::optnone", 1u, 0xfffu },
    { "cclang::os_consumed", 1u, 0xfffu },
    { "cclang::os_consumes_this", 1u, 0xfffu },
    { "cclang::os_returns_not_retained", 1u, 0xfffu },
    { "cclang::os_returns_retained", 1u, 0xfffu },
    { "cclang::os_returns_retained_on_non_zero", 1u, 0xfffu },
    { "cclang::os_returns_retained_on_zero", 1u, 0xfffu },
    { "cclang::overflow_behavior", 1u, 0xfffu },
    { "cclang::overloadable", 1u, 0xfffu },
    { "cclang::ownership_holds", 1u, 0xfffu },
    { "cclang::ownership_returns", 1u, 0xfffu },
    { "cclang::ownership_takes", 1u, 0xfffu },
    { "cclang::param_typestate", 1u, 0xfffu },
    { "cclang::pascal", 1u, 0xfffu },
    { "cclang::pass_dynamic_object_size", 1u, 0xfffu },
    { "cclang::pass_object_size", 1u, 0xfffu },
    { "cclang::personality", 1u, 0xfffu },
    { "cclang::pointer_field_protection", 1u, 0xfffu },
    { "cclang::pointer_with_type_tag", 1u, 0xfffu },
    { "cclang::preferred_name", 1u, 0xfffu },
    { "cclang::preferred_type", 1u, 0xfffu },
    { "cclang::preserve_all", 1u, 0xfffu },
    { "cclang::preserve_most", 1u, 0xfffu },
    { "cclang::preserve_none", 1u, 0xfffu },
    { "cclang::pt_guarded_var", 1u, 0xfffu },
    { "cclang::ptrauth_vtable_pointer", 1u, 0xfffu },
    { "cclang::reentrant_capability", 1u, 0xfffu },
    { "cclang::reinitializes", 1u, 0xfffu },
    { "cclang::release_capability", 1u, 0xfffu },
    { "cclang::release_generic_capability", 1u, 0xfffu },
    { "cclang::release_handle", 1u, 0xfffu },
    { "cclang::release_shared_capability", 1u, 0xfffu },
    { "cclang::require_constant_initialization", 1u, 0xfffu },
    { "cclang::require_explicit_initialization", 1u, 0xfffu },
    { "cclang::requires_capability", 1u, 0xfffu },
    { "cclang::requires_shared_capability", 1u, 0xfffu },
    { "cclang::return_typestate", 1u, 0xfffu },
    { "cclang::scoped_lockable", 1u, 0xfffu },
    { "cclang::set_typestate", 1u, 0xfffu },
    { "cclang::shared_capability", 1u, 0xfffu },
    { "cclang::shared_locks_required", 1u, 0xfffu },
    { "cclang::sized_by", 1u, 0xfffu },
    { "cclang::sized_by_or_null", 1u, 0xfffu },
    { "cclang::speculative_load_hardening", 1u, 0xfffu },
    { "cclang::stack_protector_ignore", 1u, 0xfffu },
    { "cclang::standalone_debug", 1u, 0xfffu },
    { "cclang::suppress", 1u, 0xfffu },
    { "cclang::swift_async", 1u, 0xfffu },
    { "cclang::swift_async_context", 1u, 0xfffu },
    { "cclang::swift_async_error", 1u, 0xfffu },
    { "cclang::swift_context", 1u, 0xfffu },
    { "cclang::swift_error_result", 1u, 0xfffu },
    { "cclang::swift_indirect_result", 1u, 0xfffu },
    { "cclang::swiftasynccall", 1u, 0xfffu },
    { "cclang::swiftcall", 1u, 0xfffu },
    { "cclang::sycl_external", 1u, 0xfffu },
    { "cclang::sycl_kernel", 1u, 0xfffu },
    { "cclang::sycl_kernel_entry_point", 1u, 0xfffu },
    { "cclang::sycl_special_class", 1u, 0xfffu },
    { "cclang::test_typestate", 1u, 0xfffu },
    { "cclang::trivial_abi", 1u, 0xfffu },
    { "cclang::try_acquire_capability", 1u, 0xfffu },
    { "cclang::try_acquire_shared_capability", 1u, 0xfffu },
    { "cclang::type_tag_for_datatype", 1u, 0xfffu },
    { "cclang::type_visibility", 1u, 0xfffu },
    { "cclang::unavailable", 1u, 0xfffu },
    { "cclang::uninitialized", 1u, 0xfffu },
    { "cclang::unlock_function", 1u, 0xfffu },
    { "cclang::unsafe_buffer_usage", 1u, 0xfffu },
    { "cclang::use_handle", 1u, 0xfffu },
    { "cclang::using_if_exists", 1u, 0xfffu },
    { "cclang::vecreturn", 1u, 0xfffu },
    { "cclang::vectorcall", 1u, 0xfffu },
    { "cclang::warn_unused_result", 1u, 0xfffu },
    { "cclang::weak_import", 1u, 0xfffu },
    { "cclang::xray_always_instrument", 1u, 0xfffu },
    { "cclang::xray_log_args", 1u, 0xfffu },
    { "cclang::xray_never_instrument", 1u, 0xfffu },
    { "cdeprecated", 201309u, 0xfffu },
    { "cfallthrough", 201603u, 0xfffu },
    { "cgnu::__const", 1u, 0xfffu },
    { "cgnu::abi_tag", 1u, 0xfffu },
    { "cgnu::alias", 1u, 0xfffu },
    { "cgnu::aligned", 1u, 0xfffu },
    { "cgnu::alloc_align", 1u, 0xfffu },
    { "cgnu::alloc_size", 1u, 0xfffu },
    { "cgnu::always_inline", 1u, 0xfffu },
    { "cgnu::artificial", 1u, 0xfffu },
    { "cgnu::assume_aligned", 1u, 0xfffu },
    { "cgnu::cdecl", 1u, 0xfffu },
    { "cgnu::cleanup", 1u, 0xfffu },
    { "cgnu::cold", 1u, 0xfffu },
    { "cgnu::common", 1u, 0xfffu },
    { "cgnu::const", 1u, 0xfffu },
    { "cgnu::constructor", 1u, 0xfffu },
    { "cgnu::deprecated", 1u, 0xfffu },
    { "cgnu::destructor", 1u, 0xfffu },
    { "cgnu::error", 1u, 0xfffu },
    { "cgnu::fallthrough", 1u, 0xfffu },
    { "cgnu::fastcall", 1u, 0xfffu },
    { "cgnu::flatten", 1u, 0xfffu },
    { "cgnu::force_align_arg_pointer", 1u, 0xfffu },
    { "cgnu::format", 1u, 0xfffu },
    { "cgnu::format_arg", 1u, 0xfffu },
    { "cgnu::format_matches", 1u, 0xfffu },
    { "cgnu::function_return", 1u, 0xfffu },
    { "cgnu::gcc_struct", 1u, 0xfffu },
    { "cgnu::gnu_inline", 1u, 0xfffu },
    { "cgnu::hot", 1u, 0xfffu },
    { "cgnu::ifunc", 1u, 0xfffu },
    { "cgnu::init_priority", 1u, 0xfffu },
    { "cgnu::interrupt", 1u, 0xfffu },
    { "cgnu::leaf", 1u, 0xfffu },
    { "cgnu::malloc", 1u, 0xfffu },
    { "cgnu::may_alias", 1u, 0xfffu },
    { "cgnu::mode", 1u, 0xfffu },
    { "cgnu::model", 1u, 0xfffu },
    { "cgnu::ms_abi", 1u, 0xfffu },
    { "cgnu::ms_struct", 1u, 0xfffu },
    { "cgnu::naked", 1u, 0xfffu },
    { "cgnu::no_address_safety_analysis", 1u, 0xfffu },
    { "cgnu::no_caller_saved_registers", 1u, 0xfffu },
    { "cgnu::no_instrument_function", 1u, 0xfffu },
    { "cgnu::no_profile_instrument_function", 1u, 0xfffu },
    { "cgnu::no_randomize_layout", 1u, 0xfffu },
    { "cgnu::no_sanitize", 1u, 0xfffu },
    { "cgnu::no_sanitize_address", 1u, 0xfffu },
    { "cgnu::no_sanitize_thread", 1u, 0xfffu },
    { "cgnu::no_split_stack", 1u, 0xfffu },
    { "cgnu::no_stack_protector", 1u, 0xfffu },
    { "cgnu::nocf_check", 1u, 0xfffu },
    { "cgnu::nocommon", 1u, 0xfffu },
    { "cgnu::nodebug", 1u, 0xfffu },
    { "cgnu::noinline", 1u, 0xfffu },
    { "cgnu::nonnull", 1u, 0xfffu },
    { "cgnu::nonstring", 1u, 0xfffu },
    { "cgnu::noreturn", 1u, 0xfffu },
    { "cgnu::nothrow", 1u, 0xfffu },
    { "cgnu::packed", 1u, 0xfffu },
    { "cgnu::patchable_function_entry", 1u, 0xfffu },
    { "cgnu::pcs", 1u, 0xfffu },
    { "cgnu::pure", 1u, 0xfffu },
    { "cgnu::randomize_layout", 1u, 0xfffu },
    { "cgnu::regcall", 1u, 0xfffu },
    { "cgnu::regparm", 1u, 0xfffu },
    { "cgnu::retain", 1u, 0xfffu },
    { "cgnu::returns_nonnull", 1u, 0xfffu },
    { "cgnu::returns_twice", 1u, 0xfffu },
    { "cgnu::section", 1u, 0xfffu },
    { "cgnu::selectany", 1u, 0xfffu },
    { "cgnu::sentinel", 1u, 0xfffu },
    { "cgnu::stdcall", 1u, 0xfffu },
    { "cgnu::sysv_abi", 1u, 0xfffu },
    { "cgnu::target", 1u, 0xfffu },
    { "cgnu::target_clones", 1u, 0xfffu },
    { "cgnu::thiscall", 1u, 0xfffu },
    { "cgnu::tls_model", 1u, 0xfffu },
    { "cgnu::transparent_union", 1u, 0xfffu },
    { "cgnu::unused", 1u, 0xfffu },
    { "cgnu::used", 1u, 0xfffu },
    { "cgnu::vector_size", 1u, 0xfffu },
    { "cgnu::visibility", 1u, 0xfffu },
    { "cgnu::warn_unused", 1u, 0xfffu },
    { "cgnu::warn_unused_result", 1u, 0xfffu },
    { "cgnu::warning", 1u, 0xfffu },
    { "cgnu::weak", 1u, 0xfffu },
    { "cgnu::weakref", 1u, 0xfffu },
    { "cgnu::zero_call_used_regs", 1u, 0xfffu },
    { "cgsl::Owner", 1u, 0xfffu },
    { "cgsl::Pointer", 1u, 0xfffu },
    { "cgsl::suppress", 1u, 0xfffu },
    { "chlsl::contained_type", 1u, 0xfffu },
    { "chlsl::dimension", 1u, 0xfffu },
    { "chlsl::is_array", 1u, 0xfffu },
    { "chlsl::is_counter", 1u, 0xfffu },
    { "chlsl::is_rov", 1u, 0xfffu },
    { "chlsl::raw_buffer", 1u, 0xfffu },
    { "chlsl::resource_class", 1u, 0xfffu },
    { "clikely", 201803u, 0xfffu },
    { "cmaybe_unused", 201603u, 0xfffu },
    { "cmsvc::constexpr", 1u, 0xfffu },
    { "cmsvc::forceinline", 1u, 0xfffu },
    { "cmsvc::forceinline_calls", 1u, 0xfffu },
    { "cmsvc::noinline", 1u, 0xfffu },
    { "cno_unique_address", 201803u, 0xfffu },
    { "cnodiscard", 201907u, 0xfffu },
    { "cnoreturn", 200809u, 0xfffu },
    { "comp::assume", 1u, 0xfffu },
    { "cunlikely", 201803u, 0xfffu },
    { "cvk::binding", 1u, 0xfffu },
    { "cvk::constant_id", 1u, 0xfffu },
    { "cvk::ext_builtin_input", 1u, 0xfffu },
    { "cvk::ext_builtin_output", 1u, 0xfffu },
    { "cvk::location", 1u, 0xfffu },
    { "cvk::push_constant", 1u, 0xfffu },
    { "earc_cf_code_audited", 1u, 0xfffu },
    { "eassume_nonnull", 1u, 0xfffu },
    { "eattribute_analyzer_noreturn", 1u, 0xfffu },
    { "eattribute_availability", 1u, 0xfffu },
    { "eattribute_availability_app_extension", 1u, 0xfffu },
    { "eattribute_availability_driverkit", 1u, 0xfffu },
    { "eattribute_availability_in_templates", 1u, 0xfffu },
    { "eattribute_availability_swift", 1u, 0xfffu },
    { "eattribute_availability_tvos", 1u, 0xfffu },
    { "eattribute_availability_watchos", 1u, 0xfffu },
    { "eattribute_availability_with_message", 1u, 0xfffu },
    { "eattribute_availability_with_replacement", 1u, 0xfffu },
    { "eattribute_availability_with_strict", 1u, 0xfffu },
    { "eattribute_availability_with_version_underscores", 1u, 0xfffu },
    { "eattribute_cf_consumed", 1u, 0xfffu },
    { "eattribute_cf_returns_not_retained", 1u, 0xfffu },
    { "eattribute_cf_returns_on_parameters", 1u, 0xfffu },
    { "eattribute_cf_returns_retained", 1u, 0xfffu },
    { "eattribute_deprecated_with_message", 1u, 0xfffu },
    { "eattribute_deprecated_with_replacement", 1u, 0xfffu },
    { "eattribute_diagnose_if_objc", 1u, 0xfffu },
    { "eattribute_ext_vector_type", 1u, 0xfffu },
    { "eattribute_ns_consumed", 1u, 0xfffu },
    { "eattribute_ns_consumes_self", 1u, 0xfffu },
    { "eattribute_ns_returns_not_retained", 1u, 0xfffu },
    { "eattribute_ns_returns_retained", 1u, 0xfffu },
    { "eattribute_objc_ivar_unused", 1u, 0xfffu },
    { "eattribute_objc_method_family", 1u, 0xfffu },
    { "eattribute_overloadable", 1u, 0xfffu },
    { "eattribute_unavailable_with_message", 1u, 0xfffu },
    { "eattribute_unused_on_fields", 1u, 0xfffu },
    { "ec_alignas", 1u, 0xfffu },
    { "ec_alignof", 1u, 0xfffu },
    { "ec_atomic", 1u, 0xfffu },
    { "ec_attributes", 1u, 0xfffu },
    { "ec_fixed_enum", 1u, 0xfffu },
    { "ec_generic_selection_with_controlling_type", 1u, 0xfffu },
    { "ec_generic_selections", 1u, 0xfffu },
    { "ec_static_assert", 1u, 0xfffu },
    { "ec_thread_local", 1u, 0xfffu },
    { "ec_thread_safety_attributes", 1u, 0xfffu },
    { "eclang_atomic_attributes", 1u, 0xfffu },
    { "ecxx_access_control_sfinae", 1u, 0xfffu },
    { "ecxx_aggregate_nsdmi", 1u, 0xffcu },
    { "ecxx_alias_templates", 1u, 0xfffu },
    { "ecxx_alignas", 1u, 0xfffu },
    { "ecxx_alignof", 1u, 0xfffu },
    { "ecxx_atomic", 1u, 0xfffu },
    { "ecxx_attributes", 1u, 0xfffu },
    { "ecxx_attributes_on_using_declarations", 1u, 0xfffu },
    { "ecxx_auto_type", 1u, 0xfffu },
    { "ecxx_binary_literals", 1u, 0xfffu },
    { "ecxx_constexpr", 1u, 0xfffu },
    { "ecxx_constexpr_string_builtins", 1u, 0xfffu },
    { "ecxx_contextual_conversions", 1u, 0xffcu },
    { "ecxx_decltype", 1u, 0xfffu },
    { "ecxx_decltype_auto", 1u, 0xffcu },
    { "ecxx_decltype_incomplete_return_types", 1u, 0xfffu },
    { "ecxx_default_function_template_args", 1u, 0xfffu },
    { "ecxx_defaulted_functions", 1u, 0xfffu },
    { "ecxx_delegating_constructors", 1u, 0xfffu },
    { "ecxx_deleted_functions", 1u, 0xfffu },
    { "ecxx_exceptions", 1u, 0xfffu },
    { "ecxx_explicit_conversions", 1u, 0xfffu },
    { "ecxx_explicit_this_parameter", 1u, 0xf00u },
    { "ecxx_fixed_enum", 1u, 0xfffu },
    { "ecxx_generalized_initializers", 1u, 0xfffu },
    { "ecxx_generalized_nttp", 1u, 0xfc0u },
    { "ecxx_generic_lambdas", 1u, 0xffcu },
    { "ecxx_implicit_moves", 1u, 0xfffu },
    { "ecxx_inheriting_constructors", 1u, 0xfffu },
    { "ecxx_init_captures", 1u, 0xfffu },
    { "ecxx_inline_namespaces", 1u, 0xfffu },
    { "ecxx_lambdas", 1u, 0xfffu },
    { "ecxx_local_type_template_args", 1u, 0xfffu },
    { "ecxx_noexcept", 1u, 0xfffu },
    { "ecxx_nonstatic_member_init", 1u, 0xfffu },
    { "ecxx_nullptr", 1u, 0xfffu },
    { "ecxx_override_control", 1u, 0xfffu },
    { "ecxx_range_for", 1u, 0xfffu },
    { "ecxx_raw_string_literals", 1u, 0xfffu },
    { "ecxx_reference_qualified_functions", 1u, 0xfffu },
    { "ecxx_relaxed_constexpr", 1u, 0xffcu },
    { "ecxx_return_type_deduction", 1u, 0xffcu },
    { "ecxx_rtti", 1u, 0xfffu },
    { "ecxx_rvalue_references", 1u, 0xfffu },
    { "ecxx_static_assert", 1u, 0xfffu },
    { "ecxx_strong_enums", 1u, 0xfffu },
    { "ecxx_thread_local", 1u, 0xfffu },
    { "ecxx_trailing_return", 1u, 0xfffu },
    { "ecxx_type_aware_allocators", 1u, 0xfffu },
    { "ecxx_unicode_literals", 1u, 0xfffu },
    { "ecxx_unrestricted_unions", 1u, 0xfffu },
    { "ecxx_user_literals", 1u, 0xfffu },
    { "ecxx_variable_templates", 1u, 0xfffu },
    { "ecxx_variadic_templates", 1u, 0xfffu },
    { "edatasizeof", 1u, 0xfffu },
    { "eenumerator_attributes", 1u, 0xfffu },
    { "eext_vector_type_boolean", 1u, 0xfffu },
    { "egnu_asm", 1u, 0xfffu },
    { "egnu_asm_constexpr_strings", 1u, 0xfffu },
    { "egnu_asm_goto_with_outputs", 1u, 0xfffu },
    { "egnu_asm_goto_with_outputs_full", 1u, 0xfffu },
    { "ehas_nothrow_assign", 1u, 0xfffu },
    { "ehas_nothrow_constructor", 1u, 0xfffu },
    { "ehas_nothrow_copy", 1u, 0xfffu },
    { "ehas_trivial_assign", 1u, 0xfffu },
    { "ehas_trivial_constructor", 1u, 0xfffu },
    { "ehas_trivial_copy", 1u, 0xfffu },
    { "ehas_trivial_destructor", 1u, 0xfffu },
    { "ehas_virtual_destructor", 1u, 0xfffu },
    { "eis_abstract", 1u, 0xfffu },
    { "eis_base_of", 1u, 0xfffu },
    { "eis_class", 1u, 0xfffu },
    { "eis_constructible", 1u, 0xfffu },
    { "eis_convertible_to", 1u, 0xfffu },
    { "eis_empty", 1u, 0xfffu },
    { "eis_enum", 1u, 0xfffu },
    { "eis_final", 1u, 0xfffu },
    { "eis_literal", 1u, 0xfffu },
    { "eis_pod", 1u, 0xfffu },
    { "eis_polymorphic", 1u, 0xfffu },
    { "eis_standard_layout", 1u, 0xfffu },
    { "eis_trivial", 1u, 0xfffu },
    { "eis_trivially_assignable", 1u, 0xfffu },
    { "eis_trivially_constructible", 1u, 0xfffu },
    { "eis_trivially_copyable", 1u, 0xfffu },
    { "eis_union", 1u, 0xfffu },
    { "ematrix_types_scalar_division", 1u, 0xfffu },
    { "enullability", 1u, 0xfffu },
    { "enullability_nullable_result", 1u, 0xfffu },
    { "enullability_on_arrays", 1u, 0xfffu },
    { "enullability_on_classes", 1u, 0xfffu },
    { "eobjc_arc_fields", 1u, 0xfffu },
    { "eobjc_bool", 1u, 0xfffu },
    { "eobjc_bridge_id", 1u, 0xfffu },
    { "eobjc_bridge_id_on_typedefs", 1u, 0xfffu },
    { "eobjc_c_static_assert", 1u, 0xfffu },
    { "eobjc_cxx_static_assert", 1u, 0xfffu },
    { "eobjc_nonfragile_abi", 1u, 0xfffu },
    { "eobjc_property_explicit_atomic", 1u, 0xfffu },
    { "eobjc_protocol_qualifier_mangling", 1u, 0xfffu },
    { "eobjc_subscripting", 1u, 0xfffu },
    { "eobjc_weak_class", 1u, 0xfffu },
    { "eoverloadable_unmarked", 1u, 0xfffu },
    { "eownership_holds", 1u, 0xfffu },
    { "eownership_returns", 1u, 0xfffu },
    { "eownership_takes", 1u, 0xfffu },
    { "epragma_clang_attribute_external_declaration", 1u, 0xfffu },
    { "epragma_clang_attribute_namespaces", 1u, 0xfffu },
    { "epragma_stdc_cx_limited_range", 1u, 0xfffu },
    { "estatement_attributes_with_gnu_syntax", 1u, 0xfffu },
    { "eswiftasynccc", 1u, 0xfffu },
    { "eswiftcc", 1u, 0xfffu },
    { "etls", 1u, 0xfffu },
    { "eundefined_behavior_sanitizer_finegrained_feature_checks", 1u, 0xfffu },
    { "eunderlying_type", 1u, 0xfffu },
    { "farc_cf_code_audited", 1u, 0xfffu },
    { "fassume_nonnull", 1u, 0xfffu },
    { "fattribute_analyzer_noreturn", 1u, 0xfffu },
    { "fattribute_availability", 1u, 0xfffu },
    { "fattribute_availability_app_extension", 1u, 0xfffu },
    { "fattribute_availability_driverkit", 1u, 0xfffu },
    { "fattribute_availability_in_templates", 1u, 0xfffu },
    { "fattribute_availability_swift", 1u, 0xfffu },
    { "fattribute_availability_tvos", 1u, 0xfffu },
    { "fattribute_availability_watchos", 1u, 0xfffu },
    { "fattribute_availability_with_message", 1u, 0xfffu },
    { "fattribute_availability_with_replacement", 1u, 0xfffu },
    { "fattribute_availability_with_strict", 1u, 0xfffu },
    { "fattribute_availability_with_version_underscores", 1u, 0xfffu },
    { "fattribute_cf_consumed", 1u, 0xfffu },
    { "fattribute_cf_returns_not_retained", 1u, 0xfffu },
    { "fattribute_cf_returns_on_parameters", 1u, 0xfffu },
    { "fattribute_cf_returns_retained", 1u, 0xfffu },
    { "fattribute_deprecated_with_message", 1u, 0xfffu },
    { "fattribute_deprecated_with_replacement", 1u, 0xfffu },
    { "fattribute_diagnose_if_objc", 1u, 0xfffu },
    { "fattribute_ext_vector_type", 1u, 0xfffu },
    { "fattribute_ns_consumed", 1u, 0xfffu },
    { "fattribute_ns_consumes_self", 1u, 0xfffu },
    { "fattribute_ns_returns_not_retained", 1u, 0xfffu },
    { "fattribute_ns_returns_retained", 1u, 0xfffu },
    { "fattribute_objc_ivar_unused", 1u, 0xfffu },
    { "fattribute_objc_method_family", 1u, 0xfffu },
    { "fattribute_overloadable", 1u, 0xfffu },
    { "fattribute_unavailable_with_message", 1u, 0xfffu },
    { "fattribute_unused_on_fields", 1u, 0xfffu },
    { "fc_thread_safety_attributes", 1u, 0xfffu },
    { "fclang_atomic_attributes", 1u, 0xfffu },
    { "fcxx_access_control_sfinae", 1u, 0xfffu },
    { "fcxx_aggregate_nsdmi", 1u, 0xffcu },
    { "fcxx_alias_templates", 1u, 0xfffu },
    { "fcxx_alignas", 1u, 0xfffu },
    { "fcxx_alignof", 1u, 0xfffu },
    { "fcxx_atomic", 1u, 0xfffu },
    { "fcxx_attributes", 1u, 0xfffu },
    { "fcxx_auto_type", 1u, 0xfffu },
    { "fcxx_binary_literals", 1u, 0xffcu },
    { "fcxx_constexpr", 1u, 0xfffu },
    { "fcxx_constexpr_string_builtins", 1u, 0xfffu },
    { "fcxx_contextual_conversions", 1u, 0xffcu },
    { "fcxx_decltype", 1u, 0xfffu },
    { "fcxx_decltype_auto", 1u, 0xffcu },
    { "fcxx_decltype_incomplete_return_types", 1u, 0xfffu },
    { "fcxx_default_function_template_args", 1u, 0xfffu },
    { "fcxx_defaulted_functions", 1u, 0xfffu },
    { "fcxx_delegating_constructors", 1u, 0xfffu },
    { "fcxx_deleted_functions", 1u, 0xfffu },
    { "fcxx_exceptions", 1u, 0xfffu },
    { "fcxx_explicit_conversions", 1u, 0xfffu },
    { "fcxx_generalized_initializers", 1u, 0xfffu },
    { "fcxx_generic_lambdas", 1u, 0xffcu },
    { "fcxx_implicit_moves", 1u, 0xfffu },
    { "fcxx_inheriting_constructors", 1u, 0xfffu },
    { "fcxx_init_captures", 1u, 0xffcu },
    { "fcxx_inline_namespaces", 1u, 0xfffu },
    { "fcxx_lambdas", 1u, 0xfffu },
    { "fcxx_local_type_template_args", 1u, 0xfffu },
    { "fcxx_noexcept", 1u, 0xfffu },
    { "fcxx_nonstatic_member_init", 1u, 0xfffu },
    { "fcxx_nullptr", 1u, 0xfffu },
    { "fcxx_override_control", 1u, 0xfffu },
    { "fcxx_range_for", 1u, 0xfffu },
    { "fcxx_raw_string_literals", 1u, 0xfffu },
    { "fcxx_reference_qualified_functions", 1u, 0xfffu },
    { "fcxx_relaxed_constexpr", 1u, 0xffcu },
    { "fcxx_return_type_deduction", 1u, 0xffcu },
    { "fcxx_rtti", 1u, 0xfffu },
    { "fcxx_rvalue_references", 1u, 0xfffu },
    { "fcxx_static_assert", 1u, 0xfffu },
    { "fcxx_strong_enums", 1u, 0xfffu },
    { "fcxx_thread_local", 1u, 0xfffu },
    { "fcxx_trailing_return", 1u, 0xfffu },
    { "fcxx_unicode_literals", 1u, 0xfffu },
    { "fcxx_unrestricted_unions", 1u, 0xfffu },
    { "fcxx_user_literals", 1u, 0xfffu },
    { "fcxx_variable_templates", 1u, 0xffcu },
    { "fcxx_variadic_templates", 1u, 0xfffu },
    { "fenumerator_attributes", 1u, 0xfffu },
    { "fext_vector_type_boolean", 1u, 0xfffu },
    { "fhas_nothrow_assign", 1u, 0xfffu },
    { "fhas_nothrow_constructor", 1u, 0xfffu },
    { "fhas_nothrow_copy", 1u, 0xfffu },
    { "fhas_trivial_assign", 1u, 0xfffu },
    { "fhas_trivial_constructor", 1u, 0xfffu },
    { "fhas_trivial_copy", 1u, 0xfffu },
    { "fhas_trivial_destructor", 1u, 0xfffu },
    { "fhas_virtual_destructor", 1u, 0xfffu },
    { "fis_abstract", 1u, 0xfffu },
    { "fis_base_of", 1u, 0xfffu },
    { "fis_class", 1u, 0xfffu },
    { "fis_constructible", 1u, 0xfffu },
    { "fis_convertible_to", 1u, 0xfffu },
    { "fis_empty", 1u, 0xfffu },
    { "fis_enum", 1u, 0xfffu },
    { "fis_final", 1u, 0xfffu },
    { "fis_literal", 1u, 0xfffu },
    { "fis_pod", 1u, 0xfffu },
    { "fis_polymorphic", 1u, 0xfffu },
    { "fis_standard_layout", 1u, 0xfffu },
    { "fis_trivial", 1u, 0xfffu },
    { "fis_trivially_assignable", 1u, 0xfffu },
    { "fis_trivially_constructible", 1u, 0xfffu },
    { "fis_trivially_copyable", 1u, 0xfffu },
    { "fis_union", 1u, 0xfffu },
    { "fnullability", 1u, 0xfffu },
    { "fnullability_nullable_result", 1u, 0xfffu },
    { "fnullability_on_arrays", 1u, 0xfffu },
    { "fnullability_on_classes", 1u, 0xfffu },
    { "fobjc_arc_fields", 1u, 0xfffu },
    { "fobjc_bool", 1u, 0xfffu },
    { "fobjc_bridge_id", 1u, 0xfffu },
    { "fobjc_bridge_id_on_typedefs", 1u, 0xfffu },
    { "fobjc_cxx_static_assert", 1u, 0xfffu },
    { "fobjc_nonfragile_abi", 1u, 0xfffu },
    { "fobjc_property_explicit_atomic", 1u, 0xfffu },
    { "fobjc_protocol_qualifier_mangling", 1u, 0xfffu },
    { "fobjc_subscripting", 1u, 0xfffu },
    { "fobjc_weak_class", 1u, 0xfffu },
    { "fownership_holds", 1u, 0xfffu },
    { "fownership_returns", 1u, 0xfffu },
    { "fownership_takes", 1u, 0xfffu },
    { "fpragma_stdc_cx_limited_range", 1u, 0xfffu },
    { "ftls", 1u, 0xfffu },
    { "fundefined_behavior_sanitizer_finegrained_feature_checks", 1u, 0xfffu },
    { "funderlying_type", 1u, 0xfffu },
    { "ngnu", 1u, 0xfffu },
    { "olinux", 1u, 0xfffu },
    { "tamd64", 1u, 0xfffu },
    { "tx86_64", 1u, 0xfffu },
    { "vpc", 1u, 0xfffu },
    { "w-Wbitfield-enum-conversion", 1u, 0xfffu },
    { "w-Wc++17-extensions", 1u, 0xfffu },
    { "w-Wc++1z-extensions", 1u, 0xfffu },
    { "w-Wc++98-compat", 1u, 0xfffu },
    { "w-Wc++98-compat-pedantic", 1u, 0xfffu },
    { "w-Wcast-qual", 1u, 0xfffu },
    { "w-Wdeprecated-copy", 1u, 0xfffu },
    { "w-Wdeprecated-declarations", 1u, 0xfffu },
    { "w-Wgcc-compat", 1u, 0xfffu },
    { "w-Wheader-hygiene", 1u, 0xfffu },
    { "w-Wimplicit-fallthrough", 1u, 0xfffu },
    { "w-Wold-style-cast", 1u, 0xfffu },
    { "w-Wpedantic", 1u, 0xfffu },
    { "w-Wregister", 1u, 0xfffu },
    { "w-Wsign-compare", 1u, 0xfffu },
    { "w-Wunknown-attributes", 1u, 0xfffu },
    { "w-Wunknown-pragmas", 1u, 0xfffu },
    { "w-Wunnecessary-virtual-specifier", 1u, 0xfffu },
    { "w-Wunused-function", 1u, 0xfffu },
    { "w-Wvariadic-macros", 1u, 0xfffu },
    { "x__builtin_fmax", 1u, 0xfffu },
    { "x__builtin_fmaxf", 1u, 0xfffu },
    { "x__builtin_fmaxl", 1u, 0xfffu },
};
