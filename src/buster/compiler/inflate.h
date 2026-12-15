// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
#ifndef BUSTER_INFLATE_ZLIB_H
#define BUSTER_INFLATE_ZLIB_H

#include <stdint.h>

typedef enum InflateError
{
    INFLATE_ERROR_NONE,
    // The zlib header: not DEFLATE, a window past 32 KB, a check that fails, or a preset dictionary.
    INFLATE_ERROR_HEADER,
    // The DEFLATE data: a block type 3, a stored block's lengths, a code that is oversubscribed or that the data uses
    // and doesn't have, code lengths past their count, or a distance before the output's start.
    INFLATE_ERROR_DATA,
    // The data needs bits past the input's end.
    INFLATE_ERROR_TRUNCATED,
    // The data decodes into more or fewer bytes than the output has, or ends before the input's last byte.
    INFLATE_ERROR_SIZE,
    INFLATE_ERROR_CHECKSUM,
} InflateError;

// Decompresses the zlib stream `input` into `output`, which must come out exactly `size` bytes long. Weak:
// import.c's ELF32 normalization calls it from unity units that may not include inflate.c, where the
// definition (in the units that do) still resolves it; a unit with neither must not fail to link for it.
__attribute__((weak)) InflateError inflate_zlib(const uint8_t* input, uint64_t input_length, uint8_t* output, uint64_t size);

#endif
