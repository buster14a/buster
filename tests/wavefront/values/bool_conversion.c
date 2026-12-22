// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// _Bool value conversions (#5563, #5593): every store to a _Bool lvalue converts its value to 0 or 1, including
// bit-fields, array elements, pointer dereferences, initializers, ++/-- and compound assignments (C17 6.3.1.2, 6.5.2.4,
// 6.5.16.2). The harness prints checksums and direct values so the values suite compares them with clang's.

#include <stdbool.h>

struct BcBits
{
    _Bool a : 1;
    bool b : 1;
    unsigned c : 3;
    _Bool d;
    bool arr[3];
    _Bool m : 1;
};

struct BcRow
{
    _Bool a : 1;
    bool b : 1;
    unsigned c : 3;
};

struct BcNested
{
    struct BcRow row;
    int tail;
};

static unsigned bc_mix(unsigned h, unsigned v)
{
    return h * 131u + v;
}

static unsigned bc_mix_bool(unsigned h, bool v)
{
    return bc_mix(h, v ? 1u : 0u);
}

static bool bc_ret_bool(int v)
{
    return v;
}

static int bc_take_bool(bool v)
{
    return v;
}

static int bc_param_inc(bool v)
{
    v += 2;
    return v;
}

// Global and static initializers, including bit-fields, arrays and nested rows.
static struct BcBits bc_gin = { 4, 8, 9, 16, { 2, 0, 7 }, 3 };
static struct BcBits bc_gdes = { .b = 6, .a = 0, .d = 25, .arr = { 5, 0, 0 }, .m = 2 };
static struct BcRow bc_grows[] = { { 2, 0, 9 }, { 0, 4, 0 }, { .b = 8, .a = 0, .c = 5 } };
static struct BcNested bc_gnest[2] = { { { 2, 0, 9 }, 7 }, { { 0, 4, 3 }, 8 } };
static bool bc_garr[4] = { 2, 0, 5, -1 };
static bool bc_gplain = 9;
static bool bc_gptrval = 0;
static bool* bc_gptr = &bc_gptrval;

unsigned bc_globals(void)
{
    unsigned h = 2166136261u;
    h = bc_mix_bool(h, bc_gin.a);
    h = bc_mix_bool(h, bc_gin.b);
    h = bc_mix(h, bc_gin.c);
    h = bc_mix_bool(h, bc_gin.d);
    h = bc_mix_bool(h, bc_gin.arr[0]);
    h = bc_mix_bool(h, bc_gin.arr[1]);
    h = bc_mix_bool(h, bc_gin.arr[2]);
    h = bc_mix_bool(h, bc_gin.m);
    h = bc_mix_bool(h, bc_gdes.a);
    h = bc_mix_bool(h, bc_gdes.b);
    h = bc_mix_bool(h, bc_gdes.d);
    h = bc_mix_bool(h, bc_gdes.arr[0]);
    h = bc_mix_bool(h, bc_gdes.arr[1]);
    h = bc_mix_bool(h, bc_gdes.arr[2]);
    h = bc_mix_bool(h, bc_gdes.m);
    for (unsigned i = 0u; i < 3u; i += 1u)
    {
        h = bc_mix_bool(h, bc_grows[i].a);
        h = bc_mix_bool(h, bc_grows[i].b);
        h = bc_mix(h, bc_grows[i].c);
    }
    for (unsigned i = 0u; i < 2u; i += 1u)
    {
        h = bc_mix_bool(h, bc_gnest[i].row.a);
        h = bc_mix_bool(h, bc_gnest[i].row.b);
        h = bc_mix(h, bc_gnest[i].row.c);
        h = bc_mix(h, (unsigned)bc_gnest[i].tail);
    }
    for (unsigned i = 0u; i < 4u; i += 1u)
    {
        h = bc_mix_bool(h, bc_garr[i]);
    }
    h = bc_mix_bool(h, bc_gplain);
    h = bc_mix_bool(h, bc_gptrval);
    h = bc_mix_bool(h, *bc_gptr);
    return h;
}

