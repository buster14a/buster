#include "va_comma.h"
#define B_RE_K 3
#include "va_comma_re.h"
const char* const u1_s1 = B_S(B_F(x, B_F(y)));
const char* const u1_s2 = B_S(B_GN(z, B_GN(1, 2)));
int u1_run(int a, int b)
{
    return B_LOG(1) + B_LOG(2, a, b) + B_LOGN(3, a) + B_RE_LOG(4, b);
}
