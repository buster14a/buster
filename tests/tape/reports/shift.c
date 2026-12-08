// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// A unit the tape path's reporting variant writes itself (#4403): each << or >> below has a + or a - for an operand,
// which clang questions (-Wshift-op-parentheses), and nothing else in the unit is said.
unsigned long shift_left_operand(unsigned long a, unsigned long b, unsigned long c)
{
    return a + b << c;
}

unsigned long shift_right_operand(unsigned long a, unsigned long b, unsigned long c)
{
    return a >> b - c;
}

unsigned long shift_both_operands(unsigned long a, unsigned long b, unsigned long c, unsigned long d)
{
	unsigned long x = a - b << c + d, y = (unsigned)a + sizeof b >> 1;
	return x | y;
}
