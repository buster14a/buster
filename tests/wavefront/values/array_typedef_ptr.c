// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Pointers to arrays named through a typedef and spelled out (#5589): `T*` where T is an array typedef points to the
// whole array, as `elem (*)[N]` does, so `sizeof *p` is the array's size, arithmetic steps by it and `*p` is an array
// that decays to its first element. va_list and jmp_buf are array typedefs on x86-64, so a `va_list*` helper and a
// heap va_list started through `*p` take the same path. Pointers to those pointers (`Pair**`, `elem (**)[N]` and one
// level more) keep the array as their pointee's pointee in locals, globals, typedefs, members and parameters, stepping
// by a pointer's size. array_typedef_ptr_main.c prints the values for comparison with clang.

#include <setjmp.h>
#include <stdarg.h>
#include <stdlib.h>

typedef unsigned long AtpPair[2];
typedef int AtpRow[4];
typedef unsigned char AtpDigest[20];
typedef float AtpMat4[16];
typedef int AtpGrid[2][3];
typedef unsigned long (*AtpRowPtr)[2];
typedef unsigned long (**AtpRowPtr2)[2];

static AtpPair atp_pairs[3] = { { 1, 2 }, { 3, 4 }, { 5, 6 } };
static AtpGrid atp_grids[2] = { { { 1, 2, 3 }, { 4, 5, 6 } }, { { 7, 8, 9 }, { 10, 11, 12 } } };
AtpPair* atp_gp = &atp_pairs[2];
static unsigned long (*atp_gq)[2] = &atp_pairs[1];
unsigned long (**atp_gqq)[2] = &atp_gq;
AtpPair** atp_gpp = &atp_gq;

struct AtpHolder
{
    int tag;
    AtpPair* pair;
    AtpRow* rows;
    unsigned long (**spelled2)[2];
    AtpPair** named2;
    unsigned long (***spelled3)[2];
};

static unsigned long atp_sum_named(AtpPair* p)
{
    return (*p)[0] + (*p)[1];
}

static unsigned long atp_sum_spelled(unsigned long (*p)[2])
{
    return (*p)[0] + (*p)[1];
}

static unsigned long atp_const_get(const AtpPair* p, int i)
{
    return (*p)[i];
}

static void atp_set_cell(AtpRow* r, int i, int j, int v)
{
    r[i][j] = v;
}

static void atp_scale(AtpMat4* out, const AtpMat4* a)
{
    for (int i = 0; i < 16; i += 1)
    {
        (*out)[i] = (*a)[i] * 2.0f;
    }
}

static int atp_vsum(int n, va_list* ap)
{
    int s = 0;
    for (int i = 0; i < n; i += 1)
    {
        s += va_arg(*ap, int);
    }
    return s;
}

static int atp_sum(int n, ...)
{
    va_list ap;
    va_start(ap, n);
    int s = atp_vsum(n, &ap);
    s += 1000 * atp_vsum(1, &ap);
    va_end(ap);
    return s;
}

static int atp_heap_sum(int n, ...)
{
    va_list* p = malloc(sizeof *p);
    int s = -1;
    if (p != NULL)
    {
        va_start(*p, n);
        s = atp_vsum(n, p);
        va_end(*p);
        free(p);
    }
    return s;
}

static double atp_vdsum(int n, va_list* ap)
{
    double s = 0.0;
    for (int i = 0; i < n; i += 1)
    {
        s += va_arg(*ap, double);
    }
    return s;
}

static double atp_dsum(int n, ...)
{
    va_list ap;
    va_start(ap, n);
    double s = atp_vdsum(n, &ap);
    va_end(ap);
    return s;
}

static jmp_buf atp_jb;

static void atp_jump(jmp_buf* j, int v)
{
    longjmp(*j, v);
}

static unsigned long atp_param2(unsigned long (**a)[2], AtpPair** b)
{
    return (**a)[1] * 100u + (*b)[1][0];
}

static unsigned long atp_param3(AtpPair*** c)
{
    return (***c)[0] + (**c)[1][1];
}

static void atp_bump(unsigned long (**a)[2])
{
    *a += 1;
}

