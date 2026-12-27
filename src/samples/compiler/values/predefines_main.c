// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
#include <float.h>
#include <stdio.h>

extern const int pd_values[];
extern const unsigned pd_value_count;
extern const int pd_float_h_values[];
extern const unsigned pd_float_h_count;
extern const long double pd_ldbl_values[];
extern const unsigned pd_ldbl_value_count;
extern const long double pd_ldbl_float_h_values[];
extern const unsigned pd_ldbl_float_h_count;
extern const char* const pd_ldbl_spellings[];
extern const unsigned pd_ldbl_spelling_count;
unsigned long pd_char32_size(void);
int pd_char32_is_unsigned_int(void);
double pd_point_one_plus_point_two(void);
int pd_ldbl_type(void);
const char* pd_target(void);

int main(void)
{
    for (unsigned i = 0; i < pd_value_count; i += 1)
    {
        printf("v%u=%d\n", i, pd_values[i]);
    }
    for (unsigned i = 0; i < pd_float_h_count; i += 1)
    {
        printf("f%u=%d\n", i, pd_float_h_values[i]);
    }
    for (unsigned i = 0; i < pd_ldbl_value_count; i += 1)
    {
        printf("ld%u=%La\n", i, pd_ldbl_values[i]);
    }
    for (unsigned i = 0; i < pd_ldbl_float_h_count; i += 1)
    {
        printf("ldf%u=%La\n", i, pd_ldbl_float_h_values[i]);
    }
    for (unsigned i = 0; i < pd_ldbl_spelling_count; i += 1)
    {
        printf("lds%u=%s\n", i, pd_ldbl_spellings[i]);
    }
    printf("char32=%lu/%d target=%s dbl=%.*g ldbl=%d\n", pd_char32_size(), pd_char32_is_unsigned_int(), pd_target(),
           DBL_DECIMAL_DIG, pd_point_one_plus_point_two(), pd_ldbl_type());
    return 0;
}
