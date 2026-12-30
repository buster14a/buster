#include "stk_pre.h"
int s5_fn(int k)
{
    struct StkPair pr = { 1, k };
    return STK_VAL + STK_SPLICE(k) + stk_inl(k) + (int)stk_fp_fn(1.0, pr);
}
