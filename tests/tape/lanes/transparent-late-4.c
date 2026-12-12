#include "transparent-late.h"

long lane_late_plain_4(union lane_late u)
{
    return u.ab.a + u.ab.b * 4;
}

long lane_late_call_4(int n)
{
    union lane_late u;
    u.ab.a = n;
    u.ab.b = n + 4;
    return lane_late_plain_4(u);
}
