// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
#include <float.h>
#include <stdio.h>

extern const int pd_values[];
extern const unsigned pd_value_count;
extern const int pd_float_h_values[];
extern const unsigned pd_float_h_count;
unsigned long pd_char32_size(void);
int pd_char32_is_unsigned_int(void);
double pd_point_one_plus_point_two(void);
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
    printf("char32=%lu/%d target=%s dbl=%.*g\n", pd_char32_size(), pd_char32_is_unsigned_int(), pd_target(),
           DBL_DECIMAL_DIG, pd_point_one_plus_point_two());
    return 0;
}
