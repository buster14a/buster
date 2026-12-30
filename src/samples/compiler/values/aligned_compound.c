// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Over-aligned compound literals (#6056): automatic and file-scope compound literals whose type asks for more than
// 16 bytes of alignment (structs, nested structs, unions, sized and unsized arrays, aligned scalar/struct/array
// typedefs and typedef chains, __typeof__, 32/64-byte and over-aligned 16-byte vectors, anonymous and empty aligned
// records) get addresses at a multiple of their alignment across ordinary, variadic, >96B stack-arg, realigned,
// aligned-parameter, VLA, recursive, goto-reentry (#6323) and inlined functions, and across every expression context.
#include <stdarg.h>
#include <stdint.h>

typedef int (*AcCheck)(const void* p, unsigned long align, int value);

struct Ac32
{
    _Alignas(32) int k;
};

struct Ac64
{
    _Alignas(64) int k;
};

struct Ac128
{
    _Alignas(128) int k;
};

struct Ac256
{
    _Alignas(256) int k;
};

struct Ac4096
{
    _Alignas(4096) int k;
};

struct __attribute__((aligned(64))) AcAttr64
{
    int k;
    char tail[5];
};

struct __attribute__((aligned(64))) AcEmpty64
{
};

struct AcNest32
{
    char c;
    struct Ac32 in[2];
};

struct AcNest64
{
    char c;
    struct Ac64 in[2];
};

union AcUnion32
{
    char c;
    _Alignas(32) int k;
};

union AcUnion64
{
    char c;
    _Alignas(64) long k;
};

typedef int AcI32 __attribute__((aligned(32)));
typedef AcI32 AcI32Chain;
typedef const AcI32Chain AcConstI32;
typedef long AcI64 __attribute__((aligned(64)));
typedef int AcI4096 __attribute__((aligned(4096)));
typedef struct
{
    int a[8];
} AcS32 __attribute__((aligned(32)));
typedef int AcArr32[8] __attribute__((aligned(32)));
typedef int AcArr64[16] __attribute__((aligned(64)));
typedef int AcV32 __attribute__((vector_size(32)));
typedef int AcV64 __attribute__((vector_size(64)));
typedef int AcV16_64 __attribute__((vector_size(16), aligned(64)));
typedef int AcV32_64 __attribute__((vector_size(32), aligned(64)));

struct AcOuter64
{
    _Alignas(64) const struct Ac32* p32;
    const struct Ac64* p64;
};

static char ac_pad0 = 1;
static const void* ac_fs_s32 = &(struct Ac32){ 11 };
static char ac_pad1 = 2;
static const void* ac_fs_td32 = &(AcI32){ 12 };
static char ac_pad2 = 3;
static const void* ac_fs_td64 = &(AcI64){ 13 };
static char ac_pad3 = 4;
static const void* ac_fs_td4096 = &(AcI4096){ 14 };
static char ac_pad4 = 5;
static const void* ac_fs_arr32 = (AcArr32){ 15, 1, 2, 3, 4, 5, 6, 7 };
static char ac_pad5 = 6;
static const void* ac_fs_s32_arr = (AcS32[]){ { { 16 } }, { { 17 } } };

static int ac_chk_v(AcCheck chk, const volatile void* p, unsigned long al, int val)
{
    return chk((const void*)p, al, val);
}

static inline int ac_inl_helper(AcCheck chk, int n)
{
    return chk(&(struct Ac64){ n }, 64, n) +
           chk(&(AcConstI32){ n + 1 }, 32, n + 1) +
           chk(&(AcV32){ n, 1, 2, 3, 4, 5, 6, 7 }, 32, n + 2);
}

__attribute__((noinline)) static int ac_take_multi(AcCheck chk, int a, const void* p1, const void* p2, const void* p3, const void* p4)
{
    return a + chk(p1, 32, 1) + chk(p2, 64, 2) + chk(p3, 32, 3) + chk(p4, 64, 4);
}

__attribute__((noinline)) static int ac_vec16_overaligned(AcCheck chk, int n)
{
    return chk(&(AcV16_64){ n, 1, 2, 3 }, 64, n);
}

