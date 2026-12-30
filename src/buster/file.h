// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Reads files, for tools: only regular ones, and no more than BUSTER_PERF_BYTE_LIMIT of one.
#pragma once

#include "string.h"

bool perf_read_file(const char *path, PerfBuffer *buffer);
