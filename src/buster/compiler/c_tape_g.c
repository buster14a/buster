// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The tape path with debug information (#3743): c_tape.c's unit compiled a second time, with BUSTER_TAPE_DWARF set.
// Everything -g needs is under that macro in the path's files: the front gives each token of a window its line and
// file, and the generator writes the unit's DWARF (c_tape_dwarf.c) as it compiles. A compile without -g runs the
// other unit, whose code has none of it; this one's entry is c_tape_try_compile_g (c_tape.h).

#define BUSTER_TAPE_DWARF 1

#include "buster/compiler/c_tape.c"
