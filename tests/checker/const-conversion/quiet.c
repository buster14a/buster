// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4584: no fold where the object is volatile, declared without a definition yet, initialized at run time, or where
// the value fits, the conversion is explicit or compound, or the target is a _Bool; and (0) is a null pointer constant.
extern const int declared;
static const int fits = 10;
static const int n = 1000;
static const unsigned wide = 4000000000u;
char volatile_read(void) { const volatile int k = 1000; char c = k; return c; }
char declared_read(void) { char c = declared; return c; }
char runtime(int x) { const int k = x; char c = k; return c; }
char fitting(void) { char c = fits; return c; }
char cast(void) { char c = (char)n; return c; }
char compound(char c) { c += n; return c; }
_Bool boolean(void) { _Bool b = n; return b; }
int sign_only(void) { int i = wide; return i; }
void* null(void) { void* p = (0); return p; }
