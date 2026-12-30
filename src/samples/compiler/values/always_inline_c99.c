// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// always_inline functions that are C17 inline definitions without an external one (6.7.4p7, #5830), as in GCC's torture
// test stdarg-4: nothing defines them, so the program links only when every call is expanded, those of bodies with loops
// and early returns too. always_inline_c99_main.c prints the values.
#include <stdarg.h>

#define AI inline __attribute__((always_inline))

typedef struct { long a[4]; } Big;
typedef struct { int a, b; } Pair;
typedef struct { double x, y; } Point;
typedef int V4 __attribute__((vector_size(16)));

void c9_note(int x);
int c9_total;

AI void read_two(va_list ap, double* out) { *out = va_arg(ap, int); *out += va_arg(ap, double); }
AI int early(int x) { if (x < 0) return -1; if (x > 100) { return 100; } return x; }
AI void early_void(int x) { if (x == 2) return; c9_note(x); }
AI long loop(int n) { long r = 0; for (int i = 0; i < n; i++) { if (i == 7) continue; if (i > 12) break; r += i; } return r; }
AI int find(const int* p, int n, int v) { for (int i = 0; i < n; i++) if (p[i] == v) return i; return -1; }
AI int spin(int x) { do { x -= 3; } while (x > 3); while (x < 0) x++; return x; }
AI Big big(int x) { if (x > 1) return (Big){ { x, 2, 3, 4 } }; return (Big){ { -1 } }; }
AI Pair pair(int x) { if (x > 1) return (Pair){ x, 9 }; return (Pair){ 0, x }; }
AI Point point(int x) { if (x > 1) return (Point){ x, 0.5 }; return (Point){ 0.25, x }; }
AI V4 vec(int x) { if (x > 1) return (V4){ x, x }; return (V4){ 0, 0, 0, x }; }
AI float flt(int x) { if (x > 1) return x / 3.0f; return 0.5; }
AI unsigned char byte(int x) { if (x > 1) return x * 200; return x; }
AI _Bool flag(int x) { if (x > 1) return x & 4; return 1; }
AI const char* text(int x) { if (x > 1) return "more"; return "less"; }
AI int chain(int x) { if (early(x) == 100) return loop(x / 10); return find((const int[]){ 3, 1, 2 }, 3, early(x)) + 10; }
AI int from_block(int x, int y) { return (y | 1) * ((x | 2) + (y | 4) * ({ if (x > 1) return x + y; x * 5; })) + ({ if (y > 3) return -y; y; }); }
AI Big big_from_block(int x) { Big b = big(x); b.a[1] += (x | 1) * ({ if (x > 2) return b; x; }); return b; }

double c9_va(int n, ...)
{
    double a, b;
    va_list ap;
    va_start(ap, n);
    read_two(ap, &a);
    va_end(ap);
    va_start(ap, n);
    read_two(ap, &b);
    va_end(ap);
    return a * 100 + b;
}

// Pragmas in the body, which leave the caller's packing alone.
AI int packed(int x)
{
    int r = x;
#pragma pack(push, 1)
    struct A { char c; int i; } a = { 1, x };
#pragma pack(pop)
    for (int i = 0; i < x; i++)
    {
#pragma pack(2)
        struct B { char c; int i; } b = { 2, i };
        if (i == 3) return r + (int)sizeof b;
        r += b.i + (int)sizeof b * 10;
#pragma pack()
    }
    struct C { char c; int i; } c = { 3, r };
    return c.i * 7 + (int)(sizeof a * 100 + sizeof c) + a.i;
}

int c9_ints(int x)
{
    int r = early(x) + early(-x) * early(x * 60);
    early_void(x);
    for (int i = 0; i < 4; i++)
    {
        early_void(i);
        r = r * 3 + chain(i * 40) + (i + (int)loop(i * 5)) * spin(x + i);
    }
    struct D { char c; int i; };
    return r + byte(x) + flag(x) * 2 + text(x)[0] + packed(x) * (int)sizeof(struct D);
}

double c9_values(int x)
{
    const Big b = big(x);
    return b.a[0] + big(x + 1).a[3] + pair(x).a * pair(x + 1).b + point(x).x * point(x).y + vec(x)[0] + vec(x)[3] + flt(x) + x * flt(x + 1);
}

// Values wait in registers around calls whose bodies return from statement expressions.
int c9_blocks(int x, int y)
{
    int r = 0;
    for (int i = 0; i < 3; i++)
    {
        r = r * 3 + (x | 1) * ((y | 2) + ((x | 4) * (from_block(x + i, y) + (y | 8) * from_block(y, x + i)))) + (int)big_from_block(x + i).a[1];
    }
    return r + (x | 1) * ({ const int k = from_block(x, x); k + 1; });
}

// The caller's cleanup runs at its own end, not at a return of the body.
static void done(int* p) { c9_note(*p + 1000); }
int c9_cleanup(int x)
{
    __attribute__((cleanup(done))) int guard = x;
    const int r = early(x) + find(&guard, 1, x);
    c9_note(r);
    return r;
}
