// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints every function of enum_scope.c; the values suite builds this with clang.

#include <stdio.h>

long es_first(void);
long es_second(void);
long es_no_param(void);
long es_after_no_param(void);
long es_variables_and_blocks(void);
long es_typedef_block(void);
long es_nested_blocks(void);
long es_array_sizes(void);
long es_for_body(void);
long es_cross_function(void);
long es_cross_function_use(void);

int main(void)
{
    printf("first %ld\n", es_first());
    printf("second %ld\n", es_second());
    printf("no_param %ld %ld\n", es_no_param(), es_after_no_param());
    printf("variables %ld\n", es_variables_and_blocks());
    printf("typedef %ld\n", es_typedef_block());
    printf("nested %ld\n", es_nested_blocks());
    printf("arrays %ld\n", es_array_sizes());
    printf("for_body %ld\n", es_for_body());
    printf("cross %ld %ld\n", es_cross_function(), es_cross_function_use());
    return 0;
}
