// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// GNU ranges whose value holds addresses, labels or side effects (#6113, #5760): the value is evaluated once, so its
// elements share one compound literal and one string, and a later value for one of them replaces its addresses (#6114).
// clang doesn't compile a range whose value isn't constant in a function, so the values suite compares with gcc's build.

#include <stdio.h>
#include <string.h>
int x = 1, y = 2;
struct S
{
    int* a;
    int* b;
};
union U
{
    int* p;
    int i;
    char s[8];
    struct
    {
        int* q;
    } m;
};
int* r[3] = { [0 ... 2] = (int[]){ 42, 43 } };
struct S t[4] = { [0 ... 3] = { &x, &(int){ 7 } }, [1] = { .b = &y }, [2 ... 3].a = &y };
const char* n[4] = { [0 ... 3] = "str", [2] = 0 };
struct S one = { &x, &y, .a = 0 };
struct
{
    struct S s;
    int k;
} w = { { &x, &y }, 1, .s = { .b = &x } };
union U u1 = { .p = &x, .i = 5 }, u2 = { .p = &x, .s = "abc" }, u3 = { .s = "abcdefg", .p = &y }, u4 = { .p = &x, .m = { 0 } };
struct
{
    union U u;
    int z;
} uu[2] = { [0 ... 1] = { { .p = &x }, 3 }, [1].u.i = 9 };
_Thread_local struct S tl[3] = { [0 ... 2] = { &x, &(int){ 8 } }, [1] = { &y } };
int* open[] = { [0 ... 3] = &(int){ 5 }, [1] = &x, &y, [6] = &(int){ 6 } };
struct S oo[] = { [2 ... 3] = { &(int){ 1 }, &x }, [0] = { &y } };
static int text(const char* s)
{
    return s != 0;
}
int (*fp[2][2])(const char*) = { [0 ... 1][0 ... 1] = text, [1][0] = 0 };
void lab(void)
{
    static void* l[4] = { [0 ... 3] = &&a, [2] = &&b };
    static int d[3] = { [0 ... 2] = &&b - &&a, [1] = 0 };
    int k = 0;
    goto* l[1];
a:
    k += 1;
b:
    k += 10;
    printf("lab %d %d %d %d %d %d\n", k, l[0] == l[3], l[2] == l[0], d[0] == d[2], d[1], l[2] != 0);
}
int cnt;
int nx(void)
{
    return ++cnt;
}
void loc(int v)
{
    int* p[3] = { [0 ... 2] = &(int[]){ v, 1 }[0] };
    struct S s[3] = { [0 ... 2] = { &v, &y }, [1] = { .b = &x } };
    int a[5] = { [0 ... 4] = nx() };
    struct
    {
        int q;
        struct
        {
            int a[5];
        } b;
    } z[7] = { [0 ... 6] = { v, { { [1 ... 3] = v } } } };
    long double ld[3] = { [0 ... 2] = v };
    __int128 i1[3] = { [0 ... 2] = v };
    struct S o = { &x, &y }, os[3] = { [0 ... 2] = o };
    struct
    {
        char c[3];
    } c3[5] = { [0 ... 4] = { "ab" }, [2] = { "c" } };
    struct
    {
        struct
        {
            char c;
            char d[7];
        } x[2];
    } sm = { { [0 ... 1] = { 1, "abc" } }, .x[0].d = "z" };
    printf("loc %d %d %d %d %d %d %d %d %d", p[0] == p[2], *p[1], *s[0].a, s[1].a == 0, *s[1].b, *s[2].b, a[0], a[4], cnt);
    for (int i = 0; i < 7; i++)
    {
        printf(" %d:%d,%d,%d,%d", z[i].q, z[i].b.a[0], z[i].b.a[1], z[i].b.a[3], z[i].b.a[4]);
    }
    printf(" %d %d %d %d %s%s%s %d%d%d\n", (int)ld[2], (int)i1[0], *os[2].b, *os[0].a, c3[0].c, c3[2].c, c3[4].c, sm.x[0].d[0], sm.x[0].d[1], sm.x[1].d[1]);
}
unsigned long shadow = 1;
void sh(void)
{
    static struct
    {
        unsigned long z[2];
    } shadow[3] = { { { sizeof shadow, _Alignof(shadow) } }, { { sizeof shadow[0] } } };
    static _Thread_local char tt[9] = { sizeof tt };
    static void* self[2] = { self, (void*)sizeof self };
    printf("sh %lu %lu %lu %d %d %lu\n", shadow[0].z[0], shadow[0].z[1], shadow[1].z[0], tt[0], self[0] == self, (unsigned long)self[1]);
}
// The value after .k goes to .a, so the union changes its member without a designator: gcc drops .d, as C17 6.7.9p19 has
// it, and clang keeps it.
struct T
{
    int k;
    union
    {
        struct
        {
            int a, b;
        };
        struct
        {
            int c, d;
        };
    };
} step = { .d = 4, .k = 1, 2 };
void stepped(void)
{
    struct T local = { .d = 4, .k = 1, 2 };
    printf("step %d %d %d, %d %d %d\n", step.k, step.a, step.b, local.k, local.a, local.b);
}
int main(void)
{
    printf("%d %d %d\n", r[0] == r[2], r[1][1], r[0] == r[1]);
    for (int i = 0; i < 4; i++)
    {
        printf("%d %d,", t[i].a ? *t[i].a : -1, *t[i].b);
    }
    printf("%d\n", t[0].b == t[2].b);
    printf("%s %d %d\n", n[3], n[2] == 0, n[0] == n[3]);
    printf("%d %d %d %d %d\n", one.a == 0, *one.b, w.s.a == 0, *w.s.b, w.k);
    printf("%d %s %d %d %d %d %d\n", u1.i, u2.s, *u3.p, u4.p == 0, *uu[0].u.p, uu[1].u.i, uu[1].z);
    for (int i = 0; i < 3; i++)
    {
        printf("%d %d,", *tl[i].a, tl[i].b ? *tl[i].b : -1);
    }
    for (int i = 0; i < 7; i++)
    {
        printf("%d ", open[i] ? *open[i] : -1);
    }
    printf("%d %d\n", open[0] == open[3], (int)(sizeof open / 8));
    for (int i = 0; i < 4; i++)
    {
        printf("%d %d,", oo[i].a ? *oo[i].a : -1, oo[i].b ? *oo[i].b : -1);
    }
    printf("%d\n", oo[2].a == oo[3].a);
    printf("%d %d %d\n", fp[0][0] == text, fp[1][0] == 0, fp[1][1] == text);
    lab();
    stepped();
    loc(3);
    sh();
}
