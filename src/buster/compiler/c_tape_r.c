// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The tape path's reporting variant (#4403, #3817's step 4): c_tape.c's unit compiled a fourth time, with
// BUSTER_TAPE_REPORT set. Its front gives each token of a window its place in the text and the inclusion it came from
// (front_report_*), and its generator says the warnings c_tape_report.c knows where the plain unit leaves for them,
// then goes on to the object the plain unit writes under -w. A compile with nothing to say runs the plain unit, whose
// code has none of this; this one's entry is c_tape_try_compile_r (c_tape.h), which the driver calls for a unit the
// plain one left with CTapeRequest.out_bail_reportable set.

#define BUSTER_TAPE_REPORT 1

#include "buster/compiler/c_tape.c"
