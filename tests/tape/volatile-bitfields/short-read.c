// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
struct Bits
{
    unsigned a : 3;
    unsigned b : 13;
    unsigned short neighbor;
};

long run(long address)
{
    return ((volatile struct Bits*)address)->b;
}