int ac_forms(AcCheck chk, int n)
{
    AcI32Chain x = n;
    struct Ac64 a64 = { n };
    int s = ac_vec16_overaligned(chk, n);
    s += chk(&(struct Ac32){ n }, 32, n);
    s += chk(&(struct Ac64){ n + 1 }, 64, n + 1);
    s += chk(&(struct Ac128){ n + 2 }, 128, n + 2);
    s += chk(&(struct Ac256){ n + 3 }, 256, n + 3);
    s += chk(&(struct Ac4096){ n + 4 }, 4096, n + 4);
    s += chk(&(struct AcAttr64){ n + 5, { 1, 2, 3, 4, 5 } }, 64, n + 5);
    s += chk(&(struct AcEmpty64){}, 64, n + 6);
    s += chk(((struct AcNest32){ 1, { { n }, { n + 2 } } }).in, 32, n);
    s += chk(&((struct AcNest64){ 2, { { n }, { n + 3 } } }).in[1], 64, n + 3);
    s += chk(&(union AcUnion32){ .k = n + 7 }, 32, n + 7);
    s += chk(&(union AcUnion64){ .k = n + 8 }, 64, n + 8);
    s += chk((struct Ac32[2]){ { n }, { n + 1 } }, 32, n);
    s += chk(&(struct Ac32[2]){ { n }, { n + 1 } }, 32, n + 1);
    s += chk((struct Ac32[]){ { n }, { n + 1 }, { n + 2 } }, 32, n + 2);
    s += chk((struct Ac64[2]){ { n }, { n + 1 } }, 64, n);
    s += chk((struct Ac64[]){ { n }, { n + 1 } }, 64, n + 1);
    s += chk(&(AcI32){ n }, 32, n);
    s += chk(&(AcI32Chain){ n + 1 }, 32, n + 1);
    s += chk(&(AcConstI32){ n + 2 }, 32, n + 2);
    s += chk(&(AcI64){ n + 3 }, 64, n + 3);
    s += chk(&(AcS32){ { n, 1, 2, 3, 4, 5, 6, 7 } }, 32, n);
    s += chk((AcS32[2]){ { { n } }, { { n + 1 } } }, 32, n + 1);
    s += chk((AcS32[]){ { { n } }, { { n + 1 } } }, 32, n + 2);
    s += chk((AcArr32){ n, 1, 2, 3, 4, 5, 6, 7 }, 32, n);
    s += chk((AcArr64){ n, 1, 2, 3 }, 64, n);
    s += chk(&(AcV32){ n, 1, 2, 3, 4, 5, 6, 7 }, 32, n);
    s += chk(&(AcV64){ n, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 }, 64, n);
    s += chk(&(AcV32_64){ n, 1, 2, 3, 4, 5, 6, 7 }, 64, n);
    s += chk(&(const struct Ac32){ n }, 32, n);
    s += ac_chk_v(chk, &(volatile struct Ac32){ n }, 32, n);
    s += chk(&(struct Ac32){ 0 }, 32, 0);
    s += chk(&(struct Ac64){}, 64, 0);
    s += chk(&(struct { _Alignas(32) int k; }){ n }, 32, n);
    s += chk(&(union { char c; _Alignas(64) int k; }){ .k = n }, 64, n);
    s += chk(&(__typeof__(AcI32Chain)){ n }, 32, n);
    s += chk(&(__typeof__(x)){ n }, 32, n);
    s += chk(&(__typeof__(a64)){ n }, 64, n);
    return s;
}

int ac_places(AcCheck chk, int n)
{
    int s = 0;
    s += chk(&((struct Ac32[2]){ { n }, { n + 7 } })[1], 32, ((struct Ac32[2]){ { n }, { n + 7 } })[1].k);
    s += chk((struct Ac32[2]){ { n }, { n + 8 } } + 1, 32, ((struct Ac32[2]){ { n }, { n + 8 } } + 1)->k);
    s += chk(&(*(struct Ac32[2]){ { n + 9 }, { 2 } }), 32, (*(struct Ac32[2]){ { n + 9 }, { 2 } }).k);
    s += chk((struct Ac32[2]){ { n + 10 }, { 2 } }, 32, ((struct Ac32[2]){ { n + 10 }, { 2 } })->k);
    s += (((struct Ac32){ n }).k = n + 11);
    s += ++(AcI32){ n + 12 };
    s += ((AcI32){ n + 13 } += 4);
    struct Ac32 copy32 = (struct Ac32){ n + 14 };
    s += chk(&copy32, 32, copy32.k);
    const struct AcOuter64* o = &(struct AcOuter64){ &(struct Ac32){ n + 15 }, &(struct Ac64){ n + 16 } };
    s += chk(o, 64, o->p32->k + o->p64->k) + chk(o->p32, 32, o->p32->k) + chk(o->p64, 64, o->p64->k);
    s += chk(&(struct Ac32){ ((struct Ac64){ n + 17 }).k }, 32, n + 17);
    const struct Ac32* tp = (n & 1) ? &(struct Ac32){ n + 18 } : &(struct Ac32){ n + 19 };
    s += chk(tp, 32, tp->k);
    const struct Ac32* ta = (n & 1) ? (struct Ac32[2]){ { n + 20 }, { 1 } } : (struct Ac32[2]){ { n + 21 }, { 2 } };
    s += chk(ta, 32, ta[0].k + ta[1].k);
    const struct Ac64* cp = ((void)n, &(struct Ac64){ n + 22 });
    s += chk(cp, 64, cp->k);
    s += ({ int tmp = n + 23; const struct Ac32* sp = &(struct Ac32){ tmp }; chk(sp, 32, sp->k); });
    s += ({ (struct Ac32){ n + 24 }; }).k;
    int d1 = n + 1, d2 = n + 2, d3 = n + 3, d4 = n + 4, d5 = n + 5, d6 = n + 6, d7 = n + 7;
    s += (d1 + (d2 + (d3 + (d4 + (d5 + (d6 + (d7 +
         chk(&(struct Ac32){ n + 25 }, 32, ((struct Ac32){ n + 26 }).k) +
         chk((struct Ac64[2]){ { n + 27 }, { 1 } }, 64, ((struct Ac64[2]){ { n + 28 }, { 2 } })[1].k))))))));
    s += ac_take_multi(chk, n, &(struct Ac32){ n }, &(struct Ac64){ n + 1 }, (struct Ac32[2]){ { n }, { 2 } },
                       &(AcV64){ n, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 });
    for (int i = 0; i < 4; i += 1)
    {
        s += ac_inl_helper(chk, n + i);
        s += chk(&(struct Ac32){ n + i }, 32, ((struct Ac32){ n + i }).k);
    }
    return s;
}

