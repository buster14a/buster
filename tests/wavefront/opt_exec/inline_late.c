// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// always_inline functions that are called before their definition, and that nothing defines but inline (C17 6.7.4p7, #6080). The
// optimizing driver lowers every function at the end of the unit, when it knows them all, so these calls are expanded as clang
// expands them. buster-wf-cc knows the ones before a call and doesn't link this program.
int printf(const char*, ...);

#define AI inline __attribute__((always_inline))

typedef struct Triple Triple;
struct Triple { long a, b, c; };

AI int late(int x);
AI Triple late_struct(int x);
AI int late_nested(int x);
inline int late_attribute(int x); // the attribute comes with the definition
static int late_static(int x) __attribute__((always_inline));
static AI const int (*late_row(int n, const int a[n][n]))[3]; // called: its entry computes the size of a row
static const int rows[3][3] = { { 1, 2, 3 }, { 4, 5, 6 }, { 7, 8, 9 } };
int seen;

int before(int x)
{
    const Triple t = late_struct(x);
    return late(x) * 3 + (int)(t.a + t.c) * 5 + late_nested(x) + late_attribute(x) * 7 + late_static(x) + (*late_row(3, rows))[2] * 1000;
}

// A call that never runs needs a definition too.
int never(int x)
{
    return 0 && late(x) ? late_nested(x) : x;
}

// Called, since it has a loop, and calls one that can't be: `sums` is optimized where `through` isn't.
static AI int through(int n)
{
    int r = 0;
    for (int i = 0; i < n; i += 1) r += late(i);
    return r;
}

int sums(int x)
{
    return through(x) + through(3);
}

// Its address needs code of its own.
int (*pointer(void))(int)
{
    return late_static;
}

inline int late(int x)
{
    if (x < 2) return -x;
    while (x > 9) x -= 4;
    return x + 1;
}

inline Triple late_struct(int x)
{
    return (Triple){ x, 2, late(x) };
}

inline int late_nested(int x)
{
    seen += 1;
    return late(late_attribute(x)) + late(x);
}

AI int late_attribute(int x)
{
    return x * x - 1;
}

static int late_static(int x)
{
    return x * 9;
}

static AI const int (*late_row(int n, const int a[n][n]))[3]
{
    return (const int(*)[3])a[n - 2];
}

// The optimizer gives `left` up at its end, for the assembly, and leaves its rows behind: `opposite`'s begin where they did, so
// that what follows `opposite` is of `left`.
int left(int n)
{
    while (n > 0)
    {
        n -= 3;
        n -= n & 1;
    }
    __asm__("mfence");
    return n;
}
static AI int opposite(int a) { return -a; }
int behind(int a) { return opposite(a); }

int main(void)
{
    for (int x = -1; x < 14; x += 1)
    {
        printf("%d %d %d %d %d %d\n", before(x), never(x), sums(x), pointer()(x), left(x), behind(x));
    }
    printf("%d\n", seen);
    return 0;
}
