// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
struct Bits
{
    unsigned long a : 45;
    unsigned char neighbor;
};

long run(long address)
{
    return ((volatile struct Bits*)address)->a;
}
