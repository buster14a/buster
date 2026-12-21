// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

#include <stdio.h>

extern int ai_order[8];
extern int ai_norder;
int ai_walk_regs(char* out, int cap);
int ai_counter(void);
int ai_modes(void);
int ai_ifn(int x);

int main(void)
{
    printf("constructors:");
    for (int i = 0; i < ai_norder; i++)
    {
        printf(" %d", ai_order[i]);
    }
    printf("\n");
    char buf[128];
    const int n = ai_walk_regs(buf, (int)sizeof(buf));
    printf("regs %d: %s\n", n, buf);
    const int c0 = ai_counter();
    const int c1 = ai_counter();
    printf("counter %d %d\n", c0, c1);
    printf("modes %d\n", ai_modes());
    printf("ifunc %d\n", ai_ifn(5));
    fflush(stdout);
    return 0;
}
