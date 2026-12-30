// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

#include <stdio.h>

extern const int pp_open_call[];
extern const unsigned pp_open_call_count;
extern const char pp_open_call_text[];
int pp_open_call_run(int v);

int main(void)
{
    for (unsigned i = 0u; i < pp_open_call_count; i += 1u)
    {
        printf("%d ", pp_open_call[i]);
    }
    printf("%s %d %d\n", pp_open_call_text, pp_open_call_run(3), pp_open_call_run(4));
    return 0;
}
