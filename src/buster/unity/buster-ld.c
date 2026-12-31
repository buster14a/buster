// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// buster-ld, the linker that ships, as one file.
// One clang command builds it from this file, as Release does. In a modules build each .c file here is an object of its own (docs/structure.md, "Build").
// The attribute keeps everything inside the program, as `static` does, so clang sees no user outside.

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#pragma clang diagnostic ignored "-Wunused-function"

#include <buster/system.h>
#include <buster/base.h>
#include <buster/linker/inflate.h>

#pragma clang attribute push(__attribute__((internal_linkage)), apply_to = any(function, variable(is_global)))
#include <buster/string.h>
#include <buster/cpu.h>
#include <buster/os.h>
#include <buster/arena.h>
#include <buster/arena_internal.h>
#include <buster/lane.h>
#include <buster/lane_internal.h>
#include <buster/exit_helper.h>
#include <buster/exit_helper_internal.h>
#include <buster/linker/inflate_internal.h>
#include <buster/linker/zstd.h>
#include <buster/linker/link.h>
#include <buster/linker/link_internal.h>
#include <buster/linker/link_x86.h>
#include <buster/linker/import.h>
#include <buster/linker/import_internal.h>
#include <buster/linker/runtime.h>
#include <buster/linker/runtime_internal.h>
#include <buster/linker/runtime_paths.h>
#include <buster/linker/script.h>
#include <buster/linker/response.h>
#include <buster/linker/write.h>
#include <buster/linker/write_internal.h>
#include <buster/linker/options.h>
#include <buster/linker/order.h>
#include <buster/linker/resolve.h>
#include <buster/linker/resolve_internal.h>
#include <buster/linker/unwind.h>
#include <buster/linker/converted.h>
#include <buster/linker/debug.h>
#include <buster/linker/debug_internal.h>
#include <buster/linker/convert.h>
#include <buster/linker/convert_internal.h>
#include <buster/linker/literals.h>
#include <buster/linker/literals_internal.h>
#include <buster/linker/gc.h>
#include <buster/linker/gc_internal.h>
#include <buster/linker/icf.h>
#include <buster/linker/icf_internal.h>
#include <buster/linker/place.h>
#include <buster/linker/relink.h>
#include <buster/linker/relink_internal.h>
#include <buster/linker/driver.h>
#include <buster/linker/driver_internal.h>
#include <buster/linker/wire.h>
#include <buster/linker/daemon.h>
#include <buster/linker/daemon_internal.h>
#pragma clang attribute pop

#pragma clang attribute push(__attribute__((internal_linkage)), apply_to = function)
#include <buster/cpu.c>
#include <buster/os.c>
#include <buster/os_calls.c>
#include <buster/arena.c>
#include <buster/lane.c>
#include <buster/exit_helper.c>
#include <buster/linker/link.c>
#include <buster/linker/import.c>
#include <buster/linker/runtime.c>
#include <buster/linker/script.c>
#include <buster/linker/write.c>
#include <buster/linker/write_impl.c>
#pragma clang attribute pop
#include <buster/linker/inflate.c>
#pragma clang attribute push(__attribute__((internal_linkage)), apply_to = function)
#include <buster/linker/zstd.c>
#include <buster/linker/order.c>
#include <buster/linker/resolve.c>
#include <buster/linker/unwind.c>
#include <buster/linker/gc.c>
#include <buster/linker/convert_unwind.c>
#include <buster/linker/debug_strings.c>
#include <buster/linker/debug.c>
#include <buster/linker/convert_lanes.c>
#include <buster/linker/convert.c>
#include <buster/linker/icf.c>
#include <buster/linker/gc_link.c>
#include <buster/linker/literals_constants.c>
#include <buster/linker/literals.c>
#include <buster/linker/relink.c>
#include <buster/linker/options.c>
#include <buster/linker/place.c>
#include <buster/linker/driver.c>
#include <buster/linker/response.c>
#include <buster/linker/daemon_merged.c>
#include <buster/linker/daemon.c>
#pragma clang attribute pop

#include <buster/app/ld.c>
