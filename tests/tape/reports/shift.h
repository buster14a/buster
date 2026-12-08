// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The header of included.c (#4403), musl's endian.h's shape: the warning is this file's, said behind the #include's line.
static inline unsigned long reports_swap(unsigned x)
{
	return (x >> 24 | (x >> 8 & 0xff00) | (x << 8 & 0xff0000) | x << 24)+0UL<<32;
}
