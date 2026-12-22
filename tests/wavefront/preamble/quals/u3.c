#include "one.h"
extern const int* volatile**** own_3;
void own_f3(const int* volatile****, deep_t);
const char* u3(deep_t a, const int* volatile**** b)
{
    const int* volatile**** c = b;
    (void)a;
    (void)c;
    return IF_DEEP(IF(own_3, const int* volatile****, IF(own_f3, void (*)(const int* volatile****, deep_t), IF(a, deep_t, IF(&c, const int* volatile*****, "quals right")))));
}
