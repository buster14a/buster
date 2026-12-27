// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// What the Pin tool (tools/dev/memtrace_pin.cpp) writes and the harness (tools/dev/memtrace.c) reads: the record of one
// 64-byte line in one stage, and the counts both sides size their tables by. C and C++ both include it, so it holds
// plain C alone.
#pragma once

#include <stdint.h>

// WfStageId's nine stages (compiler/engine.h), then everything before the first stage mark: start-up, the command
// line, the engine's initialisation. tools/dev/memtrace_cc.c fails to compile when the engine's stages change.
#define BUSTER_WF_MEMTRACE_STAGES 10u
#define BUSTER_WF_MEMTRACE_STAGE_START 9u
// Address classes of the per-routine totals: 0 other, 1 stack, 2 image read-only, 3 image writable, 4 source arena.
#define BUSTER_WF_MEMTRACE_CLASSES 5u
// Instructions whose memory operand is the stack by definition: 0 direct call, 1 indirect call, 2 ret, 3 push, 4 pop.
#define BUSTER_WF_MEMTRACE_KINDS 5u
// The stage-marked driver's marks are reads of this many bytes (wf_perf_switch_cold with no counters); the harness
// leaves them out of the kernel's copies.
#define BUSTER_WF_MEMTRACE_MARK_BYTES 24u

typedef struct WfMemtraceLine WfMemtraceLine;
struct WfMemtraceLine
{
    uint64_t key; // (address >> 6) << 4 | stage
    uint64_t load_bytes;
    uint64_t store_bytes;
    uint64_t read_mask; // the line's bytes this stage loaded, one bit a byte
    uint64_t write_mask;
    uint32_t loads; // operations, counted in the line of their first byte
    uint32_t stores;
    uint32_t l1_fills; // line transfers into the modelled Zen 5 L1D (48 KiB, 12 ways)
    uint32_t l2_fills; // into L2 (1 MiB, 16 ways)
    uint32_t l3_fills; // into L3 (32 MiB, 16 ways): from memory, or a first touch
    uint32_t pad;
};
