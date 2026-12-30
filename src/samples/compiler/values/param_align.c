// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// `aligned` on a function parameter (#6624): aligns the parameter's local home and sets `_Alignof(p)` as clang does
// across integers, floating-point types, structs, vectors, stack-passed parameters (including >96B stack arguments),
// variadic functions, static functions inlined by buster-opt, always_inline functions (including in variadic callers),
// aligned typedefs, array-adjusted parameters, K&R parameter declarations and prototype-vs-definition precedence.

#include <stdarg.h>
#include <stdint.h>

typedef struct
{
    char b[1];
} PaS1;

typedef struct
{
    char b[2];
} PaS2;

typedef struct
{
    char b[3];
} PaS3;

typedef struct
{
    char b[5];
} PaS5;

typedef struct
{
    char b[7];
} PaS7;

typedef struct
{
    int a;
    int b;
} PaS8;

typedef struct
{
    char b[9];
} PaS9;

typedef struct
{
    char b[12];
} PaS12;

typedef struct
{
    char b[15];
} PaS15;

typedef struct
{
    long a;
    long b;
} PaS16;

typedef struct
{
    char b[17];
} PaS17;

typedef struct
{
    char b[24];
} PaS24;

typedef struct
{
    char b[32];
} PaS32;

typedef struct
{
    char b[48];
} PaS48;

typedef struct
{
    char b[64];
} PaS64;

typedef struct
{
    _Alignas(32) int v[3];
} PaW;

typedef struct
{
    int a[4];
} PaSArr;

typedef int PaV2i __attribute__((vector_size(8)));
typedef int PaV4i __attribute__((vector_size(16)));
typedef int PaV8i __attribute__((vector_size(32)));
typedef int PaV16i __attribute__((vector_size(64)));
typedef PaV4i PaV4_256 __attribute__((aligned(256)));
typedef PaV8i PaA5 __attribute__((aligned(512)));
typedef PaV16i PaV16_512 __attribute__((aligned(512)));
typedef int PaI64a __attribute__((aligned(64)));
typedef double PaD64a __attribute__((aligned(64)));
typedef PaS8 PaS8_64a __attribute__((aligned(64)));

__attribute__((noinline)) uintptr_t pa_hide(const volatile void* p)
{
    volatile uintptr_t v = (uintptr_t)p;
    return v;
}

__attribute__((noinline)) static int pa_int64(int p __attribute__((aligned(64))))
{
    return (pa_hide(&p) % 64u == 0u) && (_Alignof(p) == 64u) && (p == 0x1234567);
}

__attribute__((noinline)) static int pa_int_types(
    char c __attribute__((aligned(64))),
    short s __attribute__((aligned(64))),
    long l __attribute__((aligned(64))),
    __int128 w __attribute__((aligned(64))),
    void* ptr __attribute__((aligned(64))))
{
    return (pa_hide(&c) % 64u == 0u) && (_Alignof(c) == 64u) && (c == 42) &&
           (pa_hide(&s) % 64u == 0u) && (_Alignof(s) == 64u) && (s == 1234) &&
           (pa_hide(&l) % 64u == 0u) && (_Alignof(l) == 64u) && (l == 987654321L) &&
           (pa_hide(&w) % 64u == 0u) && (_Alignof(w) == 64u) && (w == (((__int128)7 << 64) | 99)) &&
           (pa_hide(&ptr) % 64u == 0u) && (_Alignof(ptr) == 64u) && (ptr == (void*)(uintptr_t)0xdeadbeefULL);
}

__attribute__((noinline)) static int pa_floats(
    float f __attribute__((aligned(64))),
    double d __attribute__((aligned(64))),
    long double ld __attribute__((aligned(64))))
{
    return (pa_hide(&f) % 64u == 0u) && (_Alignof(f) == 64u) && (f == 3.5f) &&
           (pa_hide(&d) % 64u == 0u) && (_Alignof(d) == 64u) && (d == 12.25) &&
           (pa_hide(&ld) % 64u == 0u) && (_Alignof(ld) == 64u) && (ld == 27.5L);
}

