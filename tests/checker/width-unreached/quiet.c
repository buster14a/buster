// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4530: clang's DiagRuntimeBehavior drops a constant wider than its target where no path reaches it, and the
// same-width rule leaves out a listed char element, a bit pattern and a compound assignment.
int wider(void) { signed char c = 0; if (0) c = 300; return c; }
int wider_long(void) { int i = 0; if (0) i = 5000000000; return i; }
int wider_arm(void) { signed char c = 0; c = 0 ? 300 : 1; return c; }
int listed(void) { if (0) { signed char c[1] = {226}; return c[0]; } return 0; }
int pattern(void) { signed char c = 0; if (0) c = 0xe2; return c; }
int compound(void) { if (0) { signed char c = 0; c += 226; return c; } return 0; }
_Bool boolean(void) { if (0) return 2; return 0; }
int pattern_arm(void) { signed char c = 0; c = 1 ? 1 : 0xe2; return c; }
