#include "open.h"
extern int other_e __attribute__((weak));
int* b7(int which)
{
    return which ? &seen_e : &other_e;
}
