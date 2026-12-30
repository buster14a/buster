// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Variably modified types (#5560): sizes at run time, and steps over arrays whose size is known only then, through arrays,
// typedefs, pointers, casts, typeof and parameters, whose own sizes are computed on entry (C17 6.9.1p10).
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

typedef struct
{
    int a;
    char b[9];
} VtPair;
typedef int VtWide __attribute__((vector_size(32)));
struct VtSizes
{
    int n;
};

#ifdef __STDC_NO_VLA__
#error every form that C17 has is here, so the macro of 6.10.8.3 is not defined
#endif

static int vt_calls;

static __attribute__((noinline)) int vt_one(int x)
{
    vt_calls++;
    return x;
}

// A typedef keeps the size that it had where it was declared.
long vt_typedef(int n, int m)
{
    typedef int T[n];
    typedef T U[m];
    long r = 0;
    T a;
    U b;
    U* pb = &b;
    T* row = b;
    n = 99;
    m = 98;
    r += sizeof a + 10 * sizeof b + 100 * sizeof(T) + 1000 * sizeof(U) + sizeof *pb + sizeof *row + sizeof(T[2]) + sizeof(U*);
    for (unsigned i = 0; i < sizeof b / sizeof b[0]; i++)
    {
        for (unsigned j = 0; j < sizeof b[0] / sizeof b[0][0]; j++)
        {
            b[i][j] = i * 10 + j;
        }
    }
    row++;
    r += (*row)[1] + row[1][2];
    ++row;
    r += **row;
    row--;
    r += (*row)[0];
    row += 1;
    row -= 1;
    r += (row + 1) - b;
    r += &b[2] - &b[0];
    T* q = row++;
    r += (**q) + **row;
    q = row--;
    r += **q - **row;
    int k = 1;
    row += k;
    r += **row;
    row -= k;
    r += **row;
    row = 1 + row;
    r += **row;
    long lk = -1;
    row = row + lk;
    r += **row;
    unsigned char uc = 1;
    row = row - uc;
    r += **row;
    r += uc[b][1];
    return r;
}

// sizeof evaluates an operand of such a type, and _Alignof and another sizeof don't.
int vt_effects(int n)
{
    vt_calls = 0;
    int i = 1;
    int a[n][vt_one(3)];
    int r = vt_calls * 1000;
    r += sizeof a[i++];
    r += i * 100;
    r += sizeof(int[i++]);
    r += i * 100;
    r += sizeof(int[vt_one(2)][vt_one(4)]);
    r += vt_calls * 1000;
    r += sizeof a[0][i++];
    r += i;
    r += _Alignof(int[i++]);
    r += i;
    r += sizeof(sizeof(int[i++]));
    return r + i;
}

unsigned vt_three(int x, int y, int z, int64_t a[x][y][z], int (*p)[y][z])
{
    unsigned r = 0;
    for (int i = 0; i < x; i++)
    {
        for (int j = 0; j < y; j++)
        {
            for (int k = 0; k < z; k++)
            {
                a[i][j][k] = i * 100 + j * 10 + k;
                p[i][j][k] = -k;
            }
        }
    }
    for (int64_t(*q)[y][z] = a; q < a + x; q++)
    {
        for (int64_t(*w)[z] = *q; w < *q + y; ++w)
        {
            for (int64_t* e = *w; e != *w + z; e++)
            {
                r = r * 31 + (int)*e;
            }
        }
    }
    return r + (unsigned)(sizeof *a + sizeof **a + sizeof ***a) + p[1][1][1];
}

int vt_cast(void* v, int n)
{
    int r = 0;
    for (int i = 0; i < 3; i++)
    {
        r = r * 7 + ((int(*)[n])v)[i][1] + (*(int(*)[i + 1][n]) v)[i][0];
    }
    return r + sizeof *(char(*)[n])v;
}

// The type's size has operators of its own, while one before the cast waits for the cast's value.
int vt_cast_sizes(int a, int b, char* p)
{
    return 5 - (*(char(*)[a && b ? 3 : 4])p)[1] + 100 * -(*(char(*)[(a || b) + 2])p)[2];
}

int vt_pairs(int n)
{
    VtPair s[n];
    for (int i = 0; i < n; i++)
    {
        s[i] = (VtPair){ i, "abc" };
        s[i].b[1] = 'a' + i;
    }
    VtPair t = s[n - 1];
    s[0] = s[n - 2];
    VtPair* p = &s[1];
    return t.a + t.b[1] + s[0].a + p->b[1] + p[1].a + (int)sizeof s + (int)sizeof s->b;
}

