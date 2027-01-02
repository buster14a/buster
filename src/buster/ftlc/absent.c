// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Stands in for build/compiler's benchmarks in a build with ftlc, which leaves them out as Develop does: each is a program of one file whose names stay
// inside it by clang's `#pragma clang attribute`, which ftlc doesn't have.
#include <buster/tools/dev/benchmarks.h>

#include <buster/base.h>

#include <stdio.h>

static int ftlc_absent(const char* command)
{
    fprintf(stderr, "buster: %s isn't in a build with ftlc; build Release with clang\n", command);
    return 1;
}

#define BUSTER_FTLC_ABSENT(function, command) \
    int function(int argc, char** argv) \
    { \
        BUSTER_UNUSED(argc); \
        BUSTER_UNUSED(argv); \
        return ftlc_absent(command); \
    }
BUSTER_FTLC_ABSENT(run_lane_benchmark, "benchmark-lanes")
BUSTER_FTLC_ABSENT(run_import_benchmark, "benchmark-import")
BUSTER_FTLC_ABSENT(run_executable_benchmark, "benchmark-executable")
BUSTER_FTLC_ABSENT(run_foreign_benchmark, "benchmark-foreign")
BUSTER_FTLC_ABSENT(run_link_benchmark, "benchmark-link")
BUSTER_FTLC_ABSENT(run_floors_benchmark, "benchmark-floors")
