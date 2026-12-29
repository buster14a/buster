// SPDX-License-Identifier: MIT
// Copyright (c) Epic Games Tools. Local modifications Copyright (c) 2026 David Gonzalez Martin.
// This file, including local changes, uses MIT. Retain LICENSES/RAD-Debugger.txt; see THIRD_PARTY_NOTICES.md.
//
// Lets a program end before the kernel has given its memory back: a helper that shares the address space stays until that is done.
#pragma once

#include "lane.h"

// A terminal command's exit (#1444), called last before the process exits, by a process that created no thread
// (LaneProcess.threads_created): the C library's streams flushed and every descriptor closed, it starts a helper, a
// process that shares the address space and holds nothing else, which ends as soon as the caller has, so that the
// caller's exit leaves the address space's teardown to it rather than run it before its parent's wait returns. By
// default only where orphans are reaped (lane_exit_reaped); BUSTER_EXIT_HELPER=1 starts it wherever it can, =0 never.
// Never in a sanitizer build. What the caller writes after it reaches no descriptor it had. Where the caller finds that
// no huge page maps the executable's code (#2873, lane_exit_probe), the helper, before it ends, looks at how the process
// mapped the executable's own pages and asks the kernel for huge pages of the ranges it used, unless huge pages are off
// for the process or BUSTER_EXECUTABLE_HUGE_PAGES is 0.
void lane_exit_helper_start(void);
// Whether this process's PID namespace reaps orphans, by its PID 1, which takes them where no subreaper does first:
// whether it blocks, ignores or catches SIGCHLD (/proc/1/stat), as an init that waits does (systemd's signalfd, tini's
// sigwait, a shell's handler), or the kernel does for it (ignored).
bool lane_exit_reaped(void);
