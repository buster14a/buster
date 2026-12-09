// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The tape path's -Wall variant that reports (#4647): c_tape.c's unit compiled a sixth time, with both BUSTER_TAPE_WALL
// and BUSTER_TAPE_REPORT set. Its checks are the -Wall variant's (c_tape_wall.c), and where that one leaves for an
// unused parameter, this one says the warning at the body's end, as the full pipeline does; the reporting variant's
// families (c_tape_report.c) it says too. A unit the -Wall variant writes never runs it; its entry is
// c_tape_try_compile_wr (c_tape.h), which the driver calls for a unit the -Wall variant left with
// CTapeRequest.out_bail_reportable set.

#define BUSTER_TAPE_WALL 1
#define BUSTER_TAPE_REPORT 1

#include "buster/compiler/c_tape.c"
