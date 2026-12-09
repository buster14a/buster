// One of three units of a lane (#4252, #4599) that read placed.h's declarations after an object of their own placed
// in a section: a declaration recorded in one unit is replayed in the next only where neither placed anything.
int lane_pre_2 __attribute__((section("tape_lane_pre")));
#include "placed.h"
long lane_placed = 2;
long lane_get_2(void)
{
    return lane_placed + lane_placed_w + lane_pre_2;
}
