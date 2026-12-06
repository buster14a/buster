// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
struct Bits
{
    unsigned a : 16;
    unsigned b : 16;
};

static unsigned put(volatile struct Bits* p, unsigned value)
{
    return p->b = value;
}

long run(long address)
{
    return put((volatile struct Bits*)address, 0xabcd1234u);
}
