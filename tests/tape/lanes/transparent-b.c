#include "transparent.h"

long lane_call_b(float x)
{
    struct lane_xy xy = { x, x * 3.0f };
    union lane_arg arg;
    arg.xy = xy;
    return lane_take(xy) + lane_take(arg);
}
