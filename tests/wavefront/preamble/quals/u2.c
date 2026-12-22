#include "two.h"
extern volatile int* restrict**** own_2;
void own_f2(volatile int* restrict****, deep_t);
const char* u2(deep_t a, volatile int* restrict**** b)
{
    volatile int* restrict**** c = b;
    (void)a;
    (void)c;
    return IF_DEEP(IF(own_2, volatile int* restrict****, IF(own_f2, void (*)(volatile int* restrict****, deep_t), IF(a, deep_t, IF(&c, volatile int* restrict*****, "quals right")))));
}