__attribute__((noinline)) static int pa_structs_vec(
    PaS1 s1 __attribute__((aligned(64))),
    PaS8 s8 __attribute__((aligned(64))),
    PaS16 s16 __attribute__((aligned(64))),
    PaSArr sarr __attribute__((aligned(64))),
    PaV4i v __attribute__((aligned(64))),
    PaV8i v8 __attribute__((aligned(64))),
    PaV16i v16 __attribute__((aligned(128))))
{
    return (pa_hide(&s1) % 64u == 0u) && (_Alignof(s1) == 64u) && (s1.b[0] == 77) &&
           (pa_hide(&s8) % 64u == 0u) && (_Alignof(s8) == 64u) && (s8.a == 11 && s8.b == 22) &&
           (pa_hide(&s16) % 64u == 0u) && (_Alignof(s16) == 64u) && (s16.a == 101L && s16.b == 202L) &&
           (pa_hide(sarr.a) % 64u == 0u) && (_Alignof(sarr) == 64u) && (sarr.a[0] == 3 && sarr.a[3] == 11) &&
           (pa_hide(&v) % 64u == 0u) && (_Alignof(v) == 64u) && (v[0] == 10 && v[3] == 40) &&
           (pa_hide(&v8) % 64u == 0u) && (_Alignof(v8) == 64u) && (v8[0] == 1 && v8[7] == 8) &&
           (pa_hide(&v16) % 128u == 0u) && (_Alignof(v16) == 128u) && (v16[0] == 1 && v16[15] == 16);
}

__attribute__((noinline)) static int pa_stack_passed(
    long g1, long g2, long g3, long g4, long g5, long g6,
    long s1, long s2, long s3, long s4, long s5, long s6, long s7, long s8,
    long s9, long s10, long s11, long s12, long s13, long s14,
    double f1, double f2, double f3, double f4, double f5, double f6, double f7, double f8,
    __attribute__((aligned(64))) int pi,
    __attribute__((aligned(64))) double pd,
    __attribute__((aligned(128))) PaV4i pv)
{
    const long sum = g1 + g2 + g3 + g4 + g5 + g6 +
                     s1 + s2 + s3 + s4 + s5 + s6 + s7 + s8 + s9 + s10 + s11 + s12 + s13 + s14 +
                     (long)(f1 + f2 + f3 + f4 + f5 + f6 + f7 + f8);
    return (sum == 246) &&
           (pa_hide(&pi) % 64u == 0u) && (_Alignof(pi) == 64u) && (pi == 55) &&
           (pa_hide(&pd) % 64u == 0u) && (_Alignof(pd) == 64u) && (pd == 9.5) &&
           (pa_hide(&pv) % 128u == 0u) && (_Alignof(pv) == 128u) && (pv[0] == 1 && pv[3] == 4);
}

__attribute__((noinline)) static int pa_variadic(
    int p __attribute__((aligned(64))),
    double d __attribute__((aligned(64))),
    PaV4i v __attribute__((aligned(128))),
    int count, ...)
{
    va_list ap;
    va_start(ap, count);
    int acc = 0;
    for (int i = 0; i < count; i += 1)
    {
        acc += va_arg(ap, int);
    }
    va_end(ap);
    return (acc == 60) &&
           (pa_hide(&p) % 64u == 0u) && (_Alignof(p) == 64u) && (p == 7) &&
           (pa_hide(&d) % 64u == 0u) && (_Alignof(d) == 64u) && (d == 4.5) &&
           (pa_hide(&v) % 128u == 0u) && (_Alignof(v) == 128u) && (v[0] == 2 && v[3] == 8);
}

static int pa_inl_int(int p __attribute__((aligned(64))))
{
    return (pa_hide(&p) % 64u == 0u) && (_Alignof(p) == 64u) && (p == 42);
}

static int pa_inl_dbl(double p __attribute__((aligned(64))))
{
    return (pa_hide(&p) % 64u == 0u) && (_Alignof(p) == 64u) && (p == 3.5);
}

static int pa_inl_s8(PaS8 p __attribute__((aligned(64))))
{
    return (pa_hide(&p) % 64u == 0u) && (_Alignof(p) == 64u) && (p.a == 1 && p.b == 2);
}

static int pa_inl_v4i(PaV4i p __attribute__((aligned(128))))
{
    return (pa_hide(&p) % 128u == 0u) && (_Alignof(p) == 128u) && (p[0] == 5 && p[3] == 8);
}

