// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
long run(long address)
{
    volatile unsigned char* p = (volatile unsigned char*)address;
    return --*p;
}
