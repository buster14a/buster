#include "dead_pre.h"
extern int own_2(int);
int d2(int x)
{
    if (sizeof(dead_pair) == 4) x += own_2(x) + (int)dead_other(dead_pairs);
    return x + DEAD_B;
}
