// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints every result of enum_type.c; the values suite builds this with clang.

#include <stdio.h>

long et_sizes(long* out);
long et_constant_sizes(long* out);
long et_signed_checks(long* out);
long et_values(long long* out);
long et_unsigned_values(unsigned long long* out);
long et_runtime_checks(long* out);
long et_local_constants(long* out);
long et_packed(long* out);

int main(void)
{
    long sizes[8];
    long signed_checks[8];
    long checks[24];
    long long values[16];
    unsigned long long uvalues[16];
    const long ns = et_sizes(sizes);
    const long nc = et_constant_sizes(checks);
    const long nsc = et_signed_checks(signed_checks);
    const long nv = et_values(values);
    const long nu = et_unsigned_values(uvalues);
    const long nr = et_runtime_checks(checks);
    const long nl = et_local_constants(checks);
    for (long i = 0; i < ns; i += 1)
    {
        printf("size %ld %ld\n", i, sizes[i]);
    }
    for (long i = 0; i < nc; i += 1)
    {
        printf("csize %ld %ld\n", i, checks[i]);
    }
    for (long i = 0; i < nsc; i += 1)
    {
        printf("signed %ld %ld\n", i, signed_checks[i]);
    }
    for (long i = 0; i < nv; i += 1)
    {
        printf("value %ld %lld\n", i, values[i]);
    }
    for (long i = 0; i < nu; i += 1)
    {
        printf("uvalue %ld %llu\n", i, uvalues[i]);
    }
    for (long i = 0; i < nr; i += 1)
    {
        printf("check %ld %ld\n", i, checks[i]);
    }
    for (long i = 0; i < nl; i += 1)
    {
        printf("local %ld %ld\n", i, checks[i]);
    }
    const long np = et_packed(checks);
    for (long i = 0; i < np; i += 1)
    {
        printf("packed %ld %ld\n", i, checks[i]);
    }
    return 0;
}
