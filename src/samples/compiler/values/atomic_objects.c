// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// `_Atomic` pointers, structs, unions, complex numbers, vectors, __int128 and long double (#5754). An access to one is one
// instruction with memory, or a call to libatomic where no instruction takes so many bytes, whatever expression leads to the
// object. The harness compares values with clang's, puts operands at the ends of pages, and has four threads that write one
// object. Values don't show a load and a store in place of an exchange, so wf_gates reads the instructions, too
// (wf_opt_atomic), by the start of a function's name:
//   store_*          an `xchg` with memory
//   update_*         an instruction with a `lock`
//   plain_*          neither, and no call: a load of up to 8 bytes, or an initializer
//   large_load_*     __atomic_load alone, large_store_* __atomic_store alone, and large_both_* these two
//   large_fetch_*    __atomic_fetch_add_16 or one of the others like it alone
//   large_loop_*     __atomic_load and __atomic_compare_exchange
// buster-opt takes -O0's code for everything here but the pointers.
#include "atomic_objects.h"

#define UNUSED (void)s, (void)p, (void)x, (void)one
#define DEFINE_OBJECT(T, n) _Atomic T object_##n;
ALL(DEFINE_OBJECT)

#define DEFINE_POINTER(T, n, path, e)                                         \
    T store_set_##n##_##path ARGUMENTS(T, n) { UNUSED; return (e) = x; }      \
    void store_drop_##n##_##path ARGUMENTS(T, n) { UNUSED; (e) = x; }         \
    T plain_get_##n##_##path ARGUMENTS(T, n) { UNUSED; return (e); }          \
    T update_post_##n##_##path ARGUMENTS(T, n) { UNUSED; return (e)++; }      \
    T update_before_##n##_##path ARGUMENTS(T, n) { UNUSED; return --(e); }    \
    void update_drop_##n##_##path ARGUMENTS(T, n) { UNUSED; (e)--, ++(e); }
#define DEFINE_POINTERS(T, n) PATHS(DEFINE_POINTER, T, n)
POINTERS(DEFINE_POINTERS)

#define DEFINE_SMALL(T, n, path, e)                                      \
    T store_set_##n##_##path ARGUMENTS(T, n) { UNUSED; return (e) = x; } \
    T plain_get_##n##_##path ARGUMENTS(T, n) { UNUSED; return (e); }
#define DEFINE_SMALLS(T, n) PATHS(DEFINE_SMALL, T, n)
SMALL(DEFINE_SMALLS)

#define DEFINE_LARGE(T, n, path, e)                                            \
    T large_store_set_##n##_##path ARGUMENTS(T, n) { UNUSED; return (e) = x; } \
    T large_load_get_##n##_##path ARGUMENTS(T, n) { UNUSED; return (e); }
#define DEFINE_LARGES(T, n) PATHS(DEFINE_LARGE, T, n)
LARGE(DEFINE_LARGES)

#define DEFINE_INTEGER(T, n, path, e)                                                 \
    T large_fetch_add_##n##_##path ARGUMENTS(T, n) { UNUSED; return (e) += x; }       \
    T large_fetch_and_##n##_##path ARGUMENTS(T, n) { UNUSED; return (e) &= x; }       \
    T large_fetch_int_##n##_##path ARGUMENTS(T, n) { UNUSED; return (e) -= -5 * one; } \
    T large_fetch_post_##n##_##path ARGUMENTS(T, n) { UNUSED; return (e)++; }         \
    T large_loop_mul_##n##_##path ARGUMENTS(T, n) { UNUSED; return (e) *= _Generic(x, Wide: 3 - 5 * one, default: x); } \
    T large_loop_shift_##n##_##path ARGUMENTS(T, n) { UNUSED; return (e) >>= 60 + one; }
#define DEFINE_INTEGERS(T, n) PATHS(DEFINE_INTEGER, T, n)
INTEGERS(DEFINE_INTEGERS)