static int pa_inl_td(PaI64a p)
{
    return (pa_hide(&p) % 64u == 0u) && (_Alignof(p) == 64u) && (p == 77);
}

static int pa_inl_no_addr(int p __attribute__((aligned(64))))
{
    return (_Alignof(p) == 64u) && (p == 88);
}

inline __attribute__((always_inline)) int pa_ai_int(int p __attribute__((aligned(64))))
{
    return (pa_hide(&p) % 64u == 0u) && (_Alignof(p) == 64u) && (p == 99);
}

inline __attribute__((always_inline)) int pa_ai_v4i(PaV4i p __attribute__((aligned(128))))
{
    return (pa_hide(&p) % 128u == 0u) && (_Alignof(p) == 128u) && (p[0] == 9 && p[3] == 12);
}

__attribute__((noinline)) static int pa_ai_in_variadic(int n, ...)
{
    va_list ap;
    va_start(ap, n);
    const int x = va_arg(ap, int);
    va_end(ap);
    return (x == 13) && pa_ai_int(99) && pa_ai_v4i((PaV4i){ 9, 10, 11, 12 });
}

__attribute__((noinline)) static int pa_forms_proto_ignored(int p __attribute__((aligned(64))));
__attribute__((noinline)) static int pa_forms_proto_ignored(int p)
{
    return (_Alignof(p) == 4u) && (p == 11);
}

__attribute__((noinline)) static int pa_forms_def_honored(int p);
__attribute__((noinline)) static int pa_forms_def_honored(int p __attribute__((aligned(64))))
{
    return (pa_hide(&p) % 64u == 0u) && (_Alignof(p) == 64u) && (p == 22);
}

__attribute__((noinline)) static int pa_kr_multi(a, b)
    int __attribute__((aligned(32))) a, b __attribute__((aligned(64)));
{
    return (pa_hide(&a) % 32u == 0u) && (_Alignof(a) == 32u) && (a == 10) &&
           (pa_hide(&b) % 64u == 0u) && (_Alignof(b) == 64u) && (b == 20);
}

__attribute__((noinline)) static int pa_forms(
    PaI64a td_i,
    PaD64a td_d,
    PaS8_64a td_s,
    int small_al __attribute__((aligned(2))),
    char bare_al __attribute__((aligned)),
    __attribute__((aligned(16))) int multi_al __attribute__((aligned(64))),
    int (__attribute__((aligned(64))) paren_al),
    int arr_al[4] __attribute__((aligned(64))),
    int (*cb)(int x __attribute__((aligned(64)))),
    int plain_after,
    int mut __attribute__((aligned(64))),
    int big __attribute__((aligned(256))))
{
    int* const mp = &mut;
    *mp += 10;
    mut += 5;
    return (pa_hide(&td_i) % 64u == 0u) && (_Alignof(td_i) == 64u) && (_Alignof(__typeof__(td_i)) == 64u) && (td_i == 123) &&
           (pa_hide(&td_d) % 64u == 0u) && (_Alignof(td_d) == 64u) && (td_d == 6.5) &&
           (pa_hide(&td_s) % 64u == 0u) && (_Alignof(td_s) == 64u) && (td_s.a == 7 && td_s.b == 8) &&
           (_Alignof(small_al) == 2u) && (small_al == 99) &&
           (pa_hide(&bare_al) % 16u == 0u) && (_Alignof(bare_al) == 16u) && (bare_al == 12) &&
           (pa_hide(&multi_al) % 64u == 0u) && (_Alignof(multi_al) == 64u) && (multi_al == 77) &&
           (pa_hide(&paren_al) % 64u == 0u) && (_Alignof(paren_al) == 64u) && (paren_al == 88) &&
           (pa_hide(&arr_al) % 64u == 0u) && (_Alignof(arr_al) == 64u) && (arr_al[2] == 33) &&
           (_Alignof(plain_after) == 4u) && (plain_after == 7) && (cb(0x1234567) == 1) &&
           (((uintptr_t)mp % 64u) == 0u) && (mut == 25) &&
           (pa_hide(&big) % 256u == 0u) && (_Alignof(big) == 256u) && (big == 44);
}

__attribute__((noinline)) static int pa_a5_proto(PaA5 p0)
{
    return (pa_hide(&p0) % 512u == 0u) && (_Alignof(p0) == 512u) && (p0[0] == 7 && p0[7] == 14);
}

