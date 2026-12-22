// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints every value of func_name.c; the values suite builds this with clang.

#include <stddef.h>
#include <stdio.h>

const char *fn_plain(void);
const char *fn_function(void);
const char *fn_with_params(int x, const char *fallback);
const char *fn_static_initializer_name(void);
int fn_type_checks(void);
int fn_scope_checks(void);
int fn_static_init_checks(void);
int fn_size_constant_contexts(void);
int fn_block_static_checks(void);
int fn_macro_checks(void);
int fn_distinct_a(void);
int fn_distinct_b(void);
int fn_pretty_checks(void);
int this_is_a_long_function_name_for_the_wavefront_func_name_semantics_slice_5561(void);

int main(void)
{
    printf("plain [%s]\n", fn_plain());
    printf("function [%s]\n", fn_function());
    printf("params [%s] [%s]\n", fn_with_params(1, "bad"), fn_with_params(0, "fallback"));
    printf("static-name [%s]\n", fn_static_initializer_name());
    printf("type %d scope %d static %d consts %d block %d macro %d distinct %d %d pretty %d long %d\n",
           fn_type_checks(), fn_scope_checks(), fn_static_init_checks(), fn_size_constant_contexts(),
           fn_block_static_checks(), fn_macro_checks(), fn_distinct_a(), fn_distinct_b(), fn_pretty_checks(),
           this_is_a_long_function_name_for_the_wavefront_func_name_semantics_slice_5561());
    return 0;
}
