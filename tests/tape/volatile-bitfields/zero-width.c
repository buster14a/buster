// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
struct Bits
{
    unsigned a : 3;
    unsigned : 0;
    unsigned b : 3;
};

long run(long address)
{
    return ((volatile struct Bits*)address)->a;
}
