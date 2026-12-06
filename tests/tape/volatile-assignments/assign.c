// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
static int put(volatile int* p, int value)
{
    int result = *p = value;
    return result;
}

long run(long address)
{
    return put((volatile int*)address, 0x5a5a1234);
}
