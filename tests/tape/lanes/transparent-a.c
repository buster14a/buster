#include "transparent.h"

long lane_take(union lane_arg arg)
{
    return (long)(arg.xy.x * 2.0f + arg.xy.y);
}

long lane_call_a(int n)
{
    struct lane_ab ab = { n, n + 1 };
    return lane_take(ab);
}
