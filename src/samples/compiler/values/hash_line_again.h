// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Included twice in a row by hash_line.c. The '#' in D is no directive, and the second time the last place checked is
// further on in this file, at the #undef (#5912).
int hl_again_(HL_COUNT) = D(a /* c */ #) + HL_COUNT;
/* c */ #undef HL_COUNT
