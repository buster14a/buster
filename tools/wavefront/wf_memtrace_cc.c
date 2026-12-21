// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// buster-wf-cc with stage marks, for tools/wavefront/wf_memtrace.c (#5687): wf_cc.c itself, compiled with the engine's
// trace hooks and a WfPerfStages that holds no counters, so every stage switch calls wf_perf_switch_cold with the new
// stage and the Pin tool reads it there. The objects are the lean driver's, byte for byte (the harness's --lean
// compares them); the marked driver retires about 0.1% more instructions and one 24-byte read() of /dev/zero a switch.
#define BUSTER_WF_ENABLE_TRACE 1
#include <buster/compiler/c_wavefront.c>
#include "wf_memtrace.h"

_Static_assert(WF_STG_COUNT == BUSTER_WF_MEMTRACE_STAGE_START, "wf_memtrace's stage table follows WfStageId");
_Static_assert((3u + 0u) * sizeof(uint64_t) == BUSTER_WF_MEMTRACE_MARK_BYTES, "a mark is wf_perf_switch_cold's read with no counters");

static WfPerfStages wf_memtrace_stages;
// The Pin tool checks each mark it read against the stage the engine stored; the harness finds this by name (nm).
__attribute__((used)) static uint32_t* const wf_memtrace_cur_stage = &wf_memtrace_stages.cur_stage;

// The engine's initialisation clears the engine, so the marks go on after it, at each of wf_cc.c's two calls.
static bool wf_memtrace_engine_init(WfEngine* eng, uint64_t slab_bytes, uint32_t init_flags)
{
    const bool result = wf_engine_init_ex(eng, slab_bytes, init_flags);
    if (result)
    {
        // wf_perf_switch_cold records the stage only with a readable descriptor; /dev/zero gives it its zeros.
        wf_memtrace_stages.fds[0] = open("/dev/zero", O_RDONLY);
        wf_memtrace_stages.num_events = 0u;
        wf_memtrace_stages.active = true;
        wf_memtrace_stages.cur_stage = WF_STG_COUNT;
        eng->perf_stages = &wf_memtrace_stages;
    }
    return result;
}

#define wf_engine_init_ex wf_memtrace_engine_init
#include "wf_cc.c"
