#include "one.h"
enum own { OWN_A = 1L << 50 }; typedef enum own own_t;
enum late { LATE_A };
extern own_t* own_5;
extern int (*bare_e)[6];
void own_f5(own_t*, enum second (*)[3], late_t);
int* link_5(int which)
{
    return which ? &weak_e : &hidden_e;
}
int late_5(void)
{
    return bare_before() * 10000 + early_before() * 100 + early_after();
}
long deep_5(deep* d, int i)
{
    return ********d[0][i];
}
EITHER(5)
const char* u5(own_t* a)
{
    own_t* b = a;
    (void)b;
    return IF_ROWS(IF(own_5, own_t*, IF(own_f5, void (*)(own_t*, enum second (*)[3], enum late*), CHECK(_Generic(own_5, unsigned long*: 1, default: 0), IF(late_f, unsigned* (*)(unsigned*), IF(((struct late_s*)0)->m, unsigned*, CHECK(sizeof(*bare_e) == 24 && sizeof(*none_e) == 0, "rows right")))))));
}
