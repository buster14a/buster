// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints the values of always_inline.c and holds the functions it calls; the values suite builds this with clang.
#include <stdio.h>

void ai_scalars(void);
void ai_structs(void);
void ai_vectors(void);
void ai_bytes(void);
void ai_pokes(void);
int ai_snapshots(void);
int ai_borrowed(void);
int ai_declarators(int x);
int ai_names(int a, int b);
int ai_parameters(int x);
int ai_calls(int x);
int ai_variadic_caller(int n, ...);
long ai_many_parameters(long a, long b, long c, long d, long e, long f, long g, long h, long i, long j, long k, long l, long m, long n,
                        long o, long p, long q, long r, long s, long t);
int ai_aligned_caller(int x);
int ai_deep(int a, int b);
int ai_early_caller(int x);
int ai_late_caller(int x);
int ai_spellings(int x);
int ai_external(int x);
int ai_extern_inline(int x);

void ai_report(const char* text, double alone, double after_call, double beside)
{
    printf("%s: %.17g %.17g %.17g\n", text, alone, after_call, beside);
}

int ai_id(int x)
{
    return x;
}

double ai_pair(double x, double y)
{
    return x * 1000 + y;
}

void ai_store(int* p, int v)
{
    *p = v;
}

typedef int V4 __attribute__((vector_size(16)));
typedef struct { long a[5]; short z; } S48;
extern int ai_order;

V4 ai_change(V4* p)
{
    const int saw = ai_order;
    (*p)[0] += 100;
    return (V4){ 0, saw };
}

int ai_change_struct(S48* p)
{
    const int saw = ai_order;
    p->a[0] += 100;
    return saw;
}

int (*ai_pick(int (*f)(int)))(int)
{
    return f;
}

int main(void)
{
    ai_scalars();
    ai_structs();
    ai_vectors();
    ai_bytes();
    ai_pokes();
    printf("%d %d %d\n", ai_snapshots(), ai_borrowed(), ai_declarators(6));
    for (int x = -1; x < 5; x += 1)
    {
        printf("%d: %d %d %d %d %d\n", x, ai_names(x, x * 3), ai_parameters(x), ai_calls(x + 1), ai_aligned_caller(x), ai_deep(x, x + 2));
        printf("%d: %d %d %d %d %d\n", x, ai_early_caller(x), ai_late_caller(x), ai_spellings(x), ai_external(x), ai_extern_inline(x));
    }
    printf("%d %ld\n", ai_variadic_caller(3, 4, 5), ai_many_parameters(1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20));
    return 0;
}
