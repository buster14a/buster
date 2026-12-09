// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
int f(void) { int abs(); return abs(1); }
int g(void) { extern void free(); free(0); return 0; }
int h(void) { int mine(); return mine(1); }
