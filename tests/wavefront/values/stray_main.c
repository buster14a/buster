// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints every object's bytes and every function's value of stray.c; check.sh builds this with clang.
#include <stdio.h>

extern const char st_str[6];
extern int st_str_size;
extern int st_char_at;
extern int st_char_tick;
extern int st_char_bs;
extern int st_live;
extern int st_drop;
extern int st_blank_splice;
extern int st_after_splice;
int st_sum(void);

int main(void)
{
    for (int i = 0; i < 6; i += 1)
    {
        printf("st_str[%d] = %d\n", i, (unsigned char)st_str[i]);
    }
    printf("st_str_size = %d\n", st_str_size);
    printf("st_char_at = %d\n", st_char_at);
    printf("st_char_tick = %d\n", st_char_tick);
    printf("st_char_bs = %d\n", st_char_bs);
    printf("st_live = %d\n", st_live);
    printf("st_drop = %d\n", st_drop);
    printf("st_blank_splice = %d\n", st_blank_splice);
    printf("st_after_splice = %d\n", st_after_splice);
    printf("st_sum = %d\n", st_sum());
    return 0;
}
