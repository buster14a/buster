// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
static float put(volatile float* p, double value)
{
    return *p = value;
}

long run(long address)
{
    return (long)(100.0f * put((volatile float*)address, 1.25));
}
