#include "one.h"
typedef struct { short s; } _Atomic own_t;

extern own_t* own_3;
void own_f3(own_t*, enum second (*)[3], late_t);
int* link_3(int which)
{
    return which ? &weak_e : &hidden_e;
}
int late_3(void)
{
    return bare_before() * 10000 + early_before() * 100 + early_after();
}
long deep_3(deep* d, int i)
{
    return ********d[0][i];
}
EITHER(3)
const char* u3(own_t* a)
{
    own_t* b = a;
    (void)b;
    return IF_ROWS(IF(own_3, own_t*, IF(own_f3, void (*)(own_t*, enum second (*)[3], enum late*), CHECK(_Generic(*own_3, own_t: 0, default: 1), CHECK(_Generic(((struct late_s*)0)->m, unsigned*: 0, unsigned long*: 0, default: 1), CHECK(sizeof(*(1 ? bare_e : (int (*)[5])0)) == 20 && sizeof(*none_e) == 0, "rows right"))))));
}
