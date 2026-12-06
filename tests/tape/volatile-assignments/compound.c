// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
long run(long address)
{
    volatile unsigned* p = (volatile unsigned*)address;
    return *p += 2;
}
