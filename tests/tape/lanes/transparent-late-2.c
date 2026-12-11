#include "transparent-late.h"

typedef union lane_late lane_late_marked __attribute__((transparent_union));

long lane_late_take(lane_late_marked u)
{
    return (long)(u.xy.x + u.xy.y);
}

long lane_late_call_2(float x)
{
    union lane_late u;
    u.xy.x = x;
    u.xy.y = x * 2.0f;
    return lane_late_take(u);
}
