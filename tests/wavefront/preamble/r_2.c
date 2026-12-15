#include "p_line_fresh.h"




int p_unit_r2(void)
{
    return p_here_sink(P_HERE(), 2) + p_here_sink(P_HERE(), 0);
}