double vt_elements(int n)
{
    double d[n];
    float f[n + 1];
    long double l[n];
    _Complex double c[n];
    __int128 w[n];
    void* p[n];
    char* names[n][2];
    int (*fn[n])(int);
    int* pp[n][n];
    int z = 9;
    double r = 0;
    for (int i = 0; i < n; i++)
    {
        d[i] = i * .5;
        f[i] = i * .25f;
        l[i] = i;
        c[i] = i + 2.0i;
        w[i] = (__int128)i << 70;
        p[i] = &d[i];
        names[i][0] = "x";
        names[i][1] = "yz";
        fn[i] = vt_one;
        pp[i][1] = &z;
    }
    for (int i = 0; i < n; i++)
    {
        r += d[i] + f[i] + (double)l[i] + __real__ c[i] * __imag__ c[i] + (double)(long)(w[i] >> 69) + *(double*)p[i] + names[i][1][1] +
             fn[i](i) + *pp[i][1];
    }
    return r + sizeof d + sizeof f + sizeof l + sizeof c + sizeof w + sizeof p + sizeof names + sizeof fn + sizeof pp;
}

int vt_volatile(int n)
{
    volatile int v[n];
    const int c[2] = { 1, 2 };
    v[1] = 3;
    v[1]++;
    ++v[1];
    v[1] += c[1];
    v[1] <<= 2;
    volatile int* p = &v[1];
    *p |= 1;
    _Bool b[n];
    b[1] = 7;
    struct
    {
        unsigned x : 3, y : 5;
    } bf[n];
    bf[1].x = 9;
    bf[1].y = 7;
    bf[1].y++;
    return v[1] + b[1] + bf[1].x * 100 + bf[1].y;
}

int vt_aligned(int n)
{
    _Alignas(64) char a[n];
    char pad[n];
    _Alignas(128) int b[n][n];
    VtWide v[n];
    v[0] = (VtWide){ 1, 2, 3 };
    pad[0] = 1;
    return (((uintptr_t)a & 63) | ((uintptr_t)b & 127) | ((uintptr_t)pad & 15) | ((uintptr_t)v & 31)) + v[0][2] + pad[0];
}

// Sizes of every integer type, and ones that are not a name.
int vt_sizes(struct VtSizes* s, int k[], int64_t n, uint8_t u, int16_t h, unsigned x, _Bool b)
{
    int r = 0;
    int a[s->n], c[k[1]], d[s->n * k[0] + 1], e[-(-s->n)], f[!0 + 1], g[(int)2.5 + s->n], i[k[0] ? s->n : 2], j[~-k[1]], l[sizeof a / 2];
    r += sizeof a + sizeof c * 10 + sizeof d * 100 + sizeof e + sizeof f + sizeof g + sizeof i + sizeof j + sizeof l;
    struct
    {
        unsigned w : 3;
    } q = { 6 };
    enum
    {
        E = 3
    };
    char m[n][u][h][x][b];
    int o[q.w], t[h * 2], y[E];
    return r + sizeof m + sizeof *m + (int)(&m[1] - m) + sizeof m[0][0] + sizeof o + sizeof t + sizeof y;
}

int vt_typeof(int n)
{
    int a[n];
    __typeof__(a) b;
    __typeof__(int[n + 1]) c;
    __typeof__(a[0]) d = 5;
    __typeof__(&a) p = &b;
    b[1] = 3;
    __auto_type q = &a;
    (*q)[0] = 8;
    return sizeof b + sizeof c * 10 + sizeof *p * 100 + (*p)[1] + d + a[0] + sizeof(__typeof__(a));
}

int vt_names(int a)
{
    int r = 0;
    {
        int a[3 + r];
        a[0] = 1;
        r += sizeof a + a[0];
        {
            char a[r];
            a[0] = 2;
            r += sizeof a + a[0];
        }
        r += sizeof a;
    }
    return r + a;
}

int vt_values(int n, int c)
{
    int a[n], b[n];
    a[0] = 1;
    b[0] = 2;
    int* p = c ? a : b;
    char* whole = (char*)&a;
    whole[1] = 1;
    return *p + *(c ? b : a) + (a == p) + (&a[1] > a) + !a + (a && b) + (c ? sizeof a : sizeof(char[n])) + a[0] + _Alignof(a);
}

// The composite of two pointers' targets (C17 6.2.7p3), with the operands of `?:` in both orders. `[]` has no size, also with
// elements of variable size, so the other array's counts.
long vt_composite(int n, int m, int c, int (*open)[][n], int (*all)[3][m], int (*five)[3][5])
{
    long r = sizeof *(c ? open : all) + sizeof *(c ? all : open) * 100 + sizeof *(c ? open : five) * 10000;
    return r + (*(c ? open : all))[2][n - 1] + sizeof (*(c ? all : open))[1] * 1000000;
}

