// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// GNU label differences in static initializers (#5857): `&&a - &&b` is a constant of the element's width with no
// relocation. label_diff_main.c prints what each function dispatches to, which does not depend on the code's layout.

// The GCC manual's example and its long form, whose differences are negative or positive.
int ld_int(int x)
{
    static const int b[] = { &&l1 - &&l0, &&l2 - &&l0, &&l3 - &&l0 };
    int c = 0;
    goto *(&&l0 + b[x]);
l1:
    c += 2;
l2:
    c++;
l0:
    return c;
l3:
    c = 40;
    goto l0;
}

int ld_long(int x)
{
    static const long b[] = { &&l1 - &&l0, &&l2 - &&l0 };
    int c = 0;
    goto *(&&l0 + b[x]);
l1:
    c += 2;
l2:
    c++;
l0:
    return c;
}

// Casts of the operands and of the difference, parentheses, a conditional and unsigned elements that fit.
int ld_forms(int x)
{
    static const int b[] = { (int)(&&l1 - &&l0), (&&l2) - (&&l0), (char *)&&l3 - (char *)&&l0, (long)&&l1 - (long)&&l0, 1 ? &&l2 - &&l0 : 7 };
    static const unsigned u[] = { &&l1 - &&l0, (unsigned)(&&l2 - &&l0), &&l0 - &&l0 };
    static const unsigned long n[] = { &&l0 - &&l1, (unsigned long)(&&l0 - &&l2) };
    int c = 100;
    if (x < 5)
    {
        goto *(&&l0 + b[x]);
    }
    if (x < 8)
    {
        goto *(&&l0 + u[x - 5]);
    }
    goto *(&&l1 + (n[1] - n[0]) + (&&l2 - &&l1) * 2 - (&&l2 - &&l1) * (x - 7));
l0:
    c += 1;
l1:
    c += 2;
l2:
    c += 4;
l3:
    return c;
}

// Differences beside other values: in structures, ranges, scalars and thread-local objects.
struct op
{
    int off;
    short len;
    const char *name;
    long far;
    int tail[3];
};

int ld_mixed(int x, int *sum)
{
    static const struct op ops[] = {
        { &&l1 - &&l0, 1, "one", &&l2 - &&l0, { 1, &&l1 - &&l0, 3 } },
        { .far = &&l1 - &&l0, .off = &&l2 - &&l0, .name = "two", .len = 2, .tail = { [1] = &&l2 - &&l0, 6 } },
    };
    static const int range[6] = { [0 ... 3] = &&l1 - &&l0, [4] = &&l2 - &&l0, 11 };
    static const int one = &&l2 - &&l0;
    static const int lit[] = { 5, &&l1 - &&l0, 6 };
    static _Thread_local int tls[2] = { &&l1 - &&l0 };
    static _Thread_local long tls_one = &&l2 - &&l0;
    static const void *const plain[] = { &&l1, &&l2, (void *)&&l1, &&l1 + 0 };
    int c = 0;
    *sum = ops[0].len + ops[1].len * 10 + ops[0].name[0] + ops[0].tail[0] + ops[0].tail[2] + ops[1].tail[0] + ops[1].tail[2] + range[5] + lit[0] +
           lit[2] + tls[1];
    switch (x)
    {
        case 0: goto *(&&l0 + ops[0].off);
        case 1: goto *(&&l0 + ops[1].off);
        case 2: goto *(&&l0 + ops[0].far);
        case 3: goto *(&&l0 + ops[1].far);
        case 4: goto *(&&l0 + ops[0].tail[1]);
        case 5: goto *(&&l0 + ops[1].tail[1]);
        case 6: goto *(&&l0 + range[0]);
        case 7: goto *(&&l0 + range[3]);
        case 8: goto *(&&l0 + range[4]);
        case 9: goto *(&&l0 + one);
        case 10: goto *(&&l0 + lit[1]);
        case 11: goto *(&&l0 + tls[0]);
        case 12: goto *(&&l0 + tls_one);
        default: goto *plain[x - 13];
    }
l0:
    c += 1;
l1:
    c += 2;
l2:
    c += 4;
    return c;
}

// Negative differences in unsigned int elements wrap as any conversion to unsigned int does.
int ld_unsigned(int x, int *wrapped)
{
    static const unsigned u[] = { &&l1 - &&l3, (unsigned)(&&l2 - &&l3), +(&&l3 - &&l3) };
    static const int i[] = { &&l1 - &&l3, (int)(unsigned)(&&l2 - &&l3) };
    int c = 0;
    *wrapped = (u[0] > 0x80000000u) + 2 * (u[1] > u[0]) + 4 * (u[0] == (unsigned)i[0]) + 8 * (u[1] == (unsigned)i[1]) + 16 * (i[1] < 0);
    goto *(&&l3 + (int)u[x]);
l1:
    c += 2;
l2:
    c += 4;
l3:
    return c + 1;
}

