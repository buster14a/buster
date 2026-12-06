// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
struct __attribute__((packed)) Bits
{
    volatile unsigned a : 3;
    unsigned b : 5;
};

static unsigned put(struct Bits* p, unsigned value)
{
    return p->a = value;
}

long run(long address)
{
    return put((struct Bits*)address, 13);
}
