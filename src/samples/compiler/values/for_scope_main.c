// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints every function of for_scope.c; the values suite builds this with clang.

#include <stdio.h>

long fs_for_body_shadow(void);
long fs_nested_blocks(void);
long fs_while_body(void);
long fs_non_braced(void);
long fs_multiple_init(void);
long fs_break_continue(void);
long fs_pointer_loop(void);
long fs_nested_for(void);
long fs_long_and_unsigned(void);
long fs_after_loop_scope(void);
long fs_extension(void);
long fs_do_variable(int n);
long fs_do_enumerator_and_tag(int n);
long fs_do_continue(int n);
long fs_do_nested(int n);

int main(void)
{
    printf("shadow %ld\n", fs_for_body_shadow());
    printf("nested_blocks %ld\n", fs_nested_blocks());
    printf("while %ld\n", fs_while_body());
    printf("non_braced %ld\n", fs_non_braced());
    printf("multiple_init %ld\n", fs_multiple_init());
    printf("break_continue %ld\n", fs_break_continue());
    printf("pointer %ld\n", fs_pointer_loop());
    printf("nested_for %ld\n", fs_nested_for());
    printf("long_unsigned %ld\n", fs_long_and_unsigned());
    printf("after_loop %ld\n", fs_after_loop_scope());
    printf("extension %ld\n", fs_extension());
    printf("do_variable %ld\n", fs_do_variable(3));
    printf("do_enumerator_and_tag %ld\n", fs_do_enumerator_and_tag(2));
    printf("do_continue %ld\n", fs_do_continue(4));
    printf("do_nested %ld\n", fs_do_nested(7));
    return 0;
}
