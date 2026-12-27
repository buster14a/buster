#include "dead_pre.h"
int d3(int x)
{
    if (0) x += dead_small(x);
    x += dead_call(x);
    return x > 3 ? dead_object : x;
}
