#include "one.h"
enum own { OWN_A = -3 }; typedef enum own own_t;
enum late { LATE_A = 1L << 33 };
extern own_t* own_1;
extern int (*bare_e)[3];
void own_f1(own_t*, enum second (*)[3], late_t);
int* link_1(int which)
{
    return which ? &weak_e : &hidden_e;
}
int late_1(void)
{
    return bare_before() * 10000 + early_before() * 100 + early_after();
}
long deep_1(deep* d, int i)
{
    return ********d[0][i];
}
EITHER(1)
const char* u1(own_t* a)
{
    own_t* b = a;
    (void)b;
    return IF_ROWS(IF(own_1, own_t*, IF(own_f1, void (*)(own_t*, enum second (*)[3], enum late*), CHECK(_Generic(own_1, int*: 1, default: 0) && sizeof(*late_e) == 8 && sizeof(*late_f(late_e)) == 8, IF(((struct late_s*)0)->m, unsigned long*, CHECK(sizeof(*bare_e) == 12 && sizeof(*none_e) == 0, "rows right"))))));
}
