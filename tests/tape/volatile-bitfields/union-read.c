// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
union Bits
{
    unsigned long a : 20;
    unsigned b : 4;
    unsigned long alternative;
};

long run(long address)
{
    return ((volatile union Bits*)address)->a;
}
