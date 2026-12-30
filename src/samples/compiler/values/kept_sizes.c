// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

// Lists of parameters with sizes in them that are read again when the function is made, from tokens that were kept. The constants in a list are
// computed while it is read, once in the memory where buster-opt had these very tokens.
int kept(int, ...);
typedef int row(int n, int (*a)[n + (int)(1.5 * 2)]);

static inline int of_type(int n, int (*a)[n], __typeof__(char[sizeof *a]) *c, int (*d)[n + 4])
{
    return (int)(sizeof *a * 10000u + sizeof *c * 100u + sizeof *d);
}
static inline int of_float(int n, char (*a)[n + (int)(2.5 * 2)], char (*b)[(int)sizeof *a + (int)3.0])
{
    return (int)(sizeof *a * 100u + sizeof *b);
}
static inline int of_two(int n, int m, short (*a)[n][m * (int)(char)3], double (*b)[sizeof a[0][0] + 2])
{
    return (int)(sizeof *a * 1000u + sizeof **a * 10u + sizeof *b / 8u);
}
static inline int of_static(int n, int a[static (int)(1.0 + 1)], char (*b)[n << (int)(1.9)], const int *const c, char (*d)[sizeof *b ^ (int)(3.0)])
{
    return (int)(sizeof *b * 100u + sizeof *d) + (a == c);
}
static __inline__ __attribute__((always_inline)) int of_inlined(int n, long (*a)[n], __typeof__(*a) *b, char (*c)[sizeof *b / (int)(8.0)])
{
    return (int)(sizeof *a * 100u + sizeof *c);
}
static int of_pointer(int n, row *f, int (*a)[n + (int)(1.5 * 2)])
{
    return f(n, a) + (int)sizeof *a;
}
static int of_row(int n, int (*a)[n + (int)(1.5 * 2)])
{
    return (int)sizeof *a;
}
static int old_style(n, a, b)
    int n;
    char (*a)[n + (int)(4.0 / 2)];
    char (*b)[sizeof *a * (int)(2.0)];
{
    return (int)(sizeof *a * 100u + sizeof *b);
}

int kept_sizes(int which)
{
    int x[4] = { 0 };
    int result = 0;
    switch (which)
    {
        case 0: result = kept(1, of_type(6, 0, 0, 0)); break;
        case 1: result = kept(1, of_float(7, 0, 0)); break;
        case 2: result = kept(1, of_two(2, 3, 0, 0)); break;
        case 3: result = kept(1, of_static(5, x, 0, x, 0)); break;
        case 4: result = kept(1, of_inlined(3, 0, 0, 0)); break;
        case 5: result = kept(1, of_pointer(4, of_row, 0)); break;
        default: result = kept(1, old_style(9, 0, 0)); break;
    }
    return result;
}
