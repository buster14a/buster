// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
static _Bool put(volatile _Bool* p, double value)
{
    return *p = value;
}

long run(long address)
{
    return put((volatile _Bool*)address, 256.0);
}
