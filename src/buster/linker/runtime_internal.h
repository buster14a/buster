// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// What the files of `runtime` share, and what its tests look at.
#pragma once

#include <buster/base.h>
#include <buster/string.h>
#include <buster/linker/runtime.h>

// Finds the files of a runtime of `kind` as GCC's driver does (see the orientation comment): GCC's installation, the crt
// objects and the archives, and for a kind with libc.so its script's libc.so.6, libc_nonshared.a and loader. It reads the
// script alone. The paths and probe records belong to runtime->files until runtime_release. The tests and benchmarks
// of link-foreign take the system's files from it.
RuntimeError runtime_discover(Runtime* runtime, RuntimeKind kind);

// Whether every path the search probed is as it found it: absent still, or the same file or directory, by st_dev, st_ino,
// st_size, st_mtim and st_ctim, except the optional library's deferred probes, checked by binding only when needed.
bool runtime_probes_current(const Runtime* runtime);

String8 runtime_copy_path(Runtime* runtime, const char* path);

bool runtime_begin(Runtime* runtime);

String8 runtime_read(Runtime* runtime, String8 path, RuntimeError* error);

bool runtime_find_gcc(Runtime* runtime, const char* const* bases, uint32_t base_count);

RuntimeError runtime_read_interpreter(Runtime* runtime);
