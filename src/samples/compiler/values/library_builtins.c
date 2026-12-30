// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The library's functions under their builtins' names (#6555). No header declares them: the prototypes are the builtins' own.
// library_builtins_main.c calls the functions and prints what they give.
typedef __builtin_va_list List;

// The result's type, and that nothing is called for it.
#define GIVES(type, call) _Static_assert(_Generic((call), type: 1, default: 0) && sizeof(call) == sizeof(type), #call)
GIVES(int, __builtin_printf("x"));
GIVES(int, __builtin_vsnprintf(0, 0, "x", 0));
GIVES(int, __builtin_sscanf("x", "y"));
GIVES(double, __builtin_exp10(1));
GIVES(float, __builtin_exp10f(1));
GIVES(long double, __builtin_exp10l(1));
GIVES(void*, __builtin_malloc(1));
GIVES(void*, __builtin_memcpy(0, 0, 0));
GIVES(void*, __builtin_memchr(0, 0, 0));
GIVES(int, __builtin_memcmp(0, 0, 0));
GIVES(unsigned long, __builtin_strlen(0));
GIVES(unsigned long, __builtin_strspn(0, 0));
GIVES(char*, __builtin_strchr(0, 0));
GIVES(char*, __builtin_strdup(0));
GIVES(int, __builtin_abs((short)1));
GIVES(long, __builtin_labs(1));
GIVES(long long, __builtin_llabs(1));
GIVES(double, __builtin_fabs(1));
GIVES(float, __builtin_fabsf(1.0));
GIVES(long double, __builtin_fabsl(1));
GIVES(double, __builtin_pow(1, 1));
GIVES(float, __builtin_powf(1, 1));
GIVES(long double, __builtin_powl(1, 1));
GIVES(double, __builtin_nexttoward(1, 1));
GIVES(float, __builtin_nexttowardf(1, 1));
GIVES(long double, __builtin_nexttowardl(1, 1));
GIVES(double, __builtin_scalbln(1, 1));
GIVES(float, __builtin_scalblnf(1, 1));
GIVES(long double, __builtin_scalblnl(1, 1));
GIVES(double, __builtin_remquo(1, 1, 0));
GIVES(float, __builtin_remquof(1, 1, 0));
GIVES(long double, __builtin_remquol(1, 1, 0));
GIVES(double, __builtin_frexp(1, 0));
GIVES(long, __builtin_lround(1));
GIVES(long long, __builtin_llroundf(1));
GIVES(double, __builtin_roundeven(1));
GIVES(float, __builtin_roundevenf(1.0));
GIVES(long double, __builtin_roundevenl(1));
GIVES(int, __builtin_ilogb(1));
_Static_assert(_Generic(__builtin_abort(), int: 0, default: 1), "a call without a value");

// C23 nearest-even rounding, including negative zero at -0.5.
void lb_round_even(double x, float* f, double* d, long double* l)
{
    *f = __builtin_roundevenf(x);
    *d = __builtin_roundeven(x);
    *l = __builtin_roundevenl(x);
}

// Each argument gets its parameter's type.
int lb_print(signed char c, float f, unsigned short u)
{
    char text[64];
    int n = __builtin_snprintf(text, sizeof(text), "%d|%.2f|%u|%s|%Lf", c, f, u, "end", 1.5L);
    return __builtin_printf("%s\n", text) + n * 100 + __builtin_sprintf(text, "%c%ld", 'a', 12L);
}

int lb_forward(char* to, const char* format, ...)
{
    List list;
    __builtin_va_start(list, format);
    int n = __builtin_vsnprintf(to, 32, format, list);
    __builtin_va_end(list);
    return n;
}

int lb_scan(const char* text, int* a, double* b)
{
    return __builtin_sscanf(text, "%d %lf", a, b);
}

int lb_strings(const char* a, const char* b, int n)
{
    char to[32];
    __builtin_memset(to, 'z', sizeof(to));
    __builtin_strcpy(to, a);
    __builtin_strncat(__builtin_strcat(to, "-"), b, (short)n);
    int sum = (int)__builtin_strlen(to);
    sum = sum * 3 + (__builtin_strcmp(a, b) < 0) + 2 * (__builtin_strncmp(a, b, n) < 0) + 4 * (__builtin_memcmp(a, b, n) == 0);
    sum = sum * 5 + (int)(__builtin_strchr(to, '-') - to) + (int)(__builtin_strrchr(to, 'b') - to) + (int)(__builtin_strstr(to, "bc") - to);
    sum = sum * 7 + (int)((char*)__builtin_memchr(to, 'c', sizeof(to)) - to) + (int)__builtin_strcspn(to, "-") + (int)__builtin_strspn(to, "abc");
    __builtin_memmove(to + 1, to, 8);
    __builtin_strncpy(to + 4, "xyz", 2);
    return sum * 3 + to[1] + to[5];
}

