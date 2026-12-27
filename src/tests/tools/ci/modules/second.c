// The module `second`, which may use `first`, `state` and `base`. One of its functions shall move to `base`.
#include "second.h"

static int moved_function(int value)
{
    // moved
    return value + BASE_MACRO;
}

static int second_function(void)
{
    return second_table[1] + moved_function(SECOND_TWO);
}

static int second_other(void)
{
    return second_inline();
}

static int second(State* state)
{
    Second own = { .count = SECOND_OUTER, .capacity = 1 };
    // here
    state->late = own.count + own.capacity + second_other();
    return state->late + first(state);
}
