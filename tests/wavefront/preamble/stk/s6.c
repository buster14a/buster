#include "stk_pre.h"
int s6_fn(int k)
{
    struct StkLazy lz = { STK_VAL, 3.0 };
    return lz.a + STK_CHAIN(k) + stk_inl(k) + stk_asm_fn(k);
}
