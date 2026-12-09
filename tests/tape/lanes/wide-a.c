// A lane's first unit (#4252, #4599): 128-bit division calls, a constructor and an object placed in a named section,
// compiled before or after wide-b.c in one lane, each object the unit's alone.
#include "wide.h"
int lane_shared;
static long lane_counter __attribute__((section("tape_lane_counters"))) = 3;
__attribute__((constructor)) static void lane_init(void)
{
    lane_shared = 1;
    lane_counter += 1;
}
lane_u128 lane_a_mod(lane_u128 x, lane_u128 y)
{
    return x % y;
}
lane_u128 lane_a_div(lane_u128 x, lane_u128 y)
{
    return x / y;
}
long lane_a_counter(void)
{
    return lane_counter;
}
