// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Generic selections in constant expressions (#6052). A selection has the type, value and kind of the association its
// controlling expression's type picks (C17 6.5.1.1p4), so it is a constant when that one is, whatever the others and
// the controlling expression hold. Static assertions, enumerators, array sizes, bit-field widths, case labels,
// alignments, designators and static initializers, at file scope and in functions; generic_const_main.c prints them.
// `sizeof(int[_Generic(...)])` and `_Alignas(_Generic(...))` used to compile to wrong values, not to be refused.

int gc_x = 3;
long gc_y = 4;
int gc_arr[5] = { 1, 2, 3, 4, 5 };
const char* gc_p = "p";
int gc_fn(int a)
{
    return a + 1;
}
struct GcO
{
    int a;
    int b[4];
};
struct GcO gc_o = { 6, { 7, 8, 9, 10 } };

_Static_assert(_Generic(gc_x, int: 1, default: 0), "the association with the type");
_Static_assert(_Generic(gc_x, long: 0, default: 1), "default");
_Static_assert(_Generic(gc_x, default: gc_y, int: 1), "an association that is not picked");
_Static_assert(_Generic(1.0f, float: 1, double: 0, default: 0), "a floating controlling expression");
_Static_assert(_Generic(gc_x, int: 1 + 2, default: 0) * 3 == 9, "read as in parentheses");
_Static_assert(((_Generic(gc_x, int: ((1 + 2)), default: 0)) + 1) * 2 == 8, "in parentheses");
_Static_assert(-_Generic(gc_x, int: 1 + 2, default: 0) == -3, "under a unary operator");
_Static_assert((0 ? 9 : _Generic(gc_x, int: 0 ? 4 : 5, default: 0)) == 5, "conditionals in each other");
_Static_assert(_Generic(gc_x, int: 0u, default: 0) - 1 > 0, "the result expression's type");
_Static_assert(_Generic(gc_x, int: -1L, default: 0) < 0u, "the result expression's type");
_Static_assert((unsigned char)_Generic(gc_x, int: 257, default: 0) == 1, "under a cast");
_Static_assert((int)_Generic(gc_x, int: 3.9, default: 0) == 3, "a floating result under a cast");
_Static_assert(_Generic(gc_x, int: _Generic(gc_y, long: 5, default: 1) + 1, default: 0) * 2 == 12, "nested");
_Static_assert(_Generic(_Generic(gc_x, int: 1L, default: 0), long: 5, default: 1) == 5, "as the controlling expression");
_Static_assert(_Generic(gc_p, char*: 0, const char*: 1), "qualified");
_Static_assert(_Generic(gc_fn, int (*)(int): 1, default: 0), "a function");
_Static_assert(_Generic(gc_arr, int*: 1, default: 0), "an array");
_Static_assert(_Generic(gc_x, int[_Generic(gc_y, long: 1, default: 2)]: 0, int: 1), "in an association's type");
_Static_assert(__builtin_offsetof(struct GcO, b[_Generic(gc_x, int: 2, default: 1)]) == 12, "in offsetof");

// Function types that only the qualifiers of a parameter or of the result tell apart (#6008).
int gc_take_const(const int*);
int gc_take(int*);
const int* gc_give_const(void);
int* gc_give(void);
_Static_assert(_Generic(gc_take_const, int (*)(int*): 0, int (*)(const int*): 1, default: 0), "a parameter's qualifier");
_Static_assert(_Generic(&gc_take, int (*)(const int*): 0, int (*)(int*): 1, default: 0), "a parameter without one");
_Static_assert(_Generic(gc_give_const, int* (*)(void): 0, const int* (*)(void): 1), "a result's qualifier");
enum { GC_GIVE = _Generic(gc_give, const int* (*)(void): 3, int* (*)(void): 4) };
int gc_qualified[_Generic(gc_take_const, int (*)(int*): 2, int (*)(const int*): 5)] = { GC_GIVE, sizeof gc_qualified };

enum
{
    GC_A = _Generic(gc_x, int: 7, default: 0),
    GC_B,
    GC_C = GC_B << _Generic(GC_A, int: 1 ? 2 : 3, default: 0),
};
int gc_enum[] = { GC_A, GC_B, GC_C };

