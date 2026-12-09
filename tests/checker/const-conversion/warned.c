// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4584: clang folds a const object's read in an implicit conversion's check, by the value its initializer gave it: a
// local's, a file-scope object's, a static local's, a member's, an element's (either order, in parentheses), a nested
// one's, through an argument, a return and an assignment; and a 0 unary + made is no null pointer constant.
struct S { int a; };
static const int n = 1000;
const int external = 1000;
static const int t[2] = { 1000, 2 };
static const int matrix[2][2] = { { 1, 1000 } };
static const struct { int a; int b[2]; } nested = { 1, { 2, 1000 } };
void g(char);
void h(void*);
char local(void) { const int k = 1000; char c = k; return c; }
char file_scope(void) { char c = n; return c; }
char external_read(void) { char c = external; return c; }
char static_local(void) { static const int k = 1000; char c = k; return c; }
char member(void) { const struct S s = { 1000 }; char c = s.a; return c; }
char element(void) { char c = t[0]; return c; }
char reversed(void) { char c = 0[t]; return c; }
char parenthesized(void) { char c = (t)[0]; return c; }
char row(void) { char c = matrix[0][1]; return c; }
char inner(void) { char c = nested.b[1]; return c; }
void argument(void) { g(n); }
char returned(void) { return n; }
void assigned(char* p) { *p = n; }
signed char same_width(void) { const int k = 226; signed char c = k; return c; }
char folded(void) { const char m = 100; const int k = m * 10; char c = k; return c; }
void* plus_null(void) { h(+0); void* p = +0; return (+0); }
