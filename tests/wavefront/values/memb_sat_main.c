// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Driver for memb_sat.c.

#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>

uint64_t memb_sat_run(void);

int main(void)
{
    printf("%" PRIu64 "\n", memb_sat_run());
    return 0;
}
