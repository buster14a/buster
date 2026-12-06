// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
struct Bits
{
    unsigned a : 3;
    unsigned : 5;
    unsigned b : 8;
    unsigned char neighbor;
};

long run(long address)
{
    volatile struct Bits* p = (volatile struct Bits*)address;
    return p->a + p->b;
}
