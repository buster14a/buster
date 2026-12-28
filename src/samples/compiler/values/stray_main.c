// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints every object's bytes and every function's value of stray.c; the values suite builds this with clang.
#include <stdio.h>

extern const char st_str[6];
extern const char st_str_at[];
extern const char st_str_tight[];
extern const char st_str_tick[];
extern const char st_str_pair[];
extern const char st_str_raw_drop[];
extern const char st_str_x[];
extern const char st_str_x_drop[];
extern const char st_raw_escape[];
extern const char st_raw_newline[];
extern const char st_raw_number[];
extern const char st_raw_name[];
extern const char st_raw_pair[];
extern const char st_raw_wide[];
extern const char st_raw_blank[];
extern const char st_raw_char[];
extern const char st_raw_nested[];
extern const char st_raw_body[];
extern const char st_raw_digraph[];
extern int st_str_size;
extern int st_char_at;
extern int st_char_tick;
extern int st_char_bs;
extern int st_live;
extern int st_if_drop;
extern int st_drop;
extern int st_outer;
extern int st_blank_splice;
extern int st_after_splice;
int st_sum(void);

int main(void)
{
    for (int i = 0; i < 6; i += 1)
    {
        printf("st_str[%d] = %d\n", i, (unsigned char)st_str[i]);
    }
    printf("st_str_at = %s\n", st_str_at);
    printf("st_str_tight = %s\n", st_str_tight);
    printf("st_str_tick = %s\n", st_str_tick);
    printf("st_str_pair = %s\n", st_str_pair);
    printf("st_str_raw_drop = %s\n", st_str_raw_drop);
    printf("st_str_x = %s\n", st_str_x);
    printf("st_str_x_drop = %s\n", st_str_x_drop);
    printf("st_raw_escape = %s\n", st_raw_escape);
    printf("st_raw_newline = %s\n", st_raw_newline);
    printf("st_raw_number = %s\n", st_raw_number);
    printf("st_raw_name = %s\n", st_raw_name);
    printf("st_raw_pair = %s\n", st_raw_pair);
    printf("st_raw_wide = %s\n", st_raw_wide);
    printf("st_raw_blank = %s\n", st_raw_blank);
    printf("st_raw_char = %s\n", st_raw_char);
    printf("st_raw_nested = %s\n", st_raw_nested);
    printf("st_raw_body = %s\n", st_raw_body);
    printf("st_raw_digraph = %s\n", st_raw_digraph);
    printf("st_str_size = %d\n", st_str_size);
    printf("st_char_at = %d\n", st_char_at);
    printf("st_char_tick = %d\n", st_char_tick);
    printf("st_char_bs = %d\n", st_char_bs);
    printf("st_live = %d\n", st_live);
    printf("st_if_drop = %d\n", st_if_drop);
    printf("st_drop = %d\n", st_drop);
    printf("st_outer = %d\n", st_outer);
    printf("st_blank_splice = %d\n", st_blank_splice);
    printf("st_after_splice = %d\n", st_after_splice);
    printf("st_sum = %d\n", st_sum());
    return 0;
}
