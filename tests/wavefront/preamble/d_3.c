#include "p_redef.h"
int p_unit_d3(void)
{
    return __GNUC_MINOR__ * 100 + (int)sizeof(p_size_t) * 10 + (int)sizeof(__SIZE_TYPE__) + 3;
}
