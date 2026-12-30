// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// benchmark-link and the modules that its helper makes programs with.
// One clang command builds it from this file, as Release does. In a modules build each .c file here is an object of its own (docs/structure.md, "Build").
// The attribute keeps everything inside the program, as `static` does, so clang sees no user outside.

#pragma clang diagnostic ignored "-Wunused-function"
#pragma clang diagnostic ignored "-Wundefined-internal"

#include <buster/system.h>
// The C library starts once in a process, so this state is the whole program's.
#include <buster/os.h>
// Its function is weak, since only some programs have it.
#include <buster/linker/inflate.h>

#pragma clang attribute push(__attribute__((internal_linkage)), apply_to = any(function, variable(is_global)))
#include <buster/base.h>
#include <buster/string.h>
#include <buster/arena.h>
#include <buster/arena_internal.h>
#include <buster/lane.h>
#include <buster/lane_internal.h>
#include <buster/exit_helper.h>
#include <buster/exit_helper_internal.h>
#include <buster/linker/link.h>
#include <buster/linker/link_internal.h>
#include <buster/linker/link_x86.h>
#include <buster/linker/import.h>
#include <buster/linker/import_internal.h>
#include <buster/linker/runtime.h>
#include <buster/linker/runtime_internal.h>
#include <buster/linker/runtime_paths.h>
#include <buster/linker/script.h>
#include <buster/linker/write.h>
#include <buster/linker/write_internal.h>
#include <tests/linker/link_program.h>
#pragma clang attribute pop

#pragma clang attribute push(__attribute__((internal_linkage)), apply_to = function)
#include <buster/arena.c>
#include <buster/lane.c>
#include <buster/exit_helper.c>
#include <buster/linker/link.c>
#include <buster/linker/import.c>
#include <buster/linker/runtime.c>
#include <buster/linker/script.c>
#include <buster/linker/write.c>
#include <buster/linker/write_impl.c>
#include <tests/linker/link_program.c>
#pragma clang attribute pop

#include <buster/tools/dev/link_benchmark.c>
