#include "two.h"
typedef long own_t __attribute__((aligned(2)));

extern own_t* own_2;
extern int (*bare_e)[4];
void own_f2(own_t*, enum second (*)[3], late_t);
int* link_2(int which)
{
    return which ? &weak_e : &hidden_e;
}
int late_2(void)
{
    return bare_before() * 10000 + early_before() * 100 + early_after();
}
long deep_2(deep* d, int i)
{
    return ********d[0][i];
}
EITHER(2)
const char* u2(own_t* a)
{
    own_t* b = a;
    (void)b;
    return IF_ROWS(IF(own_2, own_t*, IF(own_f2, void (*)(own_t*, enum second (*)[3], enum late*), CHECK(_Alignof(own_t) == 2 && _Alignof(*own_2) == 2, CHECK(_Generic(late_e, unsigned*: 0, unsigned long*: 0, int*: 0, default: 1), CHECK(sizeof(*bare_e) == 16 && sizeof(*none_e) == 0, "rows right"))))));
}
