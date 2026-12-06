// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
struct Bits
{
    unsigned long a : 20;
    unsigned neighbor;
};

long run(long address)
{
    return ((volatile struct Bits*)address)->a;
}