__attribute__((noinline)) static int pa_a5_kr(p0)
    PaA5 p0;
{
    return (pa_hide(&p0) % 512u == 0u) && (_Alignof(p0) == 512u) && (p0[0] == 7 && p0[7] == 14);
}

__attribute__((noinline)) static int pa_a5_kr_stk(g1, g2, g3, g4, g5, g6, g7, p0)
    long g1, g2, g3, g4, g5, g6, g7;
    PaA5 p0;
{
    return (g1 + g2 + g3 + g4 + g5 + g6 + g7 == 28L) &&
           (pa_hide(&p0) % 512u == 0u) && (_Alignof(p0) == 512u) && (p0[0] == 7 && p0[7] == 14);
}

__attribute__((noinline)) static int pa_v4_kr_stk(f1, f2, f3, f4, f5, f6, f7, f8, f9, p0)
    double f1, f2, f3, f4, f5, f6, f7, f8, f9;
    PaV4_256 p0;
{
    return (f9 == 9.0) && (f1 + f8 == 9.0) &&
           (pa_hide(&p0) % 256u == 0u) && (_Alignof(p0) == 256u) && (p0[0] == 10 && p0[3] == 40);
}

__attribute__((noinline)) static int pa_v16_kr_stk(g1, g2, g3, g4, g5, g6, g7, p0)
    long g1, g2, g3, g4, g5, g6, g7;
    PaV16_512 p0;
{
    return (g7 == 7L) && (g1 == 1L) &&
           (pa_hide(&p0) % 512u == 0u) && (_Alignof(p0) == 512u) && (p0[0] == 1 && p0[15] == 16);
}

__attribute__((noinline)) static int pa_a5_var(PaA5 p0, int n, ...)
{
    va_list ap;
    va_start(ap, n);
    int sum = 0;
    for (int i = 0; i < n; i += 1)
    {
        sum += va_arg(ap, int);
    }
    va_end(ap);
    return (sum == 30) && (pa_hide(&p0) % 512u == 0u) && (_Alignof(p0) == 512u) && (p0[0] == 7 && p0[7] == 14);
}

inline __attribute__((always_inline)) int pa_a5_ai(PaA5 p0)
{
    return (pa_hide(&p0) % 512u == 0u) && (_Alignof(p0) == 512u) && (p0[0] == 7 && p0[7] == 14);
}

__attribute__((noinline)) static int pa_small_sizes_a(
    PaS2 s2 __attribute__((aligned(64))),
    PaS3 s3 __attribute__((aligned(64))),
    PaS5 s5 __attribute__((aligned(64))),
    PaS7 s7 __attribute__((aligned(64))),
    PaV2i v2 __attribute__((aligned(128))))
{
    return (pa_hide(&s2) % 64u == 0u) && (s2.b[0] == 2) &&
           (pa_hide(&s3) % 64u == 0u) && (s3.b[2] == 3) &&
           (pa_hide(&s5) % 64u == 0u) && (s5.b[4] == 5) &&
           (pa_hide(&s7) % 64u == 0u) && (s7.b[6] == 7) &&
           (pa_hide(&v2) % 128u == 0u) && (v2[0] == 21 && v2[1] == 22);
}

__attribute__((noinline)) static int pa_small_sizes_b(
    PaS9 s9 __attribute__((aligned(64))),
    PaS12 s12 __attribute__((aligned(64))),
    PaS15 s15 __attribute__((aligned(64))))
{
    return (pa_hide(&s9) % 64u == 0u) && (s9.b[8] == 9) &&
           (pa_hide(&s12) % 64u == 0u) && (s12.b[11] == 12) &&
           (pa_hide(&s15) % 64u == 0u) && (s15.b[14] == 15);
}

__attribute__((noinline)) static int pa_small_sizes_kr(s3, s7, s9, s15)
    PaS3 s3 __attribute__((aligned(64)));
    PaS7 s7 __attribute__((aligned(64)));
    PaS9 s9 __attribute__((aligned(64)));
    PaS15 s15 __attribute__((aligned(64)));
{
    return (pa_hide(&s3) % 64u == 0u) && (s3.b[2] == 3) &&
           (pa_hide(&s7) % 64u == 0u) && (s7.b[6] == 7) &&
           (pa_hide(&s9) % 64u == 0u) && (s9.b[8] == 9) &&
           (pa_hide(&s15) % 64u == 0u) && (s15.b[14] == 15);
}

