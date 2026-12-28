// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Calls the functions of ../atomic_exact.c, whose results wf_gates has (wf_opt_atomic): clang doesn't give them.
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#include "../atomic_objects.h"

struct Fields
{
    int a : 5;
    unsigned b : 3;
    unsigned long c : 40;
};
static char text[256];
static struct Link links[256];
static int* rows[256];

// Each function starts at element 150 of 256 and gives the element that it leaves its pointer at.
#define STEPS(T, n, base)                                                                                                        \
    static void steps_##n(void)                                                                                                  \
    {                                                                                                                            \
        T update_int_##n(_Atomic T*, int), update_back_##n(_Atomic T*, long), update_unsigned_##n(struct Outer_##n*, unsigned);  \
        T update_narrow_##n(struct Outer_##n*, signed char, unsigned short), update_wide_##n(_Atomic T*, Wide), update_constant_##n(_Atomic T*); \
        T update_field_##n(_Atomic T*, struct Fields*), large_load_and_step_##n(_Atomic T*, _Atomic int*, _Atomic Wide*, _Atomic _Bool*); \
        const T start = (T)(base + 150);                                                                                         \
        struct Outer_##n s = { .in.m = start, .list[1] = start, .after = 7 };                                                    \
        _Atomic T p = start;                                                                                                     \
        struct Fields f = { -9, 6, 20 };                                                                                         \
        _Atomic int i = -4;                                                                                                      \
        _Atomic Wide w = 30;                                                                                                     \
        _Atomic _Bool b = 1;                                                                                                     \
        printf("%s %ld", #n, (long)(__typeof__(&base[0]))update_int_##n(&p, -7) - (long)&base[0]);                               \
        printf(" %ld", ((long)update_back_##n(&p, -20) - (long)&base[0]) / (long)sizeof(base[0]));                               \
        printf(" %ld", ((long)update_unsigned_##n(&s, 11) - (long)&base[0]) / (long)sizeof(base[0]));                            \
        printf(" %ld", ((long)update_narrow_##n(&s, -100, 40) - (long)&base[0]) / (long)sizeof(base[0]));                        \
        printf(" %ld", ((long)update_wide_##n(&p, -13) - (long)&base[0]) / (long)sizeof(base[0]));                               \
        printf(" %ld", ((long)update_field_##n(&p, &f) - (long)&base[0]) / (long)sizeof(base[0]));                               \
        printf(" %ld", ((long)update_constant_##n(&p) - (long)&base[0]) / (long)sizeof(base[0]));                                \
        printf(" %ld", ((long)large_load_and_step_##n(&p, &i, &w, &b) - (long)&base[0]) / (long)sizeof(base[0]));                \
        printf(" %d %d\n", (T)p == (T)s.list[1], s.after);                                                                       \
    }
STEPS(Text, text, text)
STEPS(Next, next, links)
STEPS(Any, any, text)
STEPS(Deep, deep, rows)

typedef struct Empty
{
} Empty;
typedef int Row[5];
Empty* update_empty(_Atomic(Empty*)*, long);
Row* update_row(_Atomic(Row*)*, long);
CFloat update_cfloat(_Atomic CFloat*, CFloat);
CDouble large_loop_cdouble(_Atomic CDouble*, CDouble);
CExtended large_loop_cextended(_Atomic CExtended*, float);
Wide large_loop_wide(_Atomic Wide*, double);
UWide large_loop_uwide(_Atomic UWide*, Extended);
Extended large_loop_padding(_Atomic Extended*, int);
Bytes3 store_chain(Bytes3*, const Bytes3*, _Atomic Bytes3*);
long large_load_braces(int);
void race_steps(struct Outer_text*, _Atomic CFloat*, _Atomic CDouble*, int);

enum
{
    THREADS = 4,
    TURNS = 20000,
};
static pthread_barrier_t barrier;
static char race_chars[3 * THREADS * TURNS + 1]; // the pointers move from one end to the other, and by a third back
static struct Outer_text race_text = { .in.m = race_chars, .list[2] = race_chars + 3 * THREADS * TURNS };
static _Atomic CFloat race_float;
static _Atomic CDouble race_double;

static void* thread(void* arg)
{
    pthread_barrier_wait(&barrier);
    race_steps(&race_text, &race_float, &race_double, TURNS);
    return arg;
}

int main(void)
{
    steps_text();
    steps_next();
    steps_any();
    steps_deep();

    static Empty nothing;
    static Row cells[9];
    _Atomic(Empty*) empty = &nothing;
    _Atomic(Row*) row = cells + 4;
    printf("%d %d", update_empty(&empty, 5) == &nothing, (int)(update_row(&row, 3) - cells));
    _Atomic CFloat f = 1.5f;
    _Atomic CDouble d = 1;
    _Atomic CExtended e = 4;
    CFloat add;
    __real__ add = 2, __imag__ add = -3;
    const CFloat f1 = update_cfloat(&f, add);
    const CDouble d1 = large_loop_cdouble(&d, add);
    const CExtended e1 = large_loop_cextended(&e, 0.5f);
    printf(" %g%+gi %g%+gi %Lg%+Lgi", __real__ f1, __imag__ f1, __real__ d1, __imag__ d1, __real__ e1, __imag__ e1);
    _Atomic Wide w = -7;
    _Atomic UWide u = 10;
    const Wide w1 = large_loop_wide(&w, 2.75);
    const UWide u1 = large_loop_uwide(&u, 2.55L);
    printf(" %ld %ld", (long)w1, (long)u1);
    _Atomic Extended x;
    memset((void*)&x, 0xff, sizeof(x));
    const Extended two = 2;
    memcpy((void*)&x, &two, 10);
    const Extended x1 = large_loop_padding(&x, 4);
    const unsigned char* const padding = (const unsigned char*)&x + 10;
    printf(" %Lg %d %ld\n", x1, padding[0] | padding[5], large_load_braces(8));

    // The last three bytes of a page before a closed one.
    const long size = sysconf(_SC_PAGESIZE);
    unsigned char* const pages = mmap(0, 2 * size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    mprotect(pages + size, size, PROT_NONE);
    Bytes3* const last = (Bytes3*)(pages + size - 3);
    const Bytes3 from = { { 7, 8, 9 } };
    _Atomic Bytes3 object;
    const Bytes3 back = store_chain(last, &from, &object);
    const Bytes3 now = object;
    printf("%d %d %d\n", last->at[2], back.at[1], now.at[0]);

    pthread_t threads[THREADS];
    pthread_barrier_init(&barrier, 0, THREADS);
    for (int i = 0; i < THREADS; i++)
    {
        pthread_create(&threads[i], 0, thread, 0);
    }
    for (int i = 0; i < THREADS; i++)
    {
        pthread_join(threads[i], 0);
    }
    const CFloat f2 = race_float;
    const CDouble d2 = race_double;
    printf("%ld %ld %g %g\n", (long)(race_text.in.m - race_chars), (long)(race_text.list[2] - race_chars), __real__ f2, __real__ d2);
    return 0;
}
