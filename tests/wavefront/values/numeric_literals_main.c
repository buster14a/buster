// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints every value of numeric_literals.c; the values suite builds this with clang.
#include <stdio.h>

extern const char *const nl_spellings[7];
unsigned long long nl_decimal(void);
unsigned long long nl_radix(void);
unsigned long long nl_suffixes(void);
double nl_suffix_floats(void);
double nl_legacy_decimal(void);
double nl_hex_floats(void);
double nl_long_exponent(void);
double nl_long_no_dot(void);
long double nl_long_suffix(void);
long double nl_long_macro(void);
int nl_long_types(void);
double nl_macro_exp(void);
int nl_after_skipped(void);

int main(void)
{
    printf("decimal %llu\n", nl_decimal());
    printf("radix %llu\n", nl_radix());
    printf("suffixes %llu\n", nl_suffixes());
    printf("floats %.17g %.17g %.17g %.17g %d\n", nl_suffix_floats(), nl_legacy_decimal(), nl_hex_floats(), nl_macro_exp(), nl_after_skipped());
    printf("long %d %.17g %.17g %La %La\n", nl_long_types(), nl_long_exponent(), nl_long_no_dot(), nl_long_suffix(), nl_long_macro());
    for (unsigned i = 0; i < 7; i += 1)
    {
        printf("spelling %u %s\n", i, nl_spellings[i]);
    }
    return 0;
}
