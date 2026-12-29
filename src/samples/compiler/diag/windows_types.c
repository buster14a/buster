// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The rules about types with Windows x64's constants (#6202, docs/c-types-and-constants.md): `long` has `int`'s size and
// `long double` `double`'s format, and neither is the other's type. wf_gates' `target` suite has clang check it for that
// target and buster-cc built with BUSTER_WF_TEST_WINDOWS_X64, and wants both to refuse it for x86-64 Linux.
// What isn't here comes with the target itself: constants with an `L`, enums' integer types and values.

#define KIND(e) _Generic((e), int: 1, unsigned: 2, long: 3, unsigned long: 4, long long: 5, unsigned long long: 6, float: 7, double: 8, long double: 9, default: 0)
#define SAME(a, b) _Generic((__typeof__(a)*)0, __typeof__(b)*: 1, default: 0)
#define IS(e, k) _Static_assert(KIND(e) == (k), #e)
#define NOT(a, b) _Static_assert(!SAME(a, b) && !SAME(b, a), #a " and " #b)

typedef long word;
typedef unsigned long dword;
typedef long double real;
extern int i;
extern unsigned u;
extern long l;
extern unsigned long ul;
extern long long ll;
extern unsigned long long ull;
extern short s;
extern float f;
extern double d;
extern long double ld;
extern const volatile long cvl;
extern long* pl;
extern word table[3];
struct fields
{
    long a;
    unsigned long b;
    long long c;
    long double r;
    long bits : 7;
    unsigned long wide : 32;
};
extern struct fields m;
long takes(int, long, unsigned long int, word);
long double gives(long const, real);
long inline_one(const long* a, unsigned long b, dword c, long long d);

_Static_assert(sizeof(long) == 4 && sizeof(unsigned long) == 4 && sizeof(long long) == 8 && sizeof(void*) == 8, "sizes");
_Static_assert(sizeof(struct fields) == 32 && _Alignof(long) == 4, "layout");
_Static_assert(sizeof(long double) == 8 && _Alignof(long double) == 8, "long double");

NOT(int, long);
NOT(unsigned, unsigned long);
NOT(long, long long);
NOT(unsigned long, unsigned long long);
NOT(double, long double);
NOT(int*, long*);
NOT(int[3], long[3]);
NOT(int (*)(int), int (*)(long));
NOT(int (*)(int), long (*)(int));
NOT(const int*, const long*);
_Static_assert(SAME(long, word) && SAME(unsigned long, dword) && SAME(signed long int, long) && SAME(long unsigned int, dword), "one type");
_Static_assert(SAME(long double, real) && SAME(double long, real), "one type");
_Static_assert(SAME(__typeof__(cvl), const volatile long) && SAME(__typeof__(pl), word*) && SAME(__typeof__(table), long[3]), "objects");
_Static_assert(SAME(__typeof__(takes), long(int, long, unsigned long, long)) && !SAME(__typeof__(takes), int(int, int, unsigned, int)), "functions");
_Static_assert(SAME(__typeof__(gives), long double(long, long double)) && !SAME(__typeof__(gives), double(long, double)), "functions");
_Static_assert(SAME(__typeof__(inline_one), long(const long*, unsigned long, unsigned long, long long)), "functions");

// The usual arithmetic conversions go by rank, and by size only where a signed type has the higher rank.
IS(i + l, 3);
IS(l + i, 3);
IS(u + l, 4);
IS(l + u, 4);
IS(ul + i, 4);
IS(ul + ll, 5);
IS(u + ll, 5);
IS(ull + l, 6);
IS(l + ll, 5);
IS(s + l, 3);
IS(s + s, 1);
IS(-l, 3);
IS(~ul, 4);
IS(l << ll, 3);
IS(l * 2, 3);
IS(l < ll, 1);
IS(d + ld, 9);
IS(ld * f, 9);
IS(f + d, 8);
IS(f + l, 7);
IS(ld + ull, 9);
IS(-ld, 9);
IS(i ? i : l, 3);
IS(i ? u : l, 4);
IS(i ? d : ld, 9);
IS(m.a + i, 3);
IS(m.b, 4);
IS(m.r, 9);
IS(*pl, 3);
IS(table[1], 3);
IS(takes(1, 2, 3, 4), 3);
IS(gives(1, 2), 9);
IS((long)d, 3);
IS((unsigned long)i, 4);
IS((long long)l, 5);
IS((long double)i, 9);
IS((dword)i, 4);
IS(sizeof(int), 6);
IS(_Alignof(long), 6);
IS(pl - pl, 5);
IS((l, i), 1);
IS(cvl, 3);
IS(l++, 3);
IS(l = i, 3);
_Static_assert(_Generic(i ? pl : (long*)0, int*: 1, long*: 2, default: 3) == 2, "pointers");
_Static_assert(_Generic(i ? pl : (void*)0, int*: 1, long*: 2, default: 3) == 2, "pointers");
_Static_assert(_Generic(takes, long (*)(int, long, unsigned long, long): 1, default: 2) == 1, "a function");

int sizes(long n)
{
    long a = n;
    unsigned long b = 1;
    long const* c = &a;
    long double e = 0;
    register long g = 2;
    static long h;
    for (long k = 0; k < 1; k += 1)
    {
        _Static_assert(KIND(k) == 3, "a loop's");
    }
    _Static_assert(KIND(n) == 3 && KIND(a) == 3 && KIND(b) == 4 && KIND(*c) == 3 && KIND(e) == 9 && KIND(g) == 3 && KIND(h) == 3, "locals");
    _Static_assert(KIND(a + b) == 4 && KIND(a + 1) == 3 && KIND((unsigned long)a) == 4 && KIND(e + 1) == 9, "values");
    return sizeof(a) + sizeof(b) + sizeof(*c);
}

// Library builtins with typed floating output pointers keep target long double distinct from double (#6877).
_Static_assert(sizeof(__builtin_modff(0.5f, &f)) == 4 && sizeof(__builtin_modf(0.5, &d)) == 8 && sizeof(__builtin_modfl(0.5L, &ld)) == 8, "modf sizes");
IS(__builtin_modff(0.5f, &f), 7);
IS(__builtin_modf(0.5, &d), 8);
IS(__builtin_modfl(0.5L, &ld), 9);
#ifndef __clang__
_Static_assert(SAME(__typeof__(__builtin_modff), float(float, float*)) && !SAME(__typeof__(__builtin_modff), float(float, double*)), "modff");
_Static_assert(SAME(__typeof__(__builtin_modf), double(double, double*)) && !SAME(__typeof__(__builtin_modf), double(double, long double*)), "modf");
_Static_assert(SAME(__typeof__(__builtin_modfl), long double(long double, long double*)) && !SAME(__typeof__(__builtin_modfl), double(double, double*)) && !SAME(__typeof__(__builtin_modfl), long double(long double, double*)), "modfl");
// Windows x64 UCRT does not export GNU sincos/sincosf/sincosl, so the target build does not expose them (#6878).
#if __has_builtin(__builtin_sincos) || __has_builtin(__builtin_sincosf) || __has_builtin(__builtin_sincosl)
_Static_assert(0, "no libm sincos on Windows x64");
#endif
#endif
