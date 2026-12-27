// The module `hooks` in an area of its own, which may use nothing of `low` without a line.
#pragma once
#include "base.h"

static inline int hooks_value(const Base* base)
{
    return base != 0;
}
