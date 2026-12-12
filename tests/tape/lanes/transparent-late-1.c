#include "transparent-late.h"

long lane_late_plain_1(union lane_late u)
{
    return u.ab.a + u.ab.b * 1;
}

long lane_late_call_1(int n)
{
    union lane_late u;
    u.ab.a = n;
    u.ab.b = n + 1;
    return lane_late_plain_1(u);
}
