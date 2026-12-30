// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// What other tests use of link.c.
#pragma once

#include <buster/base.h>
#include <buster/linker/link.h>

// Structures of later modules, of which this one only has pointers.
typedef struct LinkProgramOptions LinkProgramOptions;

uint64_t link_test_random(uint64_t* state);

uint32_t link_test_below(uint64_t* state, uint32_t bound);

bool link_test_same(const Link* a, const Link* b);

// The programs check's sets of options, from --seed and --functions: what each is called, and the directory
// --print-assembly writes its program to.
#define BUSTER_LINK_TEST_PROGRAMS 7
extern const char* const link_test_program_names[BUSTER_LINK_TEST_PROGRAMS];

void link_test_program_options(LinkProgramOptions* options, uint64_t seed, uint32_t functions);

int run_link_tests(int argc, char** argv);
