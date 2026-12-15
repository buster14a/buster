#include "p_assert.h"
int p_unit_f22(int v)
{
    return P_ASSERT(v > 22) + P_ASSERT(v < 99);
}
