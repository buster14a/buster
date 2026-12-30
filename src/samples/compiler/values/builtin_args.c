// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// va_end evaluates its argument and __builtin_expect its second one, once each, and the second argument leaves the
// first one's value alone (#5862). __builtin_nondeterministic_value evaluates none (#6088). Only defined orders are used: no pair of arguments touches the same object.
#include <stdarg.h>

typedef long ba_long;

struct ba_holder
{
    int before;
    va_list ap;
};

struct ba_bits
{
    unsigned low : 3;
    int high : 7;
};

int ba_calls;

int ba_next(int x)
{
    ba_calls += 1;
    return x * 3;
}

va_list* ba_same(va_list* p)
{
    ba_calls += 1;
    return p;
}

// The issue's program.
int ba_va_end_postinc(int n, ...)
{
    va_list one, *p = &one;
    va_start(one, n);
    int a = va_arg(one, int);
    va_end(*p++);
    return a + 10 * (int)(p - &one);
}

int ba_va_end_index(int n, ...)
{
    va_list ap[2];
    int i = 0;
    va_start(ap[0], n);
    va_start(ap[1], n);
    int a = va_arg(ap[1], int);
    va_end(ap[i++]);
    va_end(ap[i++]);
    return a + 10 * i;
}

int ba_va_end_call(int n, ...)
{
    va_list ap;
    ba_calls = 0;
    va_start(ap, n);
    int a = va_arg(ap, int);
    va_end(*ba_same(&ap));
    va_start(ap, n);
    va_end(*(ba_same)(&ap));
    return a + 10 * ba_calls;
}

int ba_va_end_comma(int n, ...)
{
    va_list ap;
    int k = 1;
    va_start(ap, n);
    int a = va_arg(ap, int);
    (k += 4, va_end(*(k <<= 1, &ap)), k -= 3);
    return a + 10 * k;
}

int ba_va_end_plain(int n, ...)
{
    struct ba_holder h;
    struct ba_holder* p = &h;
    h.before = 7;
    va_start(p->ap, n);
    int a = va_arg(p->ap, int);
    va_end(p->ap);
    return a + h.before;
}

int ba_expect_postinc(int z)
{
    int n = 0;
    long r = __builtin_expect(z > 3, n++);
    return (int)r + 10 * n;
}

int ba_expect_condition(int z)
{
    int n = 5;
    int r = 1;
    if (__builtin_expect(z > 3, --n))
    {
        r = 2;
    }
    while (__builtin_expect(z-- > 0, n += 2))
    {
        r += 1;
    }
    return r * 100 + n;
}

int ba_expect_call(int a, int b)
{
    ba_calls = 0;
    long r = __builtin_expect(a * b + 1, ba_next(b));
    int (*f)(int) = ba_next;
    r += __builtin_expect(a - b, (*f)(a));
    return (int)r * 10 + ba_calls;
}

// The value is live beside other temporaries, up to the depth where the value stack uses rdx, rcx and rax.
int ba_expect_deep(int a, int b)
{
    int n = 0;
    int r = a + (b * (a - (b + (a * (b - (a + (int)__builtin_expect(a * b, n = a / b)))))));
    return r * 10 + n;
}

int ba_expect_nested(int a, int b)
{
    int n = 0;
    int m = 0;
    long r = __builtin_expect(__builtin_expect(a + b, n++) - b, __builtin_expect(m += a, 1));
    return (int)r * 100 + n * 10 + m;
}

// The first argument is never a constant here: clang and gcc fold such a call and drop the second one's effect.
int ba_expect_lvalues(int* p, struct ba_bits* s, signed char* c)
{
    int n = 0;
    long r = __builtin_expect(p[1], n++);
    r = r * 10 + __builtin_expect(s->high, n++);
    r = r * 10 + __builtin_expect(c[n], ba_next(n));
    return (int)r * 10 + n;
}

