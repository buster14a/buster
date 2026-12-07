// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// #4191 (#3817's step 3): functions outside what the stream sink writes, one for each thing it refuses. The sink must
// refuse each (the lowering compiles it) and write nothing for it: test-tape-stream counts them, and a function taken
// by mistake would have to be the lowering's stream. The control flow the sink does write is in control.c, logic.c and
// switches.c; what it refuses of it is here: conditions and a switch's value the lowering folds, a switch it dispatches
// through a table or one of 128 cases, a statement after a jump (it writes none), and a conversion sunk into the arm
// of an arm. The places it writes are in places.c, updates.c and commas.c; what it refuses of them is at the end. (An
// address constant as a truth is refused too, but no unit reaches it: the tape path leaves such a unit first.)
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
extern int g_outside;
int member_value(struct S s) { return s.b; }
const char* text(void) { return "text"; }
double floating(double a) { return a + 1.0; }
int from_floating(void) { return (int)real; }
float narrow_floating(float a) { return a; }
_Bool boolean(int a) { return a; }
int from_boolean(void) { return truth; }
int through(int a) { return pointer(a); }
int unprototyped(void) { return old(); }
int variadic(int a, ...) { return a; }
void stops(void) { never(); }
int after(int a) { return a; a = 1; }
int after_goto(int a) { goto end; a = 1; end: return a; }
int after_both(int a) { if (a) return 1; else return 2; return 3; }
int constant_if(int a) { if (1) return a; return 2; }
int constant_else(int a) { if (0) return a; return 2; }
int constant_choice(int a) { return 1 ? a : 2; }
int constant_first(int a) { return 0 && a; }
long arm_of_arm(int a, int b, int c) { return a ? (b && c) : 2; }
int expects(int a) { if (__builtin_expect(a, 0)) return 1; return 0; }
int constant_switch(int a) { switch (3) { case 3: g_outside = a; break; default: g_outside = 2; } return a; }
int table(int a) { switch (a) { case 1: return 1; case 3: return 2; case 5: return 3; case 7: return 4; } return 0; }
int before_cases(int a) { int x; switch (a) { int y; case 1: y = 2; x = y; break; default: x = 0; } return x; }
#define CASES_8(n) case n: case n + 1: case n + 2: case n + 3: case n + 4: case n + 5: case n + 6: case n + 7:
#define CASES_64(n) CASES_8(n) CASES_8(n + 8) CASES_8(n + 16) CASES_8(n + 24) CASES_8(n + 32) CASES_8(n + 40) CASES_8(n + 48) CASES_8(n + 56)
int many_cases(int a) { switch (a) { CASES_64(0) CASES_64(64) return 1; } return 0; }
int size(int a) { return sizeof(a) + a; }
int reads_port(void) { return port; }
void writes_port(int a) { port = a; }
int static_local(void) { static int kept; return kept; }
int array_local(void) { int a[2]; a[0] = 1; return a[0]; }
struct S aggregate(void) { struct S s = { 1, 2 }; return s; }
long double extended(long double a) { return a; }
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
// Places the sink refuses (#4191's slice 2): objects of classes it doesn't write, what the lowering folds and the
// generator doesn't, and what the generator doesn't keep.
struct Bits { int a : 3; int b : 5; };
struct Flags { _Bool t; double d; };
struct Incomplete;
extern _Thread_local int per_thread;
extern struct S records[2];
int bit_field(struct Bits* b) { return b->b; }
int boolean_member(struct Flags* f) { return f->t; }
int floating_member(struct Flags* f) { return f->d > 0; }
void record_copy(struct S* a, struct S* b) { *a = *b; }
int thread_local_read(void) { return per_thread; }
int (*designator(void))(int a, long b) { return ext; }
long address_integer(void) { return (long)&g_outside; }
long address_difference(void) { return &array[3] - &array[1]; }
int address_compare(void) { return &array[1] < &array[2]; }
int* sum_first(int* p, int a) { return (a + 1) + p; }
typedef int Step(int);
Step* function_step(Step* p) { return p + 1; }
int floating_compound(int a) { a += real; return a; }
void bracket_volatile(int x[volatile 5]) { x[3] = 42; }
int folded_comma(int a) { return ((void)a, 5); }
