// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
long run(long address)
{
    volatile double* p = (volatile double*)address;
    return (long)(*p += 1.5);
}
