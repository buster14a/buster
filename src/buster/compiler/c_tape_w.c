// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The tape path's -Wall variant (#4250, #4243's list 3): c_tape.c's unit compiled a fifth time, with BUSTER_TAPE_WALL
// set. Its hooks (c_tape_wall.h) run the checks of the warnings -Wall turns on (c_tape_wall.c), which leave the unit to
// the full pipeline wherever one could be printed; a unit they pass is the plain unit's object. A compile without
// -Wall runs the plain unit, whose code has none of this; this one's entry is c_tape_try_compile_w (c_tape.h), which
// the driver calls for a command whose warning options ask for -Wall.

#define BUSTER_TAPE_WALL 1

#include "buster/compiler/c_tape.c"
