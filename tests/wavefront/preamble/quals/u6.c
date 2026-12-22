#include "two.h"
extern const volatile int* restrict**** own_6;
void own_f6(const volatile int* restrict****, deep_t);
const char* u6(deep_t a, const volatile int* restrict**** b)
{
    const volatile int* restrict**** c = b;
    (void)a;
    (void)c;
    return IF_DEEP(IF(own_6, const volatile int* restrict****, IF(own_f6, void (*)(const volatile int* restrict****, deep_t), IF(a, deep_t, IF(&c, const volatile int* restrict*****, "quals right")))));
}