__attribute__((noinline)) static int pa_s16_kr(s16)
    PaS16 s16 __attribute__((aligned(128)));
{
    return (pa_hide(&s16) % 128u == 0u) && (s16.a == 101L && s16.b == 202L);
}

__attribute__((noinline)) static int pa_kr_w_plain(p0, p1)
    PaW p0;
    int p1;
{
    return (pa_hide(&p0) % 32u == 0u) && (_Alignof(p0) == 32u) && (p0.v[0] == 9 && p1 == 5);
}

// An attribute immediately before the first old-style parameter declaration belongs to the function, not to p0.
__attribute__((noinline)) static int pa_kr_fn_lead(p0, p1)
    __attribute__((aligned(256))) PaW p0;
    int p1;
{
    return (pa_hide(&p0) % 32u == 0u) && (_Alignof(p0) == 32u) && (p0.v[0] == 9 && p1 == 5);
}

#ifndef __clang__
// Clang leaves >16B byval structs at their ABI stack alignment rather than relocating them; both wavefront drivers
// relocate them to their requested parameter alignment.
__attribute__((noinline)) static int pa_kr_w_after(p0, p1)
    PaW __attribute__((aligned(256))) p0;
    int p1;
{
    return (pa_hide(&p0) % 256u == 0u) && (_Alignof(p0) == 256u) && (p0.v[0] == 9 && p1 == 5);
}

__attribute__((noinline)) static int pa_kr_w_second(p0, p1)
    int p1;
    __attribute__((aligned(256))) PaW p0;
{
    return (pa_hide(&p0) % 256u == 0u) && (_Alignof(p0) == 256u) && (p0.v[0] == 9 && p1 == 5);
}

__attribute__((noinline)) static int pa_big_structs(
    PaS17 s17 __attribute__((aligned(64))),
    PaS24 s24 __attribute__((aligned(64))),
    PaS32 s32 __attribute__((aligned(128))),
    PaS48 s48 __attribute__((aligned(128))),
    PaS64 s64 __attribute__((aligned(256))),
    PaW w __attribute__((aligned(256))))
{
    return (pa_hide(&s17) % 64u == 0u) && (_Alignof(s17) == 64u) && (s17.b[16] == 17) &&
           (pa_hide(&s24) % 64u == 0u) && (_Alignof(s24) == 64u) && (s24.b[23] == 24) &&
           (pa_hide(&s32) % 128u == 0u) && (_Alignof(s32) == 128u) && (s32.b[31] == 32) &&
           (pa_hide(&s48) % 128u == 0u) && (_Alignof(s48) == 128u) && (s48.b[47] == 48) &&
           (pa_hide(&s64) % 256u == 0u) && (_Alignof(s64) == 256u) && (s64.b[63] == 64) &&
           (pa_hide(&w) % 256u == 0u) && (_Alignof(w) == 256u) && (w.v[0] == 9);
}

inline __attribute__((always_inline)) int pa_ai_big(
    PaS24 s24 __attribute__((aligned(128))),
    PaW w __attribute__((aligned(256))))
{
    return (pa_hide(&s24) % 128u == 0u) && (s24.b[23] == 24) &&
           (pa_hide(&w) % 256u == 0u) && (w.v[0] == 9);
}

__attribute__((noinline)) static int pa_call_ai_big(PaS24 s24, PaW w)
{
    return pa_ai_big(s24, w);
}
#endif

// Joint acceptance checks (#6624 + #6965): addressed 32-byte vector parameter aligned to 64 beside an independent
// 128-aligned local and adjacent ordinary values, verifying addresses, lane values, in-callee mutation leaving the
// caller's copy intact, variadic, >12 stack integer arguments, always_inline, and bidirectional Clang/Buster ABI.
extern int pa_abi_clang_plain(int adj0, PaV8i p, int adj1);
extern int pa_abi_clang_var(int adj0, PaV8i p, int adj1, int n, ...);
extern int pa_abi_clang_stk14(
    long g1, long g2, long g3, long g4, long g5, long g6,
    long s1, long s2, long s3, long s4, long s5, long s6, long s7,
    long s8, long s9, long s10, long s11, long s12, long s13, long s14,
    PaV8i p, int adj1);