int ac_variadic(AcCheck chk, int n, ...)
{
    va_list ap;
    va_start(ap, n);
    int v = va_arg(ap, int);
    va_end(ap);
    return chk(&(struct Ac32){ n + v }, 32, v) +
           chk(&(struct Ac64){ v }, 64, v) +
           chk(&(struct Ac4096){ n }, 4096, n) +
           chk((struct Ac32[2]){ { n }, { v } }, 32, n + v) +
           chk(&(AcI64){ v }, 64, v) +
           chk(&(AcV64){ n, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 }, 64, n);
}

int ac_big_args(AcCheck chk, long a1, long a2, long a3, long a4, long a5,
                long s1, long s2, long s3, long s4, long s5, long s6, long s7,
                long s8, long s9, long s10, long s11, long s12, long s13, long s14)
{
    int n = (int)(a1 + a2 + a3 + a4 + a5 + s1 + s2 + s3 + s4 + s5 + s6 + s7 + s8 + s9 + s10 + s11 + s12 + s13 + s14);
    return chk(&(struct Ac32){ n }, 32, n) +
           chk(&(struct Ac64){ n }, 64, n) +
           chk(&(struct Ac4096){ n }, 4096, n) +
           chk((struct Ac64[2]){ { n }, { 1 } }, 64, n) +
           chk(&(AcI32){ n }, 32, n) +
           chk(&(AcV32){ n, 1, 2, 3, 4, 5, 6, 7 }, 32, n);
}

int ac_realigned(AcCheck chk, int n)
{
    _Alignas(64) int loc = n + 3;
    return chk(&loc, 64, loc) +
           chk(&(struct Ac32){ n }, 32, n) +
           chk(&(struct Ac128){ n }, 128, n) +
           chk((struct Ac64[2]){ { n }, { 2 } }, 64, n) +
           chk(&(AcI64){ n }, 64, n) +
           chk(&(AcV64){ n, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 }, 64, n);
}

__attribute__((noinline)) static int ac_aligned_param_callee(AcCheck chk, int n, struct Ac64 p)
{
    return chk(&(struct Ac32){ n + p.k }, 32, n + p.k) +
           chk(&(struct Ac128){ n }, 128, n) +
           chk((struct Ac32[]){ { n }, { p.k } }, 32, n);
}

int ac_aligned_param(AcCheck chk, int n)
{
    return ac_aligned_param_callee(chk, n, (struct Ac64){ n + 4 });
}

int ac_goto_reentry(AcCheck chk, int n)
{
    struct Ac32* prev_p = 0;
    AcI64* prev_q = 0;
    int acc = 10;
    int iter = 0;
    int sum = 0;
again:
    {
        struct Ac32* p = &(struct Ac32){ acc + n + 1 };
        AcI64* q = &(AcI64){ acc + 20 };
        if (prev_p != 0 && p != prev_p)
        {
            sum += 10000;
        }
        if (prev_q != 0 && q != prev_q)
        {
            sum += 20000;
        }
        prev_p = p;
        prev_q = q;
        acc = p->k;
        sum += chk(p, 32, p->k) + chk(q, 64, (int)*q);
    }
    iter += 1;
    if (iter < 3)
    {
        goto again;
    }
    return sum;
}

int ac_vla_rec(AcCheck chk, int depth, int n)
{
    volatile char vla[(depth + 1) * 16 + 16];
    vla[0] = (char)n;
    int s = chk(&(struct Ac32){ n + depth }, 32, n + depth) +
            chk(&(struct Ac64){ n + depth }, 64, n + depth) +
            chk(&(AcI32){ n + depth }, 32, n + depth) +
            chk((struct Ac32[2]){ { n }, { depth } }, 32, n + depth);
    if (depth > 0)
    {
        s += ac_vla_rec(chk, depth - 1, n + 1);
    }
    return s + vla[0];
}

int ac_file_scope(AcCheck chk)
{
    int s = ac_pad0 + ac_pad1 + ac_pad2 + ac_pad3 + ac_pad4 + ac_pad5;
    s += chk(ac_fs_s32, 32, 11);
    s += chk(ac_fs_td32, 32, 12);
    s += chk(ac_fs_td64, 64, 13);
    s += chk(ac_fs_td4096, 4096, 14);
    s += chk(ac_fs_arr32, 32, 15);
    s += chk(ac_fs_s32_arr, 32, 16);
    return s;
}
