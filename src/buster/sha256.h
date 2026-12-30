// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// SHA-256, for the integrity of files.
#pragma once

#include "string.h"

typedef struct PerfSha256 PerfSha256;
struct PerfSha256
{
    uint32_t state[8];
    uint64_t bytes;
    unsigned char tail[64];
    size_t tail_size;
};

PerfSha256 perf_sha256_start(void);

bool perf_sha256_add(PerfSha256 *hash, PerfBytes bytes);

void perf_sha256_finish(PerfSha256 *hash, char hex[65]);

bool perf_sha256(PerfBytes bytes, char hex[65]);
