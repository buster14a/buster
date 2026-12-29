// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// What the engine does with types that have a row of their own, and with the rules about types that are written once (#6202):
// enums that a pointer names before their bodies (#6225), typedefs' alignments (#6153), vectors (#6193), `_Atomic` pointers
// (#6160), the type of `?:` (#6148, #6165), pointer steps (#6169, #6177) and `_Generic`'s compatible types (#6156, #6157).
// Each value is computed, not only named: wf_sema's cells ask for sizes and types. types_main.c prints them, and the values
// suite compares them with clang's.

typedef unsigned long ulong;
#define PUT(e) (out[n] = (long)(e), n += 1)
#define AT(p, base) ((long)((const char*)(p) - (const char*)(base)))

// A pointer to an enum that has no body yet, in each kind of place; the enums' integer types differ.
enum wide;
enum narrow;
enum below;
struct late
{
    enum wide* w;
    enum narrow* n;
    enum below* b[2];
};
typedef enum wide* wide_ptr;
typedef enum below below_t;
extern enum wide* late_wide;
extern below_t* late_below;
static enum wide* pick(enum wide* a, enum wide* b, int second);
enum below before(int which);
enum wide held;
static enum narrow held_static;
enum wide
{
    WIDE_ONE = 1L << 40,
    WIDE_TWO,
};
enum narrow
{
    NARROW_ONE = 7,
};
enum below
{
    BELOW_ZERO = -3,
    BELOW_ONE = 1,
};
enum wide table[3] = { WIDE_ONE, WIDE_TWO, WIDE_ONE };
static enum below lows[2] = { BELOW_ZERO, BELOW_ONE };
static enum narrow narrows[2] = { NARROW_ONE };
enum wide* late_wide = &table[1];
below_t* late_below = lows;
static enum wide* pick(enum wide* a, enum wide* b, int second)
{
    return second ? b : a;
}
enum below before(int which)
{
    return which ? BELOW_ONE : BELOW_ZERO;
}

static int enums(long* out, int n, struct late* s, wide_ptr p, int one)
{
    enum wide local = *s->w;
    PUT(*s->w);
    PUT(*s->w > 5);
    PUT(s->w[one]);
    PUT(*(s->w + one));
    PUT(sizeof(*s->w));
    PUT(*s->n);
    PUT(*s->b[0] < 0);
    PUT(s->b[0][one]);
    PUT(-*s->b[0]);
    PUT(*s->b[one] < 0);
    PUT(*p);
    PUT(*late_wide >> 38);
    PUT(*late_below < 0);
    PUT(late_below[one] + 1);
    PUT(*pick(s->w, p, one));
    PUT(before(0) < 0);
    PUT(before(one));
    PUT(local == WIDE_ONE);
    p += one;
    PUT(AT(p, s->w));
    *s->w = WIDE_TWO;
    s->b[0][one] = BELOW_ZERO;
    PUT(table[0]);
    PUT(lows[1]);
    PUT(held);
    held = WIDE_TWO;
    held_static = NARROW_ONE;
    PUT(held);
    PUT(held_static);
    PUT(sizeof(held) + sizeof(held_static));
    // Another of the same name in a block, and the outer one behind it.
    {
        enum wide;
        enum wide* inner = 0;
        enum wide
        {
            INNER = -9,
        };
        enum wide object = INNER;
        inner = &object;
        PUT(*inner < 0);
        PUT(sizeof(*inner));
    }
    PUT(sizeof(*s->w));
    return n;
}

// Alignments that a typedef gives, smaller ones too.
typedef int tight __attribute__((aligned(1)));
typedef long half __attribute__((aligned(4)));
typedef int roomy __attribute__((aligned(64)));
typedef roomy plain_again;
typedef roomy lowered __attribute__((aligned(2)));
typedef struct
{
    int a;
} tight_struct __attribute__((aligned(1)));
struct packet
{
    char tag;
    tight value;
    half more;
    char end;
    tight_struct last;
};
struct apart
{
    char c;
    roomy x;
    char d;
    lowered y;
    char e;
};
static roomy roomy_object;
static struct apart apart_object;

