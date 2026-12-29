// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
#include <stdio.h>
extern int po_sizes[7];
extern const char* po_str;
extern int po_defined;
extern int po_expr;
int po_call(void);
int po_mul(int v);
int po_body(int x);
int po_macro_save(void);
int main(void)
{
    for (int i = 0; i < 7; i += 1)
    {
        printf("size %d %d\n", i, po_sizes[i]);
    }
    printf("str %s\ndefined %d\nexpr %d\ncall %d\nmul %d\nbody %d %d\nmacro_save %d\n",
           po_str, po_defined, po_expr, po_call(), po_mul(5), po_body(0), po_body(1), po_macro_save());
    return 0;
}
