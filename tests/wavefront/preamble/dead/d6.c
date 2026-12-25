#include "dead_pre.h"
int d6(int x)
{
    return dead_small(x) + dead_object + (int)dead_other(dead_pairs);
}