struct GcS
{
    const char* a[_Generic(gc_x, const int*: 1, default: 3)];
    const char b;
    unsigned c : _Generic(gc_x, int: 5, default: 1);
    int : _Generic(gc_x, int: 0, default: 1);
    int d;
};
typedef short GcT[_Generic(gc_x, int: 5, default: 1)][_Generic(gc_y, int: 5, default: 3)];
const char* const gc_q[_Generic(gc_x, int: 2, default: 1)] = { "q" };
int gc_size[] = {
    sizeof(struct GcS),
    sizeof(GcT),
    sizeof gc_q,
    sizeof(int[_Generic(gc_x, int: 7, default: 1)]),
    _Generic(gc_q[0], const char*: 1, default: 0),
};
_Alignas(_Generic(gc_x, int: 64, default: 1)) char gc_aligned;
struct GcAligned
{
    char a;
    char b __attribute__((aligned(_Generic(gc_x, int: 32, default: 1))));
};
int gc_aligned_size = sizeof(struct GcAligned);

int gc_int[] = {
    [_Generic(gc_x, int: 2, default: 1)] = _Generic(gc_x, int: 7, default: 1),
    2 + _Generic(gc_x, int: 7, default: gc_x) * 3,
    1 ? _Generic(gc_x, int: 4, default: 0) : _Generic(gc_x, int: gc_y, default: 1),
    _Generic(gc_x, float: 1.5, int: 7) + 1.5,
};
long gc_long = -_Generic(gc_x, int: 7u, default: 1);
double gc_double[] = {
    _Generic(gc_x, int: 7, default: 1),
    _Generic(gc_x, int: 7.5, default: 1) + 1,
    _Generic(gc_x, int: 5, default: 1) / 2,
    _Generic(gc_x, int: 5.0, default: 1) / 2,
    _Generic(gc_x, int: _Generic(gc_y, long: 5.5, default: 1), default: 0) * 2,
};
float gc_float = _Generic(gc_x, int: 2.5f, default: 0);
int* gc_ptr[] = {
    _Generic(gc_x, int: &gc_x, default: 0),
    _Generic(gc_x, int: gc_arr, default: 0) + 2,
    &_Generic(gc_x, int: gc_arr, default: 0)[_Generic(gc_x, int: 3, default: 0)],
    &_Generic(gc_x, int: gc_o, default: gc_o).b[1],
};
// Sixteen selections in each other's result expressions, the evaluators' limit; the values suite refuses seventeen.
#define GC_IN(x) _Generic(gc_x, int: x, default: 0)
#define GC_IN4(x) GC_IN(GC_IN(GC_IN(GC_IN(x))))
#define GC_IN16(x) GC_IN4(GC_IN4(GC_IN4(GC_IN4(x))))
_Static_assert(GC_IN16(7) == 7, "sixteen deep");
enum { GC_DEEP = GC_IN16(GC_A) + 1 };
int gc_deep_size[GC_IN16(3)] = { GC_DEEP, sizeof(int[GC_IN16(5)]), GC_IN16(6) };
int* gc_deep_ptr = GC_IN16(&gc_arr[3]) + 1;
int (*gc_call)(int) = _Generic(gc_y, long: gc_fn, default: 0);
const char* gc_str = _Generic(gc_x, int: "int", default: "other");

int gc_case(int v, long w)
{
    int r = 0;
    switch (v)
    {
        case _Generic(w, long: 1 ? 3 : 4, default: 1): r = 11; break;
        case _Generic(gc_fn, int (*)(int): 20, default: 1) ... _Generic(w, long: 22, default: 1): r = 12; break;
        default: r = 13; break;
    }
    return r;
}

// The controlling expressions name locals, one of which hides a file-scope object of another type.
int gc_local(long w, int* out)
{
    int n = 0;
    char gc_y = 1;
    _Static_assert(_Generic(w, long: 1, default: 0), "a parameter");
    enum { E = _Generic(gc_y, char: 6, long: 2, default: 0) };
    int a[_Generic(w, long: 6, default: 1)];
    static int s[_Generic(w, long: 7, default: 1)] = { [_Generic(gc_y, char: 6, default: 0)] = 9 };
    static short t[2 + _Generic(gc_fn, int (*)(int): 3, default: 1)][_Generic(w, long: 2, default: 1)];
    static double d = _Generic(gc_x, int: 6.5, default: 0);
    static int* p = _Generic(gc_x, int: &gc_arr[4], default: 0);
    int l[] = { [_Generic(w, long: 2, default: 1)] = 5 };
    struct { int f : _Generic(w, long: 6, default: 1); } b;
    a[5] = 1;
    b.f = 31;
    out[n++] = E;
    out[n++] = sizeof a;
    out[n++] = sizeof s;
    out[n++] = s[6];
    out[n++] = sizeof t;
    out[n++] = d * 2;
    out[n++] = *p;
    out[n++] = sizeof l;
    out[n++] = l[2] + a[5];
    out[n++] = b.f;
    out[n++] = sizeof(int[_Generic(w, long: 6, default: 1)]);
    out[n++] = t[0][0] + gc_y;
    return n;
}
