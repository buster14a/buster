// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Harness for pragma_pack_label.c (#6809): prints every layout triple, cross-body result, and stored bytes.
#include <stdio.h>

extern const unsigned long ppl_layouts[];
unsigned long ppl_layout_count(void);
int ppl_fn_body_cross(int x);
unsigned long ppl_store_repro(unsigned char* out);

int main(void)
{
    const unsigned long n = ppl_layout_count();
    for (unsigned long i = 0; i < n; i += 3)
    {
        printf("layout %lu: size %lu align %lu off %lu\n", i / 3, ppl_layouts[i], ppl_layouts[i + 1], ppl_layouts[i + 2]);
    }
    printf("fn_body_cross %d\n", ppl_fn_body_cross(7));
    unsigned char buf[64];
    const unsigned long bytes = ppl_store_repro(buf);
    printf("repro %lu:", bytes);
    for (unsigned long i = 0; i < bytes && i < sizeof(buf); i += 1)
    {
        printf(" %02x", buf[i]);
    }
    printf("\n");
    return 0;
}
