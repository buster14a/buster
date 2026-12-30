// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Text and bytes as bounded slices: String8, which the compiler's modules share for names and source text, and for tools PerfBytes and PerfBuffer, a
// slice that grows.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct String8 String8;
struct String8
{
    char* pointer;
    uint64_t length;
};

// The bytes of a string literal, and the literal as a String8: as an initializer, also of a static one, and as an expression.
#define BUSTER_COMPILE_TIME_STRING_LENGTH(literal) (sizeof(literal) - 1)
#define BUSTER_S8_INIT(literal) { .pointer = (char*)(literal), .length = BUSTER_COMPILE_TIME_STRING_LENGTH(literal) }
#define BUSTER_S8(literal) ((String8)BUSTER_S8_INIT(literal))

#define BUSTER_PERF_BYTE_LIMIT (64u * 1024u * 1024u)

typedef struct PerfBytes PerfBytes;
struct PerfBytes
{
    const unsigned char *data;
    size_t size;
};

typedef struct PerfBuffer PerfBuffer;
struct PerfBuffer
{
    unsigned char *data;
    size_t size;
    size_t capacity;
};

PerfBytes perf_literal(const char *text);

PerfBytes perf_buffer_bytes(const PerfBuffer *buffer);

bool perf_bytes_equal(PerfBytes left, PerfBytes right);

bool perf_buffer_append(PerfBuffer *buffer, PerfBytes bytes);

bool perf_buffer_byte(PerfBuffer *buffer, unsigned char byte);

bool perf_utf8(PerfBytes text);

bool perf_json_quote(PerfBuffer *buffer, PerfBytes text);
