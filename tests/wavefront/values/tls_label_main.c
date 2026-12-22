// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Harness for tls_label.c (#5850): prints each walk.
#include <stdio.h>

long tl_tls_replaced(const unsigned char* ops);
long tl_shared_replaced(const unsigned char* ops);
long tl_differences(const unsigned char* ops);

int main(void)
{
    static const unsigned char walks[3][8] = { { 0, 1, 2, 1, 0, 3 }, { 2, 2, 1, 1, 0, 3 }, { 1, 0, 0, 2, 3 } };
    for (int i = 0; i < 3; i += 1)
    {
        printf("%ld %ld %ld\n", tl_tls_replaced(walks[i]), tl_shared_replaced(walks[i]), tl_differences(walks[i]));
    }
    return 0;
}