#define DEFINE_FLOATING(path, e)                                                                     \
    Extended large_loop_add_##path ARGUMENTS(Extended, extended) { UNUSED; return (e) += x; }        \
    Extended large_loop_div_##path ARGUMENTS(Extended, extended) { UNUSED; return (e) /= one + 1; }  \
    Extended large_loop_post_##path ARGUMENTS(Extended, extended) { UNUSED; return (e)--; }
#define DEFINE_FLOATINGS(T, n, path, e) DEFINE_FLOATING(path, e)
PATHS(DEFINE_FLOATINGS, Extended, extended)

// An initializer is no atomic access (C17 7.17.2.1), a value in an expression is a load, and so is each reading of an object that
// nobody uses.
#define DEFINE_POINTER_USES(T, n)                                                                       \
    T plain_start_##n(T x) { _Atomic T y = x; return y; }                                               \
    int plain_test_##n(_Atomic T* p) { int r = !*p; if (*p) { r += 2; } while (*p) { r += 4; break; } return r + (*p && object_##n) + (*p == object_##n) * 8; } \
    T plain_choose_##n(_Atomic T* p, int one, T x) { T y = one ? *p : x; return one ? y : (object_##n, *p); }
POINTERS(DEFINE_POINTER_USES)
#define DEFINE_SMALL_USES(T, n)                                                                              \
    T plain_start_##n(const T* q) { _Atomic T y = *q; return y; }                                            \
    void plain_out_##n(T* q) { *q = object_##n; }                                                            \
    void store_from_##n(const T* q) { object_##n = *q; }                                                     \
    T store_chain_##n(T* q, const T* r) { return *q = object_##n = *r; }                                     \
    T plain_choose_##n(_Atomic T* p, int one, T x) { T y = one ? *p : x; T list[2] = { *p, x }; return one ? y : list[0]; }
SMALL(DEFINE_SMALL_USES)
#define DEFINE_LARGE_USES(T, n)                                                                                 \
    T large_load_start_##n(const T* q) { _Atomic T y = *q; return y; }                                          \
    void large_load_out_##n(T* q) { *q = object_##n; }                                                          \
    void large_store_from_##n(const T* q) { object_##n = *q; }                                                  \
    T large_store_chain_##n(T* q, const T* r) { return *q = object_##n = *r; }                                  \
    void large_both_copy_##n(_Atomic T* p) { object_##n = *p; }                                                 \
    T large_load_choose_##n(_Atomic T* p, int one, T x) { T y = one ? *p : x; T list[2] = { *p, x }; return one ? y : list[0]; } \
    void large_load_unused_##n(_Atomic T* p) { *p; (void)object_##n; object_##n, (void)0; }
LARGE(DEFINE_LARGE_USES)

int large_load_wide_test(_Atomic Wide* p, _Atomic Extended* q)
{
    int r = !*p + 2 * !!*q;
    if (*p && *q)
    {
        r += 4;
    }
    for (; *p;)
    {
        r += 8;
        break;
    }
    return r + (*p == 3) * 16 + (*q > 2) * 32 + (int)*p + (int)*q;
}

// Values that wait in registers while a call reads or writes the object.
long large_fetch_deep(_Atomic Wide* p, long a, long b, long c, long d, long e)
{
    return a * (b + (c * (d + (e * (a + (b * (c + (d * (e + (long)(*p += a))))))))));
}
long update_deep(_Atomic Text* p, Text base, long a, long b, long c, long d, long e)
{
    return a * (b + (c * (d + (e * (a + (b * (c + (d * (e + (long)((*p)++ - base))))))))));
}
long take(Text a, Wide b, Extended c, Bytes3 d, Bytes24 e, long f, Text g, Wide h, Longs i, Text j);
long large_load_arguments(_Atomic Text* t, _Atomic Wide* w, _Atomic Extended* x, _Atomic Bytes3* b, _Atomic Bytes24* c, _Atomic Longs* l, long f)
{
    return take(*t, *w, *x, *b, *c, f, *t, *w, *l, *t) + f;
}

