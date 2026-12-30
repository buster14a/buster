#include "va_comma.h"
#define B_RE_K 3
#include "va_comma_re.h"
#define B_M 55
const char* const u2_s1 = B_S(B_F(x, B_F(y)));
const char* const u2_s2 = B_S(B_F(x,));
int u2_run(int a)
{
    return B_LOG(1) + B_LOG(2, a, B_M) + B_LOGN(3) + B_RE_LOG(5, B_M);
}
