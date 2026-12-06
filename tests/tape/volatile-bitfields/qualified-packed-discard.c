// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
struct __attribute__((packed)) Bits
{
    volatile unsigned a : 3;
    unsigned b : 5;
};

long run(long address)
{
    (void)((struct Bits*)address)->a;
    return 7;
}