// Floating-point numbers, vectors and what is in memory wait over the calls, too, whose callee may change every xmm register.
double waiting_double(double a, double b, double c, _Atomic Extended* p, _Atomic Wide* w)
{
    return (a + 1) * ((b + 2) * ((c + 3) + ((a * b) - ((double)*p * ((b - c) + (double)(*w -= 3))))));
}
float waiting_float(float a, float b, _Atomic Wide* p, _Atomic CDouble* q)
{
    return (a / b) + (float)(*p)++ * (b - a) + (a - b) * (float)__real__(*q *= 2);
}
Lanes waiting_lanes(Lanes a, Lanes b, _Atomic Wide* p, _Atomic Lanes* q)
{
    return (a + b) * ((a - b) + (int)*p) - ((a * b) ^ ({ Lanes read = *q; read; }));
}
Extended waiting_extended(Extended a, Extended b, _Atomic Extended* p)
{
    return (a + b) * ((a - b) - (*p *= 2));
}
CDouble waiting_complex(CDouble a, CDouble b, _Atomic CDouble* p)
{
    return (a + b) * ((a - b) + *p);
}
double waiting_small(double a, double b, _Atomic Bytes3* p, Bytes3 q)
{
    return (a + b) * ((a - b) + (*p = q).at[1]);
}
double take_floats(double a, double b, float c, long d, Extended e, double f);
double waiting_arguments(double a, double b, _Atomic Extended* p, _Atomic Wide* w, _Atomic CDouble* z)
{
    return a * b + take_floats(a + b, (double)*p, (float)(a - b), (long)(*w += 1), (a * 2) * *p, __imag__(CDouble)*z + a);
}
double waiting_arms(double a, double b, _Atomic Extended* p, int one)
{
    return a * b + (one ? (double)*p + a : (double)(*p = b)) * (a - b);
}
double waiting_elements(double a, long i, double* q, _Atomic Wide* p)
{
    return q[i + 1] * (a + q[i]) + q[(i + (long)*p) & 3] * (a - q[i]);
}

// Objects of every storage duration, and qualified ones.
_Atomic Extended file_extended = 2.5L;
_Atomic Wide file_wide = -5;
_Atomic Text file_text = (Text)&file_wide + 3;
static _Thread_local _Atomic Extended thread_extended = 1.25L;
static _Thread_local _Atomic Text thread_text;
_Thread_local _Atomic Bytes12 thread_bytes;
double durations(Text t, Bytes12 b, int n)
{
    static _Atomic Wide held = 40;
    static _Atomic Bytes3 zero;
    volatile _Atomic Wide watched = n;
    const _Atomic Extended fixed = n + 0.5L;
    register _Atomic Pair pair = (Pair){ n, 9 };
    thread_text = t;
    thread_text++;
    --thread_text;
    thread_bytes = b;
    held += n;
    watched--;
    file_text++;
    file_wide ^= n;
    thread_extended += file_extended;
    const Bytes3 z = zero;
    const Pair q = pair;
    const Bytes12 c = thread_bytes;
    return (double)held + (double)watched * 10 + (double)fixed * 100 + q.a + q.b + z.at[2] + c.at[11] + (double)thread_extended * 1000 + thread_text[1] + (double)file_wide + (file_text - (Text)&file_wide);
}

// Through the pointer: members, elements, the function.
long update_list(_Atomic Next* head, struct Link* add)
{
    add->next = *head;
    *head = add;
    (*head)->value += 5;
    long sum = 0;
    for (struct Link* l = *head; l; l = l->next)
    {
        sum = sum * 10 + l->value;
    }
    (*head)++;
    return sum + (*head)[-1].value;
}
int plain_call(int (*_Atomic* f)(int), _Atomic(int (*)(int)) g, int x)
{
    return (*f)(x) + (**f)(x + 1) * 10 + g(x) * 100;
}
int store_call(int (*_Atomic* f)(int), int (*g)(int))
{
    *f = g;
    return *f == g;
}
int update_deep_pointer(int* _Atomic* _Atomic* q, int* x)
{
    **q = x;
    ++**q;
    (*q)++;
    return *(*q)[-1];
}