int vt_open(int n, int m, int (*open)[][n], int deep[][n][m])
{
    int (*known)[4][n] = open;
    int (*rows)[n][m] = deep;
    return (*open)[2][1] + (int)sizeof *known + rows[0][4][3] * 100 + (int)sizeof *rows * 10000;
}

// The elements have a composite too: only the prototype says that the argument becomes a double.
int vt_prototype(int n, int c, int (*(*old)[n])(), int (*(*new)[n])(double), int (*(*rows)[][n])(), int (*(*all)[2][n])(double))
{
    int r = (*(c ? old : new))[n - 1](3) + (*(c ? new : old))[0](4) * 100;
    return r + (*(c ? rows : all))[1][n - 1](5) * 10000 + (*(c ? all : rows))[0][0](6) * 1000000;
}

// Each bound is computed once, where its type is declared, and not again for a composite.
int vt_bounds(int n, int c, void* first, void* second)
{
    const int before = vt_calls;
    int (*(*a)[vt_one(2)][vt_one(n)])() = first;
    int (*(*b)[vt_one(2)][vt_one(n)])(double) = second;
    const int r = (*(c ? a : b))[1][n - 1](7) + (int)sizeof *(c ? b : a) * 100 + (int)sizeof (*(c ? a : b))[0] * 100000;
    return vt_calls == before + 4 ? r : -1;
}

int vt_initializers(int n)
{
    int a[n];
    a[1] = 4;
    int m = sizeof a / sizeof *a;
    double d[2] = { sizeof a, a[1] };
    struct
    {
        size_t s;
        int* p;
    } z = { sizeof a, a };
    unsigned char u = sizeof a;
    float f = sizeof a;
    const size_t k = sizeof(int[m]);
    char s[] = { sizeof a, 1 };
    return m + d[0] + z.s + z.p[1] + u + f + k + s[0];
}

int vt_declarators(int n)
{
    int a[n], b[n + 1], *c = a, d = sizeof b;
    char e[n][3], (*f)[3] = e;
    int z[3][0], (*none)[0] = z;
    e[1][2] = 9;
    a[0] = b[n] = 7;
    none++;
    return *c + d + b[n] + f[1][2] + (int)sizeof e + ((char*)none - (char*)z) + (int)sizeof(struct {
        int x;
        char y[3];
    }[n]);
}

int vt_before(int n)
{
    int m[n][n];
    int* base = &m[1][1];
    base[-1] = 3;
    m[0][n - 1] = 4;
    int(*p)[n] = &m[2];
    m[1][0] += 1;
    int(*list[2])[n] = { m, p };
    int(**at)[n] = list;
    at++;
    return p[-1][0] + (*(p - 1))[0] + m[0][n - 1] + (p - m) + (int)((char*)&m[1] - (char*)m) + (at - list) + ((*at)[-1][0] == 4) +
           (int)sizeof **at;
}

double vt_middle(int n, double x)
{
    double a[n];
    a[n - 1] = x;
    return x * a[vt_one(n) - 1] + sizeof a * x - a[n - 1] / sizeof a;
}

static void vt_done(int (**p)[3])
{
    vt_calls += (**p)[1];
}

// Sizes with declarations in them, which leave the alignment and the cleanup that the array's own asks for.
int vt_nested(int m, int (*v)[3])
{
    vt_calls = 0;
    _Alignas(256) char a[({ int q = m; _Alignas(8) char z[q]; z[0] = 1; q + z[0]; })];
    char b[m];
    _Alignas(128) char c[({ static int s = 3; s; })];
    a[0] = b[0] = c[0] = 0;
    {
        __attribute__((cleanup(vt_done))) int (*p)[({ int q = 3; char z[q]; z[1] = 2; q; })] = v;
        b[0] = (*p)[0];
    }
    return (((uintptr_t)a & 255) | ((uintptr_t)c & 127)) + b[0] * 10 + vt_calls * 100 + (int)sizeof a * 10000;
}

// A size is computed once, although a constant is looked for first.
int vt_once(int n, int* v)
{
    vt_calls = 0;
    int a[((int (*)[n])v)[1][0]];
    int b[(vt_one(0), (int)(((char (*)[vt_one(2)])v)[0][0]))];
    typedef int T[vt_one(4)];
    T c;
    return sizeof a + sizeof b * 100 + sizeof c * 10000 + vt_calls;
}

// Parameters.
int vt_square(int n, int a[n][n]);
int vt_star(int, int[*][*]);
int vt_square(int n, int a[*][n]);

