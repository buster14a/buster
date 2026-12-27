#include "dead_pre.h"
int d1(int x)
{
    DEAD_IF(0, x += dead_call(x) + dead_object);
    return x + DEAD_A;
}
