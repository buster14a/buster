// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Constructs -Wpedantic and -Wformat=2 are quiet on (#4648), which the -Wall variant writes: a flexible array member,
// a constant expression whose short circuit names only constants, sizeof of a name in a constant, a literal format.
int printf(const char* format, ...);
struct flexible { int count; int items[]; };
enum { FOLDED = 1 || 0, SIZE = sizeof(struct flexible) };
_Static_assert(SIZE == 4 && (0 ? 1 : FOLDED), "quiet");
int quiet(struct flexible* f) { int local = f->count; return printf("%d %zu\n", local, sizeof(local)); }
