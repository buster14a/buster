// The module `first`. The cases put a use of something at one of the marks.
#include "state.h"
#include "second.h"

#define FIRST_MACRO 5
// top

static int first(State* state)
{
    int result = state->early + state->shared + second_function() + FIRST_MACRO + BASE_ONE;
    // here
#if EXTRA
    // extra
#endif
    return result + base_function() + base_inline(&state->base);
}
