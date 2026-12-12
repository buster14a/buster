// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4252: __builtin_bitreverse8, 16, 32 and 64, as c_check_builtin_bits.c's wide folds use them: each of a value (an
// argument converted to the builtin's unsigned type first: a negative int's low byte, a long's low word), of a
// constant (folded, in a _Static_assert too), and of the results' types. run's value is clang -O0's.

_Static_assert(__builtin_bitreverse8(-1) == 0xff && __builtin_bitreverse16(1) == 0x8000 && __builtin_bitreverse32(1) == 0x80000000u, "folds");
_Static_assert(_Generic(__builtin_bitreverse8(1), unsigned char: 1) && _Generic(__builtin_bitreverse16(1), unsigned short: 1) &&
               _Generic(__builtin_bitreverse32(1), unsigned int: 1) && _Generic(__builtin_bitreverse64(1), unsigned long: 1),
               "types");

static unsigned long mix(unsigned long h, unsigned long v)
{
    return (h ^ v) * 0x100000001b3ul;
}

long run(long x)
{
    unsigned long h = 0xcbf29ce484222325ul;
    unsigned long values[4] = { (unsigned long)x, (unsigned long)x * 0x9e3779b97f4a7c15ul, (unsigned long)-x, 0x0123456789abcdeful };
    for (int i = 0; i < 4; i += 1)
    {
        const unsigned long v = values[i];
        h = mix(h, __builtin_bitreverse8((unsigned char)v));
        h = mix(h, __builtin_bitreverse8((int)x - i));
        h = mix(h, __builtin_bitreverse16((unsigned short)(v >> 8)));
        h = mix(h, __builtin_bitreverse16(v));
        h = mix(h, __builtin_bitreverse32((unsigned)(v >> 16)));
        h = mix(h, __builtin_bitreverse32(v));
        h = mix(h, __builtin_bitreverse64(v));
        h = mix(h, __builtin_bitreverse64(v) + __builtin_bitreverse64(0x8000000000000001ul));
    }
    return (long)(h ^ (h >> 32)) + __builtin_bitreverse8(-x) * 3;
}
