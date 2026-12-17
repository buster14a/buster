// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Constant byte offsets at and past the signed 32-bit limit (#5310): a literal subscript, pointer +/- a constant,
// `+=`/`-=` and a member offset after a subscript form their final displacement at full width, and keep the disp32
// or imm32 form only when it fits. Every element type is below 512 MiB (type sizes are #5311). The functions only
// form addresses, which wide_main.c prints as byte differences from the base; the two loads read one mapped page.
#include <stdint.h>
typedef struct { int a, b, c; } S12;
typedef struct { long a, b; int c, d; } S24;
typedef struct { char bytes[1 << 20]; } Big;
typedef uintptr_t U;
extern int* wide_gp;
extern int wide_g[];

long i_max(int* p) { return (long)((U)&p[536870911] - (U)p); }
long i_2g(int* p) { return (long)((U)&p[536870912] - (U)p); }
long i_4g(int* p) { return (long)((U)&p[1073741824] - (U)p); }
long i_last(int* p) { return (long)((U)&p[1073741823] - (U)p); }
long i_neg_min(int* p) { return (long)((U)&p[-536870912] - (U)p); }
long i_neg_past(int* p) { return (long)((U)&p[-536870913] - (U)p); }
long i_ptrdiff(const int* p) { return &p[536870912] - p; }
long i_char(char* p) { return (long)((U)&p['\x7f'] - (U)p); }
long s12_fit(S12* p) { return (long)((U)&p[178956970] - (U)p); }
long s12_past(S12* p) { return (long)((U)&p[178956971] - (U)p); }
long s12_neg(S12* p) { return (long)((U)&p[-178956971] - (U)p); }
long s24_fit(S24* p) { return (long)((U)&p[89478485] - (U)p); }
long s24_past(S24* p) { return (long)((U)&p[89478486] - (U)p); }
long s24_member_a(S24* p) { return (long)((U)&p[89478485].a - (U)p); }
long s24_member_d(S24* p) { return (long)((U)&p[89478485].d - (U)p); }
long s24_member_neg(S24* p) { return (long)((U)&p[-89478486].d - (U)p); }
long s24_arrow(S24* p) { return (long)((U)&(&p[89478485])->d - (U)p); }
long big_fit(Big* p) { return (long)((U)&p[2047] - (U)p); }
long big_2g(Big* p) { return (long)((U)&p[2048] - (U)p); }
long big_neg(Big* p) { return (long)((U)&p[-2049] - (U)p); }
long row_fit(int (*p)[1024]) { return (long)((U)&p[524287] - (U)p); }
long row_2g(int (*p)[1024]) { return (long)((U)&p[524288] - (U)p); }
long row_inner(int (*p)[1024]) { return (long)((U)&p[524287][1023] - (U)p); }
long row_inner_past(int (*p)[1024]) { return (long)((U)&p[524288][1] - (U)p); }
long add_fit(int* p) { return (long)((U)(p + 536870911) - (U)p); }
long add_2g(int* p) { return (long)((U)(p + 536870912) - (U)p); }
long add_4g(int* p) { return (long)((U)(p + 1073741824) - (U)p); }
long add_neg(int* p) { return (long)((U)(p + -536870913) - (U)p); }
long add_commuted(int* p) { return (long)((U)(536870912 + p) - (U)p); }
long sub_fit(int* p) { return (long)((U)(p - 536870912) - (U)p); }
long sub_2g(int* p) { return (long)((U)(p - 536870913) - (U)p); }
long sub_neg(int* p) { return (long)((U)(p - -536870912) - (U)p); }
long sub_4g(int* p) { return (long)((U)(p - 1073741824) - (U)p); }
long add_unsigned(int* p) { return (long)((U)(p + 3000000000u) - (U)p); }
long add_unsigned_m1(char* p) { return (long)((U)(p + (unsigned)-1) - (U)p); }
long add_s24(S24* p) { return (long)((U)(p + 89478486) - (U)p); }
long add_big(Big* p) { return (long)((U)(p - 2048) - (U)p); }
long addeq_2g(int* p) { int* q = p; q += 536870912; return (long)((U)q - (U)p); }
long addeq_4g(int* p) { int* q = p; q += 1073741824; return (long)((U)q - (U)p); }
long subeq_2g(int* p) { int* q = p; q -= 536870913; return (long)((U)q - (U)p); }
long subeq_fit(int* p) { int* q = p; q -= 536870912; return (long)((U)q - (U)p); }
long addeq_global(void) { int* const old = wide_gp; wide_gp += 536870912; const long r = (long)((U)wide_gp - (U)old); wide_gp = old; return r; }
long subeq_global(void) { int* const old = wide_gp; wide_gp -= 1073741824; const long r = (long)((U)wide_gp - (U)old); wide_gp = old; return r; }
long local_slot(int* p) { int* q = p; int** volatile qq = &q; (void)qq; return (long)((U)&q[536870912] - (U)p); }
long local_slot_member(S24* p) { S24* q = p; S24** volatile qq = &q; (void)qq; return (long)((U)&q[89478485].d - (U)p); }
long global_ptr(void) { return (long)((U)&wide_gp[536870912] - (U)wide_gp); }
long global_ptr_neg(void) { return (long)((U)&wide_gp[-536870913] - (U)wide_gp); }
long global_arr(void) { return (long)((U)&wide_g[536870912] - (U)wide_g); }
long stack_arr(void) { int a[4]; return (long)((U)&a[536870912] - (U)a); }
long stack_arr_neg(void) { int a[4]; return (long)((U)&a[-536870913] - (U)a); }
long stack_rows(void) { int a[2][1024]; return (long)((U)&a[524288][3] - (U)a); }
int load_last(const int* p) { return p[1073741823]; }
int load_g(void) { return wide_g[536870912]; }
int load_member(const S24* p) { return p[89478485].d; }
void store_last(int* p, int v) { p[1073741823] = v; }
long fast_index(int* p) { return (long)((U)&p[3] - (U)p); }
long fast_member(S24* p) { return (long)((U)&p[2].d - (U)p); }
long fast_add(int* p) { return (long)((U)(p + 7) - (U)p); }
