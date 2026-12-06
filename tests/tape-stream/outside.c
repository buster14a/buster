// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// #4191 (#3817's step 3): functions outside the stream sink's first slice, one for each thing it refuses. The sink must
// refuse each (the lowering compiles it) and write nothing for it: test-tape-stream counts them, and a function taken
// by mistake would have to be the lowering's stream.
struct S { int a; int b; };
union U { int a; long b; };
extern int ext(int a, long b);
extern int (*pointer)(int);
extern void never(void) __attribute__((noreturn));
extern int old();
extern int array[4];
extern volatile int port;
extern double real;
extern _Bool truth;
int branch(int a) { if (a) return 1; return 2; }
int loop(int a) { while (a) a = a - 1; return a; }
int loop_for(int a) { int s = 0; for (int i = 0; i < a; i = i + 1) s = s + i; return s; }
int loop_do(int a) { do a = a - 1; while (a); return a; }
int choose(int a) { switch (a) { case 1: return 2; default: return 3; } }
int jump(int a) { goto out; out: return a; }
int member(struct S* s) { return s->a; }
int member_value(struct S s) { return s.b; }
int member_union(union U* u) { return u->a; }
int indirect(int* p) { return *p; }
int index_of(int i) { return array[i]; }
int* address(void) { return &array[1]; }
int address_local(int a) { int* p = &a; return p == 0; }
const char* text(void) { return "text"; }
double floating(double a) { return a + 1.0; }
int from_floating(void) { return (int)real; }
float narrow_floating(float a) { return a; }
_Bool boolean(int a) { return a; }
int from_boolean(void) { return truth; }
int compound(int a) { a += 2; return a; }
int increment(int a) { a++; return a; }
int decrement(int a) { return --a; }
int comma(int a) { return (ext(a, 1), a); }
int ternary(int a) { return a ? 1 : 2; }
int both(int a, int b) { return a && b; }
int either(int a, int b) { return a || b; }
int through(int a) { return pointer(a); }
int unprototyped(void) { return old(); }
int variadic(int a, ...) { return a; }
void stops(void) { never(); }
int after(int a) { return a; a = 1; }
int size(int a) { return sizeof(a) + a; }
int reads_port(void) { return port; }
void writes_port(int a) { port = a; }
int static_local(void) { static int kept; return kept; }
int array_local(void) { int a[2]; a[0] = 1; return a[0]; }
struct S aggregate(void) { struct S s = { 1, 2 }; return s; }
long double extended(long double a) { return a; }
int pointer_difference(int* a, int* b) { return a - b; }
int* pointer_sum(int* a, int b) { return a + b; }
int mixed(int a, double b) { return a; }
// Library functions whose calls the lowering computes inline, or whose callers it marks (CTapeStreamReader.lowered_call).
extern int abs(int);
extern long labs(long);
extern void* memcpy(void*, const void*, unsigned long);
extern void* memset(void*, int, unsigned long);
extern int memcmp(const void*, const void*, unsigned long);
extern int setjmp(void*);
extern int vfork(void);
int absolute(int a) { return abs(a); }
long absolute_long(long a) { return labs(a); }
void* copies(void* a, void* b) { return memcpy(a, b, 4); }
void* fills(void* a) { return memset(a, 0, 4); }
int compares(void* a, void* b) { return memcmp(a, b, 4); }
int saves(void* a) { return setjmp(a); }
int forks(void) { return vfork(); }
