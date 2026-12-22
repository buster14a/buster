// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Vectors wider than 16 bytes by value between functions of one unit (#5849): --wf-opt accepts these calls with an AVX -march
// although its convention is its own, so what they compute has to be right. wf_gates compares the output with clang's.
#include <immintrin.h>
#include <stdio.h>

typedef int V32 __attribute__((vector_size(32)));
typedef double V64 __attribute__((vector_size(64)));

typedef struct Holder Holder;
struct Holder
{
    int before;
    V32 v;
    char after;
};

typedef union Overlay Overlay;
union Overlay
{
    V32 v;
    int i[8];
    long l;
};

typedef struct Aligned Aligned;
struct Aligned
{
    _Alignas(128) V64 a[2];
    short tail;
};

static void show32(const char* name, V32 v)
{
    printf("%s:", name);
    for (int i = 0; i < 8; i += 1)
    {
        printf(" %d", v[i]);
    }
    printf("\n");
}

static void show64(const char* name, V64 v)
{
    printf("%s:", name);
    for (int i = 0; i < 8; i += 1)
    {
        printf(" %g", v[i]);
    }
    printf("\n");
}

static V32 later(V32 a, V32 b);

static V32 ramp(int start, int step)
{
    V32 v;
    for (int i = 0; i < 8; i += 1)
    {
        v[i] = start + i * step;
    }
    return v;
}

static V64 ramp64(double start, double step)
{
    V64 v;
    for (int i = 0; i < 8; i += 1)
    {
        v[i] = start + i * step;
    }
    return v;
}

extern __inline __attribute__((__gnu_inline__, __always_inline__)) V32 twice(V32 a)
{
    return a + a;
}

// Each kind of argument register runs out, with vectors in between. A function with this many stack arguments can't have a
// local aligned above 16.
static double mixed(int a, V32 u, double b, long c, V64 w, int d, int e, V32 v, int f, int g, char h, double i, V32 x)
{
    double sum = a + b * 2 + c * 3 + d * 4 + e * 5 + f * 6 + g * 7 + h * 8 + i * 9;
    for (int k = 0; k < 8; k += 1)
    {
        sum += (u[k] - v[k] * 3 + x[k] * 5) * (k + 1) + w[k] * (9 - k);
    }
    return sum;
}

static int old_style(k, v, d) int k; V32 v; float d;
{
    return v[k] + (int)d;
}

static Holder hold(Holder h, V32 add)
{
    h.before += 1;
    h.v += add;
    h.after += 1;
    return h;
}

static Overlay overlay(Overlay o, int at)
{
    o.i[at] = -o.i[at];
    return o;
}

static Aligned aligned(int k, Aligned s, V32 v)
{
    s.a[1] = s.a[0] * 2.0 + (double)k;
    s.a[0][3] = v[5];
    s.tail += 7;
    return s;
}

// The caller's own copy has to survive, and each level's.
static V32 deep(V32 v, int n)
{
    V32 kept = v;
    if (n > 0)
    {
        v += 1;
        kept += deep(v, n - 1);
    }
    return kept;
}

static V32 later(V32 a, V32 b)
{
    a[7] = b[0];
    return a;
}

int main(void)
{
    const V32 a = ramp(1, 3);
    const V32 b = ramp(100, -7);
    const V64 w = ramp64(0.5, 1.25);
    show32("ramp", a);
    show64("ramp64", w);
    show32("later", later(a, b));
    show32("nested", later(twice(later(b, a)), ramp(5, 5)));
    printf("mixed: %g\n", mixed(1, a, 2.5, 3L, w, 4, 5, b, 6, 7, 8, 9.5, twice(a)));
    printf("old style: %d\n", old_style(4, b, 2.75f));

    Holder h = { 41, a, 'x' };
    const Holder g = hold(hold(h, b), a);
    printf("hold: %d %c %d %c\n", g.before, g.after, h.before, h.after);
    show32("hold.v", g.v);
    show32("h.v", h.v);

    Overlay o = { .v = b };
    o = overlay(overlay(o, 2), 7);
    show32("overlay", o.v);

    Aligned s = { { w, ramp64(-1.0, 0.0) }, 3 };
    const Aligned t = aligned(4, s, a);
    show64("aligned.a[0]", t.a[0]);
    show64("aligned.a[1]", t.a[1]);
    show64("s.a[0]", s.a[0]);
    printf("tail: %d %d\n", t.tail, s.tail);
    show32("deep", deep(a, 6));

    int out[16];
    _mm256_storeu_si256((__m256i*)out, _mm256_add_epi32(_mm256_loadu_si256((const __m256i*)&a), _mm256_loadu_si256((const __m256i*)&b)));
    printf("intrinsics: %d %d\n", out[0], out[7]);
#ifdef __AVX512F__
    _mm512_storeu_si512(out, _mm512_add_epi32(_mm512_loadu_si512(&w), _mm512_loadu_si512(&w)));
    printf("wide intrinsics: %d %d\n", out[1], out[15]);
#endif
    return 0;
}