static int alignments(long* out, int n, const unsigned char* bytes)
{
    const struct packet* const p = (const struct packet*)bytes;
    roomy local = 5;
    char filler = 1;
    plain_again second = 6;
    const roomy* const q = &roomy_object;
    const int one = 1;
    extern tight same[2];
    extern roomy other;
    PUT(sizeof(struct packet));
    PUT(__builtin_offsetof(struct packet, value));
    PUT(__builtin_offsetof(struct packet, more));
    PUT(__builtin_offsetof(struct packet, last));
    PUT(p->value);
    PUT(p->more);
    PUT(p->last.a);
    PUT(sizeof(struct apart));
    PUT(__builtin_offsetof(struct apart, x));
    PUT(__builtin_offsetof(struct apart, y));
    PUT((ulong)&local % 64 + (ulong)&second % 64 + (ulong)&roomy_object % 64 + (ulong)&apart_object % 64);
    PUT(_Alignof(tight) * 1000 + _Alignof(half) * 100 + _Alignof(lowered));
    PUT(_Alignof(plain_again));
    // What the promotions and `?:` leave as it is stays the variant that it was, and two variants give the plain type.
    PUT(_Alignof(__typeof__(+same[0])) * 1000 + _Alignof(__typeof__(same[0] + same[1])) * 100 + _Alignof(__typeof__(one ? same[0] : same[1])) * 10 +
        _Alignof(__typeof__(-other)));
    PUT(_Alignof(__typeof__(one ? same[0] : other)) * 1000 + _Alignof(__typeof__(same[0] + other)) * 100 + _Alignof(__typeof__(same[0] + 1)) * 10 +
        _Alignof(__typeof__(same[0] + 1L)));
    PUT(__alignof__(*q));
    PUT(__alignof__(p->value));
    PUT(__alignof(int));
    PUT(__alignof(*q));
    PUT(__alignof(p->value));
    PUT(local + second + filler);
    PUT(_Generic(&local, int*: 1, default: 2));
    PUT(_Generic(&p->value, const int*: 1, default: 2));
    return n;
}

// Vectors of one element type and size are one type, whatever their alignment.
typedef long long lanes __attribute__((vector_size(16)));
typedef long long loose __attribute__((vector_size(16), aligned(1)));
typedef lanes loose_too __attribute__((aligned(1)));
struct packed_lanes
{
    char c;
    loose v;
};
static lanes add(lanes a, loose b)
{
    return a + b;
}

static int vectors(long* out, int n, const char* bytes, int one)
{
    const loose* const from = (const loose*)(bytes + one);
    const lanes ones = { 1, 1 };
    const lanes sum = add(ones, *from);
    const lanes chosen = one ? *from : ones;
    struct packed_lanes m = { 1, { 2, 3 } };
    PUT(sum[0]);
    PUT(sum[1]);
    PUT(chosen[1]);
    PUT(m.v[one]);
    PUT(sizeof(struct packed_lanes));
    PUT(_Alignof(loose) * 100 + _Alignof(loose_too) * 10 + _Alignof(lanes));
    PUT(_Generic(*from, lanes: 1, default: 2));
    PUT(_Generic(&m.v, lanes*: 1, default: 2));
    PUT(_Generic((loose_too*)0, loose*: 1, default: 2));
    return n;
}

// `?:`: null pointer constants, `void*`, composites and the common real type.
static int grid[3][5] = { { 1, 2, 3, 4, 5 }, { 6, 7, 8, 9, 10 }, { 11, 12, 13, 14, 15 } };
static int twice(int x)
{
    return 2 * x;
}

