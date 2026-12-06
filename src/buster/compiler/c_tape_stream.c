// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The tape path's stream variant (#3817's step 3, #4191): the path's files compiled a third time, with
// BUSTER_TAPE_STREAM set, so that the generator's reductions also write the typed stream Tier 1 reads
// (c_tape_stream.h has the hooks, c_tape_stream_sink.c what they write). The other two units (c_tape.c, which every
// plain -c runs, and c_tape_g.c) have none of it.
//
// Entry: c_tape_stream_compile (c_tape.h), which compiles a request's unit as the path does and hands over its
// functions' streams and its symbols' names in place of an object. This slice's reader is test-tape-stream
// (c_tape_stream_test.c), which compares each stream with the lowering's; --tier1 reads them in a later one.

#define _GNU_SOURCE
#define BUSTER_TAPE_STREAM 1

#include "buster/compiler/c_tape.h"

// The reader of the unit being compiled on this thread (c_tape_stream_compile's), which the sink asks.
static __thread const CTapeStreamReader* tape_stream_reader;

#include "buster/compiler/c_tape_base.c"
#include "buster/compiler/c_tape_front.c"
#include "buster/compiler/c_tape_pipe.c"

// As c_tape.c: nothing below names a tape's own identifier table, the front's state or the way to it from a tape, so
// that the sink reads the generator's tape as a piped compile's generator must (c_tape_pipe.c's contract).
#pragma GCC poison idents TapeFront tape_front_of

#include "buster/compiler/c_tape_cc.c"
#include "buster/compiler/c_tape_stream_sink.c"

#include <stdio.h>

// The address space every table of a compile is carved from, as c_tape.c's.
#define BUSTER_TAPE_STREAM_RESERVATION (UINT64_C(1) << 34)

// A symbol's linkage as the hand-over gives it (BUSTER_C_TAPE_SYMBOL_*).
static uint8_t tape_stream_symbol_flags(const TapeObjSym* sym)
{
    return (uint8_t)(((sym->flags & BUSTER_TAPE_SYM_DEFINED) != 0 ? BUSTER_C_TAPE_SYMBOL_DEFINED : 0u) | ((sym->flags & BUSTER_TAPE_SYM_STATIC) != 0 ? BUSTER_C_TAPE_SYMBOL_INTERNAL : 0u) |
                     ((sym->flags & BUSTER_TAPE_SYM_HIDDEN) != 0 ? BUSTER_C_TAPE_SYMBOL_HIDDEN : 0u) | ((sym->extra_flags & BUSTER_TAPE_SYM_PROTECTED) != 0 ? BUSTER_C_TAPE_SYMBOL_PROTECTED : 0u) |
                     ((sym->flags & BUSTER_TAPE_SYM_WEAK) != 0 ? BUSTER_C_TAPE_SYMBOL_WEAK : 0u) | ((sym->flags & BUSTER_TAPE_SYM_FUNCTION) != 0 ? BUSTER_C_TAPE_SYMBOL_FUNCTION : 0u) |
                     (sym->tls != 0 ? BUSTER_C_TAPE_SYMBOL_THREAD_LOCAL : 0u));
}

// A symbol's name: its identifier's spelling, or the name the generator made for it.
static const char* tape_stream_symbol_name(const TapeCompiled* compiled, const TapeObjSym* sym, uint32_t* length)
{
    const char* name = "";
    *length = 0;
    if ((sym->flags & BUSTER_TAPE_SYM_SECTION) != 0)
    {
    }
    else if (sym->name == 0 && sym->ident != 0)
    {
        name = tape_ident_text(compiled->identifiers, sym->ident);
        *length = tape_ident_length(compiled->identifiers, sym->ident);
    }
    else if (sym->name != 0)
    {
        name = (const char*)compiled->names + sym->name;
        *length = (uint32_t)strlen(name);
    }
    return name;
}

