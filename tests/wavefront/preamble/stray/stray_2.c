#include "stray_pre.h"
#undef STRAY_DROP
#define STRAY_DROP(x) x
int stray_2_fn(void) { return STRAY_BODY; }
