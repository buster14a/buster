// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
int abs(a) int a; { return a; }
void exit(a) int a; { for (;;); }
int mine(a) int a; { return a; }
int f(void) { return abs(1, 2) + (abs)(3, 4) + (&abs)(5, 6); }
void g(void) { exit(1, 2); }
int h(void) { return mine(1, 2); }
