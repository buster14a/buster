#include "two.h"
extern int* const volatile**** own_4;
void own_f4(int* const volatile****, deep_t);
const char* u4(deep_t a, int* const volatile**** b)
{
    int* const volatile**** c = b;
    (void)a;
    (void)c;
    return IF_DEEP(IF(own_4, int* const volatile****, IF(own_f4, void (*)(int* const volatile****, deep_t), IF(a, deep_t, IF(&c, int* const volatile*****, "quals right")))));
}
