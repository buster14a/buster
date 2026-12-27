// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

#ifndef TWO_H
#define TWO_H
// one.h's names with other types.
typedef int number __attribute__((aligned(1)));
typedef char* _Atomic shared;
enum first
{
    FIRST_A = 1L << 40,
};
enum second
{
    SECOND_A,
    SECOND_B = -2,
};
typedef struct pair
{
    long a;
    long b;
} pair;
typedef _Atomic(pair) shared_pair;
typedef enum first row_fn(enum second, shared*, number*);
// `[]` before `[0]`, unlike in one.h, so that they have each other's numbers.
struct tail
{
    int count;
    int bare[];
};
extern int (*bare_e)[];
extern int (*none_e)[0];
struct holder
{
    char before;
    number wide;
    enum first* one;
    enum second two;
    row_fn* f;
    int none[0];
};
typedef int lanes __attribute__((vector_size(32)));
typedef lanes loose __attribute__((aligned(8)));
extern enum first* first_e;
extern enum second second_e;
extern shared shared_e;
extern number number_e;
extern shared_pair* pair_e;
extern loose loose_e;
extern row_fn* fn_e;
// one.h's unions the other way round: the first is transparent here.
union plain
{
    long* number;
    const char* text;
} __attribute__((transparent_union));
typedef union
{
    long* number;
    const char* text;
} either;
int take_plain(union plain);
int take_either(either);
#define EITHER(N) \
    int either_##N(long* p, deep* d, late_t e) \
    { \
        either first[2] = { { .number = p }, { .number = p } }; \
        union plain second[2] = { { .number = p }, { .number = p } }; \
        first[0] = first[1]; \
        second[0] = second[1]; \
        return take_plain(p) + take_plain("") + take_either(first[0]) + take_plain(second[0]) + (d + 1 != 0) + (&e != 0); \
    }
// More levels than a type's word counts.
typedef long *const ******** deep;
extern deep deep_e;
extern row_fn ****** deep_fn_e;
extern int hidden_e __attribute__((weak));
extern int weak_e __attribute__((visibility("hidden")));
static inline int bare_before(void)
{
    return sizeof(*(1 ? bare_e : (int (*)[5])0));
}
extern int (*early_e)[];
static inline int early_before(void)
{
    return sizeof(*(1 ? early_e : (int (*)[6])0));
}
extern int (*early_e)[7];
static inline int early_after(void)
{
    return sizeof(*early_e);
}
enum first first_f(enum second* a, number* b);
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
    IF(first_e, unsigned long*, \
    CHECK(_Generic(first_e, enum second*: 0, unsigned*: 0, default: 1), \
    IF(&second_e, int*, \
    CHECK(sizeof(second_e) == 4, \
    IF(&shared_e, char* _Atomic*, \
    CHECK(_Generic(&shared_e, char**: 0, default: 1), \
    CHECK(_Alignof(number) == 1 && _Alignof(number_e) == 1 && sizeof(number) == 4, \
    IF(&number_e, int*, \
    IF(*pair_e, pair, \
    CHECK(_Generic(pair_e, pair*: 0, default: 1), \
    CHECK(sizeof(*none_e) == 0, \
    CHECK(sizeof(*(1 ? &((struct tail*)0)->bare : (int (*)[5])0)) == 20 && sizeof(((struct holder*)0)->none) == 0, \
    IF(loose_e, lanes, \
    CHECK(_Alignof(loose) == 8, \
    IF(first_f, enum first (*)(enum second*, number*), \
    CHECK(__builtin_offsetof(struct holder, wide) == 1, \
    IF(deep_e, long *const ********, \
    IF(*deep_e, long *const *******, \
    IF(&deep_e, long *const *********, \
    CHECK(_Generic(deep_e, long*********: 0, char *const ********: 0, default: 1), \
    IF(***deep_fn_e, row_fn ***, \
    IF(((struct holder*)0)->f, unsigned long (*)(int, char* _Atomic*, int*), NEXT)))))))))))))))))))))))
#endif
