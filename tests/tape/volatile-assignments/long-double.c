// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
static long double put(volatile long double* p, long double value)
{
    return *p = value;
}

long run(long address)
{
    return (long)put((volatile long double*)address, 1.5L);
}
