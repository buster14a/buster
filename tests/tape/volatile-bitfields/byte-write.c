// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
struct Bits
{
    unsigned char neighbor;
    unsigned a : 4;
};

long run(long address)
{
    ((volatile struct Bits*)(address - 1))->a = 5;
    return 7;
}
