// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The tape path (#3743): a one-core -c for a single C file, built for throughput. The front streams small windows of
// final tokens (AVX-512 lexing, interned identifiers, directives and macros done) that stay in the core's own caches,
// and the generator turns each window into x86-64 code as it arrives. It takes the direct path's request and answers
// as it does: a unit it doesn't compile leaves, with nothing written, for the paths behind it.

#ifndef BUSTER_C_TAPE_H
#define BUSTER_C_TAPE_H

#include "buster/compiler/c_direct.h"

// Returns 0 on success (object written), 1 on a clean bailout (nothing written: the caller runs the paths behind it),
// or -1 on a fatal output-file error (reported on stderr).
int c_tape_try_compile(const CDirectRequest* request);

// The same with the unit's debug information (-g): DWARF 5 sections in the object, whose code and data are what
// c_tape_try_compile writes. It is the path compiled a second time (c_tape_g.c), so that a compile without -g runs
// no code of it. docs/tape-path.md, "Debug information".
int c_tape_try_compile_g(const CDirectRequest* request);

// The tests' entry to that unit: a compile at the windows' sizes given (0: the front's own).
int c_tape_compile_g(const CDirectRequest* request, uint32_t window_tokens, uint32_t segment_tokens);

// The path's tests (`build/compiler test-tape`).
int run_c_tape_tests(int argc, char** argv);

// The paths' differential (c_paths_differential.c): every C file under the directories ARGV names compiled with -c by the
// full pipeline and by the paths under test, which must print what it prints; COMMAND names the command in its report.
// `test-tape --differential` and `test-direct --differential` (#3577, #3818).
int c_paths_differential(const char* command, int argc, char** argv);

#endif
