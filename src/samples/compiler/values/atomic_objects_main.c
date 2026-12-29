// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Calls each function of atomic_objects.c and prints a line for each: what it returned, and the bytes that it left in every object
// that it could reach, padding included, since a compare-exchange compares that, too. The functions *_from_*, *_out_* and
// *_start_* get plain objects at both ends of a page between two closed ones, so that a copy with the atomic object's size
// faults. *_chain_* gets one with room behind it: in `*q = object = *r` clang 23 writes the atomic object's bytes to `*q`. At the
// end four threads write the same objects.
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#include "atomic_objects.h"

static unsigned hash;

static void note(const void* p, unsigned long n)
{
    for (unsigned long i = 0; i < n; i++)
    {
        hash = (hash ^ ((const unsigned char*)p)[i]) * 16777619u;
    }
}

static void line(const char* name)
{
    printf("%s %08x\n", name, hash);
    hash = 2166136261u;
}

// The value K of a type, and what of a value counts: a long double has 10 bytes.
#define FILL(T, n) static T make_##n(int k) { T x; for (unsigned i = 0; i < sizeof(x); i++) { ((unsigned char*)&x)[i] = (unsigned char)(k * 37 + i * 11); } return x; }
#define NUMBER(T, n) static T make_##n(int k) { return (T)(k * 3 + 1) / 2; }
#define PLAIN_NOTE(T, n) static void note_##n(T x) { note(&x, sizeof(x)); }
static char text[64];
static struct Link links[16];
static int ints[16];
static int* rows[16];
static Text make_text(int k) { return text + (k + 8); }
static Next make_next(int k) { return links + (k + 8); }
static Any make_any(int k) { return text + (k + 8); }
static Deep make_deep(int k) { return rows + (k + 8); }
static void note_text(Text x) { const long i = x - text; note(&i, sizeof(i)); }
static void note_next(Next x) { const long i = x - links; note(&i, sizeof(i)); }
static void note_any(Any x) { const long i = (Text)x - text; note(&i, sizeof(i)); }
static void note_deep(Deep x) { const long i = x - rows; note(&i, sizeof(i)); }
SMALL(PLAIN_NOTE) INTEGERS(PLAIN_NOTE)
FILL(Bytes1, bytes1) FILL(Bytes2, bytes2) FILL(Bytes3, bytes3) FILL(Bytes5, bytes5) FILL(Bytes7, bytes7) FILL(Bytes8, bytes8) FILL(Pair, pair) FILL(Either, either) NUMBER(CFloat, cfloat)
FILL(UWide, uwide) NUMBER(Extended, extended) NUMBER(CDouble, cdouble) NUMBER(CExtended, cextended)
FILL(Bytes9, bytes9) FILL(Bytes12, bytes12) FILL(Bytes15, bytes15) FILL(Bytes16, bytes16) FILL(Bytes17, bytes17) FILL(Bytes24, bytes24) FILL(Bytes40, bytes40) FILL(Longs, longs) FILL(Lanes, lanes)
static Wide make_wide(int k) { return (Wide)make_uwide(k) >> 3; } // three times it still fits
PLAIN_NOTE(CDouble, cdouble) PLAIN_NOTE(Bytes9, bytes9) PLAIN_NOTE(Bytes12, bytes12) PLAIN_NOTE(Bytes15, bytes15) PLAIN_NOTE(Bytes16, bytes16) PLAIN_NOTE(Bytes17, bytes17) PLAIN_NOTE(Bytes24, bytes24) PLAIN_NOTE(Bytes40, bytes40) PLAIN_NOTE(Longs, longs) PLAIN_NOTE(Lanes, lanes)
static void note_extended(Extended x) { note(&x, 10); }
static void note_cextended(CExtended x) { note(&x, 10); note((char*)&x + 16, 10); }

// The 6 bytes behind each long double are 0, as every atomic store leaves them: clang's `x += 1` compares them with 0 and never
// ends where they aren't.
static void clear_padding(void* p, unsigned long n)
{
    for (unsigned long i = 10; i < n; i += 16)
    {
        memset((char*)p + i, 0, 6);
    }
}

