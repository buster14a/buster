// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
static int* put(int* volatile* p, int* value)
{
    return *p = value;
}

long run(long address)
{
    return put((int* volatile*)address, (int*)0) == 0;
}
