// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The system's headers that the base, the linker and their tests use. A modules build precompiles this one and reads it in front of each file, and a program's
// file in unity/ has it in front of everything that shall stay inside the program (docs/structure.md, "Build"). A file includes what it uses all the same, so
// that it compiles without this one.
//
// _GNU_SOURCE isn't set here, since it has to be in front of the first of these headers wherever that is: the build's flags have it.
#pragma once

#include <assert.h>
#include <ctype.h>
#include <cpuid.h>
#include <dirent.h>
#include <elf.h>
#include <errno.h>
#include <fcntl.h>
#include <fnmatch.h>
#include <glob.h>
#include <inttypes.h>
#include <limits.h>
#include <linux/futex.h>
#include <linux/magic.h>
#include <math.h>
#include <poll.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <spawn.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/auxv.h>
#include <sys/file.h>
#include <sys/inotify.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/ptrace.h>
#include <sys/random.h>
#include <sys/resource.h>
#include <sys/sendfile.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <sys/syscall.h>
#include <sys/time.h>
#include <sys/types.h>
#include <sys/uio.h>
#include <sys/un.h>
#include <sys/utsname.h>
#include <sys/vfs.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <x86intrin.h>

// unistd.h declares it only where _GNU_SOURCE is set.
extern char** environ;

// What os.h calls in a program with a sanitizer.
#if defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(leak_sanitizer)
#include <sanitizer/lsan_interface.h>
#endif
#if __has_feature(memory_sanitizer) || __has_feature(thread_sanitizer)
#include <sanitizer/linux_syscall_hooks.h>
#endif
#endif
