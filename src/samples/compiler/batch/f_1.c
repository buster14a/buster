#include "p_assert.h"
int p_unit_f1(int v)
{
    return P_ASSERT(v > 1) + P_ASSERT(v < 99);
}