// Vectors that differ in whether their lanes are `long` or `long long`, or `char` or `signed char`, are different types.
typedef long longs __attribute__((vector_size(16)));
typedef long long wides __attribute__((vector_size(16)));
typedef long long wides_apart __attribute__((vector_size(16), aligned(1)));
typedef char chars __attribute__((vector_size(16)));
typedef signed char signeds __attribute__((vector_size(16)));
#define LANES(e) _Generic((e), longs: 1, wides: 2, chars: 3, signeds: 4, default: 5)
#define LANE(e) _Generic((e), long: 1, long long: 2, char: 3, signed char: 4, default: 5)
static int lanes_apart(long* out, int n, longs a, wides b, wides_apart* c, chars d, signeds e)
{
    PUT(LANES(a) * 10000 + LANES(b) * 1000 + LANES(*c) * 100 + LANES(d) * 10 + LANES(e));
    PUT(LANE(a[0]) * 10000 + LANE(b[0]) * 1000 + LANE((*c)[1]) * 100 + LANE(d[2]) * 10 + LANE(e[3]));
    PUT(LANES(a + a) * 10000 + LANES(b + b) * 1000 + LANE((b + b)[1]) * 100 + LANES(-e) * 10 + LANES(&b == 0 ? b : *(wides*)c));
    return n;
}
// An object that is declared again has the composite of both types from there on (#6154).
extern int again[];
extern int again[3];
extern int again[];
extern int (*again_row)[];
extern int (*again_row)[5];
extern int (*again_rows[])[];
extern int (*again_rows[2])[];
extern int (*again_rows[])[7];
enum again_tag { AGAIN_A };
extern enum again_tag (*again_enum)[9];
extern enum again_tag (*again_enum)[];
extern enum again_tag again_enums[];
extern enum again_tag again_enums[11], (*again_enum)[];
extern int (*again_fn)();
extern int (*again_fn)(long);
extern volatile int *const (*again_deep)[];
extern volatile int *const (*again_deep)[13];
// A body that is read late has the types that its place gives it: each of these has a conditional whose other operand only the
// type at that place matches.
extern int (*late_rows[])[];
static inline int late_first(void)
{
    return sizeof(*(1 ? &late_rows : (int (*(*)[2])[])0));
}
extern int (*late_rows[2])[];
static inline int late_second(void)
{
    return sizeof(late_rows) + sizeof(*(1 ? late_rows[0] : (int (*)[7])0));
}
extern int (*late_rows[])[3];
static inline int late_third(void)
{
    return sizeof(late_rows) + sizeof(*late_rows[0]);
}
extern int late_count[];
static inline __attribute__((always_inline)) int late_inner(void);
static inline int late_outer(void)
{
    return late_inner() * 100 + sizeof(*(1 ? &late_count : (int (*)[9])0));
}
static inline __attribute__((always_inline)) int late_open(void)
{
    return sizeof(*(1 ? &late_count : (int (*)[5])0));
}
int late_count[3];
static inline __attribute__((always_inline)) int late_inner(void)
{
    return sizeof(late_count) * 100 + late_open();
}
extern int late_list[];
extern char late_text[];
extern struct shared_pair_of_ints { int a, b; } late_pairs[];
static inline int late_listed(void)
{
    return sizeof(*(1 ? &late_list : (int (*)[5])0)) + sizeof(*(1 ? &late_text : (char (*)[6])0)) * 100 + sizeof(*(1 ? &late_pairs : (struct shared_pair_of_ints (*)[7])0)) * 10000;
}
int late_list[] = { 1, [6] = 2, 3 };
char late_text[] = "three";
struct shared_pair_of_ints late_pairs[] = { { 1, 2 }, { 3 }, 4, 5 };
extern int (*fixed_row)[3];
int (*fixed_row)[];
extern int fixed_count[3];
int fixed_count[];
int (*open_row)[];
int (*open_row)[3];
const int fixed_values[3] = { 1, 2, 3 };
extern const int fixed_values[];
static int declared_again(long* out, int n)
{
    PUT(sizeof(again));
    PUT(sizeof(*again_row) * 1000 + sizeof(again_rows) + sizeof(*again_rows[1]));
    PUT(sizeof(*again_enum) * 1000 + sizeof(again_enums));
    PUT(_Generic(again_fn, int (*)(long): 1, default: 2) + sizeof(*again_deep) * 10);
    PUT(late_first() + late_second() * 100 + late_third() * 10000);
    {
        int late_count = 2;
        PUT(late_outer() * 10 + late_count);
        PUT(late_open() + late_inner() * 100 + late_count);
    }
    PUT(sizeof(*fixed_row) + sizeof(fixed_count) * 100 + sizeof(*open_row) * 10000 + sizeof(fixed_values) * 1000000);
    PUT(late_listed());
    PUT(sizeof(late_list) + sizeof(late_text) * 100 + sizeof(late_pairs) * 10000 + late_list[7] + late_pairs[2].b);
    fixed_count[2] = 7;
    PUT(fixed_count[2] + late_count[2]);
    return n;
}
static int conditionals(long* out, int n, int one, int* ip, void* vp, double d, _Complex float z)
{
    int (*row)[5] = grid;
    int (*open)[] = grid;
    int (*fn)(int) = twice;
    const int* cp = ip;
    int zero = one - 1;
    PUT((zero ? (void*)0 : ip)[one]);
    PUT(*((zero ? 0 : ip) + 2));
    PUT(AT((one ? ip : vp) + 1, ip));
    PUT(AT((zero ? vp : ip) + 1, ip));
    PUT(AT((one ? ip : (const void*)0) + 1, ip));
    PUT(AT((one ? ip : (void*)(char*)0) + 1, ip));
    PUT(AT((zero ? (void*)0 : cp) + 1, ip));
    PUT(AT((one ? row : (void*)0) + 1, grid));
    PUT((*((zero ? open : row) + 1))[2]);
    PUT((*((one ? open : row) + 1))[2]);
    PUT((one ? fn : (void*)0)(21));
    PUT((zero ? 0 : fn)(4));
    PUT(sizeof(one ? d : z));
    PUT(__real__(one ? d : z));
    PUT(sizeof(zero ? (char)1 : (short)2));
    PUT(_Generic(one ? ip : cp, const int*: 1, default: 2));
    PUT(_Generic(one ? (const int*)0 : (volatile int*)0, const volatile int*: 1, default: 2));
    PUT(_Generic(one ? cp : vp, const void*: 1, default: 2));
    PUT((zero ?: 3) + (one ?: 7));
    PUT(*(ip ?: (int*)0));
    return n;
}