unsigned long lb_memory(unsigned char n)
{
    unsigned* p = __builtin_malloc(n * sizeof(unsigned));
    unsigned* q = __builtin_calloc(n, sizeof(unsigned));
    for (unsigned i = 0; i < n; i += 1)
    {
        p[i] = i * 3 + 1;
    }
    __builtin_memcpy(q, p, (n / 2) * sizeof(unsigned));
    p = __builtin_realloc(p, 1000);
    unsigned long sum = 0;
    for (unsigned i = 0; i < n; i += 1)
    {
        sum = sum * 5 + p[i] + q[i];
    }
    __builtin_free(p);
    __builtin_free(q);
    return sum;
}

// Pass an integer to exercise all three argument conversions and libm entries.
int lb_exp10(int n)
{
    float f = __builtin_exp10f(n);
    double d = __builtin_exp10(n);
    long double l = __builtin_exp10l(n);
    return (f > 9.999f && f < 10.001f) + 2 * (d > 9.99999 && d < 10.00001) + 4 * (l > 9.99999L && l < 10.00001L);
}

long lb_magnitudes(int i, long l, signed char c)
{
    return __builtin_abs(i) + __builtin_labs(l) * 3 + __builtin_llabs(c) * 5 + __builtin_abs(c);
}

double lb_fabs(double x) { return __builtin_fabs(x); }
float lb_fabsf(float x) { return __builtin_fabsf(x); }
double lb_fabs_int(int x) { return __builtin_fabs(x) + __builtin_fabsf(x * 0.5); }
double lb_fabs_deep(double a, double b, double c) { return (a - b) * (__builtin_fabs(a) - __builtin_fabs(b * __builtin_fabs(c)) / (1 + __builtin_fabsf(a - c))); }
long double lb_fabsl(long double x) { return __builtin_fabsl(x); }

double lb_floats(float x, int n)
{
    return __builtin_sqrt(x) + __builtin_pow(x, n) + __builtin_ldexp(x, n) + __builtin_copysign(n, -x) + __builtin_fmod(x, n) + __builtin_sqrtf(n * 4) + __builtin_lround(x) +
           (double)__builtin_sqrtl(n);
}

// The direction differs from 1 only in long double. The quotient is the nearest even integer.
int lb_math_args(float x, long n, long double direction)
{
    int q = 0;
    const float step = __builtin_nexttowardf(x, direction);
    const double r = __builtin_remquo(7 * x, 2, &q);
    const long double scale = __builtin_scalblnl(x, n);
    return (step == 0x1.000002p0f) + 2 * (r == -1) + 4 * ((q & 7) == 4) + 8 * (scale == 8);
}

// A name of the function's own is another thing, here a variable, and so is a member.
int lb_shadowed(const char* text)
{
    struct
    {
        int __builtin_strlen;
    } own = { 5 };
    int strlen = 3;
    int abs = -4;
    return (int)__builtin_strlen(text) * strlen + __builtin_abs(abs) + own.__builtin_strlen;
}

static inline __attribute__((always_inline)) unsigned long lb_length(const char* text)
{
    return __builtin_strlen(text) + 1;
}

// The builtin and the function declared later are one.
unsigned long lb_inlined(const char* text) { return lb_length(text) * 10 + lb_length("four"); }
unsigned long strlen(const char*);
unsigned long lb_both(const char* text) { return strlen(text) * 100 + __builtin_strlen(text); }
unsigned long (*lb_length_at)(const char*) = strlen;

// An object with a function's name isn't what the builtin calls, in a block or at file scope.
unsigned long lb_beside_object(const char* text)
{
    static int strcspn = 40;
    strcspn += 1;
    return __builtin_strcspn(text, "x") + (unsigned long)strcspn;
}
#ifndef __clang__
static int strcasecmp = 9;
int lb_beside_static(const char* text) { return __builtin_strcasecmp(text, "AB") + (strcasecmp += 1); }
#else
int lb_beside_static(const char* text) // clang's call goes to the object
{
    static int calls = 9;
    return __builtin_strcasecmp(text, "AB") + (calls += 1);
}
#endif

// An alias that defines the function is.
__SIZE_TYPE__ lb_span(const char* text, const char* set) { return (__SIZE_TYPE__)(text[0] - set[0]) + 70; }
__SIZE_TYPE__ lb_by_alias(const char* text) { return __builtin_strspn(text, "a"); }
__SIZE_TYPE__ strspn(const char*, const char*) __attribute__((alias("lb_span")));

// Nothing comes behind the call, so the function needs no other value.
int lb_ends(int x)
{
    if (x < 10)
    {
        return x * 2;
    }
    __builtin_abort();
}

int lb_unless(int x)
{
    return x > 100 ? (__builtin_abort(), 1) : x + 1;
}

// Clang has no such builtins and gcc has.
void lb_goodbye(int status)
{
#ifndef __clang__
    __builtin_puts("bye");
    __builtin_putchar('!');
    __builtin_putchar('\n');
    __builtin_exit(status);
#else
    int puts(const char*);
    int putchar(int);
    _Noreturn void exit(int);
    puts("bye");
    putchar('!');
    putchar('\n');
    exit(status);
#endif
}
