#define B_TAG 99
#include "va_comma.h"
#define B_RE_K 7
#include "va_comma_re.h"
const char* const u3_s1 = B_S(B_GN(p, B_GN(q, r)));
int u3_run(int a)
{
    return B_LOG(1) + B_LOG(2, a) + B_LOGN(3, a, 8) + B_RE_LOG(6, a);
}
