// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Old-style definitions, and callers in another file (#6202). C17 6.7.6.3p15 makes a prototype compatible with such a definition
// if it has the parameters' types after the default promotions, so the caller passes a double where the definition says float,
// and an int where it says char, short or _Bool. The definition converts what arrives (6.9.1p10). This file is compiled twice,
// with -DCALLER and without, by any two compilers, and both know the prototypes, as from a header. The expected numbers follow
// from C and are written out. A _Bool gets 0 or 1 here: of another int, gcc, clang and buster-wf-cc take the low byte alone.
//
// With -DGNU the prototypes pass float, char, short and _Bool as such. C17 doesn't have that. gcc and clang take it, and the
// prototype decides what is passed. If only some parameters are like that, clang's definition still reads each by its own
// type, and not what its callers pass, so clang is no callee then.

#ifndef GNU

double as_float(double);
double behind_a_double(double, double);
double twelve(double, double, double, double, double, double, double, double, double, double, double, double);
long narrow(int, int, int, int);
long eight(long, long, long, long, long, long, int, int);
float all_kinds(int, double, float*, double, double);

#ifndef CALLER

double as_float(x)
    float x;
{
    return x;
}

double without_a_prototype(x)
    float x;
{
    return x;
}

double behind_a_double(x, y)
    double x;
    float y;
{
    return x * 100 + y;
}

// Four of them come on the stack.
double twelve(a, b, c, d, e, f, g, h, i, j, k, l)
    float a, b, c, d, e, f, g, h, i, j, k, l;
{
    return a + b * 2 + c * 3 + d * 4 + e * 5 + f * 6 + g * 7 + h * 8 + i * 9 + j * 10 + k * 11 + l * 12;
}

long narrow(a, b, c, d)
    signed char a;
    unsigned short b;
    _Bool c;
    short d;
{
    return a + b * 1000L + c * 100000000L + d * 1000000000L;
}

// The last two come on the stack.
long eight(a, b, c, d, e, f, g, h)
    long a, b, c, d, e, f;
    signed char g;
    unsigned char h;
{
    return a + b + c + d + e + f + g * 1000L + h * 1000000L;
}

float all_kinds(c, x, p, y, z)
    char c;
    float x;
    float* p;
    double y;
    float z;
{
    *p = x;
    return c + x * 2 + (float)y * 4 + z * 8;
}

#else

int printf(const char*, ...);
double without_a_prototype(double);

static int wrong;

static void check(const char* what, double got, double expected)
{
    if (got != expected)
    {
        printf("%s: %.17g, not %.17g\n", what, got, expected);
        wrong += 1;
    }
}

// The same functions without a prototype, which C17 6.5.2.2p6 has called with the promoted arguments.
static void without_prototypes(float tenth, signed char c, unsigned short s, _Bool b, short d)
{
    double (*as_float_open)() = as_float;
    double (*behind_open)() = behind_a_double;
    long (*narrow_open)() = narrow;
    long (*eight_open)() = eight;
    check("open as_float", as_float_open(tenth), 0.100000001490116119384765625);
    check("open behind_a_double", behind_open(3.0, tenth), 300.100000001490116119384765625);
    check("open narrow", (double)narrow_open(c, s, b, d), -299840000003.0);
    check("open eight", (double)eight_open(1L, 2L, 3L, 4L, 5L, 6L, c, (unsigned char)200), 199997021.0);
}

int main(void)
{
    float stored = 0;
    int seven = 7;
    double (*pointer)(double) = as_float;
    check("as_float(16777217)", as_float(16777217), 16777216);
    check("as_float(0.1)", as_float(0.1), 0.100000001490116119384765625);
    check("as_float(seven)", as_float(seven), 7);
    check("pointer(seven)", pointer(seven), 7);
    check("without_a_prototype", without_a_prototype(0.1), 0.100000001490116119384765625);
    check("behind_a_double", behind_a_double(3, seven), 307);
    check("twelve", twelve(1, 2, 3, 4, 5, 6, seven, 8, 9, 10, 11, 12), 650);
    check("narrow", (double)narrow(300, 70000, 1, -40000), 25536104464044.0);
    check("narrow with zeros", (double)narrow(256, 65536, 0, 65536), 0);
    check("eight", (double)eight(1, 2, 3, 4, 5, 6, 300, -1), 255044021.0);
    check("all_kinds", all_kinds(5, 1.25, &stored, seven, 0.5), 39.5);
    check("stored", stored, 1.25);
    without_prototypes(0.1f, -3, 60000, 1, -300);
    return wrong != 0;
}

#endif

#else

float own_float(float);
int own_narrow(char, short, _Bool);
float mixed(double, float, int);

#ifndef CALLER

float own_float(x)
    float x;
{
    return x * 2;
}

int own_narrow(c, s, b)
    char c;
    short s;
    _Bool b;
{
    return c + s * 1000 + b * 100000000;
}

float mixed(x, y, c)
    float x, y;
    char c;
{
    return x + y * 10 + c * 100;
}

#else

int printf(const char*, ...);

int main(void)
{
    int seven = 7;
    const float f = own_float(seven);
    const int n = own_narrow(300, 70000, 256);
    const float m = mixed(1.5, seven, 300);
    if (f != 14 || n != 104464044 || m != 4471.5f)
    {
        printf("own_float: %g, not 14; own_narrow: %d, not 104464044; mixed: %g, not 4471.5\n", f, n, m);
    }
    return f != 14 || n != 104464044 || m != 4471.5f;
}

#endif

#endif
