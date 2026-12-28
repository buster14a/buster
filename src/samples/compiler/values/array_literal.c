// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// GNU C's initialization of an array in a function by a compound literal of its type (#6192): the literal's elements, with
// the size from either side, every kind of element, and declarations that run again.
int printf(const char*, ...);

typedef int A2[2];
typedef int Aligned[2] __attribute__((aligned(64)));
typedef int Open[];
typedef __WCHAR_TYPE__ Wide;
struct S
{
    int a;
    int b;
};
struct H
{
    int a[2];
    char c[4];
};

static int n;

__attribute__((noinline)) static int al_sum(const int* p, int count)
{
    int s = 0;
    for (int i = 0; i < count; i += 1)
    {
        s = s * 10 + p[i];
    }
    return s;
}

__attribute__((noinline)) static void al_sizes(void)
{
    int x[2] = (int[]){ 7, 8 };
    printf("%d %d\n", x[0], x[1]);
    char c[4] = (char[4]){ 1, 2, 3, 4 };
    printf("%d %d %d %d\n", c[0], c[1], c[2], c[3]);
    int y[] = (int[]){ 1, 2, 3 };
    printf("%d %d %d\n", (int)sizeof y, y[0], y[2]);
    int z[2] = ((int[2]){ n + 1, n + 2 });
    printf("%d %d %d\n", z[0], z[1], n);
    int m[2][2] = (int[2][2]){ { 1, 2 }, { 3, 4 } };
    printf("%d %d\n", m[0][1], m[1][1]);
    struct S s[2] = (struct S[]){ { 1, 2 }, { 3, 4 } };
    printf("%d %d\n", s[0].b, s[1].b);
    A2 t = (A2){ 5, 6 };
    printf("%d %d\n", t[0], t[1]);
    char st[4] = (char[]){ "abc" };
    printf("%s\n", st);
    const int q[2] = (const int[2]){ [1] = 4 };
    printf("%d %d\n", q[0], q[1]);
    struct S o = (struct S){ 7, 8 }, o2 = o;
    printf("%d %d\n", o2.a, o2.b);
    int u[2] = (int[]){ 7, 8 }, v = 3, w[3] = (int[3]){ 9, 9, 9 };
    printf("%d %d %d\n", u[1], v, w[2]);
    int l[3] = (int[]){ (int){ 1 }, ((int[]){ 5, 6 })[1], sizeof l };
    printf("%d %d %d\n", l[0], l[1], l[2]);
    long double ld[2] = (long double[]){ 1, 2.5L };
    printf("%Lf %Lf\n", ld[0], ld[1]);
}

__attribute__((noinline)) static void al_forms(void)
{
    Aligned x = (int[]){ 1, 2 };
    printf("%d %d\n", (int)((unsigned long)&x & 63), al_sum(x, 2));
    Open y = (int[]){ 1, 2, 3 };
    printf("%d %d\n", (int)sizeof y, al_sum(y, 3));
    Open z = (int[4]){ 5 };
    printf("%d %d\n", (int)sizeof z, al_sum(z, 4));
    int e[] = __extension__ (int[]){ [2] = 3, 4 };
    printf("%d %d\n", (int)sizeof e, al_sum(e, 4));
    int m[][2] = (int[][2]){ 1, 2, 3, 4, 5 };
    printf("%d %d\n", (int)sizeof m, al_sum(m[0], 6));
    Wide w[4] = (Wide[]){ L"abc" };
    printf("%d %d\n", (int)w[2], (int)w[3]);
    char s[] = (char[]){ "hello" };
    printf("%s %d\n", s, (int)sizeof s);
    char s8[8] = (char[8]){ "hello" };
    printf("%s %d\n", s8, (int)sizeof s8);
    struct H h[2] = (struct H[2]){ { { 1, 2 }, "ab" }, { { 3, 4 }, "cd" } };
    printf("%d %s\n", h[1].a[1], h[1].c);
    const char* const n[] = (const char* const[]){ "x", "yy", [3] = "z" };
    printf("%s %s %d\n", n[1], n[3], n[2] == 0);
    int (*f[1])(const char*, ...) = (int (*[])(const char*, ...)){ printf };
    f[0]("%d\n", 5);
    double d[3] = (double[3]){ 1, x[0] + 0.5, 3 };
    printf("%f %f\n", d[1], d[2]);
    volatile int v[2] = (volatile int[2]){ 8, 9 };
    printf("%d %d\n", v[0], v[1]);
    for (int i[2] = (int[]){ 0, 3 }; i[0] < i[1]; i[0] += 1)
    {
        int k[2] = (int[2]){ i[0], i[1] };
        printf("%d\n", al_sum(k, 2));
    }
    int q = ({ int t[2] = (int[]){ 4, 2 }; t[0] * t[1]; }) + al_sum(x, 2);
    printf("%d\n", q);
    _Bool b[3] = (_Bool[]){ 5, 0, 1 };
    printf("%d%d%d\n", b[0], b[1], b[2]);
    int big[100] = (int[100]){ [99] = 7, [0 ... 3] = 2 };
    printf("%d %d %d\n", big[99], big[3], big[4]);
    int o = 5, r[2] = (int[]){ o, o + 1 }, o2 = r[1];
    printf("%d\n", o2);
    char c4[4] = (char[4]){ 1, 2, 3, 4 };
    char after = 9;
    printf("%d %d\n", c4[3], after);
    long double ld[1] = (long double[]){ 2.5L };
    __int128 i1[1] = (__int128[]){ -1 };
    printf("%Lf %d\n", ld[0], (int)(i1[0] >> 100));
}

void al_run(void)
{
    al_sizes();
    al_forms();
}