int pa_v8_eq(PaV8i v, int base)
{
    return v[0] == base && v[1] == base + 1 && v[2] == base + 2 && v[3] == base + 3 &&
           v[4] == base + 4 && v[5] == base + 5 && v[6] == base + 6 && v[7] == base + 7;
}

__attribute__((noinline)) int pa_abi_buster_plain(int adj0, PaV8i p __attribute__((aligned(64))), int adj1)
{
    _Alignas(128) int loc[4] = { 101, 102, 103, 104 };
    volatile int ord_before = adj0 * 10 + adj1;
    const int addr_ok = (pa_hide(&p) % 64u == 0u) && (_Alignof(p) == 64u) &&
                        (pa_hide(loc) % 128u == 0u) && (_Alignof(loc) == 128u);
    const int lanes_ok = pa_v8_eq(p, 7);
    int* const pp = (int*)&p;
    pp[0] += 100;
    p[7] += 200;
    loc[0] += 50;
    loc[3] += 60;
    const int mut_ok = (p[0] == 107) && (p[1] == 8) && (p[6] == 13) && (p[7] == 214) &&
                       (loc[0] == 151) && (loc[1] == 102) && (loc[2] == 103) && (loc[3] == 164) &&
                       (ord_before == adj0 * 10 + adj1) && (adj0 == 19) && (adj1 == 23);
    return addr_ok && lanes_ok && mut_ok;
}

__attribute__((noinline)) int pa_abi_buster_var(int adj0, PaV8i p __attribute__((aligned(64))), int adj1, int n, ...)
{
    _Alignas(128) int loc[4] = { 201, 202, 203, 204 };
    volatile int ord = adj0 + adj1;
    va_list ap;
    va_start(ap, n);
    int acc = 0;
    for (int i = 0; i < n; i += 1)
    {
        acc += va_arg(ap, int);
    }
    va_end(ap);
    const int addr_ok = (pa_hide(&p) % 64u == 0u) && (_Alignof(p) == 64u) &&
                        (pa_hide(loc) % 128u == 0u) && (_Alignof(loc) == 128u);
    const int lanes_ok = pa_v8_eq(p, 7);
    int* const pp = (int*)&p;
    pp[2] += 300;
    p[5] += 400;
    loc[1] += 70;
    return addr_ok && lanes_ok && (acc == 60) && (p[2] == 309) && (p[5] == 412) &&
           (loc[0] == 201 && loc[1] == 272 && loc[3] == 204) && (ord == adj0 + adj1) && (adj0 == 19) && (adj1 == 23);
}

__attribute__((noinline)) int pa_abi_buster_stk14(
    long g1, long g2, long g3, long g4, long g5, long g6,
    long s1, long s2, long s3, long s4, long s5, long s6, long s7,
    long s8, long s9, long s10, long s11, long s12, long s13, long s14,
    PaV8i p __attribute__((aligned(64))), int adj1)
{
    _Alignas(128) int loc[4] = { 301, 302, 303, 304 };
    const long sum = g1 + g2 + g3 + g4 + g5 + g6 +
                     s1 + s2 + s3 + s4 + s5 + s6 + s7 + s8 + s9 + s10 + s11 + s12 + s13 + s14;
    volatile long ord = sum + adj1;
    const int addr_ok = (pa_hide(&p) % 64u == 0u) && (_Alignof(p) == 64u) &&
                        (pa_hide(loc) % 128u == 0u) && (_Alignof(loc) == 128u);
    const int lanes_ok = pa_v8_eq(p, 7);
    int* const pp = (int*)&p;
    pp[1] += 500;
    p[6] += 600;
    loc[2] += 80;
    return addr_ok && lanes_ok && (sum == 210L) && (adj1 == 29) && (ord == 239L) &&
           (p[1] == 508) && (p[6] == 613) && (loc[0] == 301 && loc[2] == 383 && loc[3] == 304);
}

