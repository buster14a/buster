// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The benchmarks of build/compiler. Each is one file with the modules that it measures (src/buster/unity/), so that clang sees all of its code, as it does in the
// programs that ship.
#pragma once

int run_lane_benchmark(int argc, char** argv);
int run_import_benchmark(int argc, char** argv);
int run_executable_benchmark(int argc, char** argv);
int run_foreign_benchmark(int argc, char** argv);
int run_link_benchmark(int argc, char** argv);
int run_floors_benchmark(int argc, char** argv);
int run_floors_input_tests(void);
