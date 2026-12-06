// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
long run(long address)
{
    volatile unsigned short* p = (volatile unsigned short*)address;
    return *p *= 257;
}
