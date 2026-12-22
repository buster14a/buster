#include "mh.h"
#define const
#define M3_LONG_MACRO_OVER_TWENTY_FOUR_BYTES 17
int m3_a(const int x)
{
    int MH_TMP = 2;
    return x + MH_S + MH_TMP + M3_LONG_MACRO_OVER_TWENTY_FOUR_BYTES;
}
#undef const
#undef MH_S
#undef M3_LONG_MACRO_OVER_TWENTY_FOUR_BYTES
int m3_b(const int MH_S, int M3_LONG_MACRO_OVER_TWENTY_FOUR_BYTES)
{
    return MH_S + M3_LONG_MACRO_OVER_TWENTY_FOUR_BYTES + C1S;
}
