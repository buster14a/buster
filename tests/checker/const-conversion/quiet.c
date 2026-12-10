// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4584: no fold where the object is volatile, declared without a definition yet, initialized at run time, or where
// the value fits, the conversion is explicit or compound, or the target is a _Bool; and (0) is a null pointer constant.
// The same for an expression folded over such reads, a bit-field assignment, a conditional's arm and a vector element
// through a const pointer whose value fits or is not known.
struct BF { int x:4; };
typedef int I4 __attribute__((vector_size(16)));
static const I4 fits_vec = { 10 };
extern const int declared;
static const int fits = 10;
static const int small3 = 3;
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
char fitting_add(void) { char c = fits + 0; return c; }
char fitting_neg(void) { char c = -fits; return c; }
char nonconst_add(void) { int k = 1000; char c = k + 0; return c; }
char volatile_add(void) { const volatile int k = 1000; char c = k + 0; return c; }
char runtime_add(int x) { const int k = x; char c = k + 0; return c; }
char cast_expr(void) { char c = (char)(n + 0); return c; }
void bitfield_fits(struct BF* bf) { bf->x = small3; }
void bitfield_runtime(struct BF* bf, int x) { const int k = x; bf->x = k; }
char conditional_fits(int x) { char c = x ? fits : 0; return c; }
char conditional_runtime(int x, int y) { const int k = y; char c = x ? k : 0; return c; }
char vec_ptr_fits(void) { const I4 *const p = &fits_vec; char c = (*p)[0]; return c; }