int c_tape_stream_compile(const CTapeRequest* request, const CTapeStreamReader* reader, CTapeStreamUnit* unit)
{
    int status = 1;
    TapeArena arena = { 0 };
    const char* bail = NULL;
    // (The path's parts this variant has no use for: an object's file or its bytes for a link, the tests' windows, a
    // dependency rule, the front on a thread of its own.)
    (void)tape_object_write;
    (void)tape_object_copy;
    (void)tape_front_window;
    (void)tape_front_dependencies;
    (void)tape_pipe_open;
    (void)tape_pipe_close;
    if (unit != NULL)
    {
        memset(unit, 0, sizeof(*unit));
    }
    if (request != NULL && unit != NULL && request->input_path != NULL && tape_arena_init(&arena, BUSTER_TAPE_STREAM_RESERVATION))
    {
        arena.huge_way = BUSTER_TAPE_HUGE_NONE;
        Tape tape = { 0 };
        if (tape_front_open(&tape, &arena, request))
        {
            TapeCompiled compiled;
            tape_stream_reader = reader;
            const bool compiled_ok = tape_cc_compile(&tape, &arena, request, &compiled) && tape.bail == NULL;
            tape_stream_reader = NULL;
            if (compiled_ok)
            {
                // The names are copied: the front's tables go with it.
                const TapeStream* const stream = compiled.stream;
                const uint32_t function_count = stream != NULL ? stream->function_count : 0u;
                uint64_t bytes = 0;
                for (uint32_t i = 1; i < compiled.sym_count; i += 1)
                {
                    uint32_t length = 0;
                    (void)tape_stream_symbol_name(&compiled, compiled.syms + i, &length);
                    bytes += (uint64_t)length + 1u;
                }
                const uint8_t** const names = (const uint8_t**)tape_arena_span(&arena, ((uint64_t)compiled.sym_count + 1u) * sizeof(uint8_t*));
                uint32_t* const lengths = (uint32_t*)tape_arena_span(&arena, ((uint64_t)compiled.sym_count + 1u) * 4u);
                uint8_t* const text = (uint8_t*)tape_arena_span(&arena, bytes + 1u);
                uint8_t* const symbol_flags = (uint8_t*)tape_arena_span(&arena, (uint64_t)compiled.sym_count + 1u);
                if (names != NULL && lengths != NULL && text != NULL && symbol_flags != NULL)
                {
                    uint64_t at = 0;
                    names[0] = text;
                    lengths[0] = 0;
                    symbol_flags[0] = 0;
                    for (uint32_t i = 1; i < compiled.sym_count; i += 1)
                    {
                        uint32_t length = 0;
                        const char* const name = tape_stream_symbol_name(&compiled, compiled.syms + i, &length);
                        memcpy(text + at, name, length);
                        text[at + length] = 0;
                        names[i] = text + at;
                        lengths[i] = length;
                        symbol_flags[i] = tape_stream_symbol_flags(compiled.syms + i);
                        at += (uint64_t)length + 1u;
                    }
                    CTapeStreamFunction* const functions = stream != NULL ? stream->functions : NULL;
                    for (uint32_t f = 0; f < function_count; f += 1)
                    {
                        functions[f].name = names[functions[f].symbol];
                        functions[f].name_length = lengths[functions[f].symbol];
                    }
                    unit->functions = functions;
                    unit->function_count = function_count;
                    unit->symbol_names = names;
                    unit->symbol_name_lengths = lengths;
                    unit->symbol_flags = symbol_flags;
                    unit->symbol_count = compiled.sym_count;
                    status = 0;
                }
                else
                {
                    bail = "the stream's names don't fit the reservation";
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
        if (status == 0)
        {
            unit->memory = arena.base;
            unit->memory_bytes = arena.size;
        }
        else
        {
            tape_arena_destroy(&arena);
        }
    }
    if (status != 0 && request != NULL && request->out_bail_reason != NULL)
    {
        *request->out_bail_reason = bail;
    }
    return status;
}

void c_tape_stream_release(CTapeStreamUnit* unit)
{
    if (unit != NULL && unit->memory != NULL)
    {
        (void)munmap(unit->memory, unit->memory_bytes);
        memset(unit, 0, sizeof(*unit));
    }
}