// Puts the objects of a type back to known values, by bytes, and notes them. A pointer's bytes change from run to run.
#define PLACES(T, n)                                                                       \
    static struct Outer_##n outer_##n;                                                     \
    static _Atomic T other_##n;                                                            \
    static void put_##n(_Atomic T* p, int k) { T x = make_##n(k); if (_Generic(x, Extended: 1, CExtended: 1, default: 0)) { clear_padding(&x, sizeof(x)); } memset((void*)p, 0, sizeof(*p)); memcpy((void*)p, &x, sizeof(x)); } \
    static void reset_##n(void)                                                            \
    {                                                                                      \
        memset((void*)&outer_##n, 0x5a, sizeof(outer_##n));                                \
        put_##n(&object_##n, 1); put_##n(&other_##n, 2); put_##n(&outer_##n.in.m, 3); put_##n(&outer_##n.hidden, 4); \
        put_##n(&outer_##n.list[0], 5); put_##n(&outer_##n.list[1], 6); put_##n(&outer_##n.list[2], 7); \
    }
ALL(PLACES)
#define SEE_BYTES(T, n) static void see_##n(void) { note((void*)&object_##n, sizeof(object_##n)); note((void*)&other_##n, sizeof(other_##n)); note((void*)&outer_##n, sizeof(outer_##n)); }
#define SEE_POINTER(T, n)                                                                  \
    static void see_##n(void)                                                              \
    {                                                                                      \
        _Atomic T* const all[] = { &object_##n, &other_##n, &outer_##n.in.m, &outer_##n.hidden, outer_##n.list, outer_##n.list + 1, outer_##n.list + 2 }; \
        for (int i = 0; i < 7; i++) { T x; memcpy(&x, (void*)all[i], sizeof(x)); note_##n(x); } \
        note(&outer_##n.before, 1); note(&outer_##n.between, 1); note(&outer_##n.after, 1); \
    }
POINTERS(SEE_POINTER) SMALL(SEE_BYTES) LARGE(SEE_BYTES)

#define RUN(T, n, f)                                              \
    {                                                             \
        T f ARGUMENTS(T, n);                                      \
        for (int one = 0; one < 2; one++)                         \
        {                                                         \
            reset_##n();                                          \
            note_##n(f(&outer_##n, &other_##n, make_##n(8 - one * 9), one)); \
            see_##n();                                            \
        }                                                         \
        line(#f);                                                 \
    }
#define RUN_VOID(T, n, f)                                         \
    {                                                             \
        void f ARGUMENTS(T, n);                                   \
        for (int one = 0; one < 2; one++)                         \
        {                                                         \
            reset_##n();                                          \
            f(&outer_##n, &other_##n, make_##n(8 - one * 9), one); \
            see_##n();                                            \
        }                                                         \
        line(#f);                                                 \
    }
#define POINTER(T, n, path, e) RUN(T, n, store_set_##n##_##path) RUN_VOID(T, n, store_drop_##n##_##path) RUN(T, n, plain_get_##n##_##path) RUN(T, n, update_post_##n##_##path) RUN(T, n, update_before_##n##_##path) RUN_VOID(T, n, update_drop_##n##_##path)
#define SMALL_ONE(T, n, path, e) RUN(T, n, store_set_##n##_##path) RUN(T, n, plain_get_##n##_##path)
#define LARGE_ONE(T, n, path, e) RUN(T, n, large_store_set_##n##_##path) RUN(T, n, large_load_get_##n##_##path)
#define INTEGER(T, n, path, e) RUN(T, n, large_fetch_add_##n##_##path) RUN(T, n, large_fetch_and_##n##_##path) RUN(T, n, large_fetch_int_##n##_##path) RUN(T, n, large_fetch_post_##n##_##path) RUN(T, n, large_loop_mul_##n##_##path) RUN(T, n, large_loop_shift_##n##_##path)
#define FLOATING(T, n, path, e) RUN(T, n, large_loop_add_##path) RUN(T, n, large_loop_div_##path) RUN(T, n, large_loop_post_##path)
#define RUN_POINTERS(T, n) static void run_##n(void) { PATHS(POINTER, T, n) }
#define RUN_SMALLS(T, n) static void run_##n(void) { PATHS(SMALL_ONE, T, n) }
#define RUN_LARGES(T, n) static void run_##n(void) { PATHS(LARGE_ONE, T, n) }
#define RUN_INTEGERS(T, n) static void run_more_##n(void) { PATHS(INTEGER, T, n) }
POINTERS(RUN_POINTERS) SMALL(RUN_SMALLS) LARGE(RUN_LARGES) INTEGERS(RUN_INTEGERS)

// A page with a closed one on both sides. An object at its end is less aligned than its type asks for: the typedef says so.
static unsigned char* page;
static long page_size;
#define USES(T, n, start, out, from, chain, choose)                              \
    static void use_##n(void)                                                    \
    {                                                                            \
        typedef T At __attribute__((aligned(1)));                                \
        T start(const At*), chain(At*, const At*), choose(_Atomic T*, int, T);   \
        void out(At*), from(const At*);                                          \
        for (int end = 0; end < 2; end++)                                        \
        {                                                                        \
            At* const q = (At*)(end ? page + page_size - sizeof(T) : page);      \
            const T x = make_##n(6 + end);                                       \
            reset_##n(); memcpy(q, &x, sizeof(x)); note_##n(start(q)); from(q); see_##n(); \
            reset_##n(); out(q); note_##n(*q); note_##n(choose(&other_##n, end, x)); \
            At roomy[2]; note_##n(chain(roomy, &x)); note_##n(roomy[0]); see_##n(); \
        }                                                                        \
        line("uses of " #n);                                                     \
    }
#define SMALL_USES(T, n) USES(T, n, plain_start_##n, plain_out_##n, store_from_##n, store_chain_##n, plain_choose_##n)
#define LARGE_USES(T, n) USES(T, n, large_load_start_##n, large_load_out_##n, large_store_from_##n, large_store_chain_##n, large_load_choose_##n)
SMALL(SMALL_USES) LARGE(LARGE_USES)
#define LARGE_COPY(T, n) static void copy_##n(void) { void large_both_copy_##n(_Atomic T*), large_load_unused_##n(_Atomic T*); reset_##n(); large_both_copy_##n(&other_##n); large_load_unused_##n(&other_##n); see_##n(); line("copy of " #n); }
LARGE(LARGE_COPY)
#define POINTER_USES(T, n) static void use_##n(void) { T plain_start_##n(T), plain_choose_##n(_Atomic T*, int, T); int plain_test_##n(_Atomic T*); reset_##n(); note_##n(plain_start_##n(make_##n(3))); int r = plain_test_##n(&other_##n) * 100 + plain_test_##n(&object_##n); memset((void*)&other_##n, 0, 8); r = r * 100 + plain_test_##n(&other_##n); note(&r, sizeof(r)); reset_##n(); note_##n(plain_choose_##n(&other_##n, 1, make_##n(4))); note_##n(plain_choose_##n(&other_##n, 0, make_##n(4))); line("uses of " #n); }
POINTERS(POINTER_USES)

long large_fetch_deep(_Atomic Wide*, long, long, long, long, long), update_deep(_Atomic Text*, Text, long, long, long, long, long);
long large_load_arguments(_Atomic Text*, _Atomic Wide*, _Atomic Extended*, _Atomic Bytes3*, _Atomic Bytes24*, _Atomic Longs*, long);
long update_list(_Atomic Next*, struct Link*), large_load_lists(int, Bytes3, Text, Pair, char*);
int large_load_wide_test(_Atomic Wide*, _Atomic Extended*), plain_call(int (*_Atomic*)(int), _Atomic(int (*)(int)), int), store_call(int (*_Atomic*)(int), int (*)(int)), update_deep_pointer(int* _Atomic* _Atomic*, int*);
long take(Text a, Wide b, Extended c, Bytes3 d, Bytes24 e, long f, Text g, Wide h, Longs i, Text j)
{
    return (a - text) + (long)b * 3 + (long)(c * 5) + d.at[0] * 7 + d.at[2] * 11 + e.at[23] * 13 + f * 17 + (g - text) * 19 + (long)h * 23 + i.a * 29 + i.b * 31 + (j - text) * 37;
}
static int twice(int x) { return x * 2; }
static int next(int x) { return x + 1; }

static void others(void)
{
    static _Atomic Wide w = 3;
    static _Atomic Extended x = 2.5L;
    static _Atomic Text t = text + 7;
    static _Atomic Bytes3 b;
    static _Atomic Bytes24 c;
    static _Atomic Longs l;
    b = make_bytes3(2), c = make_bytes24(3), l = (Longs){ 4, -5 };
    // One call in each printf where it changes an object: C leaves the order of the arguments open.
    printf("%d %ld", large_load_wide_test(&w, &x), large_load_arguments(&t, &w, &x, &b, &c, &l, 6));
    printf(" %ld", large_fetch_deep(&w, 2, 3, 4, 5, 6));
    printf(" %ld", (long)w);
    static _Atomic Text at = text + 1;
    printf(" %ld", update_deep(&at, text, 2, 3, 4, 5, 6));
    printf(" %ld", (long)(at - text));
    w = 0, x = 0;
    printf(" %d\n", large_load_wide_test(&w, &x));
    static _Atomic Next head;
    struct Link chain[4] = { { 0, 1 }, { 0, 2 }, { 0, 3 }, { 0, 4 } };
    printf("%ld", update_list(&head, &chain[0]));
    head = 0;
    for (int i = 0; i < 3; i++)
    {
        printf(" %ld", update_list(&head, &chain[i]));
        head = &chain[i];
    }
    int (*_Atomic call)(int) = twice;
    printf(" %d", plain_call(&call, next, 3));
    printf(" %d", store_call(&call, next));
    printf(" %d", call(6));
    int numbers[3] = { 7, 8, 9 };
    int* _Atomic row[2] = { 0, 0 };
    int* _Atomic* _Atomic place = row;
    printf(" %d", update_deep_pointer(&place, numbers));
    printf(" %d", place == row + 1);
    char out[1];
    text[9] = 'z';
    printf(" %ld", large_load_lists(6, make_bytes3(1), text + 9, (Pair){ 1, 2 }, out));
    printf(" %c\n", out[0]);
}

double waiting_double(double, double, double, _Atomic Extended*, _Atomic Wide*), waiting_small(double, double, _Atomic Bytes3*, Bytes3);
double waiting_arguments(double, double, _Atomic Extended*, _Atomic Wide*, _Atomic CDouble*), waiting_arms(double, double, _Atomic Extended*, int);
double waiting_elements(double, long, double*, _Atomic Wide*), durations(Text, Bytes12, int);
int stand_ins(int*);
float waiting_float(float, float, _Atomic Wide*, _Atomic CDouble*);
Lanes waiting_lanes(Lanes, Lanes, _Atomic Wide*, _Atomic Lanes*);
Extended waiting_extended(Extended, Extended, _Atomic Extended*);
CDouble waiting_complex(CDouble, CDouble, _Atomic CDouble*);
double take_floats(double a, double b, float c, long d, Extended e, double f)
{
    return a + 10 * b + 100 * c + 1000 * d + 10000 * (double)e + 100000 * f;
}
extern _Thread_local _Atomic Bytes12 thread_bytes;

static void waiting(void)
{
    static _Atomic Extended x = 7;
    static _Atomic Wide w = 11;
    static _Atomic CDouble z;
    static _Atomic Lanes v;
    static _Atomic Bytes3 b;
    double list[4] = { 1.5, 2.5, 3.5, 4.5 };
    CDouble first, second;
    __real__ first = 2, __imag__ first = 3, __real__ second = -1, __imag__ second = 4;
    z = first, v = (Lanes){ 1, 2, 3, 4 };
    printf("%g", waiting_double(1.25, 2.5, 3.75, &x, &w));
    printf(" %g %g", waiting_float(2, 4, &w, &z), waiting_small(3, 4, &b, make_bytes3(6)));
    const Lanes lanes = waiting_lanes((Lanes){ 1, 2, 3, 4 }, (Lanes){ 5, -6, 7, 9 }, &w, &v);
    const CDouble c = waiting_complex(first, second, &z);
    printf(" %d %d %d %d %Lg %g%+gi", lanes[0], lanes[1], lanes[2], lanes[3], waiting_extended(2, 3, &x), __real__ c, __imag__ c);
    printf(" %g %g", waiting_arguments(2, 3, &x, &w, &z), waiting_arms(2, 3, &x, 1));
    printf(" %g", waiting_arms(2, 3, &x, 0));
    printf(" %Lg", (Extended)x);
    printf(" %g %g", waiting_elements(1, 1, list, &w), durations(text, make_bytes12(2), 5));
    int seven = 7;
    printf(" %g", durations(text, make_bytes12(4), -6));
    printf(" %d %d\n", ((Bytes12)thread_bytes).at[11], stand_ins(&seven));
}

enum
{
    THREADS = 4,
    TURNS = 20000,
};
static pthread_barrier_t barrier;
// The pointers move from one end of these to the other.
static char race_chars[THREADS * TURNS + 1];
static struct Link race_links[THREADS * TURNS + 1];
static _Atomic Text race_text = race_chars;
static struct Outer_next race_next = { .in.m = race_links, .list[1] = race_links + THREADS * TURNS };
static _Atomic Wide race_wide;
static _Atomic Extended race_extended;
void race_updates(_Atomic Text*, struct Outer_next*, _Atomic Wide*, _Atomic Extended*, int);
int race_bytes3(int, int), race_bytes7(int, int), race_bytes12(int, int), race_bytes16(int, int), race_bytes40(int, int);

static void* thread(void* arg)
{
    const int id = (int)(long)arg;
    pthread_barrier_wait(&barrier);
    race_updates(&race_text, &race_next, &race_wide, &race_extended, TURNS);
    return (void*)(long)(race_bytes3(id, TURNS) + race_bytes7(id, TURNS) + race_bytes12(id, TURNS / 4) + race_bytes16(id, TURNS / 4) + race_bytes40(id, TURNS / 4));
}

static void race(void)
{
    pthread_t threads[THREADS];
    long torn = 0;
    pthread_barrier_init(&barrier, 0, THREADS);
    for (long i = 0; i < THREADS; i++)
    {
        pthread_create(&threads[i], 0, thread, (void*)i);
    }
    for (int i = 0; i < THREADS; i++)
    {
        void* r;
        pthread_join(threads[i], &r);
        torn += (long)r;
    }
    const Extended x = race_extended;
    printf("%ld %ld %ld %ld %Lg torn %ld\n", (long)(race_text - race_chars), (long)(race_next.in.m - race_links), (long)(race_next.list[1] - race_links), (long)race_wide, x, torn);
}

int main(void)
{
    page_size = sysconf(_SC_PAGESIZE);
    unsigned char* const pages = mmap(0, 3 * page_size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    page = pages + page_size;
    mprotect(pages, page_size, PROT_NONE);
    mprotect(page + page_size, page_size, PROT_NONE);
    for (int i = 0; i < 16; i++)
    {
        rows[i] = ints + i;
    }
    hash = 2166136261u;
#define CALL(T, n) run_##n(); use_##n();
    ALL(CALL)
#define CALL_MORE(T, n) run_more_##n();
    INTEGERS(CALL_MORE)
    PATHS(FLOATING, Extended, extended)
#define CALL_COPY(T, n) copy_##n();
    LARGE(CALL_COPY)
    others();
    waiting();
    race();
    return 0;
}
