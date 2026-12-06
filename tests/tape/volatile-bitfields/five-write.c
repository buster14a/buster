// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
struct Bits
{
    unsigned long a : 37;
    unsigned char neighbor;
};

long run(long address)
{
    ((volatile struct Bits*)address)->a = 0x1abcdef012ul;
    return 7;
}