// The same where a program runs, in functions that the optimizer compiles itself: `one` is 1 and `zero` is 0 (#6148). BOTH has the
// operand in either place, taken or not, and a step of the result shows what it points to.
typedef void* plain_pointer;
typedef const void* const_pointer;
struct arm
{
    int a, b;
};
static int is_three(double x)
{
    return x == 3.0;
}
static int is_three_wide(float x, double y)
{
    return x == 3.0f && y == 3.0;
}
#define STEP(e) ((long)((const char*)((e) + 1) - (const char*)(e)))
#define BOTH(e) (STEP(zero ? (e) : ip) * 1000 + STEP(one ? ip : (e)) * 100 + STEP(0 ? (e) : ip) * 10 + STEP(1 ? ip : (e)))
static __attribute__((noinline)) int arms_used(long* out, int n, int one, int zero, int* ip, struct arm* sp)
{
    PUT(*(zero ? (void*)0 : ip));
    PUT((zero ? (void*)0 : sp)->b);
    PUT((zero ? (void*)0 : ip)[one]);
    PUT((zero ? sp : (void*)sp) == sp);
    *(zero ? (void*)0 : ip + 3) = 0x55667788;
    PUT(ip[3]);
    PUT((*(zero ? (void*)0 : ip + 3))++);
    PUT(ip[3]);
    PUT(*(one ? ip + 1 : (void*)0));
    PUT((1 ? sp : (void*)0)->a);
    return n;
}
static __attribute__((noinline)) int arms_stepped(long* out, int n, int one, int zero, int* ip, void* vp, struct arm* sp, int (*row)[5], int* (*pointers)[5])
{
    PUT(STEP(one ? ip : vp) * 1000 + STEP(zero ? ip : vp) * 100 + STEP(one ? vp : ip) * 10 + STEP(zero ? vp : ip));
    PUT(STEP(one ? sp : ip) * 10 + STEP(zero ? sp : ip));
    PUT(STEP(one ? row : (void*)0) * 1000 + STEP(zero ? (void*)0 : row));
    PUT(STEP(one ? pointers : (void*)0) * 1000 + STEP(zero ? (void*)0 : pointers));
    PUT(STEP(one ? pointers : vp) * 1000 + STEP(one ? sp : (void*)0) * 10 + STEP(zero ? (void*)0 : sp));
    PUT(STEP(one ? (zero ? (void*)0 : ip) : ip) * 100 + STEP(zero ? ip : zero ? (void*)0 : ip) * 10 + STEP(zero ? ip : one ? (void*)0 : (void*)0));
    return n;
}
static __attribute__((noinline)) int arms_null(long* out, int n, int one, int zero, int* ip, void* vp)
{
    // Null pointer constants, which leave the type to the other operand ...
    PUT(BOTH((void*)0) + 10000 * BOTH(((void*)0)));
    PUT(BOTH((void*)(2 - 2)) + 10000 * BOTH((void*)(1 == 2)));
    PUT(BOTH((void*)(long)0) + 10000 * BOTH((void*)'\0'));
    PUT(BOTH((void*)(sizeof(int) - 4)) + 10000 * BOTH((void*)(1 ? 0 : 5)));
    PUT(BOTH((void*)(int)0.0) + 10000 * BOTH((plain_pointer)0));
    PUT(BOTH(_Generic(one, int: (void*)0, default: vp)) + 10000 * BOTH((void*)AGAIN_A));
    PUT(BOTH((void*)((int)0.0 * 2)) + 10000 * BOTH((void*)(unsigned long)0.0));
    PUT(BOTH((void*)&((struct arm*)0)->a) + 10000 * BOTH((void*)__builtin_offsetof(struct arm, a)));
    // ... and null pointers that aren't.
    PUT(BOTH((const void*)0) + 10000 * BOTH((void*)(void*)0));
    PUT(BOTH((void*)(int*)0) + 10000 * BOTH((void*)(0 && zero)));
    PUT(BOTH((void*)(zero * 0)) + 10000 * BOTH((const_pointer)0));
    PUT(BOTH((one, (void*)0)) + 10000 * BOTH((one, ((void*)0))));
    PUT(BOTH((one, (void*)(2 - 2))) + 10000 * BOTH((one, ((void*)(sizeof(int) - 4)))));
    PUT(BOTH(({ (void*)0; })) + 10000 * BOTH((vp = (void*)0)));
    PUT(BOTH((one ? (void*)0 : (void*)0)) + 10000 * BOTH((void*)zero));
    return n;
}
static __attribute__((noinline)) int arms_by_condition(long* out, int n, int one, int* ip, void* vp)
{
    PUT(STEP((void*)0 ?: ip) * 1000 + STEP(((void*)0) ?: ip) * 100 + STEP((void*)(2 - 2) ?: ip) * 10 + STEP((one, (void*)0) ?: ip));
    PUT(STEP(ip ?: (void*)0) * 1000 + STEP(vp ?: ip) * 100 + STEP(ip ?: vp) * 10 + STEP((one, (void*)0 ?: ip)));
    PUT(*(one ? (void*)0 ?: ip : ip + 1));
    return n;
}
// A function without a prototype beside one with it: the call converts its arguments as the composite says (C17 6.5.2.2p7).
static __attribute__((noinline)) int arms_called(long* out, int n, int one, int zero)
{
    int (*open)() = is_three;
    int (*fixed)(double) = is_three;
    int (*open_wide)() = (int (*)())is_three_wide;
    int (*fixed_wide)(float, double) = is_three_wide;
    PUT((one ? open : fixed)(3) * 1000 + (zero ? open : fixed)(3) * 100 + (one ? fixed : open)(3) * 10 + (zero ? fixed : open)(3));
    PUT((one ? open : is_three)(3) * 100 + (1 ? open : fixed)(3) * 10 + (0 ? fixed : open)(3));
    PUT((one ? fixed_wide : (void*)0)(3, 3) * 10 + (zero ? (void*)0 : fixed_wide)(3, 3));
    return n + (open_wide == 0);
}

