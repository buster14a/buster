// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// -Wunused-but-set-variable (#4250): an assignment a comma operator discards sets alone, in parentheses too.
int g(void);
int set_in_comma(int x) { int y; return (y = g(), x); }
