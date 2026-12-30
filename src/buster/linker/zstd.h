// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Decompresses zstd frames of debug sections.
#pragma once

#include <buster/base.h>

typedef enum ZstdError
{
    ZSTD_ERROR_NONE,
    // The frame header: a bad magic, a reserved block type, a dictionary, or a table description that doesn't close.
    ZSTD_ERROR_FORMAT,
    // A block's data: an FSE or Huffman code the counts don't have, a match before the output's start, or a block
    // past the 128 KB regenerated limit.
    ZSTD_ERROR_DATA,
    // The data needs bits or bytes past the input's end.
    ZSTD_ERROR_TRUNCATED,
    // The frames decode into more or fewer bytes than the output has, or a content checksum that differs.
    ZSTD_ERROR_SIZE,
} ZstdError;

ZstdError zstd_decompress(const uint8_t* source, size_t source_size, uint8_t* destination, size_t destination_size);
