// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The tape path's translation unit (#3743): a one-core -c for a single C file, built for throughput. It owns
// c_tape_base.c (the contract), c_tape_front.c (bytes to windows of final tokens) and c_tape_cc.c (windows to x86-64
// code and the object) privately, so that the three compile and inline as one unit and their symbols stay local;
// and c_tape_pipe.c, which runs the front on a thread of its own where a compile asks for that.
//
// Entry point: c_tape_try_compile, which takes the direct path's request and answers as c_direct_try_compile does.
// docs/tape-path.md has the design and its measurements.
//
// c_tape_g.c is this unit again with BUSTER_TAPE_DWARF set: the path with its debug information's hooks compiled in,
// whose entry is c_tape_try_compile_g. This unit, which every compile without -g runs, has none of them.

#define _GNU_SOURCE

#include "buster/compiler/c_tape.h"

#include "buster/compiler/c_tape_base.c"
#include "buster/compiler/c_tape_front.c"
#include "buster/compiler/c_tape_pipe.c"
#include "buster/compiler/c_tape_cc.c"

#include <stdio.h>
#include <sys/stat.h>

// The address space every table of a compile is carved from. Nothing of it costs anything until a page is written.
#define BUSTER_TAPE_RESERVATION (UINT64_C(1) << 34)
// The main file's size from which the unit's large tables are of huge pages (tape_arena_span_huge).
#define BUSTER_TAPE_LARGE_UNIT (UINT64_C(1) << 18)

static bool c_tape_default_output_path(const char* input_path, char* buffer, size_t capacity)
{
    bool ok = false;
    if (input_path != NULL && input_path[0] != '\0')
    {
        const char* base = strrchr(input_path, '/');
        base = base != NULL ? base + 1 : input_path;
        const char* const dot = strrchr(base, '.');
        const size_t stem = dot != NULL && dot > base ? (size_t)(dot - base) : strlen(base);
        if (stem > 0 && stem + 3u <= capacity)
        {
            memcpy(buffer, base, stem);
            memcpy(buffer + stem, ".o", 3);
            ok = true;
        }
    }
    return ok;
}

// The compile. `window_tokens` and `segment_tokens` are the tests' (0: the front's own sizes): a unit's object must
// not depend on where its tokens fall in the windows.
#if BUSTER_TAPE_DWARF
int c_tape_compile_g(const CDirectRequest* request, uint32_t window_tokens, uint32_t segment_tokens)
#else
static int c_tape_compile(const CDirectRequest* request, uint32_t window_tokens, uint32_t segment_tokens)
#endif
{
    int status = 1;
    char default_output[1024];
    const char* output = request != NULL ? request->output_path : NULL;
    bool ready = request != NULL && request->input_path != NULL;
    if (ready && output == NULL)
    {
        ready = c_tape_default_output_path(request->input_path, default_output, sizeof(default_output));
        output = default_output;
    }
    // What the path doesn't do yet leaves at once: a dependency rule's records. (The driver then gives the unit to
    // the direct path, which writes them; a unit this path read and left it gives to the full pipeline.)
    if (ready && request->dependencies != NULL)
    {
        ready = false;
        if (request->out_bail_reason != NULL)
        {
            *request->out_bail_reason = "a dependency rule's records, which the path doesn't write";
        }
    }
    TapeArena arena = { 0 };
    if (ready && tape_arena_init(&arena, BUSTER_TAPE_RESERVATION))
    {
        struct stat status_of_input;
        arena.huge_way = request->avoid_huge_pages ? BUSTER_TAPE_HUGE_NONE : tape_huge_way();
        arena.huge = !request->avoid_huge_pages && stat(request->input_path, &status_of_input) == 0 && (uint64_t)status_of_input.st_size >= BUSTER_TAPE_LARGE_UNIT;
        arena.piped = request->tape_pipe;
        Tape tape = { 0 };
        const char* bail = NULL;
        if (tape_front_open(&tape, &arena, request))
        {
            if (window_tokens != 0)
            {
                tape_front_window(&tape, window_tokens, segment_tokens, false);
            }
            if (request->mark_stage != NULL)
            {
                request->mark_stage(request->clock_context, request->stage_setup);
            }
            // Where asked, and the compile may run on two CPUs, the front on a thread of its own: the generator
            // reads the pipe's view of the tape then (c_tape_pipe.c).
            Tape* const view = request->tape_pipe ? tape_pipe_open(&tape, &arena) : NULL;
            TapeCompiled compiled;
            bool compiled_ok = tape_cc_compile(view != NULL ? view : &tape, &arena, request, &compiled);
            if (view != NULL)
            {
                tape_pipe_close(view, request->out_pipe_windows);
            }
            compiled_ok = compiled_ok && tape.bail == NULL;
            if (request->mark_stage != NULL)
            {
                // One stage: the front's work happens inside the generator's pulls, or beside them.
                request->mark_stage(request->clock_context, request->stage_codegen);
            }
            if (compiled_ok)
            {
                status = tape_object_write(&compiled, output) == 0 ? 0 : -1;
                if (request->mark_stage != NULL)
                {
                    request->mark_stage(request->clock_context, request->stage_object_write);
                }
                if (request->out_token_count != NULL)
                {
                    *request->out_token_count = (uint32_t)tape.tokens;
                }
            }
            else
            {
                bail = tape.bail != NULL ? tape.bail : "the tape path's generator refused the unit";
            }
            tape_front_close(&tape);
        }
        else
        {
            bail = tape.bail != NULL ? tape.bail : "the tape path's front could not start";
        }
        if (status == 1 && request->out_bail_reason != NULL)
        {
            *request->out_bail_reason = bail;
        }
        if (request->release || status != 0)
        {
            tape_arena_destroy(&arena);
        }
    }
    return status;
}

#if BUSTER_TAPE_DWARF
int c_tape_try_compile_g(const CDirectRequest* request)
{
    return c_tape_compile_g(request, 0, 0);
}
#else
int c_tape_try_compile(const CDirectRequest* request)
{
    return c_tape_compile(request, 0, 0);
}

#include "buster/compiler/c_tape_test.c"
#endif
