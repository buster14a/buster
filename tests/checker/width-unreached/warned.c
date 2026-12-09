// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4530: a positive constant exactly as wide as its signed target is clang's isSameWidthConstantConversion, reported
// with a plain Diag where no path reaches it: after a return, under if (0), while (0) and for (;0;), past a switch's
// return, in a short-circuited operand and in a conditional's arm its constant condition skips.
void g(signed char);
int after_if(void) { signed char c = 0; if (0) c = 226; return c; }
int after_return(void) { return 0; signed char c = 226; return c; }
int in_while(int x) { signed char c = 0; while (0) c = 226; return c + x; }
int in_for(void) { signed char c = 0; for (;0;) c = 255; return c; }
int in_switch(int x) { signed char c = 0; switch (x) { case 1: return 0; c = 226; } return c; }
void argument(void) { if (0) g(226); }
signed char returned(void) { if (0) return 226; return 0; }
short returned_short(void) { if (0) return 40000; return 0; }
int long_value(void) { int i = 0; if (0) i = 3000000000; return i; }
int short_circuit(void) { signed char c = 0; return 0 && (c = 226); }
int skipped_arm(void) { signed char c = 0; return 1 ? 0 : (c = 226); }
int constant_arm(void) { signed char c = 0; c = 0 ? 226 : 1; return c; }
void argument_arm(void) { if (0) g(0 ? 1 : 226); }
int local(void) { if (0) { signed char c = 226; return c; } return 0; }
int static_local(void) { if (0) { static signed char c = 226; return c; } return 0; }
int jumped(void) { goto L; { signed char c = 226; (void)c; } L: return 0; }
