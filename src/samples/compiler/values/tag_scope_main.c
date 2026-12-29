// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints every function of tag_scope.c; the values suite builds this with clang.

#include <stdio.h>

struct tag
{
    int v;
};

long ts_local_struct_size(void);
long ts_local_union_size(void);
long ts_inner_block_shadow(void);
long ts_pointer_parameter(struct tag* p);
long ts_file_types_unchanged(void);
long ts_lazy_local_shadow(void);
long ts_lazy_file_after(void);
long ts_before_and_after_block(void);
long ts_forward_local(void);
long ts_declared_again(void);
long ts_union_declared_again(void);
long ts_enum_tag_shadow(void);
long ts_nested_definition(void);
long ts_defined_in_braces(void);
long ts_read_again(long x);
long ts_braces_of_the_function_before(long x);
long ts_braces_of_the_function_behind(long x);
long ts_member_of_a_cast(long x);

int main(void)
{
    struct tag o = { 30 };
    printf("local %ld %ld\n", ts_local_struct_size(), ts_local_union_size());
    printf("inner %ld\n", ts_inner_block_shadow());
    printf("pointer %ld\n", ts_pointer_parameter(&o));
    printf("file %ld\n", ts_file_types_unchanged());
    printf("lazy %ld %ld\n", ts_lazy_local_shadow(), ts_lazy_file_after());
    printf("block %ld\n", ts_before_and_after_block());
    printf("forward %ld\n", ts_forward_local());
    printf("again %ld %ld\n", ts_declared_again(), ts_union_declared_again());
    printf("enum %ld\n", ts_enum_tag_shadow());
    printf("nested %ld\n", ts_nested_definition());
    printf("braces %ld\n", ts_defined_in_braces());
    printf("again %ld %ld\n", ts_read_again(0), ts_read_again(1));
    printf("functions %ld %ld\n", ts_braces_of_the_function_before(1), ts_braces_of_the_function_behind(1));
    printf("member %ld\n", ts_member_of_a_cast(1));
    return 0;
}