long ba_expect_wide(long a, long b)
{
    int n = 0;
    long r = __builtin_expect(a * b, ({ n += 3; n; }));
    return r + n;
}

// More than 64 tokens before the only side effect.
int ba_expect_long(int z)
{
    int n = 0;
    long r = __builtin_expect(z, 1 + 2 + 3 + 4 + 5 + 6 + 7 + 8 + 9 + 10 + 11 + 12 + 13 + 14 + 15 + 16 + 17 + 18 + 19 + 20 +
                                     21 + 22 + 23 + 24 + 25 + 26 + 27 + 28 + 29 + 30 + 31 + 32 + 33 + n++);
    return (int)r * 10 + n;
}

int ba_expect_unevaluated(int z)
{
    int n = 0;
    int size = (int)sizeof(__builtin_expect(z, n++));
    long r = __builtin_expect(z, sizeof(n++) == 4);
    return (int)r * 100 + (size > 0) * 10 + n;
}

int ba_expect_plain(int z, int w)
{
    return (int)__builtin_expect(z, (long)(w)) + (int)__builtin_expect(w, (ba_long)(z)) * 10;
}

// Volatile reads (#5872's review). The harness keeps each object on an inaccessible page and counts the faults.
typedef volatile int ba_vint;

struct ba_vmember
{
    volatile int v;
    volatile int bits : 5;
};

extern volatile int ba_vol_int;
extern ba_vint ba_vol_typedef;
extern volatile long double ba_vol_ld;
extern struct ba_vmember ba_vol_member;
extern va_list* volatile ba_vol_list;

int ba_vol_name(int z)
{
    return (int)__builtin_expect(z, ba_vol_int);
}

int ba_vol_name_sum(int z)
{
    return (int)__builtin_expect(z + 1, 1 + ba_vol_typedef);
}

int ba_vol_long_double(int z)
{
    return (int)__builtin_expect(z, ba_vol_ld);
}

int ba_vol_dot(int z)
{
    return (int)__builtin_expect(z, ba_vol_member.v);
}

int ba_vol_bits(int z, struct ba_vmember* p)
{
    return (int)__builtin_expect(z, p->bits);
}

// A list keeps its type as a parameter, where it is a pointer, through typedefs, with qualifiers and in a copy (#5637). Each is ended once, by
// the function that started or copied it (C17 7.16.1p1). One that a called function has read from isn't read again, unless that had its address.
typedef va_list ba_list;
typedef ba_list ba_list_again;

double ba_list_param(ba_list_again ap)
{
    double sum = va_arg(ap, int);
    sum += va_arg(ap, double);
    return sum;
}

long ba_list_copies(const ba_list from, ba_list* other)
{
    ba_list_again own;
    va_copy(own, from);
    const long first = va_arg(own, int);
    __typeof__(from) same = own;
    const long second = (long)(va_arg(own, double) * 2) + (same == own);
    va_end(own);
    return first * 100 + second * 10 + va_arg(*other, int);
}

long ba_lists(int n, ...)
{
    struct ba_holder h;
    ba_list ap;
    ba_list two[2];
    int i = 0;
    va_start(ap, n);
    va_copy(h.ap, ap);
    va_copy(two[i], ap);
    va_copy(two[i += 1], two[0]);
    const long copies = ba_list_copies(ap, &two[0]);
    const long rest = (long)(va_arg(two[0], double) * 2);
    const long param = (long)(ba_list_param(two[i]) * 2);
    long held = va_arg((h.ap), int);
    held += (long)va_arg(*(i ? &h.ap : &ap), double);
    va_end(*(i-- ? &h.ap : &ap));
    va_end(two[i++]);
    va_end(two[i]);
    va_end(*(i += 2, &ap));
    return copies * 100000 + rest * 10000 + param * 100 + held * 10 + i;
}

int ba_vol_deref(int z, volatile int* p)
{
    return (int)__builtin_expect(z, *p);
}

