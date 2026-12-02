// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

void *limit(void) __attribute__((assume_aligned(1ULL << 32)));
void *signed_minimum(void) __attribute__((assume_aligned(-2147483647 - 1)));
void *signed_wide_minimum(void) __attribute__((assume_aligned(-9223372036854775807LL - 1)));
void *signed_bitint_minimum(void)
    __attribute__((assume_aligned((signed _BitInt(129))((unsigned _BitInt(129))1 << 128))));
void *large_offset(void) __attribute__((assume_aligned(8, 1ULL << 63)));
void *bitint_offset(void) __attribute__((assume_aligned(8, (unsigned _BitInt(575))1 << 550)));
__attribute__((assume_aligned(8, -1))) void *defined(void) { return 0; }

#ifndef VALID_ONLY
int variable_offset;
void *next_power(void) __attribute__((assume_aligned(1ULL << 33)));
void *int128_power(void) __attribute__((assume_aligned((unsigned __int128)1 << 100)));
void *bitint_power(void) __attribute__((assume_aligned((unsigned _BitInt(575))1 << 550)));
void *bitint_multi(void) __attribute__((assume_aligned(((unsigned _BitInt(575))1 << 550) + 1)));
void *bitint_zero(void) __attribute__((assume_aligned((unsigned _BitInt(256))0)));
void *bad_offset(void) __attribute__((assume_aligned(1ULL << 33, variable_offset)));
void *one_nonconstant(void) __attribute__((assume_aligned(variable_offset)));
void *first_nonconstant(void) __attribute__((assume_aligned(8., 1)));
void *unbound_offset(void) __attribute__((assume_aligned(1ULL << 33, missing)));
void *bad_alignment_first(void) __attribute__((assume_aligned(5, variable_offset)));
void *wrong_count(void) __attribute__((assume_aligned(1ULL << 33, 0, 1)));
int wrong_result(void) __attribute__((assume_aligned(1ULL << 33)));
int wrong_subject __attribute__((assume_aligned(1ULL << 33)));
[[gnu::assume_aligned(1ULL << 33)]] void *c23_spelling(void);
#define ASSUME_ALIGNMENT(n) __attribute__((assume_aligned(n)))
void *macro_spelling(void) ASSUME_ALIGNMENT(1ULL << 33);
#endif
