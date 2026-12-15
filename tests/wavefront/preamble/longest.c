#include <p_ab.h>
#include "p_cond.h"
#include <p_once.h>
int longest(void) { return sizeof(p_cond_b_t) + sizeof(p_once_t) + __LINE__; }
