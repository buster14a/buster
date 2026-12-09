// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
struct S { int x; };
int f(a) char* a; { return 0; }
int p(char*); int p(a) char* a; { return 0; }
int k(a, s) long* a; struct S s; { return 0; }
int g(void) { return f(1); }
int h(void) { return f(1, 2) + f(1, 2, 1 << 40) + (f)(1, 2) + (&f)(1); }
int m(void) { return p(1); }
int n(unsigned char* u, const char* c, int* i, struct S s, double d)
{
    return f(u) + f(c) + f(i) + k(1, d) + k(i, s) + k(d, 1) + f();
}
