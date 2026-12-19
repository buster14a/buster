// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Driver for unity_grow.c.

#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>

uint64_t unity_grow_run(uint64_t seed);

int main(void)
{
    printf("%" PRIu64 "\n", unity_grow_run(UINT64_C(0xfeedfacecafebeef)));
    return 0;
}
