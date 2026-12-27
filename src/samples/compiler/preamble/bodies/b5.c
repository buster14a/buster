#include "open.h"
enum open
{
    OPEN_A = 1L << 40,
};
long b5(void)
{
    return open_f() + *open_g(open_e) + open_v + sizeof(open_f());
}
