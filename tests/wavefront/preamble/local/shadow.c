#include <p_ab.h>
#include "p_cond.h"
#include <p_once.h>
int shadow(void) { return sizeof(p_local_t) + __LINE__; }
