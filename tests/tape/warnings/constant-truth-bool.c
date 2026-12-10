// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// A value whose truth clang knows made a _Bool (-Wtautological-constant-compare, #4733): the unit leaves.
int c;
void take(_Bool);
_Bool shifted(void) { return 1 << 3; }
void initialized(void) { _Bool b = c ? 1 : 2; _Bool l[1] = { 4 << 1 }; (void)b; (void)l; }
void passed(void) { take(2 << 1); }