// Steps over a function and an empty struct, and over the arrays of a pointer.
struct empty
{
};
union nothing
{
};
static struct empty empties[4];
static struct
{
    struct empty m[2];
    int x;
} around;
static union nothing nothings[3];
struct tail
{
    int count;
    int data[0];
};
static struct tail tails[2];
static struct empty* const at_two = &empties[2];
// Defined in types_main.c: in this object an address between two instructions would be wrong.
int types_outside(int x);
const char* types_past = (const char*)(types_outside + 3);
static int* const in_tail = &tails[0].data[1];

static int steps(long* out, int n, int i, int (*fn)(int), struct empty* e, void* vp)
{
    int (*moved)(int) = fn;
    struct empty* walk = e;
    int (*none)[0] = &tails[0].data;
    int (**slots)(int) = &fn;
    PUT(AT(fn + i, fn));
    moved += i;
    moved += 1;
    moved -= 1;
    PUT(AT(moved, fn));
    PUT(AT(&empties[i], empties));
    walk += i;
    walk++;
    PUT(AT(walk, e));
    PUT(AT(e - i, e));
    PUT(AT(i + e, e));
    PUT(AT(&around.m[1], &around));
    PUT(AT(&nothings[i], nothings));
    PUT(AT((char*)(vp + i), vp));
    PUT(AT(none + i, tails));
    PUT(AT(&tails[0].data[i], tails));
    PUT(AT(slots + 1, slots));
    PUT(AT(at_two, empties));
    PUT(types_past - (const char*)types_outside);
    PUT(AT(in_tail, tails));
    PUT(sizeof(struct empty) + sizeof(*none) + sizeof(tails));
    return n;
}

