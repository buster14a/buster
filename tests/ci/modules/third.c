// The module `third`, the last one: it may use everything of the area `low`, but nothing of `part`.
#include "second.h"
// top

static int third(State* state)
{
    int result = state->late + SECOND_OUTER;
    // here
    return result + second(state);
}
