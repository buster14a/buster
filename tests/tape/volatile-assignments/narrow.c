// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
static signed char put(volatile signed char* p, long value)
{
    return *p = value;
}

long run(long address)
{
    return put((volatile signed char*)address, 0x181);
}
