// The module `entry`: each of the fixture's programs is this one unit, `two` with EXTRA. The build shall define MAIN_SWITCH.
#define MAIN_SWITCH 1
#define MAIN_OTHER 2
#include "stand_in.h"
#ifndef EXTRA
#include "conditions.h"
#endif
#include "base.h"
#include "state.h"
#include "hooks.h"
#include "first.c"
#include "second.c"
#include "third.c"
#include "first_internal.h"

int main(void)
{
    State state = { 0 };
    __asm__ volatile("syscall" : : : "memory"); // a way to the system, where a table asks for them
    return stand_in(first(&state) + second(&state) + third(&state));
}
