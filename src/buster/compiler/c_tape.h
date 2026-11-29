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

// The path's tests (`build/compiler test-tape`).
int run_c_tape_tests(int argc, char** argv);

#endif