// A later initializer of the same element replaces a difference or an address, and the elements beside it stay.
union word
{
    long l;
    int i;
};
struct pair
{
    int a;
    int b;
};

int g_obj = 77;

int ld_override(int x, long *sum)
{
    static const int a[4] = { &&l1 - &&l0, &&l2 - &&l0, &&l1 - &&l0, 9, [0] = 5, [2] = &&l2 - &&l0 };
    static const int run[20] = { [3] = &&l1 - &&l0, [18] = &&l2 - &&l0, [0] = 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20 };
    static const long w[3] = { &&l1 - &&l0, &&l2 - &&l0, [0] = 6 };
    static const union word u = { .l = &&l1 - &&l0, .i = 8 };
    static const struct pair p[4] = { [1] = { &&l1 - &&l0, &&l2 - &&l0 }, [0] = { 1, 2 }, { 3, 4 }, { 5, 6 }, { 7, 8 } };
    static const struct pair q = { .b = &&l2 - &&l0, .a = 4 };
    static const void *const v[4] = { &&l1, &g_obj, &&l1, &&l2, [0] = &&l2, [2] = 0 };
    static const void *const o[3] = { &&l1, &&l2, &&l1, [0] = &g_obj };
    int c = 0;
    long s = a[0] + a[3] + w[0] + u.i + q.a + *(const int *)v[1] + (v[2] == 0) + *(const int *)o[0];
    for (int i = 0; i < 20; i++)
    {
        s = s * 3 + run[i];
    }
    for (int i = 0; i < 4; i++)
    {
        s = s * 3 + p[i].a * 2 + p[i].b;
    }
    *sum = s;
    switch (x)
    {
        case 0: goto *(&&l0 + a[1]);
        case 1: goto *(&&l0 + a[2]);
        case 2: goto *(&&l0 + w[1]);
        case 3: goto *(&&l0 + q.b);
        case 4: goto *v[0];
        case 5: goto *v[3];
        case 6: goto *o[1];
        default: goto *o[2];
    }
l0:
    c += 1;
l1:
    c += 2;
l2:
    c += 4;
    return c;
}

// Blocks between the labels large enough that the differences pass 127 and 32767.
#define S1 v = v * 33u + (v >> 7) + k; v ^= v << 5; k += v & 15u;
#define S8 S1 S1 S1 S1 S1 S1 S1 S1
#define S64 S8 S8 S8 S8 S8 S8 S8 S8
#define S512 S64 S64 S64 S64 S64 S64 S64 S64
#define S1024 S512 S512
unsigned ld_big(int x, unsigned v)
{
    static const int b[] = { &&l0 - &&l0, &&l1 - &&l0, &&l2 - &&l0, &&l3 - &&l0 };
    static const long d[] = { &&l0 - &&l3, &&l1 - &&l3, &&l2 - &&l3, &&l3 - &&l3 };
    unsigned k = 1;
    if (x < 4)
    {
        goto *(&&l0 + b[x]);
    }
    if (x < 8)
    {
        goto *(&&l3 + d[x - 4]);
    }
    return (b[1] > 127) + 2 * (b[2] > 32767) + 4 * (d[0] < -32768) + 8 * (d[0] == -(long)b[3]);
l0:
    S8
l1:
    S1024
l2:
    S64
l3:
    return v + k;
}

// More label elements than one table of fix-ups holds, over several functions of one tile.
#define T16(a, b) &&a - &&b, &&b - &&a, &&a - &&b, &&b - &&a, &&a - &&b, &&b - &&a, &&a - &&b, &&b - &&a, &&a - &&b, &&b - &&a, &&a - &&b, &&b - &&a, &&a - &&b, &&b - &&a, &&a - &&b, &&b - &&a
#define T256(a, b) T16(a, b), T16(a, b), T16(a, b), T16(a, b), T16(a, b), T16(a, b), T16(a, b), T16(a, b), T16(a, b), T16(a, b), T16(a, b), T16(a, b), T16(a, b), T16(a, b), T16(a, b), T16(a, b)
#define MANY(name, n)                                       \
    int name(int x)                                         \
    {                                                       \
        static const int t[] = { T256(a, b), T256(a, b) };  \
        int c = n;                                          \
        if ((x & 1) != 0) goto *(&&a + t[x]);               \
        goto *(&&b + t[x]);                                 \
    a:                                                      \
        c += 10;                                            \
    b:                                                      \
        c += 100;                                           \
        return c;                                           \
    }
MANY(ld_many0, 0)
MANY(ld_many1, 1)
MANY(ld_many2, 2)
MANY(ld_many3, 3)