// Types that `_Generic` tells apart, and those that it doesn't.
static int* _Atomic shared;
static _Atomic(struct tail*) shared_tail;
static int unlisted();
static int unlisted(int a)
{
    return a + 1;
}

static int selections(long* out, int n, void* vp, const char* const volatile* const* deep)
{
    int (*open)[] = grid;
    int (*any)() = unlisted;
    int value = 3;
    enum narrow small = NARROW_ONE;
    shared = &value;
    shared_tail = &tails[1];
    PUT(_Generic(&small, enum below*: 1, enum narrow*: 2, default: 3));
    PUT(_Generic(&small, unsigned*: 1, default: 3));
    PUT(_Generic(open, int (*)[7]: 1, default: 2));
    PUT(_Generic(open, long (*)[5]: 1, default: 2));
    PUT(_Generic(any, int (*)(int): 1, default: 2));
    PUT(_Generic(any, int (*)(char): 1, default: 2));
    PUT(_Generic(&shared, int**: 1, int* _Atomic*: 2, default: 3));
    PUT(_Generic(shared, int*: 1, default: 3));
    PUT(*shared);
    PUT(AT(shared_tail, tails));
    PUT(_Generic(&*vp, void*: 1, char*: 2, default: 3));
    PUT(_Generic(&vp[1], void*: 1, char*: 2, default: 3));
    PUT(_Generic(deep, const char* volatile* const*: 1, const char* const volatile* const*: 2, default: 3));
    PUT(_Generic(*deep, const char* const volatile*: 1, default: 3));
    PUT(any(4));
    PUT(sizeof(__typeof__(*vp)) + sizeof(*vp));
    PUT(_Generic((_Atomic int)1, _Atomic int: 1, default: 2));
    return n;
}

// What each function says about a pointer to an enum is what was known where the function stands, however late it is read:
// queued (seen), held back until something names it (kept) or expanded in its caller (put_in).
#define KIND(p) _Generic((p), unsigned*: 1, unsigned long*: 2, int*: 3, default: 4)
#define PUT_IN static inline __attribute__((always_inline))
enum early;
enum later;
extern enum early* early_e;
struct has_early
{
    enum early* m;
};
static inline int kept(enum early* x)
{
    return KIND(x) * 1000 + KIND(early_e) * 100 + KIND(((struct has_early*)x)->m) * 10 + _Generic(x, unsigned*: 1, enum early*: 2, default: 3);
}
static inline int kept_choice(int c, enum early* x, unsigned* y)
{
    return _Generic(c ? x : y, unsigned*: 1, void*: 2, default: 3);
}
static inline enum later* kept_same(enum later* x)
{
    return x;
}
PUT_IN int put_in(enum early* x)
{
    return KIND(x);
}
PUT_IN int put_in_twice(enum early* x)
{
    return put_in(x) * 10 + KIND(x);
}
PUT_IN enum later* put_in_same(enum later* x)
{
    return x;
}
PUT_IN enum later* put_in_pick(int c, enum later* x, enum later* y)
{
    if (c)
    {
        return x;
    }
    return y;
}
int seen(enum early* x)
{
    return KIND(x);
}
int seen_kinds(void)
{
    enum later* x = 0;
    return seen(0) * 10 + KIND(x);
}
enum early
{
    EARLY_A,
};
PUT_IN int put_in_between(enum early* x)
{
    return put_in(x) * 10 + KIND(x);
}
int seen_between(enum later* x, enum early* y)
{
    return KIND(x) * 10 + KIND(y);
}
enum later
{
    LATER_A = 1L << 40,
    LATER_B,
};
PUT_IN int put_in_after(enum early* x)
{
    return put_in_twice(x) * 10 + KIND(x);
}
static inline int kept_after(enum later* x, struct has_early* s)
{
    return put_in_after(0) * 100 + KIND(x) * 10 + KIND(s->m);
}

