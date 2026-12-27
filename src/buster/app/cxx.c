// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// buster-cxx, the C++ driver of the wavefront engine (#6135, docs/cxx-rust-frontends.md). It reads a unit's text into
// its tape and says so; it can't compile one yet. Its options are the C drivers' (compiler/cli.c) with C++'s dialects,
// and
//
//   --text        stop after the text: the exit status says whether it could be read
//   --tokens      print the tape, a token a line, for tests/compiler/cxx/check.c (compiler/cxx/print.c has the format)
//   --index       build the index of the declarations too, as --unchecked will, and stop
//   --declarations    print it, a row a line
//
// The engine is compiled into this file with BUSTER_WF_CXX. Its C lowering comes with it, and a C++ unit never reaches it.
#define BUSTER_WF_CXX 1
#define BUSTER_WF_NO_BAKED_PREDEFS 1
#ifndef BUSTER_WF_ENABLE_TRACE
#define BUSTER_WF_ENABLE_TRACE 0
#endif
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-function"
#pragma clang diagnostic ignored "-Wunused-const-variable"
#pragma clang diagnostic ignored "-Wunused-variable"
#include <buster/compiler/unit.c>
#pragma clang diagnostic pop
#define BUSTER_WF_CC_TOOL "buster-cxx"
#if __has_feature(address_sanitizer)
static int wf_cc_main(int argc, char** argv);
#else
#include "cc_start.c"
#endif
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-function"
#include <buster/compiler/cli.c>
#pragma clang diagnostic pop
#include <buster/compiler/cxx/print.c>

// The engine's setup for a unit of some size. A C++ unit's size is its headers', so it is the one for large units: on X0's 17
// it takes 10% fewer user cycles than the medium one, 17% fewer kernel cycles and a seventh of the page faults.
#ifndef BUSTER_WF_CXX_INIT
#define BUSTER_WF_CXX_INIT BUSTER_WF_INIT_UNITY
#endif

static WfEngine eng;
static WfCli wf_cxx_cli;

// app/cc.c has the reason for these.
void __wrap___register_frame_info(const void* begin, void* object);
void* __wrap___deregister_frame_info(const void* begin);

void __wrap___register_frame_info(const void* begin, void* object)
{
    BUSTER_UNUSED(begin);
    BUSTER_UNUSED(object);
}

void* __wrap___deregister_frame_info(const void* begin)
{
    BUSTER_UNUSED(begin);
    return NULL;
}

// The driver: entered by wf_cc_start before glibc has initialised, or by main after it has (app/cc_start.c).
static int wf_cc_main(int argc, char** argv)
{
    WfCli* const cli = &wf_cxx_cli;
    uint32_t tile_target = 0u;
    bool print_tokens = false;
    bool print_declarations = false;
    bool text_only = false;
    bool index = false;
    cli->tool = BUSTER_WF_CC_TOOL;
    cli->dialect = CXX_DIALECT_GNU17;
    for (int i = 1; i < argc; i += 1)
    {
        const char* const a = argv[i];
        if (strcmp(a, "--tile-target") == 0 && i + 1 < argc)
        {
            i += 1;
            tile_target = (uint32_t)strtoul(argv[i], NULL, 10);
        }
        else if (strcmp(a, "--tokens") == 0)
        {
            print_tokens = true;
        }
        else if (strcmp(a, "--declarations") == 0)
        {
            print_declarations = true;
        }
        else if (strcmp(a, "--index") == 0)
        {
            index = true;
        }
        else if (strcmp(a, "--text") == 0)
        {
            text_only = true;
        }
        else
        {
            wf_cli_take(cli, argc, argv, &i);
        }
    }
    int result = 1;
    if (!wf_cli_check(cli))
    {
        fprintf(stderr, "usage: buster-cxx [-std=c++NN] [-nostdinc] [-nostdinc++] [-I dir] [-D NAME[=VAL]] [-U NAME] {--text | --tokens | --index | --declarations} input.cpp\n");
    }
    else if (cli->manifest_path != NULL || cli->in_count != 1u)
    {
        fprintf(stderr, "buster-cxx: error: one input file at a time\n");
    }
    else
    {
        cxx_set_dialect(&eng, cli->dialect);
        // Twice C's address space, for the larger tables that Boost's macros need. Only what a unit fills is ever supplied.
        if (!wf_engine_init_ex(&eng, BUSTER_WF_SLAB_BYTES * 2u, BUSTER_WF_INIT_ALREADY_ZERO | (BUSTER_WF_CXX_INIT)))
        {
            fprintf(stderr, "fatal error: wavefront engine init failed\n");
        }
        else
        {
            wf_cli_apply(cli, &eng);
            eng.tile_target = tile_target;
            eng.raw_bytes_cap = 0u; // a list of numbers stays tokens
            const bool read = wf_read_source_into_slab(&eng, cli->in_files[0]) && wf_compile_memory(&eng, false);
            if (!read)
            {
                fprintf(stderr, "fatal error: wavefront compile failed (%s): %s\n", cli->in_files[0], eng.fail_reason != NULL ? eng.fail_reason : "memory/io");
            }
            else if (print_tokens)
            {
                result = cxx_print_tokens(&eng) ? 0 : 1;
            }
            else if (print_declarations || index)
            {
                const bool indexed = cxx_index_unit(&eng);
                const bool printed = !print_declarations || cxx_print_declarations(&eng);
                if (!indexed)
                {
                    fprintf(stderr, "fatal error: %u declarations of %s can't be read%s%s\n", eng.cxx.index_refused, cli->in_files[0], eng.failed ? ": " : "", eng.failed && eng.fail_reason != NULL ? eng.fail_reason : "");
                }
                result = indexed && printed ? 0 : 1;
            }
            else if (text_only)
            {
                result = 0;
            }
            else
            {
                fprintf(stderr, "buster-cxx: error: C++ can't be compiled yet (#6135): %s has %u tokens\n", cli->in_files[0], eng.cxx.tape.count);
            }
        }
    }
    return result;
}

#if __has_feature(address_sanitizer)
// app/cc_start.c's string functions read whole blocks of 64 bytes, so a build with ASan starts as any program does.
int main(int argc, char** argv)
{
    return wf_cc_main(argc, argv);
}
#endif
