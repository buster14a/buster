// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// What the files of `call_graph` share, and what its tests look at.
#pragma once

#include <buster/base.h>
#include <buster/string.h>
#include <buster/arena.h>
#include <buster/tools/dev/call_graph.h>

typedef struct CallGraphAllowed CallGraphAllowed;
struct CallGraphAllowed
{
    // The names of the component's functions, separated by single spaces, in any order. A component is allowed when its
    // functions' names are the entry's names, each as many times (static functions of the same name in two translation
    // units are named twice), so every translation unit's copy of the same static functions matches one entry, and a
    // cycle that grows is a new cycle.
    String8 functions;
    // An interim entry, for a component too large to list while it waits for its rewrite: it matches any component
    // that holds every function it names, whatever else the component holds. A new recursion that joins such a
    // component goes unreported, so each anchored entry names the issue that removes it.
    bool anchored;
};

typedef struct CallGraphInput CallGraphInput;
struct CallGraphInput
{
    // The name the report gives the translation unit, and its IR text.
    String8 name;
    String8 text;
};

typedef struct CallGraphResult CallGraphResult;
struct CallGraphResult
{
    // The report: a line for each problem in the IR, each cycle and each unused allowlist entry, then a summary line.
    String8 report;
    uint64_t function_count;
    // Calls of defined functions, one for each call instruction.
    uint64_t call_count;
    uint64_t cycle_count;
    uint64_t allowed_count;
    uint64_t unused_allowed_count;
    uint64_t problem_count;
    // Static variables that a command reaches in two translation units' copies (call_graph_check's split-state walk).
    uint64_t split_count;
    // The arena was too small for the graph or the report, which is then incomplete.
    bool full;
    // No problem, no cycle outside the allowlist, every entry used, no split variable, and the arena large enough.
    bool success;
};

// Checks the call graph of `inputs`' translation units against `allowed`. The report is pushed into `arena`, which the
// caller pops; the graph is built in a scratch arena.
CallGraphResult call_graph_check(Arena* arena, const CallGraphInput* inputs, uint32_t input_count, const CallGraphAllowed* allowed, uint64_t allowed_count);

bool call_graph_equal(String8 a, String8 b);

// ---------------------------------------------------------------------------------------------------------------------
// The command

// The arena holds the files and everything call_graph_check pushes; its pages are committed only as they are touched.
#define BUSTER_CALL_GRAPH_ARENA_CAPACITY (64ull << 30)
