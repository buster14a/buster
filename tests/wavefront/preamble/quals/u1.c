#include "one.h"
extern const volatile int* const**** own_1;
void own_f1(const volatile int* const****, deep_t);
const char* u1(deep_t a, const volatile int* const**** b)
{
    const volatile int* const**** c = b;
    (void)a;
    (void)c;
    return IF_DEEP(IF(own_1, const volatile int* const****, IF(own_f1, void (*)(const volatile int* const****, deep_t), IF(a, deep_t, IF(&c, const volatile int* const*****, "quals right")))));
}
