#include "one.h"
typedef int own_t[8];

extern own_t* own_8;
// u9.c has these two the other way round, so what this unit leaves behind would reach into that one's function. It changes nothing
// else of the header's, so the preamble stays in the engine and isn't copied back.
static inline int own_before(void)
{
    return sizeof(*(1 ? bare_e : (int (*)[8])0));
}
extern int (*bare_e)[5];
void own_f8(own_t*, enum second (*)[3], late_t);
int* link_8(int which)
{
    return which ? &weak_e : &hidden_e;
}
int late_8(void)
{
    return own_before() * 1000000 + bare_before() * 10000 + early_before() * 100 + early_after();
}
long deep_8(deep* d, int i)
{
    return ********d[0][i];
}
EITHER(8)
const char* u8(own_t* a)
{
    own_t* b = a;
    (void)b;
    return IF_ROWS(IF(own_8, own_t*, IF(own_f8, void (*)(own_t*, enum second (*)[3], enum late*), CHECK(_Generic(late_e, unsigned*: 0, unsigned long*: 0, int*: 0, default: 1), CHECK(_Generic(((struct late_s*)0)->m, unsigned*: 0, unsigned long*: 0, int*: 0, default: 1), CHECK(_Generic(late_f(0), unsigned*: 0, unsigned long*: 0, int*: 0, default: 1), CHECK(sizeof(*(1 ? bare_e : (int (*)[5])0)) == 20 && sizeof(*none_e) == 0, "rows right")))))));
}
