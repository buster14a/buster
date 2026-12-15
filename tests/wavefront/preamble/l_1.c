#include "p_line.h"
int p_unit_l1(void)
{
    int r = p_line_sink(P_WHERE());
    return r + p_line_sink(P_WHERE()) + 1;
}
