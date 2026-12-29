// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Driver for fn_section.c (#5792).

#include <stdio.h>

extern int fs_ctor_ran;
int fs_hot(int x, int y);
int fs_fwd(int x);
int fs_def(int x);
int fs_plain_text(int x);
int fs_cust_a(int x);
int fs_cust_b(int x);
int fs_call_statics(int x);
int fs_test_ai(int x);
int fs_test_aligned(void);
int fs_realign(int n);
int fs_cgoto(int n);
int fs_tls_ext(int d);
int fs_alias(int x);

int fs_ext_add(int a, int b)
{
    return a + b;
}

int main(void)
{
    printf("%d %d %d %d %d %d %d %d %d %d %d %d %d %d\n",
           fs_hot(3, 4), fs_fwd(5), fs_def(8), fs_plain_text(9),
           fs_cust_a(1), fs_cust_b(2), fs_call_statics(5), fs_test_ai(2),
           fs_test_aligned(), fs_realign(5),
           fs_cgoto(0) + fs_cgoto(1) + fs_cgoto(2),
           fs_tls_ext(4), fs_ctor_ran, fs_alias(3));
    return 0;
}
