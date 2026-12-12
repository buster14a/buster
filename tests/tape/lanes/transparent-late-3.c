#include "transparent-late.h"

long lane_late_plain_3(union lane_late u)
{
    return u.ab.a + u.ab.b * 3;
}

long lane_late_call_3(int n)
{
    union lane_late u;
    u.ab.a = n;
    u.ab.b = n + 3;
    return lane_late_plain_3(u);
}