int vt_square(int n, int a[n][n]) { return a[1][1] + a[n - 1][0]; }
int vt_star(int n, int a[n][n]) { return a[2][1]; }
static inline int vt_static(int n, int m, double a[const static n][m])
{
    double s = 0;
    for (int i = 0; i < n; i++)
    {
        for (int j = 0; j < m; j++)
        {
            s += a[i][j];
        }
    }
    return s;
}
static inline __attribute__((always_inline)) int vt_expanded(int n, int a[n][n]) { return a[n - 1][n - 1] + (int)sizeof a[0]; }
int vt_inlines(int n, double d[2][3], int a[n][n]) { return vt_static(2, 3, d) + vt_expanded(n, a); }

int vt_many(int a, int b, int c, int d, int e, int f, int g, int (*p)[g], float x, int q[g][a])
{
    return p[1][g - 1] + q[1][0] + (int)x + b + c + d + e + f + (int)sizeof *q;
}

int vt_callback(int n, int (*cb)(int k, int a[k][k]), int a[n][n])
{
    int local(int k, int a[k][k]);
    return cb(n, a) + a[1][0];
}

int vt_variadic(int n, int a[n][n], ...)
{
    va_list l;
    va_start(l, a);
    int r = va_arg(l, int);
    va_end(l);
    return r + a[1][1] + (int)sizeof a[0];
}

int vt_entry_one(int i, int a[i++]) { return i; }
int vt_entry_two(int i, int k, int a[i++][k++])
{
    return i * 10 + k;
}
int vt_entry_inner(int i, int a[3][i++]) { return i * 100 + (int)sizeof *a; }
int vt_entry_pointer(int i, int (*a)[i++]) { return i; }
static int vt_entry_call(int a[vt_one(3)][vt_one(5)]) { return vt_calls * 100 + (int)sizeof *a; }
static int vt_entry_object(int* x, int a[(*x)++]) { return *x; }
int vt_entries(void)
{
    int x = 4;
    int cells[3][5] = { { 0 } };
    vt_calls = 0;
    return vt_entry_call(cells) * 10 + vt_entry_object(&x, 0);
}

// Old-style definitions, whose sizes are computed on entry too, in the order of the declarations.
int vt_old_style(n, a, x, m, b) int m;
int n;
float x;
int a[n][m];
int (*b)[m];
{
    return a[1][m - 1] + (int)x + b[1][0] + (int)sizeof *a + (int)sizeof *b;
}

int vt_old_effect(i, a, b) int i;
int a[i++];
struct VtSizes* b;
{
    return i + b->n;
}

// Pointers with static storage duration (C17 6.7.6.2p10). The first keeps its value between calls, which all give the same n; the
// second points to the call's own array, whose rows have the call's n.
int vt_static_pointer(int n)
{
    static int s[4][3] = { { 1, 2, 3 }, { 4, 5, 6 }, { 7, 8, 9 }, { 10, 11, 12 } };
    static int (*p)[n] = s;
    p++;
    return p[0][1] + (int)sizeof *p * 100;
}

int vt_static_type(int n)
{
    int cells[4][n];
    static int (*p)[n];
    for (int i = 0; i < 4; i++)
    {
        for (int j = 0; j < n; j++)
        {
            cells[i][j] = i * 10 + j;
        }
    }
    p = cells;
    p++;
    return p[0][1] + p[2][n - 1] + (int)sizeof *p * 100;
}

// Only the first extent isn't constant. It is evaluated once, where the array is declared: buster-opt makes the code for this, and
// leaves the next two functions to -O0's.
int vt_own_extent(int* counter, int n)
{
    int a[(*counter)++ + n][3], b = *counter;
    int(c)[(*counter)++ * 2 + n], d = *counter;
    int(*row)[3] = a + 1;
    a[0][0] = 5;
    a[1][2] = n * 7;
    a[*counter][1] = b;
    c[*counter + n] = d;
    return (*row)[2] + a[0][0] * 100 + a[*counter][1] * 1000 + c[*counter + n] * 10000 + (int)sizeof a[0] * 100000 + (int)((&a[2] - a) * 3 + (&a[2][1] - a[2])) * 10000000;
}

int vt_own_size(int* counter, int n)
{
    int a[(*counter)++ + n][3];
    a[1][2] = n * 7;
    return a[1][2] + (int)sizeof a * 100 + *counter * 100000;
}

int vt_own_pointer(int* counter, int n, void* cells)
{
    int(*p)[(*counter)++ + n] = cells;
    return p[1][0] + (int)sizeof *p * 100 + *counter * 100000;
}
