// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// A u8 string literal's type on the tape path (#4591): char's array before C23, unsigned char's (char8_t's) in C23, as
// clang types it, through _Generic, sizeof, adjacent literals, a decayed element's sign, and initializers of each
// character array (C23 lets a u8 literal initialize a char array). test-tape compiles it with -std=c17 and -std=c23.
static char plain[] = u8"xé";
static unsigned char unsigned_elements[] = u8"yz";

long run(long x)
{
    char local[] = u8"lm";
    long r = x;
    r += _Generic(u8"x", unsigned char*: 10, char*: 20, default: 30);
    r += 100 * (long)sizeof(u8"ab" "c");
    r += 1000 * _Generic(&*(u8"a" "b"), unsigned char*: 1, default: 2);
    r += 10000 * (u8"é"[0] < 0);
    r += 100000 * (long)sizeof plain + plain[1] + unsigned_elements[1] + local[1];
    return r;
}