// Issue #5563: assigning any scalar to a _Bool bit-field converts it to 0 or 1 before masking.
unsigned bc_bitfield_store(void)
{
    unsigned h = 2166136261u;
    volatile int gv = 12;
    volatile double gd = 0.5;
    int *gp = (int*)&gv;
    struct BcBits s = { 1, 0, 0, 0, { 0, 0, 0 }, 0 };
    struct BcBits t = { 4, 8, 9, 16, { 2, 0, 3 }, 1 };
    struct BcBits *p = &s;
    s.b = gv;
    h = bc_mix_bool(h, s.b);
    h = bc_mix_bool(h, s.b == true);
    h = bc_mix_bool(h, (s.b = gv) == 1);
    s.b = 2;
    h = bc_mix_bool(h, s.b);
    s.b = gd;
    h = bc_mix_bool(h, s.b);
    s.b = gp != 0;
    h = bc_mix_bool(h, s.b);
    s.b = 0;
    s.b |= gv;
    h = bc_mix_bool(h, s.b);
    s.a = 256;
    h = bc_mix_bool(h, s.a);
    h = bc_mix_bool(h, (s.a = 256) == 1);
    s.d = gv;
    h = bc_mix_bool(h, s.d);
    s.d = 256;
    h = bc_mix_bool(h, s.d);
    s.d = 0.0;
    h = bc_mix_bool(h, s.d);
    s.d = -0.0;
    h = bc_mix_bool(h, s.d);
    s.d = gd;
    h = bc_mix_bool(h, s.d);
    p->b = 0;
    p->b = gv & 4;
    h = bc_mix_bool(h, p->b);
    p->b = gp;
    h = bc_mix_bool(h, p->b);
    p->b = 0;
    p->b = (double)0.0;
    h = bc_mix_bool(h, p->b);
    p->b = 2.5;
    h = bc_mix_bool(h, p->b);
    p->a = -1;
    h = bc_mix_bool(h, p->a);
    s.arr[1] = gv;
    h = bc_mix_bool(h, s.arr[1]);
    s.arr[2] = 0;
    h = bc_mix_bool(h, s.arr[2]);
    s.arr[2] = gd;
    h = bc_mix_bool(h, s.arr[2]);
    s.m = 256;
    h = bc_mix_bool(h, s.m);
    s.m = 0;
    h = bc_mix_bool(h, s.m);
    h = bc_mix_bool(h, t.a);
    h = bc_mix_bool(h, t.b);
    h = bc_mix(h, t.c);
    h = bc_mix_bool(h, t.d);
    h = bc_mix_bool(h, t.arr[0]);
    h = bc_mix_bool(h, t.arr[1]);
    h = bc_mix_bool(h, t.arr[2]);
    h = bc_mix_bool(h, t.m);
    return h;
}

// Issue #5593 and its _Bool* report: stores, prefix/postfix ++/-- and compound assignments to plain _Bool objects,
// array elements, pointer targets and bit-fields all produce 0 or 1.
unsigned bc_incdec(void)
{
    unsigned h = 2166136261u;
    volatile int two = 2;
    bool a = 0;
    bool b = 1;
    bool c = 0;
    bool cpost = 0;
    bool d = 0;
    bool e = 1;
    bool f = 1;
    bool arr[3] = { 0, 1, 0 };
    struct BcBits s = { 0, 1, 0, 0, { 0, 1, 0 }, 0 };
    bool *p = &a;
    h = bc_mix_bool(h, a++);
    h = bc_mix_bool(h, a);
    h = bc_mix_bool(h, ++a);
    h = bc_mix(h, a + a);
    h = bc_mix_bool(h, b--);
    h = bc_mix_bool(h, b);
    h = bc_mix_bool(h, --c);
    h = bc_mix_bool(h, c);
    h = bc_mix_bool(h, cpost--);
    h = bc_mix_bool(h, cpost);
    d += two;
    h = bc_mix_bool(h, d);
    e <<= 1;
    h = bc_mix_bool(h, e);
    f |= 256;
    h = bc_mix_bool(h, f);
    h = bc_mix_bool(h, arr[0]++);
    h = bc_mix_bool(h, arr[0]);
    h = bc_mix_bool(h, ++arr[1]);
    h = bc_mix_bool(h, arr[2]--);
    h = bc_mix_bool(h, arr[2]);
    h = bc_mix_bool(h, s.a++);
    h = bc_mix_bool(h, s.a);
    h = bc_mix_bool(h, ++s.a);
    h = bc_mix_bool(h, s.b--);
    h = bc_mix_bool(h, s.b);
    h = bc_mix_bool(h, s.arr[0]++);
    h = bc_mix_bool(h, s.arr[0]);
    h = bc_mix_bool(h, ++s.arr[2]);
    h = bc_mix_bool(h, s.m--);
    h = bc_mix_bool(h, s.m);
    h = bc_mix_bool(h, ++s.m);
    h = bc_mix_bool(h, s.m);
    h = bc_mix_bool(h, (*p)++);
    h = bc_mix_bool(h, a);
    h = bc_mix_bool(h, ++(*p));
    h = bc_mix_bool(h, *p);
    h = bc_mix_bool(h, (*p = two) == 1);
    h = bc_mix_bool(h, a);
    return h;
}

