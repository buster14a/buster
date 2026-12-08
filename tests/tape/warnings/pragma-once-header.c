// #pragma once in an included header is quiet (#4333).
#include "pragma-once-header.h"
#include "pragma-once-header.h"
int g(void)
{
    return f();
}
