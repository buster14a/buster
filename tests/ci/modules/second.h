// The module `second`, with one name of each kind. `first` comes before it and may use one function alone, though it sees all.
#pragma once
#include "state.h"

#define SECOND_MACRO 3
#define SECOND_VALUE 4
#define SECOND_INNER SECOND_MACRO
#define SECOND_OUTER SECOND_INNER
#define SECOND_ROW(value) -(value)

typedef enum SecondKind
{
    SECOND_ONE,
    SECOND_TWO,
} SecondKind;

typedef struct Second Second;
struct Second
{
    int count;
    int capacity;
};

static const int second_table[2] = { SECOND_ONE, SECOND_TWO };

// The macro of a list, which `third` defines for itself too: whose it is, only the place says where it is expanded.
#define LATE_ROW(value) value,
static const int second_rows[2] = { LATE_ROW(1) LATE_ROW(2) };
#undef LATE_ROW

static inline int second_inline(void)
{
    return SECOND_VALUE;
}

static int second_function(void);
static int second_other(void);
