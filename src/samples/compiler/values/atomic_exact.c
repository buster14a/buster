// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Atomic pointers, complex numbers and wide types where clang 23 can't be the reference (#5754), so extra/atomic_exact_main.c has
// the results that C17 asks for:
//   - it refuses `p += n` and `p -= n` for an atomic pointer, which 6.5.16.2p1 has, and a list in braces for an atomic struct
//   - `+=` on an atomic complex object is a load and a store there, which loses other threads' updates (6.5.16.2p3)
//   - it converts a floating right operand to __int128 before the operation, so that `i += 2.75` adds 2
//   - `*q = object = *r` writes the atomic object's bytes to the smaller `*q`
//   - `x += 1` on an atomic long double never ends where the 6 bytes of padding aren't 0
// wf_opt_atomic reads the instructions by the names, as for atomic_objects.c.
#include "atomic_objects.h"

#define DEFINE_STEP(T, n)                                                                                                             \
    T update_int_##n(_Atomic T* p, int i) { return *p += i; }                                                                         \
    T update_back_##n(_Atomic T* p, long i) { return *p -= i; }                                                                       \
    T update_unsigned_##n(struct Outer_##n* s, unsigned i) { return s->list[1] += i; }                                                \
    T update_narrow_##n(struct Outer_##n* s, signed char i, unsigned short j) { s->in.m += i; return s->in.m -= j; }                  \
    T update_wide_##n(_Atomic T* p, Wide i) { return *p += i; }                                                                       \
    T update_field_##n(_Atomic T* p, struct Fields* f) { *p += f->a; *p -= f->b; return *p += f->c; }                                 \
    T update_constant_##n(_Atomic T* p) { *p += 3; *p -= 5u; *p += -2l; return *p -= -9; }                                            \
    T update_atomic_##n(_Atomic T* p, _Atomic int* i, _Atomic Wide* w, _Atomic _Bool* b);
struct Fields
{
    int a : 5;
    unsigned b : 3;
    unsigned long c : 40;
};
POINTERS(DEFINE_STEP)
#undef DEFINE_STEP
#define DEFINE_STEP(T, n) T large_load_and_step_##n(_Atomic T* p, _Atomic int* i, _Atomic Wide* w, _Atomic _Bool* b) { *p += *i; *p += *w; return *p -= *b; }
POINTERS(DEFINE_STEP)

typedef struct Empty
{
} Empty;
typedef int Row[5];
Empty* update_empty(_Atomic(Empty*)* p, long i)
{
    (*p)++;
    return *p += i;
}
Row* update_row(_Atomic(Row*)* p, long i)
{
    (*p)++;
    return *p -= i;
}

CFloat update_cfloat(_Atomic CFloat* z, CFloat x)
{
    *z += x;
    *z *= 2.0f;
    ++*z;
    return *z -= 1;
}
CDouble large_loop_cdouble(_Atomic CDouble* z, CDouble x)
{
    *z += x;
    return *z /= 2;
}
CExtended large_loop_cextended(_Atomic CExtended* z, float x)
{
    return *z -= x;
}
Wide large_loop_wide(_Atomic Wide* w, double x)
{
    return *w += x;
}
UWide large_loop_uwide(_Atomic UWide* w, Extended x)
{
    return *w *= x;
}
Extended large_loop_padding(_Atomic Extended* x, int n)
{
    (*x)++;
    *x *= n;
    return *x -= 0.5f;
}
Bytes3 store_chain(Bytes3* q, const Bytes3* r, _Atomic Bytes3* object)
{
    return *q = *object = *r;
}

_Atomic Bytes3 exact_list = { { 1, 2, 3 } };
_Atomic Longs exact_longs[3] = { { 1, 2 }, [2] = { .b = 3 } };
static _Atomic Pair exact_pair = { 4, 5 };
long large_load_braces(int x)
{
    _Atomic Bytes3 a = { { x, 2, 3 } };
    _Atomic Longs b[2] = { { x, 6 }, { 7, x } };
    _Atomic Bytes12 c[3] = { [0 ... 1] = { { 1, x } }, [2] = { .at[11] = 9 } };
    const Bytes3 d = a, e = exact_list;
    const Longs f = b[1], g = exact_longs[2], h = exact_longs[0];
    const Bytes12 i = c[1], j = c[2];
    const Pair k = exact_pair;
    return d.at[0] + e.at[2] * 10 + f.a * 100 + f.b * 1000 + g.b * 10000 + h.b * 100000 + i.at[1] * 1000000L + j.at[11] * 10000000L + k.b * 100000000L;
}

void race_steps(struct Outer_text* s, _Atomic CFloat* f, _Atomic CDouble* d, int n)
{
    for (int i = 0; i < n; i++)
    {
        s->in.m += 3;
        s->list[2] -= 1;
        *f += 1;
        if (i % 8 == 0)
        {
            *d += 1;
        }
    }
}
