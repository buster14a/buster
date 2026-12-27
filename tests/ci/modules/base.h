// The module `base`: one name of each kind, which every later module may use.
#pragma once
#include <stddef.h>

#define BASE_MACRO 1
#define BASE_OTHER_MACRO 2
#define BASE_OUTER BASE_MACRO
#define BASE_LIST(row) row(1) row(2)
#define BASE_ROW(value) +(value)

typedef enum BaseKind
{
    BASE_ONE,
    BASE_TWO,
} BaseKind;

// A list that makes enumerators: without the macro its name is one.
#define BASE_MORE(row) row(THREE) row(FOUR)
enum BaseMore
{
#define BASE_NAME(name) BASE_##name,
    BASE_MORE(BASE_NAME)
#undef BASE_NAME
};
static const int base_more[2] = {
#define BASE_NAME(name) BASE_##name,
    BASE_MORE(BASE_NAME)
#undef BASE_NAME
};

typedef struct Base Base;
struct Base
{
    int value;
    int other;
};

typedef struct BaseKept BaseKept;
struct BaseKept
{
    int* place;
};

static const int base_table[2] = { BASE_ONE, BASE_TWO };

static inline int base_inline(const Base* base)
{
    return base->value;
}

static int base_function(void)
{
    return base_table[0];
}

static void base_set(int* place)
{
    *place = 0;
}

static int base_look(const int* place)
{
    return *place;
}

// A macro alone in front of a loop, again inside, and behind it: without it clang skips both loops.
#define BASE_PLAIN _Pragma("clang loop unroll(disable)")
static int base_loops(int count)
{
    int sum = 0;
    BASE_PLAIN
    for (int i = 0; i < count; i += 1)
    {
        BASE_PLAIN
        for (int k = 0; k < i; k += 1)
        {
            sum += k;
        }
    }
    BASE_PLAIN
    for (int i = 0; i < count; i += 1)
    {
        sum += i;
    }
    return sum;
}
