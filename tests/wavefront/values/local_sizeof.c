// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Constant expressions in a function body that take the size or alignment of its locals (#5958): array bounds, enumerators,
// case labels, designators, bit-field widths, typedefs, local structures and static initializers, with shadowed names, and
// arrays of no elements. local_sizeof_main.c prints ls_results. Each function also writes the last element of what it
// declares, so that an object with too little room overwrites something.

struct Table { struct { long a, b, c, d; } sec[36]; };
typedef struct { int q[4]; } Four;
typedef int Name;
int ls_ten[10];

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))

static int bound_by_member(void)
{
    struct Table r = { 0 };
    int present[COUNT(r.sec)] = { 0 };
    r.sec[0].a = 1;
    present[COUNT(r.sec) - 1] = 2;
    return (int)sizeof present + present[35] + present[7];
}

static int bound_by_array(void)
{
    char big[7];
    char other[sizeof big * 2];
    char again[sizeof other + 1];
    other[13] = 5;
    again[14] = 6;
    return (int)(sizeof other * 100 + sizeof again) + other[13] + again[14];
}

static int bound_by_parameter(int p[5], struct Table* t, char c[9])
{
    char pointer[sizeof p + sizeof *p];
    char member[sizeof t->sec[0].a];
    char adjusted[sizeof c];
    pointer[11] = member[7] = adjusted[7] = 1;
    return (int)(sizeof pointer * 100 + sizeof member * 10 + sizeof adjusted) + pointer[11] + member[7] + adjusted[7];
}

static int bound_by_unary(void)
{
    Four f, *p = &f;
    double x[3][5];
    char a[sizeof p->q / sizeof p->q[0] + sizeof(*p)], b[sizeof x[0]], c[COUNT(x)], d[sizeof x[0][0]], e[sizeof -a[0]], g[sizeof !x];
    a[19] = b[39] = c[2] = d[7] = e[3] = g[3] = 1;
    return (int)(sizeof a + sizeof b * 3 + sizeof c * 5 + sizeof d * 7 + sizeof e * 11 + sizeof g * 13) + a[19] + b[39] + c[2] + d[7] + e[3] + g[3];
}

static int bound_in_condition(void)
{
    unsigned char a[4];
    char b[sizeof(a) > 3 ? sizeof a : 1][sizeof a - 1];
    b[3][2] = 5;
    return (int)sizeof b + b[3][2];
}

static int enumerators(void)
{
    short s;
    _Static_assert(sizeof s == 2 && _Alignof(s) == 2, "a short");
    enum { first = sizeof s * 3, second };
    char a[first];
    a[5] = 1;
    return first * 10 + second + (int)sizeof a + a[5];
}

static int case_labels(int x)
{
    char a[3];
    int result = 0;
    switch (x)
    {
        case sizeof a: result = 1; break;
        case sizeof(x) + 5: result = 2; break;
        case sizeof a * 4 ... sizeof a * 5: result = 3; break;
        default: result = 4; break;
    }
    return result;
}

static int bit_field(void)
{
    char a[3];
    struct { unsigned b : sizeof a; unsigned c : sizeof(a) + 1; } f = { 7, 15 };
    f.b += 1;
    f.c += 2;
    return (int)(f.b * 100 + f.c);
}

static int designators(void)
{
    char a[3];
    int t[] = { [sizeof a] = 4, 5 };
    return (int)sizeof t + t[3] + t[4] + ((char[sizeof a + 2]) { [sizeof a] = 7 })[3] + (int)sizeof((char[sizeof a]) { 0 });
}

static int local_types(void)
{
    struct Table r;
    typedef char Bytes[sizeof r.sec];
    struct Quarter { char m[sizeof r.sec / 4]; } l;
    __typeof__(r.sec[0]) one[COUNT(r.sec) / 12];
    Bytes t;
    t[1151] = l.m[287] = 1;
    one[2].d = 3;
    return (int)(sizeof t + sizeof l + sizeof one) + t[1151] + l.m[287] + (int)one[2].d;
}

static int shadowed(void)
{
    long Name = 3;
    char ls_ten[3];
    char b[sizeof ls_ten], n[sizeof Name];
    b[2] = n[7] = 1;
    {
        short ls_ten[4];
        char c[sizeof ls_ten];
        c[7] = 1;
        b[0] = (char)(sizeof c + c[7]);
    }
    char d[sizeof ls_ten];
    d[2] = 1;
    return (int)(sizeof b * 1000 + sizeof d * 100 + sizeof n * 10) + b[0] + b[2] + d[2] + n[7] + (int)Name;
}

static int linkage(void)
{
    extern int ls_ten[10];
    static char s[] = "hello";
    static const int n = sizeof s;
    static int t[sizeof s] = { [sizeof s - 1] = 9 };
    char b[COUNT(ls_ten)], c[sizeof s];
    b[9] = c[5] = 1;
    return (int)(sizeof b * 100 + sizeof c * 10) + n + t[5] + b[9] + c[5];
}

static int in_loops(void)
{
    int sum = 0;
    for (char c[5]; sum < 12; sum += 1)
    {
        char d[sizeof c];
        d[4] = 1;
        sum += (int)sizeof d + d[4];
        for (int i = 0; i < 1; i += 1)
        {
            char e[sizeof i];
            e[3] = 2;
            sum += (int)sizeof e * 100 + e[3];
        }
    }
    return sum;
}

static int no_elements(void)
{
    int z[0], y[2] = { 1, 2 }, w[2][0], v[0][3];
    struct { int n; int f[0]; } s = { 3 };
    int* const p = z;
    return (int)(sizeof z + sizeof w + sizeof v + sizeof v[0] + sizeof s) + s.n + y[0] + (p != 0);
}

int ls_results(int* out)
{
    int numbers[5] = { 0 };
    struct Table t;
    char c[9];
    int n = 0;
    out[n++] = bound_by_member();
    out[n++] = bound_by_array();
    out[n++] = bound_by_parameter(numbers, &t, c);
    out[n++] = bound_by_unary();
    out[n++] = bound_in_condition();
    out[n++] = enumerators();
    out[n++] = case_labels(3) * 1000 + case_labels(9) * 100 + case_labels(14) * 10 + case_labels(1);
    out[n++] = bit_field();
    out[n++] = designators();
    out[n++] = local_types();
    out[n++] = shadowed();
    out[n++] = linkage();
    out[n++] = in_loops();
    out[n++] = no_elements();
    return n;
}
