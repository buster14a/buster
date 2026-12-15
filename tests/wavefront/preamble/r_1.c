#include "p_line_fresh.h"


int p_unit_r1(void)
{
    return p_here_sink(P_HERE(), 1) + p_here_sink(P_HERE(), 0);
}
