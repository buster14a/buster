// A lane's other unit (#4252, #4599): its own 128-bit division calls and __float128's helpers (#4246), whose symbols
// a unit before it in the lane numbered differently.
#include "wide.h"
int lane_b_get(void)
{
    return lane_shared;
}
lane_u128 lane_b_div(lane_u128 x, lane_u128 y)
{
    return x / y;
}
__int128 lane_b_sdiv(__int128 x, __int128 y)
{
    return x / y;
}
double lane_b_scale(__float128 x, __float128 y)
{
    return (double)(x * y);
}
