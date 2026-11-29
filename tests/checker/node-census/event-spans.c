// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Original #3017 regressions. File-scope warnings deliberately have no lowered expression span.
enum Color { RED, GREEN };
int old_value __attribute__((deprecated));
int ignored_attribute __attribute__((inventory_unknown));
int* global_null = (char)0;
static int missing(void);

long initializer_spans(int value)
{
    int* n1 = (char)0;
    int* n2 = (RED);
    int* n3 = (1 - 1);
    int* n4 = (int)0.0;
    int* n5 = _Generic(0, int: 1 - 1);
    int* n6 = __builtin_choose_expr(1, 1 - 1, 1);
    int deprecated = (old_value);
    int clean = (value + 1);
    int* literal = 0;
    return (long)n1 + (long)n2 + (long)n3 + (long)n4 + (long)n5 + (long)n6 + (long)literal + deprecated + clean;
}

int undefined_use(void)
{
    return missing();
}
