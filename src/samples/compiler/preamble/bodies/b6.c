#include "open.h"
extern int seen_e __attribute__((weak));
int* b6(void)
{
    return &seen_e;
}
