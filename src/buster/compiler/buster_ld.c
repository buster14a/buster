// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Standalone thin linker executable hosting the foreign linker directly.
// Avoids mapping and advising the full compiler executable for link-foreign invocations.

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <stdint.h>
#include <inttypes.h>
#include <stdbool.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <limits.h>
#include <assert.h>
#include <errno.h>
#include <time.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>

#include "host_isa.h"
#include "buster/compiler/string8.h"

#define BUSTER_COMPILE_TIME_STRING_LENGTH(literal) (sizeof(literal) - 1)
#define BUSTER_S8_INIT(literal) { literal, BUSTER_COMPILE_TIME_STRING_LENGTH(literal) }
#define BUSTER_S8(literal) ((String8)BUSTER_S8_INIT(literal))
#define BUSTER_LINKER_ENTRY static

// buster-ld links standalone rather than with main.c's units; do not emit extern ASan references to main.c's tables.
#ifdef BUSTER_EXECUTABLE_UNIT
#undef BUSTER_EXECUTABLE_UNIT
#endif

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-function"
#include "buster/compiler/x86_64_encoder.c"
#pragma clang diagnostic pop

#include "buster/compiler/lane.c"
#include "buster/compiler/link.c"
#include "buster/compiler/object_writer.c"
#include "buster/compiler/import.c"
#include "buster/compiler/runtime.c"
#include "buster/compiler/bind.c"
#include "buster/compiler/executable.c"
#include "buster/compiler/dynamic.c"
#include "buster/compiler/inflate.c"
#include "buster/compiler/foreign.c"
#include "buster/compiler/foreign_unwind.c"
#include "buster/compiler/foreign_gc.c"
#include "buster/compiler/foreign_link.c"
#include "buster/compiler/foreign_gc_link.c"
#include "buster/compiler/foreign_unwind_dedup.c"
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-function"
#include "buster/compiler/foreign_unwind_dedup_link.c"
#pragma clang diagnostic pop
#include "buster/compiler/foreign_strings.c"
#include "buster/compiler/foreign_strings_link.c"
#include "buster/compiler/foreign_driver.c"
#include "buster/compiler/main_response.c"

#if defined(BUSTER_HOST_STATIC) && BUSTER_HOST_STATIC
void __wrap___register_frame_info(const void* begin, void* object);
void* __wrap___deregister_frame_info(const void* begin);

void __wrap___register_frame_info(const void* begin, void* object)
{
    (void)begin;
    (void)object;
}

void* __wrap___deregister_frame_info(const void* begin)
{
    (void)begin;
    return NULL;
}
#endif

int main(int argc, char** argv)
{
    int result = 1;
    arena_limits_fix();
    arena_page_policy(getenv("BUSTER_HUGE_PAGES"), true);
    if (main_response_expand(&argc, &argv))
    {
        const bool has_subcommand = argc > 1 && strcmp(argv[1], "link-foreign") == 0;
        const int count = has_subcommand ? argc - 2 : (argc > 1 ? argc - 1 : 0);
        char** const arguments = has_subcommand ? argv + 2 : (argc > 1 ? argv + 1 : argv);
        result = run_foreign_link(count, arguments);
        lane_exit_helper_start();
    }
    return result;
}