int atp_values(long* out)
{
    int n = 0;
    AtpPair local = { 10, 20 };
    AtpPair* p = &atp_pairs[1];
    unsigned long (*q)[2] = &atp_pairs[0];
    AtpRow grid[3] = { { 1, 2, 3, 4 }, { 5, 6, 7, 8 }, { 9, 10, 11, 12 } };
    AtpRow* r = grid;
    AtpDigest d = { 0 };
    AtpDigest* dp = &d;
    unsigned char buf[64] = { 0 };
    AtpPair* cast = (AtpPair*)buf;
    AtpPair* arr[2] = { &atp_pairs[0], &atp_pairs[2] };
    AtpMat4 m;
    AtpMat4 o;
    for (int i = 0; i < 16; i += 1)
    {
        m[i] = (float)i;
    }
    atp_scale(&o, &m);
    (*cast)[1] = 99u;
    (*dp)[19] = 5u;
    atp_set_cell(r, 2, 1, 77);

    out[n++] = (long)sizeof *p;
    out[n++] = (long)sizeof *r;
    out[n++] = (long)sizeof *dp;
    out[n++] = (long)sizeof *atp_gp;
    out[n++] = (long)sizeof(AtpPair*);
    out[n++] = (long)((char*)(p + 1) - (char*)p);
    out[n++] = (long)((char*)(r + 2) - (char*)r);
    out[n++] = (long)((char*)(dp + 1) - (char*)dp);
    out[n++] = (void*)*p == (void*)p;
    out[n++] = (long)((char*)&(*p)[1] - (char*)p);
    out[n++] = (long)(*p)[1];
    out[n++] = (long)p[0][0];
    out[n++] = (long)p[1][1];
    out[n++] = (long)(*atp_gp)[1];
    out[n++] = r[1][2];
    out[n++] = grid[2][1];
    out[n++] = (*(r + 2))[3];
    out[n++] = (long)atp_sum_named(&local);
    out[n++] = (long)atp_sum_spelled(&local);
    out[n++] = (long)atp_const_get(p, 0);
    out[n++] = (long)atp_const_get(&atp_pairs[2], 1);
    out[n++] = (long)((*arr[1])[0] + arr[0][0][1]);
    out[n++] = (long)((unsigned long*)buf)[1];
    out[n++] = d[19];
    out[n++] = (long)o[15];

    struct AtpHolder h = { 7, atp_pairs, grid, &q, &p, &atp_gqq };
    out[n++] = (long)((*h.pair)[1] + h.pair[2][0]);
    out[n++] = h.rows[1][0];
    out[n++] = (long)((**h.spelled2)[1] * 10u + (*h.named2)[0][0]);
    out[n++] = (long)(***h.spelled3)[1];

    unsigned long (**qq)[2] = &q;
    unsigned long (***qqq)[2] = &qq;
    AtpPair** pp = &p;
    AtpPair*** ppp = &pp;
    AtpGrid* g = atp_grids;
    AtpGrid** gg = &g;
    AtpRowPtr rp = &atp_pairs[2];
    AtpRowPtr2 rpp = &rp;
    out[n++] = (long)sizeof **qq;
    out[n++] = (long)sizeof *qq;
    out[n++] = (long)sizeof ***qqq;
    out[n++] = (long)sizeof **qqq;
    out[n++] = (long)sizeof **pp;
    out[n++] = (long)sizeof *pp;
    out[n++] = (long)sizeof ***ppp;
    out[n++] = (long)sizeof **gg;
    out[n++] = (long)(sizeof *rpp * 100u + sizeof **rpp);
    out[n++] = (long)((**rpp)[1] * 10u + (*rpp)[0][0]);
    out[n++] = (long)((char*)(*qq + 1) - (char*)*qq);
    out[n++] = (long)((char*)(qq + 1) - (char*)qq);
    out[n++] = (long)((char*)(*gg + 1) - (char*)*gg);
    out[n++] = (long)((**qq)[1] * 100u + (*qq)[1][0] * 10u + qq[0][0][1]);
    out[n++] = (long)(***qqq)[0];
    out[n++] = (long)((**pp)[1] * 100u + (*pp)[1][0] * 10u + (**ppp)[1][1]);
    out[n++] = (**gg)[1][2];
    out[n++] = (long)((**atp_gqq)[1] * 10u + (*atp_gpp)[1][1]);
    out[n++] = (long)atp_param2(&q, &p);
    out[n++] = (long)atp_param3(&pp);
    atp_bump(qq);
    out[n++] = (long)(*q)[0];
    pp[0] += 1;
    out[n++] = (long)(*p)[1];

    out[n++] = atp_sum(4, 1, 2, 3, 4, 100);
    out[n++] = atp_heap_sum(3, 4, 5, 6);
    out[n++] = (long)(atp_dsum(3, 1.5, 2.25, 3.0) * 100.0);
    volatile int jumped = setjmp(atp_jb);
    if (jumped == 0)
    {
        atp_jump(&atp_jb, 42);
    }
    out[n++] = jumped;
    return n;
}