static int positions(long* out, int n)
{
    enum later value = LATER_B;
    PUT(kept(0));
    PUT(kept_choice(1, 0, 0));
    PUT(put_in(0));
    PUT(put_in_twice(0));
    PUT(seen_kinds());
    PUT(put_in_between(0));
    PUT(seen_between(0, 0));
    PUT(put_in_after(0));
    PUT(kept_after(0, 0));
    PUT(*kept_same(&value));
    PUT(*put_in_same(&value));
    PUT(*put_in_pick(1, &value, 0));
    PUT(KIND(put_in_same(0)) * 10 + KIND(kept_same(0)));
    PUT(sizeof(*put_in_same(&value)) * 10 + sizeof(*kept_same(&value)));
    PUT((char*)(put_in_same(&value) + 1) - (char*)&value);
    PUT((char*)&kept_same(&value)[2] - (char*)&value);
    return n;
}

// `[0]`, which GNU C has, behind each kind of parameter, and beside `[]` and other counts in `?:`: each order gives the one
// with a size (C17 6.2.7p3).
static int none_kept(n)
    int (*n)[0];
{
    return sizeof(*n);
}
static int none_deep(int (**n)[0], int rows[][0], int (*const c)[0][3], int (*list[2])[0], int (*f(void))[0])
{
    return sizeof(**n) * 1000 + sizeof(*rows) * 100 + sizeof(*c) * 10 + sizeof(**c) + sizeof(*list[1]) + sizeof(*f());
}
static int nones(long* out, int n, int one, int (*none)[0], int (*open)[], int (*three)[3], int (*none_rows)[0][2], int (*open_rows)[][2])
{
    __typeof__(none) copy = none;
    PUT(sizeof(*none) + sizeof(none[one]) + sizeof(*copy));
    PUT(AT(none + one, none));
    PUT(none_kept(none));
    PUT(none_deep(0, 0, 0, 0, 0));
    PUT(sizeof(*(one ? open : none)));
    PUT(sizeof(*(one ? none : open)));
    PUT(AT((one ? open : none) + 1, open));
    PUT(AT((one ? none : open) + 1, none));
    PUT(_Generic(one ? open : none, int (*)[0]: 1, default: 2) * 10 + _Generic(one ? none : open, int (*)[0]: 1, default: 2));
    PUT(sizeof(*(one ? open_rows : none_rows)) * 10 + sizeof(*(one ? none_rows : open_rows)));
    PUT(_Generic(one ? open_rows : none_rows, int (*)[0][2]: 1, default: 2) * 10 + _Generic(one ? none_rows : open_rows, int (*)[0][2]: 1, default: 2));
    PUT(sizeof(*(one ? open : three)) * 100 + sizeof(*(one ? three : open)));
    PUT(_Generic(one ? open : three, int (*)[4]: 1, default: 2) * 10 + _Generic(one ? three : open, int (*)[4]: 1, default: 2));
    PUT(sizeof(*(one ? none : three)) * 10 + sizeof(*(one ? three : none)));
    return n;
}

