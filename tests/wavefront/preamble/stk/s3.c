#include "stk_pre.h"
#undef STK_VAL
#define STK_VAL 777
double stk_fp_fn(double x, struct StkPair p) { return x + (double)(p.x + p.y + STK_VAL); }
int s3_fn(int k)
{
    int LOCAL_MAC = 5;
    return LOCAL_MAC + STK_VAL + STK_CHAIN(k) + stk_inl(k) + stk_ext_fn(k);
}
