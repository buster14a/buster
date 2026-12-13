#include "p_line.h"

int p_unit_l3(void)
{
    int r = 0;




    r += p_line_sink(P_WHERE());
    return r + p_line_sink(P_WHERE()) + 3;
}
