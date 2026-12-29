// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Clang __attribute__((overloadable)) mangled symbol names (#6927), compared against clang's symbol table:
// builtin types, compound types, qualifiers, _Atomic, vectors, complex, tags, anonymous typedefs, base-36
// substitutions, static (_ZL), one unmarked overload, and custom __asm__ labels.

struct ov_s
{
    int x;
};

union ov_u
{
    int x;
};

enum ov_e
{
    OV_E0 = 0
};

typedef struct
{
    int x;
} ov_anon_s;

typedef int ov_v4i __attribute__((vector_size(16)));

int ov_b(void) __attribute__((overloadable)) { return 0; }
int ov_b(_Bool a) __attribute__((overloadable)) { return a; }
int ov_b(char a) __attribute__((overloadable)) { return a; }
int ov_b(signed char a) __attribute__((overloadable)) { return a; }
int ov_b(unsigned char a) __attribute__((overloadable)) { return a; }
int ov_b(short a) __attribute__((overloadable)) { return a; }
int ov_b(unsigned short a) __attribute__((overloadable)) { return a; }
int ov_b(int a) __attribute__((overloadable)) { return a; }
int ov_b(unsigned int a) __attribute__((overloadable)) { return (int)a; }
int ov_b(long a) __attribute__((overloadable)) { return (int)a; }
int ov_b(unsigned long a) __attribute__((overloadable)) { return (int)a; }
int ov_b(long long a) __attribute__((overloadable)) { return (int)a; }
int ov_b(unsigned long long a) __attribute__((overloadable)) { return (int)a; }
int ov_b(float a) __attribute__((overloadable)) { return (int)a; }
int ov_b(double a) __attribute__((overloadable)) { return (int)a; }
int ov_b(long double a) __attribute__((overloadable)) { return (int)a; }
int ov_b(__int128 a) __attribute__((overloadable)) { return (int)a; }
int ov_b(unsigned __int128 a) __attribute__((overloadable)) { return (int)a; }
int ov_b(__float128 a) __attribute__((overloadable)) { return (int)a; }
int ov_b(float _Complex a) __attribute__((overloadable)) { return (int)__real__ a; }
int ov_b(double _Complex a) __attribute__((overloadable)) { return (int)__real__ a; }
int ov_b(long double _Complex a) __attribute__((overloadable)) { return (int)__real__ a; }

int ov_c(int* p) __attribute__((overloadable)) { return *p; }
int ov_c(const int* p) __attribute__((overloadable)) { return *p; }
int ov_c(volatile int* p) __attribute__((overloadable)) { return *p; }
int ov_c(int* restrict* p) __attribute__((overloadable)) { return **p; }
int ov_c(int** p) __attribute__((overloadable)) { return **p; }
int ov_c(struct ov_s s) __attribute__((overloadable)) { return s.x; }
int ov_c(struct ov_s* s) __attribute__((overloadable)) { return s->x; }
int ov_c(struct ov_s* a, struct ov_s* b) __attribute__((overloadable)) { return a->x + b->x; }
int ov_c(union ov_u u) __attribute__((overloadable)) { return u.x; }
int ov_c(enum ov_e e) __attribute__((overloadable)) { return (int)e; }
int ov_c(ov_anon_s s) __attribute__((overloadable)) { return s.x; }
int ov_c(int (*fp)(int, double)) __attribute__((overloadable)) { return fp(1, 0.0); }
int ov_c(int (*ap)[4]) __attribute__((overloadable)) { return (*ap)[0]; }
int ov_c(ov_v4i v) __attribute__((overloadable)) { return v[0]; }
int ov_c(int x, ...) __attribute__((overloadable)) { return x; }
int ov_c(...) __attribute__((overloadable)) { return 7; }
int ov_c(_Atomic int* p) __attribute__((overloadable)) { return *p; }
int ov_c(const _Atomic int* p) __attribute__((overloadable)) { return *p; }
int ov_c(int* a, const int* b, int* c) __attribute__((overloadable)) { return *a + *b + *c; }
int ov_c(const int* a, const int* b) __attribute__((overloadable)) { return *a + *b; }
int ov_c(struct ov_s* a, struct ov_s* b, const struct ov_s* c, const struct ov_s* d) __attribute__((overloadable))
{
    return a->x + b->x + c->x + d->x;
}
int ov_c(int (*a)(int), int (*b)(int)) __attribute__((overloadable)) { return a(1) + b(2); }

static int ov_static_fn(int x) __attribute__((overloadable)) { return x + 1; }
int ov_call_static(int x) { return ov_static_fn(x); }

int ov_mix(int x) __attribute__((overloadable)) __asm__("ov_custom_i");
int ov_mix(int x) __attribute__((overloadable)) { return x + 10; }
int ov_mix(double x) __attribute__((overloadable)) { return (int)x + 20; }
int ov_mix(long x) { return (int)x + 30; }

int ov_first(int x) { return x + 1; }
int ov_first(double x) __attribute__((overloadable)) { return (int)x + 2; }

__attribute__((overloadable, section(".text.as_ov1")))
int ov_sec(int x) { return x + 10; }
__attribute__((overloadable, section(".text.as_ov2")))
int ov_sec(double x) { return (int)x + 20; }
int ov_sec(long x) __attribute__((overloadable, section(".text.as_ov3"))) { return (int)x + 30; }

__attribute__((section(".text.as_ov_unm")))
int ov_sec_unm(int x) { return x + 100; }
static __attribute__((always_inline)) int ov_sec_ai_before(double x) { return ov_sec_unm(x); }
__attribute__((section(".text.as_ov_join")))
int ov_sec_unm(double x) __attribute__((overloadable)) { return (int)x + 200; }
static __attribute__((always_inline)) int ov_sec_ai_after(int x, double y) { return ov_sec_unm(x) + ov_sec_unm(y); }

int ov_use_mix(int a, double b, long c)
{
    return ov_mix(a) + ov_mix(b) + ov_mix(c) + ov_first(a) + ov_first(b) +
           ov_sec(a) + ov_sec(b) + ov_sec(c) +
           ov_sec_unm(a) + ov_sec_unm(b) + ov_sec_ai_before(b) + ov_sec_ai_after(a, b);
}
