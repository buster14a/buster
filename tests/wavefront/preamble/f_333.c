#include "p_assert.h"
int p_unit_f333(int v)
{
    return P_ASSERT(v > 333) + P_ASSERT(v < 99);
}
