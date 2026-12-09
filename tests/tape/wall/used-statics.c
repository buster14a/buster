// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Statics named by a table, typeof, sizeof and a call, and a static inline one nothing calls (#4250): written.
static int used_twice(int x) { return x * 2; }
static int (*const used_table[])(int) = { used_twice };
static int used_size;
static inline int used_inline(void) { return 1; }
extern __typeof(used_twice) used_alias;
int used_statics(int x) { return used_table[0](x) + (int)sizeof used_size; }
