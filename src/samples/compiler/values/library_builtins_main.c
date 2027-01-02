// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Calls library_builtins.c's functions and prints what they give.
#include <math.h>
#include <stdio.h>
#include <string.h>

int lb_print(signed char c, float f, unsigned short u);
int lb_forward(char* to, const char* format, ...);
int lb_scan(const char* text, int* a, double* b);
int lb_strings(const char* a, const char* b, int n);
unsigned long lb_memory(unsigned char n);
int lb_exp10(int n);
long lb_magnitudes(int i, long l, signed char c);
double lb_fabs(double x);
float lb_fabsf(float x);
double lb_fabs_int(int x);
double lb_fabs_deep(double a, double b, double c);
long double lb_fabsl(long double x);
double lb_floats(float x, int n);
int lb_math_args(float x, long n, long double direction);
int lb_shadowed(const char* text);
unsigned long lb_inlined(const char* text);
unsigned long lb_both(const char* text);
extern unsigned long (*lb_length_at)(const char*);
unsigned long lb_beside_object(const char* text);
unsigned long lb_by_alias(const char* text);
int lb_beside_static(const char* text);
int lb_ends(int x);
int lb_unless(int x);
void lb_goodbye(int status);
void lb_round_even(double x, float* f, double* d, long double* l);

int main(void)
{
    char text[32];
    int a = 0;
    double b = 0;
    for (int i = -4; i < 4; i += 1)
    {
        float single;
        double normal;
        long double extended;
        const double x = i + 0.5;
        lb_round_even(x, &single, &normal, &extended);
        printf("roundeven %a %a %a %La\n", x, (double)single, normal, extended);
    }
    printf("print %d\n", lb_print(-7, 2.5f, 65535));
    printf("forward %d", lb_forward(text, "%d %s %.1f", 3, "x", 0.5));
    printf(" %s\n", text);
    printf("scan %d", lb_scan("12 2.25", &a, &b));
    printf(" %d %a\n", a, b);
    printf("strings %d\n", lb_strings("abc", "abd", 2));
    printf("memory %lu\n", lb_memory(9));
    printf("exp10 %d\n", lb_exp10(1));
    printf("magnitudes %ld\n", lb_magnitudes(-3, -(1L << 40), -128));
    const double values[] = { 0.0, -0.0, 1.5, -1.5, -5e-324, -INFINITY, INFINITY };
    for (unsigned i = 0; i < sizeof(values) / sizeof(values[0]); i += 1)
    {
        printf("fabs %a %a %La\n", lb_fabs(values[i]), (double)lb_fabsf((float)values[i]), lb_fabsl(values[i]));
    }
    printf("nan %d %d\n", signbit(lb_fabs(-__builtin_nan(""))) != 0, signbit(lb_fabsf(-__builtin_nanf(""))) != 0);
    printf("mixed %a %a\n", lb_fabs_int(-9), lb_fabs_deep(-3.5, 2.25, -8));
    printf("floats %a\n", lb_floats(6.25f, 4));
    printf("direction, remainder and scale %d\n", lb_math_args(1.0f, 3L, 0x1.000000000000001p0L));
    printf("names %d %lu %lu\n", lb_shadowed("seven77"), lb_inlined("ab"), lb_both("abc"));
    printf("label %lu %d\n", lb_length_at("abc"), lb_length_at == strlen);
    printf("beside %lu %d %lu\n", lb_beside_object("abxc"), lb_beside_static("ab"), lb_by_alias("cc"));
    printf("ends %d %d\n", lb_ends(4), lb_unless(4));
    lb_goodbye(0);
    return 1;
}