int ba_vol_subscript(int z, volatile signed char* p)
{
    return (int)__builtin_expect(z * 2, p[1]);
}

int ba_vol_va_end(int n, ...)
{
    va_list ap;
    va_start(ap, n);
    int a = va_arg(ap, int);
    va_end(*ba_vol_list);
    va_end(ap);
    return a;
}

int ba_vol_unread(int z)
{
    return (int)__builtin_expect(z, sizeof(ba_vol_int)) + (int)__builtin_expect(z, &ba_vol_int != 0);
}

// Its results may be anything, so only what the arguments would have changed is returned.
typedef int ba_i4 __attribute__((vector_size(16)));
typedef long long ba_q8 __attribute__((vector_size(64)));
typedef unsigned short ba_mask16; // <immintrin.h>'s __mmask16

struct ba_vecs
{
    int bits : 5;
    ba_i4 v;
};

// Defined nowhere: only arguments that aren't evaluated name them, and the program links all the same.
int ba_nowhere(int);
double ba_nowhere_double(void);
extern int ba_nowhere_object;
extern __thread int ba_nowhere_thread;

int ba_any_undefined(int n)
{
    int from_call = __builtin_nondeterministic_value(ba_nowhere(n++));
    double from_double = __builtin_nondeterministic_value(ba_nowhere_double());
    int from_object = __builtin_nondeterministic_value(ba_nowhere_object);
    int from_sum = __builtin_nondeterministic_value(ba_nowhere_object + n++);
    int from_thread = __builtin_nondeterministic_value(ba_nowhere_thread + 1);
    int from_mixed = __builtin_nondeterministic_value(({ static int k = 1; static int* kp = &k; ba_nowhere(n) + *kp + ((int[2]){ n, 2 })[1]; }));
    int from_static = __builtin_nondeterministic_value(({ static int (*q)(int) = ba_nowhere; static int z; static int* zp = &z; q(n++) + *zp; }));
    int (*pointer)(int) = __builtin_nondeterministic_value((ba_nowhere(1), n)) ? ba_next : ba_next;
    (void)from_mixed, (void)from_static, (void)from_call, (void)from_double, (void)from_object, (void)from_sum, (void)from_thread;
    return pointer(n);
}

// The result has the argument's type: its size and sign show once its value is masked out.
int ba_any_types(int n)
{
    unsigned u = 1;
    unsigned short s = 2;
    long l = 3;
    ba_i4 v = { 4, 5, 6, 7 };
    int unsigned_int = (__builtin_nondeterministic_value(u++) & 0) - 1 > 0;
    int promoted = (__builtin_nondeterministic_value(s++) & 0) - 1 < 0;
    int is_long = ((__builtin_nondeterministic_value(l++) & 0) + 1) << 40 != 0;
    ba_i4 picked = __builtin_nondeterministic_value(_Generic(n++, int: v, default: n)) & 0;
    long other = (__builtin_nondeterministic_value(_Generic(v[0]++, ba_i4: v, int: l)) & 0) + (1L << 40);
    return unsigned_int + 10 * promoted + 100 * is_long + 1000 * (picked[3] == 0) + 10000 * (other >> 40 == 1) + 100000 * (int)(u + s + l + n);
}

// buster-opt gives this function -O0's code: the types of these builtins are known only there (#6341).
int ba_any_builtins(int n)
{
    ba_i4 v = { 1, 2, 3, 4 };
    ba_calls = 0;
    int from_count = __builtin_nondeterministic_value(__builtin_popcount(n++));
    ba_i4 from_shuffle = __builtin_nondeterministic_value(__builtin_shufflevector((v[0]++, v), v, 0, 1, 2, 3));
    ba_i4 from_same = __builtin_nondeterministic_value(__builtin_nondeterministic_value((ba_nowhere(n), v)));
    (void)from_count, (void)from_shuffle, (void)from_same;
    return n + 10 * v[0];
}

ba_i4 ba_next_vector(ba_i4 x)
{
    ba_calls += 1;
    return x + x;
}

