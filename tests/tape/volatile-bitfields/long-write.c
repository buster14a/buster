// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
struct Bits
{
    unsigned long a : 20;
    unsigned neighbor;
};

long run(long address)
{
    ((volatile struct Bits*)address)->a = 0x54321;
    return 7;
}