// To an enum whose body comes later, to a pointer behind more levels than a type word counts, and to another atomic pointer.
enum Late;
enum Late* _Atomic late;
enum Late** _Atomic lates[2];
enum Late* late_get(void)
{
    return late;
}
enum Late
{
    SOON = 3,
    LATER = 9,
};
typedef int******** Eight;
_Atomic(Eight) eight;
_Atomic(Eight*) nine;
_Atomic(Eight* _Atomic*) ten;
int stand_ins(int* x)
{
    enum Late list[2] = { SOON, LATER };
    enum Late* place = list;
    int *a = x, **b = &a, ***c = &b, ****d = &c, *****e = &d, ******f = &e, *******g = &f;
    Eight levels[2] = { &g, 0 };
    late = list;
    late++;
    lates[1] = &place;
    eight = levels[0];
    nine = levels;
    ten = &nine;
    ++nine;
    --*ten;
    return *late + *late_get() * 10 + **lates[1] * 100 + (int)sizeof(*late) * 1000 + ********eight * 10000 + *********nine * 100000 + **********ten * 1000000 +
           _Generic(*late, unsigned: 1, default: 0) + 2 * _Generic(*nine, Eight: 1, default: 0) + 4 * _Generic(**ten, Eight: 1, default: 0);
}

// In lists, and through __typeof__, _Generic and compound literals.
struct Mixed
{
    char id;
    _Atomic Bytes3 b;
    _Atomic Text t;
    _Atomic Wide w;
    _Atomic Pair p[2];
    char end;
};
_Static_assert(sizeof(struct Mixed) == 64, "clang's layout");
long large_load_lists(int x, Bytes3 b, Text t, Pair q, char* out)
{
    struct Mixed m = { 1, b, t, x, { q, q }, 7 };
    struct Mixed n = { .p[1] = m.p[0], .w = m.w, .b = m.b, .t = m.t, .end = 8 };
    struct Mixed copy = n;
    Bytes3 list[2] = { copy.b, m.b };
    _Atomic Text texts[3] = { t, copy.t, [2] = m.t };
    Pair p = copy.p[1];
    __typeof__(m.b) again = list[1];
    __auto_type value = again;
    Bytes3 c = value;
    out[0] = *texts[2];
    return list[0].at[0] + list[1].at[2] * 10 + p.b * 100 + c.at[1] * 1000 + copy.end * 10000 + (long)copy.w * 100000 + (texts[0] == texts[1]) + _Generic(m.t, char*: 2, default: 0) + _Generic(&m.t, char**: 0, default: 4);
}

// Four threads.
void race_updates(_Atomic Text* p, struct Outer_next* s, _Atomic Wide* w, _Atomic Extended* x, int n)
{
    for (int i = 0; i < n; i++)
    {
        (*p)++;
        --s->list[1];
        s->in.m++;
        if (i % 8 == 0)
        {
            *w += 3;
            (*w)--;
            ++*x;
        }
    }
}
#define DEFINE_RACE(T, n) int race_##n(int id, int count) { int torn = 0; for (int i = 0; i < count; i++) { T x; for (unsigned k = 0; k < sizeof(x.at); k++) { x.at[k] = (unsigned char)(id * 64 + i % 64); } object_##n = x; T y = object_##n; for (unsigned k = 1; k < sizeof(y.at); k++) { torn += y.at[k] != y.at[0]; } } return torn; }
DEFINE_RACE(Bytes3, bytes3) DEFINE_RACE(Bytes7, bytes7) DEFINE_RACE(Bytes12, bytes12) DEFINE_RACE(Bytes16, bytes16) DEFINE_RACE(Bytes40, bytes40)
