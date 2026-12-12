// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4252: this caller is cross-linked with the other compiler's callee.

#include "bitints.h"

int main(void)
{
    long errors = 0;
    const long x = -0x123456789abcl;
    errors += bits_small((_BitInt(7))x, (unsigned _BitInt(1))x, (unsigned _BitInt(37))x, (_BitInt(48))x, (unsigned _BitInt(64))x) !=
              (unsigned long)(long)(_BitInt(7))x * 3 + (unsigned long)(unsigned _BitInt(1))x * 5 + (unsigned long)(unsigned _BitInt(37))x * 7 +
                  (unsigned long)(long)(_BitInt(48))x * 11 + (unsigned long)x * 13;
    const unsigned __int128 wide = bits_wide((unsigned _BitInt(65))x, (_BitInt(100))x, (unsigned _BitInt(128))x);
    const unsigned __int128 expected = (unsigned __int128)(unsigned _BitInt(65))x * 3 + (unsigned __int128)(__int128)(_BitInt(100))x * 5 + (unsigned __int128)(__int128)x * 7;
    errors += wide != expected;
    errors += bits_stack(1, 2, 3, 4, 5, (_BitInt(48))x, (unsigned _BitInt(100))x, (_BitInt(9))x, (_BitInt(128))x) !=
              1 + 4 + 9 + 16 + 25 + (long)(_BitInt(48))x * 6 + (long)(unsigned long)(unsigned _BitInt(100))x * 7 + (long)(_BitInt(9))x * 8 + x * 9;
    errors += (long)bits_return7(x) != (long)(_BitInt(7))x;
    errors += (unsigned long)bits_return37(x) != (unsigned long)(unsigned _BitInt(37))x;
    errors += (__int128)bits_return100(x) != (__int128)x;
    errors += (unsigned __int128)bits_return128(x) != ((unsigned __int128)(unsigned long)x << 64 | (unsigned long)~x);
    return errors != 0;
}
