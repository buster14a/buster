// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Subscripts of unsigned char and of signed char (#4250): written.
int unsigned_char_subscript(const int* t, unsigned char u, signed char s) { return t[u] + t[s]; }