// The type of `?:` in an address constant: the one that both operands have in common, whichever is taken, where `(void*)0`
// leaves it to the other one (C17 6.5.15p6). A step shows it.
static int selected_object[8];
static void* const selected[] = {
    (1 ? (int*)8 : (void*)4) + 1,
    (0 ? (void*)4 : (int*)8) + 1,
    (1 ? (long*)8 : (char*)4) + 1,
    (1 ? (void*)0 : (int*)8) + 1,
    (0 ? (int*)8 : (void*)(2 - 2)) + 1,
    (1 ? (void*)(void*)0 : (int*)8) + 1,
    (1 ? (void*)(char*)0 : (int*)8) + 1,
    (1 ? ((void*)0) + 0 : (int*)8) + 1,
    (1 ? 0 : (int*)8) + 1,
    (1 ? (int*)8 : 0) + 1,
    (1 ? (int (*)[])8 : (int (*)[3])4) + 1,
    (0 ? (int (*)[3])8 : (int (*)[])4) + 1,
    (1 ? (int*********)8 : (void*)0) + 1,
    // Null pointer constants: an integer constant expression that is 0, cast to `void*` or not (C17 6.3.2.3p3) ...
    (1 ? (void*)(1 ? 0 : 0) : (int*)8) + 1,
    (1 ? (void*)(long)0 : (int*)8) + 1,
    (1 ? (void*)(int)0.5 : (int*)8) + 1,
    (1 ? (void*)!1 : (int*)8) + 1,
    (1 ? (void*)'\0' : (int*)8) + 1,
    (1 ? (void*)(sizeof(int) - 4) : (int*)8) + 1,
    (1 ? (void* const)0 : (int*)8) + 1,
    (1 ? (plain_pointer)0 : (int*)8) + 1,
    (1 ? (const plain_pointer)0 : (int*)8) + 1,
    // ... and null pointers that aren't.
    (1 ? (void*)(int)(0.5 - 0.25) : (int*)8) + 1,
    (1 ? (void*)(long)(int*)0 : (int*)8) + 1,
    (1 ? (const void*)0 : (int*)8) + 1,
    (1 ? (volatile void*)0 : (int*)8) + 1,
    (1 ? (const_pointer)0 : (int*)8) + 1,
    (1 ? (void*)(const void*)0 : (int*)8) + 1,
    (1 ? (1 ? (void*)0 : (void*)0) : (int*)8) + 1,
};
static const char* const selected_places[] = {
    (const char*)((1 ? selected_object : (void*)0) + 1),
    (const char*)((1 ? selected_object : (void*)selected_object) + 1),
    (const char*)((1 ? &selected_object[1] : (char*)selected_object) + 1),
};
static int constant_selections(long* out, int n)
{
    for (unsigned i = 0; i < sizeof(selected) / sizeof(selected[0]); i++)
    {
        PUT((long)selected[i]);
    }
    for (unsigned i = 0; i < sizeof(selected_places) / sizeof(selected_places[0]); i++)
    {
        PUT(selected_places[i] - (const char*)selected_object);
    }
    return n;
}

int types_values(long* out)
{
    static const unsigned char bytes[32] = { 9, 1, 0, 0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 8, 3, 0, 0, 0, 7, 7, 7, 7, 7, 7, 7 };
    static const _Alignas(16) char lines[24] = { 0, 5, 0, 0, 0, 0, 0, 0, 0, 6 };
    int numbers[4] = { 31, 32, 33, 34 };
    int arm_numbers[4] = { 0x01020304, 0x05060708, 3, 4 };
    struct arm pair = { 5, 6 };
    struct late s = { &table[0], &narrows[0], { &lows[0], &lows[1] } };
    const char* const text = "t";
    const char* const volatile* const first = &text;
    int n = enums(out, 0, &s, &table[1], 1);
    n = alignments(out, n, bytes);
    n = vectors(out, n, lines, 1);
    n = conditionals(out, n, 1, numbers, numbers, 2.5, 1.5f);
    n = arms_used(out, n, 1, 0, arm_numbers, &pair);
    n = arms_stepped(out, n, 1, 0, arm_numbers, arm_numbers, &pair, grid, 0);
    n = arms_null(out, n, 1, 0, arm_numbers, arm_numbers);
    n = arms_by_condition(out, n, 1, arm_numbers, arm_numbers);
    n = arms_called(out, n, 1, 0);
    n = steps(out, n, 3, twice, empties, numbers);
    n = positions(out, n);
    n = lanes_apart(out, n, (longs){ 1, 2 }, (wides){ 3, 4 }, 0, (chars){ 5 }, (signeds){ 6 });
    n = declared_again(out, n);
    n = nones(out, n, 1, (void*)numbers, (void*)numbers, (void*)numbers, (void*)numbers, (void*)numbers);
    n = constant_selections(out, n);
    return selections(out, n, numbers, &first);
}
