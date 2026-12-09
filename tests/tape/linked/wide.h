// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

typedef __int128 wide_signed;
typedef unsigned __int128 wide_unsigned;

wide_unsigned wide_combine(wide_unsigned a, long b, wide_unsigned c);
wide_signed wide_stacked(long a, wide_signed b, wide_signed c, wide_signed d, wide_signed e, long f);
wide_signed wide_divide(wide_signed a, wide_signed b, wide_signed* remainder);
wide_unsigned wide_divide_unsigned(wide_unsigned a, wide_unsigned b, wide_unsigned* remainder);
