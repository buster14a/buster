#include "dead_pre.h"
static int own_4(int x)
{
    return x + dead_object;
}
int d4(int x)
{
    if (x > DEAD_D) dead_stop(x + own_4(x));
    dead_stop(0);
    return (int)dead_other(&dead_pairs[x]);
}
