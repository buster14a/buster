#include "p_line_fresh.h"






int p_unit_r3(void)
{
    return p_here_sink(P_HERE(), 3) + p_here_sink(P_HERE(), 0);
}
