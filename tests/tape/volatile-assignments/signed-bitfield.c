// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
struct Bits
{
    unsigned a : 16;
    signed b : 16;
};

static int put(volatile struct Bits* p, int value)
{
    return p->b = value;
}

long run(long address)
{
    return put((volatile struct Bits*)address, 0x8001);
}
