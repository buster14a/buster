// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

#ifndef ONE_H
#define ONE_H
// Types that have rows in the unit's table (#6202): enums, more alignment, `_Atomic` and what is made of them. And `[0]` and
// `[]`, whose array numbers say which they are.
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
extern int (*bare_e)[];
struct tail
{
    int count;
    int bare[];
};
extern loose loose_e;
extern row_fn* fn_e;
// Struct numbers that a flag tells apart: a union, a transparent one, and with the pointers and the enum below those of deep pointers and of an
// enum without a body. two.h has the two unions the other way round.
union plain
{
    int* number;
    const char* text;
};
typedef union
{
    int* number;
    const char* text;
} either __attribute__((transparent_union));
int take_plain(union plain);
int take_either(either);
#define EITHER(N) \
    int either_##N(int* p, deep* d, late_t e) \
    { \
        either first[2] = { { .number = p }, { .number = p } }; \
        union plain second[2] = { { .number = p }, { .number = p } }; \
        first[0] = first[1]; \
        second[0] = second[1]; \
        return take_either(p) + take_either("") + take_plain(second[0]) + take_either(first[0]) + (d + 1 != 0) + (&e != 0); \
    }
// More levels than a type's word counts.
typedef char *const ******** deep;
extern deep deep_e;
extern row_fn ****** deep_fn_e;
extern int weak_e __attribute__((weak));
extern int hidden_e __attribute__((visibility("hidden")));
// Bodies that are read behind the unit's declarations, with the types of their place here: the header completes early_e itself.
static inline int bare_before(void)
{
    return sizeof(*(1 ? bare_e : (int (*)[5])0));
}
extern int (*early_e)[];
static inline int early_before(void)
{
    return sizeof(*(1 ? early_e : (int (*)[6])0));
}
extern int (*early_e)[4];
static inline int early_after(void)
{
    return sizeof(*early_e);
}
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
    CHECK(sizeof(*(1 ? &((struct tail*)0)->bare : (int (*)[5])0)) == 20 && sizeof(((struct holder*)0)->none) == 0, \
    IF(loose_e, lanes, \
    CHECK(_Alignof(loose) == 4, \
    IF(first_f, enum first (*)(enum second*, number*), \
    CHECK(__builtin_offsetof(struct holder, wide) == 32, \
    IF(deep_e, char *const ********, \
    IF(*deep_e, char *const *******, \
    IF(&deep_e, char *const *********, \
    CHECK(_Generic(deep_e, char*********: 0, long *const ********: 0, default: 1), \
    IF(***deep_fn_e, row_fn ***, \
    IF(((struct holder*)0)->f, unsigned (*)(long, int* _Atomic*, int*), NEXT)))))))))))))))))))))))
#endif
