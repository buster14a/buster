// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
long run(long address)
{
    volatile __int128* p = (volatile __int128*)address;
    __int128 value = ((__int128)7 << 64) | 13;
    return (long)(*p = value);
}