__attribute__((noinline)) int pa_abi_buster_kr(p)
    PaA5 p;
{
    _Alignas(128) int loc[4] = { 401, 402, 403, 404 };
    const int addr_ok = (pa_hide(&p) % 512u == 0u) && (_Alignof(p) == 512u) &&
                        (pa_hide(loc) % 128u == 0u) && (_Alignof(loc) == 128u);
    const int lanes_ok = pa_v8_eq(p, 7);
    p[0] += 700;
    p[7] += 800;
    loc[3] += 90;
    return addr_ok && lanes_ok && (p[0] == 707) && (p[7] == 814) && (loc[0] == 401 && loc[3] == 494);
}

inline __attribute__((always_inline)) int pa_joint_ai(int adj0, PaV8i p __attribute__((aligned(64))), int adj1)
{
    _Alignas(128) int loc[4] = { 501, 502, 503, 504 };
    volatile int ord = adj0 * 3 + adj1;
    const int addr_ok = (pa_hide(&p) % 64u == 0u) && (_Alignof(p) == 64u) &&
                        (pa_hide(loc) % 128u == 0u) && (_Alignof(loc) == 128u);
    const int lanes_ok = pa_v8_eq(p, 7);
    int* const pp = (int*)&p;
    pp[3] += 111;
    p[4] += 222;
    loc[0] += 11;
    return addr_ok && lanes_ok && (p[3] == 121) && (p[4] == 233) &&
           (loc[0] == 512 && loc[3] == 504) && (ord == adj0 * 3 + adj1) && (adj0 == 19) && (adj1 == 23);
}

__attribute__((noinline)) static int pa_joint_ai_from_var(PaV8i v, int n, ...)
{
    va_list ap;
    va_start(ap, n);
    const int x = va_arg(ap, int);
    va_end(ap);
    const int r = pa_joint_ai(19, v, 23);
    return (x == 31) && r && pa_v8_eq(v, 7);
}

__attribute__((noinline)) static int pa_joint_ai_from_stk14(
    long g1, long g2, long g3, long g4, long g5, long g6,
    long s1, long s2, long s3, long s4, long s5, long s6, long s7,
    long s8, long s9, long s10, long s11, long s12, long s13, long s14,
    PaV8i v)
{
    const long sum = g1 + g2 + g3 + g4 + g5 + g6 +
                     s1 + s2 + s3 + s4 + s5 + s6 + s7 + s8 + s9 + s10 + s11 + s12 + s13 + s14;
    const int r = pa_joint_ai(19, v, 23);
    return (sum == 210L) && r && pa_v8_eq(v, 7);
}

__attribute__((noinline)) static void pa_run_a(long* out)
{
    int arr4[4] = { 11, 22, 33, 44 };
    PaV4i v4 = { 10, 20, 30, 40 };
    PaV16i v16 = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16 };
    PaS16 s16 = { 101L, 202L };
    out[0] &= pa_int64(0x1234567);
    out[1] &= pa_int_types(42, 1234, 987654321L, ((__int128)7 << 64) | 99, (void*)(uintptr_t)0xdeadbeefULL);
    out[2] &= pa_floats(3.5f, 12.25, 27.5L);
    out[3] &= pa_structs_vec((PaS1){ { 77 } }, (PaS8){ 11, 22 }, s16, (PaSArr){ { 3, 5, 7, 11 } },
                             v4, (PaV8i){ 1, 2, 3, 4, 5, 6, 7, 8 }, v16);
    out[4] &= pa_stack_passed(1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20,
                              1.0, 2.0, 3.0, 4.0, 5.0, 6.0, 7.0, 8.0,
                              55, 9.5, (PaV4i){ 1, 2, 3, 4 });
    out[5] &= pa_variadic(7, 4.5, (PaV4i){ 2, 4, 6, 8 }, 3, 10, 20, 30);
    out[6] &= pa_inl_int(42) && pa_inl_dbl(3.5) && pa_inl_s8((PaS8){ 1, 2 }) && pa_inl_v4i((PaV4i){ 5, 6, 7, 8 }) &&
              pa_inl_td(77) && pa_inl_no_addr(88);
    out[7] &= pa_ai_int(99) && pa_ai_v4i((PaV4i){ 9, 10, 11, 12 }) && pa_ai_in_variadic(1, 13);
    out[8] &= pa_forms_proto_ignored(11) && pa_forms_def_honored(22) && pa_kr_multi(10, 20) &&
              pa_forms(123, 6.5, (PaS8){ 7, 8 }, 99, 12, 77, 88, arr4, pa_int64, 7, 10, 44);
}

