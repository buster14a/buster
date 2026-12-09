// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
int thrice(a) int a; { return a; }
int thrice(a) int a; { return a; }
int thrice(a) int a; { return a; }
static int internal(a) int a; { return a; }
static int internal(a) int a; { return a; }
int between(a) int a; { return a; }
int between();
int between(a) int a; { int x = {{1}}; return a + x; }
int hidden(a) int a; { return a; }
void g(void) { extern int hidden(); }
int hidden(a) int a; { return a; }
int conflicting(a, b) int a; double b; { return a; }
int conflicting(a) int a; { return a; }
int inherited(int);
int inherited();
int inherited(a) int a; { return a; }