int ba_any_scalar(int n)
{
    long double wide = 2;
    double d = 3;
    signed char c = 4;
    _Bool b = 1;
    struct ba_vecs s = { 0 };
    ba_calls = 0;
    int from_step = __builtin_nondeterministic_value(n++);
    int from_call = __builtin_nondeterministic_value(ba_next(n));
    int from_bits = __builtin_nondeterministic_value(s.bits = 9);
    signed char from_char = __builtin_nondeterministic_value((n += 2, c));
    double from_double = __builtin_nondeterministic_value(d *= 2);
    long double from_wide = __builtin_nondeterministic_value(wide -= 1);
    _Bool from_bool = __builtin_nondeterministic_value(b = n > 100);
    (void)from_step, (void)from_call, (void)from_bits, (void)from_char, (void)from_double, (void)from_wide, (void)from_bool;
    return n + 10 * ba_calls + 100 * s.bits + 1000 * (int)d + 10000 * (int)wide + 100000 * c + 1000000 * b;
}

// The first call leaves in rax what is no address: a zero of 16 bytes isn't read from one.
int ba_any_sixteen(int n)
{
    __int128 i = 1;
    ba_next(n);
    __int128 from_i128 = __builtin_nondeterministic_value(i++);
    ba_next(n);
    unsigned __int128 from_u128 = __builtin_nondeterministic_value((unsigned __int128)(i += 2));
    ba_next(n);
    long double from_wide = __builtin_nondeterministic_value((long double)n++);
    (void)from_i128, (void)from_u128, (void)from_wide;
    return n + 100 * (int)i;
}

int ba_any_vector(int n)
{
    ba_i4 v = { 1, 2, 3, 4 };
    ba_q8 w = { 5, 6 };
    ba_i4 two[2] = { { 7 }, { 8 } };
    const ba_i4* p = two;
    ba_mask16 mask = 3;
    ba_calls = 0;
    ba_i4 from_call = __builtin_nondeterministic_value(ba_next_vector(v));
    ba_i4 from_place = __builtin_nondeterministic_value(*p++);
    ba_i4 from_block = __builtin_nondeterministic_value(({ n++; v[0] = 9; v; }));
    ba_q8 from_wide = __builtin_nondeterministic_value((w[1]++, w));
    ba_mask16 from_mask = __builtin_nondeterministic_value(mask++);
    ba_i4 half = __builtin_shufflevector(v, __builtin_nondeterministic_value((n++, v)), 0, 1, 2, 3);
    int from_volatile = __builtin_nondeterministic_value(ba_vol_int + ba_vol_member.bits);
    int from_choice = __builtin_nondeterministic_value(n > 3 && ba_next(n) ? n++ : --n);
    (void)from_volatile, (void)from_choice, (void)from_call, (void)from_place, (void)from_block, (void)from_wide, (void)from_mask;
    return n + 10 * ba_calls + 100 * v[0] + 1000 * (int)w[1] + 10000 * mask + 100000 * (*p)[0] + 1000000 * half[2];
}

// buster-opt gives a function with __float128 -O0's code.
int ba_any_fallback(int n)
{
    __float128 q = n;
    __float128 from_quad = __builtin_nondeterministic_value(q += 1);
    ba_i4 v = { 1, 2, 3, 4 };
    ba_calls = 0;
    int from_step = __builtin_nondeterministic_value(n++);
    int from_call = __builtin_nondeterministic_value(ba_next(n) + ba_nowhere(n));
    ba_i4 from_vector = __builtin_nondeterministic_value((v[1]++, v));
    int from_static = __builtin_nondeterministic_value(({ static int (*p)(int) = ba_nowhere; p(n++); }));
    (void)from_static, (void)from_quad, (void)from_step, (void)from_call, (void)from_vector;
    return n + 10 * ba_calls + 100 * v[1] + 1000 * (int)(q + 1);
}
