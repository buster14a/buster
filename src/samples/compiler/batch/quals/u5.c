#include "one.h"
extern volatile int* const restrict**** own_5;
void own_f5(volatile int* const restrict****, deep_t);
const char* u5(deep_t a, volatile int* const restrict**** b)
{
    volatile int* const restrict**** c = b;
    (void)a;
    (void)c;
    return IF_DEEP(IF(own_5, volatile int* const restrict****, IF(own_f5, void (*)(volatile int* const restrict****, deep_t), IF(a, deep_t, IF(&c, volatile int* const restrict*****, "quals right")))));
}
