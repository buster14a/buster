// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Declarators in parentheses at block scope, in members and in typedefs (#5835), and the size of a compound literal,
// whose braces `sizeof` used to step over (#5836).
#include <stdio.h>

struct S
{
    int (x);
    int (y)[2];
    const char *(z), (w);
    int (*(fn))(int);
    unsigned (b) : 3, (c) : 5;
};

struct N
{
    struct
    {
        int v;
    } (a), (*p), (arr)[2];
};

typedef int (*Table[2])(int);
typedef long (Reader)(const char *, long);
typedef int (*(Getter)(int))(int);

static int twice(int v)
{
    return v * 2;
}

static int next(int v)
{
    return v + 1;
}

static long reader(const char *s, long n)
{
    return s[n];
}

static int (*getter(int which))(int)
{
    return which ? twice : next;
}

int paren_declarators(void)
{
    typedef int (*A)[3];
    typedef int (I), *(P);
    typedef int (Fn)(int);
    typedef int (*Pair[2])(int);
    int a[3] = { 7, 8, 9 };
    A p = &a;
    int (z) = 5;
    int ((m))[2] = { 1, 2 }, (*q) = m;
    static int (s) = 6;
    I i = 4;
    P ip = &i;
    Fn *f = twice;
    Pair pair = { twice, next };
    Table table = { next, twice };
    Reader *r = reader;
    Getter *g = getter;
    struct S o = { 1, { 2, 3 }, "zz", 'w', next, 5, 17 };
    struct N n = { { 10 }, &n.a, { { 11 }, { 12 } } };
    printf("%zu %zu %d\n", sizeof(struct S), sizeof *p, z);
    printf("%d %d %d %d %d\n", (*p)[0], (*p)[2], m[1], q[0], s);
    printf("%d %d %d %d %zu\n", *ip, f(3), pair[0](4), pair[1](4), sizeof(Pair));
    printf("%d %d %ld %d %d %zu\n", table[0](5), table[1](5), r("abc", 1), g(1)(6), g(0)(6), sizeof(Table));
    printf("%d %d %d %s %c %d %u %u\n", o.x, o.y[0], o.y[1], o.z, o.w, o.fn(8), o.b, o.c);
    printf("%zu %d %d %d\n", sizeof(struct N), n.a.v, n.p->v, n.arr[1].v);
    printf("%zu %zu %zu\n", sizeof (int){ 1 } + 1, sizeof (char[3]){ 1, 2, 3 }, sizeof (struct S){ .x = 1 }.y);
    return 0;
}
