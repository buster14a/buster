// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The tape path's reporting variant with debug information (#4613, #3817's step 4): c_tape.c's unit compiled a
// seventh time, with both BUSTER_TAPE_REPORT and BUSTER_TAPE_DWARF set. Its front keeps each token's place in the
// text and its line and file, its generator says the warnings c_tape_report.c knows where the plain unit leaves
// for them and writes the unit's DWARF (c_tape_dwarf.c) as it compiles, then the object c_tape_try_compile_g
// writes under -w. Its entry is c_tape_try_compile_rg (c_tape.h), which the driver calls for a -g unit the -g
// unit left with CTapeRequest.out_bail_reportable set. Like the -Wall variant that reports (c_tape_wr.c) it keeps
// no lane's cache; a compile without -g, and every -g compile with nothing to say, runs the plain or the -g unit
// alone, whose code has none of the other's.

#define BUSTER_TAPE_REPORT 1
#define BUSTER_TAPE_DWARF 1

#include "buster/compiler/c_tape.c"
