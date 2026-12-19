// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>

void li_dirty_stack(void);
uint64_t li_test_zero_init(void);
uint64_t li_test_brace_elision(int32_t seed);
uint64_t li_test_designated(int32_t seed);
uint64_t li_test_strings(void);

int main(void)
{
    li_dirty_stack();
    printf("zero %" PRIx64 "\n", li_test_zero_init());
    li_dirty_stack();
    printf("elide0 %" PRIx64 "\n", li_test_brace_elision(0));
    li_dirty_stack();
    printf("elide7 %" PRIx64 "\n", li_test_brace_elision(7));
    li_dirty_stack();
    printf("desig0 %" PRIx64 "\n", li_test_designated(0));
    li_dirty_stack();
    printf("desig5 %" PRIx64 "\n", li_test_designated(5));
    li_dirty_stack();
    printf("str %" PRIx64 "\n", li_test_strings());
    return 0;
}
