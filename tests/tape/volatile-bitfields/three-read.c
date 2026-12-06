// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
struct Bits
{
    unsigned char before;
    unsigned a : 20;
    unsigned char after;
};

long run(long address)
{
    return ((volatile struct Bits*)(address - 1))->a;
}
