// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The tape path's translation unit (#3743): a plain -c of a single C file (#3820), built for throughput. It owns
// c_tape_base.c (the contract), c_tape_front.c (bytes to windows of final tokens) and c_tape_cc.c (windows to x86-64
// code and the object) privately, so that the three compile and inline as one unit and their symbols stay local;
// and c_tape_pipe.c, which runs the front on a thread of its own where a compile asks for that.
//
// Entry point: c_tape_try_compile (c_tape.h), which compiles the driver's request or leaves it to the full pipeline.
// docs/tape-path.md has the design and its measurements.
//
// c_tape_g.c is this unit again with BUSTER_TAPE_DWARF set: the path with its debug information's hooks compiled in,
// whose entry is c_tape_try_compile_g. This unit, which every compile without -g runs, has none of them.
// c_tape_r.c is it again with BUSTER_TAPE_REPORT set (#4403): the reporting variant, whose entry is
// c_tape_try_compile_r, for a unit this one left for a warning that one says.

#define _GNU_SOURCE

#include "buster/compiler/c_tape.h"

#include "buster/compiler/c_tape_base.c"
#include "buster/compiler/c_tape_front.c"
#include "buster/compiler/c_tape_pipe.c"

// The generator's side of the pipe's contract (c_tape_pipe.c), held at compile time for everything after this line:
// the generator, the object's writer, the entry and the tests. In a piped compile the generator's tape is the pipe's
// view, whose own identifier table is empty and whose front is none: the unit's identifiers are Tape.names, and the
// front's state is its thread's until the generator takes the unit's last window. So no code below names a tape's own
// table (`idents`), the front's state (`TapeFront`) or the way to it from a tape (`tape_front_of`); a one-thread
// compile would pass with either, and only a piped one would read the wrong table or race with the front's thread.
#pragma GCC poison idents TapeFront tape_front_of

#include "buster/compiler/c_tape_cc.c"

#include <stdio.h>

// -S's pieces of the object are its image's iovecs, read as they are.
_Static_assert(sizeof(struct iovec) == sizeof(CTapePiece) && offsetof(struct iovec, iov_base) == offsetof(CTapePiece, bytes) &&
                   offsetof(struct iovec, iov_len) == offsetof(CTapePiece, size) && sizeof(((struct iovec*)0)->iov_len) == sizeof(uint64_t),
               "an iovec is a CTapePiece");

