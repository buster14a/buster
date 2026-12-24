// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

#ifndef ONE_H
#define ONE_H
// Types that have rows in the unit's table (#6202): enums, more alignment, `_Atomic`, `[0]`, and what is made of them.
// two.h gives the same names types whose rows have the same numbers and mean something else.
enum first
{
    FIRST_A,
};
enum second
{
    SECOND_A = -1,
    SECOND_B = 1L << 40,
};
typedef int number __attribute__((aligned(32)));
typedef int* _Atomic shared;
typedef struct pair
{
    int a;
    int b;
} pair;
typedef _Atomic(pair) shared_pair;
typedef enum first row_fn(enum second, shared*, number*);
struct holder
{
    char before;
    number wide;
    enum first* one;
    enum second two;
    row_fn* f;
    int none[0];
};
typedef int lanes __attribute__((vector_size(16)));
typedef lanes loose __attribute__((aligned(4)));
extern enum first* first_e;
extern enum second second_e;
extern shared shared_e;
extern number number_e;
extern shared_pair* pair_e;
extern int (*none_e)[0];
extern loose loose_e;
extern row_fn* fn_e;
extern int weak_e __attribute__((weak));
extern int hidden_e __attribute__((visibility("hidden")));
enum first first_f(enum second* a, number* b);
// Each unit completes it in its own way, or not at all.
enum late;
extern enum late* late_e;
typedef enum late* late_t;
enum late* late_f(enum late*);
struct late_s
{
    enum late* m;
};
// NEXT if e has type T, or if c holds.
#define IF(e, T, NEXT) _Generic((e), T: NEXT, default: "rows wrong at " #e)
#define CHECK(c, NEXT) _Generic((char (*)[(c) ? 1 : 2])0, char (*)[1]: NEXT, default: "rows wrong at " #c)
#define IF_ROWS(NEXT) \
    IF(first_e, enum first*, \
    IF(first_e, unsigned*, \
    CHECK(_Generic(first_e, enum second*: 0, int*: 0, default: 1), \
    IF(&second_e, long*, \
    CHECK(sizeof(second_e) == 8, \
    IF(&shared_e, int* _Atomic*, \
    CHECK(_Generic(&shared_e, int**: 0, default: 1), \
    CHECK(_Alignof(number) == 32 && _Alignof(number_e) == 32 && sizeof(number) == 4, \
    IF(&number_e, int*, \
    IF(*pair_e, pair, \
    CHECK(_Generic(pair_e, pair*: 0, default: 1), \
    CHECK(sizeof(*none_e) == 0, \
    IF(loose_e, lanes, \
    CHECK(_Alignof(loose) == 4, \
    IF(first_f, enum first (*)(enum second*, number*), \
    CHECK(__builtin_offsetof(struct holder, wide) == 32, \
    IF(((struct holder*)0)->f, unsigned (*)(long, int* _Atomic*, int*), NEXT)))))))))))))))))
#endif