// Compound assignments to _Bool lvalues convert the result to 0 or 1 and yield that converted value.
unsigned bc_compound(void)
{
    unsigned h = 2166136261u;
    volatile int two = 2;
    volatile int big = 256;
    volatile int zero = 0;
    volatile double half = 0.5;
    bool x = 0;
    struct BcBits s = { 0, 0, 0, 0, { 0, 0, 0 }, 0 };
    bool *p = &x;
    x = 0;
    x += two;
    h = bc_mix_bool(h, x);
    x = 1;
    x -= two;
    h = bc_mix_bool(h, x);
    x = 0;
    x *= two;
    h = bc_mix_bool(h, x);
    x = 1;
    x *= big;
    h = bc_mix_bool(h, x);
    x = 0;
    x /= two;
    h = bc_mix_bool(h, x);
    x = 1;
    x /= two;
    h = bc_mix_bool(h, x);
    x = 1;
    x %= two;
    h = bc_mix_bool(h, x);
    x = 1;
    x &= two;
    h = bc_mix_bool(h, x);
    x = 0;
    x |= big;
    h = bc_mix_bool(h, x);
    x = 1;
    x ^= two;
    h = bc_mix_bool(h, x);
    x = 1;
    x <<= 1;
    h = bc_mix_bool(h, x);
    x = 1;
    x >>= 1;
    h = bc_mix_bool(h, x);
    x = 0;
    x = half;
    h = bc_mix_bool(h, x);
    x = 0;
    x = zero;
    h = bc_mix_bool(h, x);
    x = 0;
    x = big;
    h = bc_mix_bool(h, x);
    x = 0;
    h = bc_mix_bool(h, (x += two) == 1);
    s.b = 0;
    s.b |= big;
    h = bc_mix_bool(h, s.b);
    s.a = 1;
    s.a &= two;
    h = bc_mix_bool(h, s.a);
    s.a = 0;
    s.a += big;
    h = bc_mix_bool(h, s.a);
    s.arr[0] = 0;
    s.arr[0] += two;
    h = bc_mix_bool(h, s.arr[0]);
    s.arr[1] = 1;
    s.arr[1] ^= two;
    h = bc_mix_bool(h, s.arr[1]);
    s.m = 0;
    s.m -= two;
    h = bc_mix_bool(h, s.m);
    *p = 0;
    *p |= big;
    h = bc_mix_bool(h, *p);
    *p = 1;
    *p -= two;
    h = bc_mix_bool(h, *p);
    bool ba[3] = { 0, 1, 0 };
    ba[1] += two;
    ba[2] -= two;
    h = bc_mix_bool(h, ba[0]);
    h = bc_mix_bool(h, ba[1]);
    h = bc_mix_bool(h, ba[2]);
    return h;
}

// Stores through _Bool*, _Bool**, array decay and function parameters (the comment on #5593).
static void bc_set_param(bool *dst, int v)
{
    *dst = v;
}

static void bc_set_param2(bool **dst, int v)
{
    **dst = v;
}

unsigned bc_pointer_store(void)
{
    unsigned h = 2166136261u;
    volatile int two = 2;
    volatile int big = 256;
    bool b = 0;
    bool *pb = &b;
    bool **ppb = &pb;
    bool arr[3] = { 0, 1, 0 };
    bool mat[2][2] = { { 0, 0 }, { 0, 0 } };
    bool (*pmat)[2] = mat;
    *pb = two;
    h = bc_mix_bool(h, *pb);
    **ppb = 0;
    h = bc_mix_bool(h, b);
    pb[0] = 256;
    h = bc_mix_bool(h, b);
    pb = arr;
    pb[1] = 9;
    h = bc_mix_bool(h, arr[1]);
    pb[2] = 0;
    h = bc_mix_bool(h, arr[2]);
    bc_set_param(&b, two);
    h = bc_mix_bool(h, b);
    bc_set_param2(&pb, 4);
    h = bc_mix_bool(h, *pb);
    pmat[1][0] = two;
    h = bc_mix_bool(h, mat[1][0]);
    mat[0][1] = 0;
    h = bc_mix_bool(h, (*pmat)[1]);
    struct BcBits s = { 0, 0, 0, 0, { 0, 0, 0 }, 0 };
    struct BcBits *sptr = &s;
    (&sptr->d)[0] = two;
    h = bc_mix_bool(h, s.d);
    h = bc_mix(h, (unsigned)(pb - arr));
    h = bc_mix(h, (unsigned)(bc_take_bool(big) + bc_ret_bool(two) + bc_ret_bool(0) + bc_ret_bool(-1)));
    h = bc_mix(h, (unsigned)bc_param_inc(0));
    h = bc_mix(h, (unsigned)bc_param_inc(1));
    return h;
}

