// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
#include <stdio.h>
extern int pb_before;
extern int pb_hidden_data;
extern int pb_after_pop;
extern int pb_between;
extern int pb_after_late;
extern int pb_after_complex;
extern int pb_last;
extern int pb_weak_data;
int pb_push(void);
int pb_hidden_fn(void);
int pb_after_pop_fn(void);
int pb_opens(int n);
int pb_protected_fn(void);
int pb_closes(void);
int pb_ordinary_fn(void);
int pb_complex(void);
int pb_makes_weak(void);
int pb_weak_fn(void);
int pb_strong_fn(void);
#pragma GCC visibility push(hidden)
int pb_hidden_ext = 20;
#pragma GCC visibility pop
int main(void)
{
    printf("%d %d %d %d %d %d %d %d\n", pb_before, pb_hidden_data, pb_after_pop, pb_between, pb_after_late, pb_after_complex, pb_last, pb_weak_data);
    printf("%d %d %d %d %d %d %d\n", pb_push(), pb_hidden_fn(), pb_after_pop_fn(), pb_opens(1), pb_protected_fn(), pb_closes(), pb_ordinary_fn());
    printf("%d %d %d %d\n", pb_complex(), pb_makes_weak(), pb_weak_fn(), pb_strong_fn());
    return 0;
}
