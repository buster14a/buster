// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Clang-compiled harness of the narrow call-boundary fixture (#5557, #5669): it prints every value that
// narrow_call_caller.c computes with narrow_call_callee.c's functions. The values suite links it with each pairing of the two
// files' builds.

#include <stdio.h>
#include "narrow_call.h"

static const NcIn nc_in = {
    .i = { 0x1234, 0x1280, -1, 0x7fff80, 256, 0x17f, 0x10000, 0x17fff },
    .l = { 0x12345678L, 0x1ffff8080L, -0x100000001L, 0x100000000L },
    .u = { 256u, 0x101u, 0xffffff34u, 0xffu },
    .d = { 200.75, -1234.5, 0.25, 0.0 },
    .uc = 0xfe,
    .sc = -2,
    .c = -128,
    .us = 0xff80,
    .sh = -32640,
    .b = 1,
    .bf3 = 5,
    .sbf5 = -9,
    .ubf7 = 0x55,
};

static void nc_print(const char* name, const long* out, int n)
{
    for (int k = 0; k < n; k += 1)
    {
        printf("%s %d: %ld\n", name, k, out[k]);
        fflush(stdout);
    }
}

int main(void)
{
    static long out[512];
    nc_print("args", out, nc_run_args(&nc_in, out));
    nc_print("rets", out, nc_run_rets(&nc_in, out));
    nc_print("ptrs", out, nc_run_ptrs(&nc_in, out));
    nc_print("back", out, nc_run_back(&nc_in, out));
    nc_print("decls", out, nc_run_decls(&nc_in, out));
    return 0;
}