__attribute__((noinline)) static void pa_run_b(long* out)
{
    PaV4i v4 = { 10, 20, 30, 40 };
    PaV8i v8 = { 7, 8, 9, 10, 11, 12, 13, 14 };
    PaV16i v16 = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16 };
    PaS2 s2 = { { 2, 2 } };
    PaS3 s3 = { { 1, 2, 3 } };
    PaS5 s5 = { { 1, 2, 3, 4, 5 } };
    PaS7 s7 = { { 1, 2, 3, 4, 5, 6, 7 } };
    PaS9 s9 = { { 1, 2, 3, 4, 5, 6, 7, 8, 9 } };
    PaS12 s12 = { { [11] = 12 } };
    PaS15 s15 = { { [14] = 15 } };
    PaS16 s16 = { 101L, 202L };
    PaW w = { { 9, 1, 2 } };
    out[9] &= pa_a5_proto(v8) && pa_a5_kr(v8) && pa_a5_kr_stk(1L, 2L, 3L, 4L, 5L, 6L, 7L, v8) &&
              pa_v4_kr_stk(1.0, 2.0, 3.0, 4.0, 5.0, 6.0, 7.0, 8.0, 9.0, v4) &&
              pa_v16_kr_stk(1L, 2L, 3L, 4L, 5L, 6L, 7L, v16) &&
              pa_a5_var(v8, 2, 10, 20) && pa_a5_ai(v8);
    out[10] &= pa_small_sizes_a(s2, s3, s5, s7, (PaV2i){ 21, 22 }) &&
               pa_small_sizes_b(s9, s12, s15) &&
               pa_small_sizes_kr(s3, s7, s9, s15) && pa_s16_kr(s16) && pa_kr_w_plain(w, 5) &&
               pa_kr_fn_lead(w, 5);
#ifndef __clang__
    PaS17 s17 = { { [16] = 17 } };
    PaS24 s24 = { { [23] = 24 } };
    PaS32 s32 = { { [31] = 32 } };
    PaS48 s48 = { { [47] = 48 } };
    PaS64 s64 = { { [63] = 64 } };
    out[11] &= pa_kr_w_after(w, 5) && pa_kr_w_second(w, 5) &&
               pa_big_structs(s17, s24, s32, s48, s64, w) && pa_call_ai_big(s24, w);
#endif
}

__attribute__((noinline)) static void pa_run_c(long* out)
{
    PaV8i keep = { 7, 8, 9, 10, 11, 12, 13, 14 };
    out[12] &= pa_abi_buster_plain(19, keep, 23) && pa_v8_eq(keep, 7) &&
               pa_abi_buster_kr(keep) && pa_v8_eq(keep, 7);
    out[13] &= pa_abi_buster_var(19, keep, 23, 3, 10, 20, 30) && pa_v8_eq(keep, 7) &&
               pa_abi_buster_stk14(1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, keep, 29) &&
               pa_v8_eq(keep, 7);
    out[14] &= pa_joint_ai(19, keep, 23) && pa_v8_eq(keep, 7) &&
               pa_joint_ai_from_var(keep, 1, 31) && pa_v8_eq(keep, 7) &&
               pa_joint_ai_from_stk14(1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, keep) &&
               pa_v8_eq(keep, 7);
    out[15] &= pa_abi_clang_plain(19, keep, 23) && pa_v8_eq(keep, 7) &&
               pa_abi_clang_var(19, keep, 23, 3, 10, 20, 30) && pa_v8_eq(keep, 7) &&
               pa_abi_clang_stk14(1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, keep, 29) &&
               pa_v8_eq(keep, 7);
}

__attribute__((noinline)) static void pa_at_depth(int depth, long* out)
{
    volatile char pad[16];
    pad[0] = (char)depth;
    if (depth > 0)
    {
        pa_at_depth(depth - 1, out);
    }
    else
    {
        pa_run_a(out);
        pa_run_b(out);
        pa_run_c(out);
    }
    (void)pad[0];
}

int param_align_values(long* out)
{
    const int n = 16;
    for (int i = 0; i < n; i += 1)
    {
        out[i] = 1;
    }
    for (int d = 0; d < 8; d += 1)
    {
        pa_at_depth(d, out);
    }
    return n;
}