// Local, static and compound-literal initializers for plain _Bool, arrays and bit-fields.
unsigned bc_initializers(void)
{
    unsigned h = 2166136261u;
    struct BcBits l = { 2, 8, 9, 3, { 2, 3, 4 }, 8 };
    struct BcBits d = { .d = 2, .a = 6, .arr = { [1] = 7 }, .m = 0 };
    static struct BcBits sl = { 2, 8, 9, 3, { 2, 3, 4 }, 8 };
    static struct BcRow srows[] = { { 2, 0, 9 }, { 0, 4, 0 }, { .b = 8, .a = 0, .c = 5 } };
    static bool sarr[3] = { 2, 0, 9 };
    bool larr[3] = { 2, 0, 9 };
    bool sc = 7;
    bool p1 = 0;
    bool *pp = &p1;
    *pp = 42;
    bool arr2[2][2] = { { 2, 0 }, { 0, 5 } };
    struct BcBits cl = (struct BcBits){ 4, 8, 9, 16, { 2, 0, 7 }, 3 };
    struct BcBits braced = { { 2 } };
    h = bc_mix_bool(h, l.a);
    h = bc_mix_bool(h, l.b);
    h = bc_mix(h, l.c);
    h = bc_mix_bool(h, l.d);
    h = bc_mix_bool(h, l.arr[0]);
    h = bc_mix_bool(h, l.arr[1]);
    h = bc_mix_bool(h, l.arr[2]);
    h = bc_mix_bool(h, l.m);
    h = bc_mix_bool(h, d.a);
    h = bc_mix_bool(h, d.b);
    h = bc_mix_bool(h, d.d);
    h = bc_mix_bool(h, d.arr[1]);
    h = bc_mix_bool(h, d.m);
    h = bc_mix_bool(h, sl.a);
    h = bc_mix_bool(h, sl.b);
    h = bc_mix(h, sl.c);
    h = bc_mix_bool(h, sl.d);
    h = bc_mix_bool(h, sl.arr[0]);
    h = bc_mix_bool(h, sl.arr[1]);
    h = bc_mix_bool(h, sl.arr[2]);
    h = bc_mix_bool(h, sl.m);
    for (unsigned i = 0u; i < 3u; i += 1u)
    {
        h = bc_mix_bool(h, srows[i].a);
        h = bc_mix_bool(h, srows[i].b);
        h = bc_mix(h, srows[i].c);
    }
    h = bc_mix_bool(h, larr[0]);
    h = bc_mix_bool(h, larr[1]);
    h = bc_mix_bool(h, larr[2]);
    h = bc_mix_bool(h, sarr[0]);
    h = bc_mix_bool(h, sarr[1]);
    h = bc_mix_bool(h, sarr[2]);
    h = bc_mix_bool(h, sc);
    h = bc_mix_bool(h, p1);
    h = bc_mix_bool(h, arr2[0][0]);
    h = bc_mix_bool(h, arr2[0][1]);
    h = bc_mix_bool(h, arr2[1][0]);
    h = bc_mix_bool(h, arr2[1][1]);
    h = bc_mix_bool(h, cl.a);
    h = bc_mix_bool(h, cl.b);
    h = bc_mix(h, cl.c);
    h = bc_mix_bool(h, cl.d);
    h = bc_mix_bool(h, cl.arr[0]);
    h = bc_mix_bool(h, cl.arr[1]);
    h = bc_mix_bool(h, cl.arr[2]);
    h = bc_mix_bool(h, cl.m);
    h = bc_mix_bool(h, braced.a);
    return h;
}
