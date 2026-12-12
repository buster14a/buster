#include "transparent.h"

long lane_vtake(int n, ...)
{
    __builtin_va_list ap;
    __builtin_va_start(ap, n);
    union lane_arg arg = __builtin_va_arg(ap, union lane_arg);
    __builtin_va_end(ap);
    return n + (long)arg.xy.x;
}

long lane_call_c(int n)
{
    union lane_arg arg;
    arg.xy.x = 1.5f;
    arg.xy.y = 2.5f;
    return lane_vtake(n, arg) + lane_take(arg.xy);
}
