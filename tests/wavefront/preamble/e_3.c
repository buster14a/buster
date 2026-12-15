#include "p_line_fs.h"
int p_unit_e3(void)
{
    return P_FS_AT + p_fs_sink(P_FS()) * 3;
}
