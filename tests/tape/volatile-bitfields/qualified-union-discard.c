// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
union Bits
{
    volatile unsigned a : 3;
    unsigned whole;
};

long run(long address)
{
    (void)((union Bits*)address)->a;
    return 7;
}
