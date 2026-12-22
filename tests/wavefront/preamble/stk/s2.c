#include "stk_pre.h"
#undef STK_VAL
#define LOCAL_MAC 99
struct LocalS { int m1; int m2; };
int stk_ext_fn(int x) { return x + LOCAL_MAC; }
double s2_fn(int k)
{
    int STK_VAL = k + 1;
    struct StkLazy lz = { STK_VAL, 2.5 };
    struct StkPair pr = { k, k + 2 };
    struct LocalS ls = { 3, 4 };
    int arr[7] = { 1, 2, 3, 4, 5, 6, 7 };
    return stk_fp_fn(lz.b + (double)STK_SPLICE(lz.a + ls.m1 + arr[2] + stk_inl(k)), pr);
}
