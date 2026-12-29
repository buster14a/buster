// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The base's modules in a program that is one file, until Mod 4 brings the build table (docs/modules.md, "Programs that are still one file"). Their
// names stay inside the program, so clang sees them as it sees `static`. build/compiler's units share arena's and lane's state: only the driver's unit
// defines it. Whether the C library has started is one fact for the whole process, so there every unit shares os's state, also the benchmarks, which have an
// arena and lanes of their own.
#pragma once

#include <cpuid.h>
#include <elf.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <linux/futex.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/auxv.h>
#include <sys/file.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/random.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <sys/syscall.h>
#include <sys/uio.h>
#include <sys/utsname.h>
#include <sys/vfs.h>
#include <time.h>
#include <unistd.h>
#include <x86intrin.h>
// The sanitizers' own, which os.h includes too: inside the attribute below their functions would become internal (docs/structure.md).
#if defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(leak_sanitizer)
#include <sanitizer/lsan_interface.h>
#endif
#if __has_feature(memory_sanitizer) || __has_feature(thread_sanitizer)
#include <sanitizer/linux_syscall_hooks.h>
#endif
#endif
#include "base.h"

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-function"
#pragma clang diagnostic ignored "-Wunused-variable"

#if !defined(BUSTER_UNIT) && !defined(BUSTER_EXECUTABLE_UNIT)
#pragma clang attribute push(__attribute__((internal_linkage)), apply_to = any(function, variable(is_global)))
#include "os.c"
#include "os_calls.c"
#pragma clang attribute pop
#elif defined(BUSTER_UNIT) && BUSTER_UNIT == BUSTER_UNIT_DRIVER
#include "os.c"
#include "os_calls.c"
#else
#include "os.h"
#endif
#if defined(BUSTER_UNIT)
#pragma clang attribute push(__attribute__((internal_linkage)), apply_to = function)
#include "arena_internal.h"
#include "lane_internal.h"
#pragma clang attribute pop
#else
#pragma clang attribute push(__attribute__((internal_linkage)), apply_to = any(function, variable(is_global)))
#include "arena_internal.h"
#include "lane_internal.h"
#pragma clang attribute pop
#endif
#pragma clang attribute push(__attribute__((internal_linkage)), apply_to = any(function, variable(is_global)))
#include "exit_helper_internal.h"
#pragma clang attribute pop

#if !defined(BUSTER_UNIT) || BUSTER_UNIT == BUSTER_UNIT_DRIVER
#include "arena_state.c"
#include "lane_state.c"
#endif

#pragma clang attribute push(__attribute__((internal_linkage)), apply_to = function)
#include "arena.c"
#include "lane.c"
#include "exit_helper.c"
#pragma clang attribute pop
#pragma clang diagnostic pop
