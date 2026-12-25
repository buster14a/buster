// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints every object of dollar_names.c; the values suite builds this with clang.

#include <stdio.h>

struct S$
{
    int m$;
    int $m;
};
extern int dn_header, dn_ifdef, dn_ifndef, dn_if, dn_if_flat, dn_elif, dn_defined, dn_pushed, dn_popped, dn_undef, dn_undef_other;
extern int dn_macros[19];
extern int p$q, x$y, z$w;
extern const char* const dn_text[18];
extern struct S$ v$;
int dn_use(struct S$* p);

int main(void)
{
    printf("%d %d %d %d %d %d %d %d %d %d %d\n", dn_header, dn_ifdef, dn_ifndef, dn_if, dn_if_flat, dn_elif, dn_defined, dn_pushed, dn_popped, dn_undef, dn_undef_other);
    for (int i = 0; i < 19; i++)
    {
        printf("macro %d %d\n", i, dn_macros[i]);
    }
    printf("%d %d %d\n", p$q, x$y, z$w);
    for (int i = 0; i < 18; i++)
    {
        printf("text %d [%s]\n", i, dn_text[i]);
    }
    printf("%d\n", dn_use(&v$));
    return 0;
}
