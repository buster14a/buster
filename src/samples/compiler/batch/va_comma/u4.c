#include "va_comma.h"
#define B_RE_K 3
#include "va_comma_re.h"
int u4_first(int a)
{
    return B_LOG(1, a) + B_RE_LOG(2, a);
}
#undef B_TAG
#define B_TAG 42
#undef B_RE_K
#define B_RE_K 19
#include "va_comma_re.h"
int u4_second(int a)
{
    return B_LOG(1, a) + B_RE_LOG(2, a);
}
