// The module `third`, the last one: it may use everything of the area `low`, but nothing of `part`.
#include "second.h"
#define LATE_ROW(value) -(value),
static const int third_rows[1] = { LATE_ROW(3) };
#undef LATE_ROW
// top

static int third(State* state)
{
    int result = state->late + SECOND_OUTER;
    // here
    return result + second(state);
}
