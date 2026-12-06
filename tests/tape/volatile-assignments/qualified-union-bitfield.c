// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
union Bits
{
    volatile unsigned a : 3;
    unsigned whole;
};

static unsigned put(union Bits* p, unsigned value)
{
    return p->a = value;
}

long run(long address)
{
    return put((union Bits*)address, 13);
}
