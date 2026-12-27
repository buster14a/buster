// The module `state`: a structure that all share, one of whose fields belongs to `second`.
#pragma once
#include "base.h"

typedef struct State State;
struct State
{
    int early;
    int shared;
    int late;
    Base base;
    int list[4];
    int* behind;
    Base many[3];
    State* next;
};
