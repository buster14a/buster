// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
struct Bits
{
    signed a : 3;
    signed b : 13;
    unsigned short neighbor;
};

long run(long address)
{
    return ((volatile struct Bits*)address)->b;
}
