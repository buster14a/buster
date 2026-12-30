#include "stk_pre.h"
int s4_before(int k)
{
    struct StkLazy lz = { k, 1.5 };
    return STK_VAL + STK_SPLICE(lz.a) + stk_ext_fn(k) + stk_asm_fn(k);
}
#define STK_VAL 888
int s4_after(void) { return STK_VAL; }