// The address space every table of a compile is carved from. Nothing of it costs anything until a page is written.
#define BUSTER_TAPE_RESERVATION (UINT64_C(1) << 34)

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
int c_tape_compile_g(const CTapeRequest* request, uint32_t window_tokens, uint32_t segment_tokens)
#elif BUSTER_TAPE_REPORT
int c_tape_compile_r(const CTapeRequest* request, uint32_t window_tokens, uint32_t segment_tokens)
#else
static int c_tape_compile(const CTapeRequest* request, uint32_t window_tokens, uint32_t segment_tokens)
#endif
{
    int status = 1;
    char default_output[1024];
    const char* output = request != NULL ? request->output_path : NULL;
    bool ready = request != NULL && request->input_path != NULL;
    if (ready && output == NULL && request->object_memory == NULL)
    {
        ready = c_tape_default_output_path(request->input_path, default_output, sizeof(default_output));
        output = default_output;
    }
    TapeArena arena = { 0 };
    if (ready && tape_arena_init(&arena, BUSTER_TAPE_RESERVATION))
    {
        // (Whether the unit is large, the front decides from the main file it opens.)
        arena.huge_way = request->avoid_huge_pages ? BUSTER_TAPE_HUGE_NONE :
                         (tape_huge_way_forced != BUSTER_TAPE_HUGE_NONE ? tape_huge_way_forced :
                          (request->huge_way != 0 ? request->huge_way : BUSTER_TAPE_HUGE_UNREAD));
        arena.huge = false;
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
            // Where asked, the front on a thread of its own: the generator reads the pipe's view of the tape
            // (c_tape_pipe.c), whose thread starts once the unit outlasts its first window, where the compile may run
            // on two CPUs (before the first, where a test asks). On single-threaded compiles, prime the first window
            // before reserving generator/ELF tables so unity builds whose tiny root file #includes megabytes of
            // headers/code promote arena.huge before .text/.rodata/bindings are allocated (#3743).
            // (The reporting variant reads each token's place beside it, which the pipe's windows don't carry: it
            // stays on one thread.)
            Tape* const view = request->tape_pipe && !BUSTER_TAPE_REPORT ? tape_pipe_open(&tape, &arena, request->tape_pipe_thread) : NULL;
            if (view == NULL)
            {
                (void)tape_refill(&tape, 0);
            }
            TapeCompiled compiled;
            bool compiled_ok = (view != NULL || tape.bail == NULL) && tape_cc_compile(view != NULL ? view : &tape, &arena, request, &compiled);
            // Whether it left for a warning the reporting variant says (#4403): the generator's word, on its own tape.
            tape.bail_reportable = !compiled_ok && (view != NULL ? view : &tape)->bail_reportable;
            if (view != NULL)
            {
                tape_pipe_close(view, request->out_pipe_windows);
            }
            compiled_ok = compiled_ok && tape.bail == NULL;
            if (compiled_ok && request->dependencies != NULL)
            {
                // -MD and its kin (#3820): the files the front read, before the object is written, as the full pipeline
                // publishes its rule after its object; a rule the callback can't take leaves the unit.
                uint32_t count = 0;
                const CTapeDependency* const files = tape_front_dependencies(&tape, &count);
                compiled_ok = files != NULL && request->dependencies(request->dependency_context, files, count);
                tape.bail = compiled_ok ? NULL : "a dependency rule the driver couldn't take";
            }
            if (compiled_ok && request->shown != NULL)
            {
                // -H (#4251): the files the main file's includes entered, for the driver to print once the unit is
                // the path's.
                uint32_t count = 0;
                const CTapeShown* const files = tape_front_shown(&tape, &count);
                compiled_ok = files != NULL && request->shown(request->shown_context, files, count);
                tape.bail = compiled_ok ? NULL : "-H's list the driver couldn't take";
            }
            if (request->mark_stage != NULL)
            {
                // One stage: the front's work happens inside the generator's pulls, or beside them.
                request->mark_stage(request->clock_context, request->stage_codegen);
            }
            if (compiled_ok)
            {
                // -S (#3817's step 2): the file's pieces (iovecs, CTapePiece's layout) to the driver's writer of its
                // text, which may still leave the unit; a link's unit (object_memory): its bytes in memory.
                const TapeElfImage* const image = compiled.image;
                status = request->object_sink != NULL ? request->object_sink(request->object_sink_context, (const CTapePiece*)image->vectors, image->vector_count, image->file_size, &bail) :
                         request->object_memory != NULL ? tape_object_copy(&compiled, request) :
                                                          tape_object_write(&compiled, output) == 0 ? 0 : -1;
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
        if (status == 1 && request->out_bail_reportable != NULL)
        {
            *request->out_bail_reportable = tape.bail_reportable;
        }
        if (request->release || status != 0)
        {
            tape_arena_destroy(&arena);
        }
    }
    return status;
}

#if BUSTER_TAPE_DWARF
int c_tape_try_compile_g(const CTapeRequest* request)
{
    return c_tape_compile_g(request, 0, 0);
}
#elif BUSTER_TAPE_REPORT
int c_tape_try_compile_r(const CTapeRequest* request)
{
    return c_tape_compile_r(request, 0, 0);
}
#else
int c_tape_try_compile(const CTapeRequest* request)
{
    return c_tape_compile(request, 0, 0);
}

#include "buster/compiler/c_tape_test.c"
#endif
