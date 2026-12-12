// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4252: _BitInts passed and returned as clang passes them: to 64 bits in a general register, past 64 bits in two (or
// on the stack where the registers ran out), the bits past N unspecified, so that each side makes the value again.

unsigned long bits_small(_BitInt(7) a, unsigned _BitInt(1) b, unsigned _BitInt(37) c, _BitInt(48) d, unsigned _BitInt(64) e);
unsigned __int128 bits_wide(unsigned _BitInt(65) a, _BitInt(100) b, unsigned _BitInt(128) c);
long bits_stack(long a, long b, long c, long d, long e, _BitInt(48) f, unsigned _BitInt(100) g, _BitInt(9) h, _BitInt(128) i);
_BitInt(7) bits_return7(long x);
unsigned _BitInt(37) bits_return37(long x);
_BitInt(100) bits_return100(long x);
unsigned _BitInt(128) bits_return128(long x);
