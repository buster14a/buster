// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4303: this caller is cross-linked with the other compiler's callee.

#include "va-records.h"

int main(void)
{
    struct GPRecord gp = { 17, 29 };
    struct GPPadded gp_padded = { 17 };
    struct SSERecord sse = { 17.0, 29.0 };
    struct SSEPadded sse_padded = { 17.0 };
    struct MixedRecord mixed = { 17.0, 29 };
    long errors = 0;
    errors += take_gp_record(0, gp, 99L);
    errors += take_gp_record(5, 1L, 2L, 3L, 4L, 5L, gp, 99L);
    errors += take_gp_record(6, 1L, 2L, 3L, 4L, 5L, 6L, gp, 99L);
    errors += take_gp_padded(0, gp_padded, 99L);
    errors += take_gp_padded(5, 1L, 2L, 3L, 4L, 5L, gp_padded, 99L);
    errors += take_gp_padded(6, 1L, 2L, 3L, 4L, 5L, 6L, gp_padded, 99L);
    errors += take_sse_record(0, sse, 99.0);
    errors += take_sse_record(8, 1.0, 2.0, 3.0, 4.0, 5.0, 6.0, 7.0, 8.0, sse, 99.0);
    errors += take_sse_record(9, 1.0, 2.0, 3.0, 4.0, 5.0, 6.0, 7.0, 8.0, 9.0, sse, 99.0);
    errors += take_sse_padded(0, sse_padded, 99.0);
    errors += take_sse_padded(8, 1.0, 2.0, 3.0, 4.0, 5.0, 6.0, 7.0, 8.0, sse_padded, 99.0);
    errors += take_sse_padded(9, 1.0, 2.0, 3.0, 4.0, 5.0, 6.0, 7.0, 8.0, 9.0, sse_padded, 99.0);
    errors += take_mixed_record(0, 0, mixed, 99L, 101.0);
    errors += take_mixed_record(4, 0, 1L, 2L, 3L, 4L, mixed, 99L, 101.0);
    errors += take_mixed_record(5, 0, 1L, 2L, 3L, 4L, 5L, mixed, 99L, 101.0);
    errors += take_mixed_record(0, 8, 1.0, 2.0, 3.0, 4.0, 5.0, 6.0, 7.0, 8.0, mixed, 99L, 101.0);
    errors += take_mixed_record(0, 9, 1.0, 2.0, 3.0, 4.0, 5.0, 6.0, 7.0, 8.0, 9.0, mixed, 99L, 101.0);
    return errors != 0;
}
