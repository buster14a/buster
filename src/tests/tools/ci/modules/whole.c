// A program's one file, which only the rules for such files look at.
#include "base.h"
#include "second.h"
#pragma clang attribute push(__attribute__((internal_linkage)), apply_to = any(function, variable(is_global)))
#include "state.h"
#include "hooks.h"
#pragma clang attribute pop
#include "second.c"
#pragma clang attribute push(__attribute__((internal_linkage)), apply_to = function)
#include "first.c"
#pragma clang attribute pop
#include "third.c"
