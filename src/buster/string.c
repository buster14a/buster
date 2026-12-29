// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Bounded slices of bytes, and buffers of them.

#include "string.h"
#include <stdlib.h>
#include <string.h>

PerfBytes perf_literal(const char *text)
{
    PerfBytes result = {
        .data = (const unsigned char *)text,
        .size = strlen(text)
    };
    return result;
}

PerfBytes perf_buffer_bytes(const PerfBuffer *buffer)
{
    PerfBytes result = {
        .data = buffer->data,
        .size = buffer->size
    };
    return result;
}

bool perf_bytes_equal(PerfBytes left, PerfBytes right)
{
    bool result = left.size == right.size && (left.size == 0 || memcmp(left.data, right.data, left.size) == 0);
    return result;
}

bool perf_buffer_append(PerfBuffer *buffer, PerfBytes bytes)
{
    bool result = buffer->size <= BUSTER_PERF_BYTE_LIMIT && bytes.size <= BUSTER_PERF_BYTE_LIMIT - buffer->size;
    size_t needed = result ? buffer->size + bytes.size : 0;
    if (result && needed > buffer->capacity)
    {
        size_t capacity = buffer->capacity == 0 ? 256 : buffer->capacity;
        while (capacity < needed)
        {
            capacity = capacity > BUSTER_PERF_BYTE_LIMIT / 2 ? BUSTER_PERF_BYTE_LIMIT : capacity * 2;
        }
        unsigned char *grown = realloc(buffer->data, capacity);
        result = grown != NULL;
        if (result)
        {
            buffer->data = grown;
            buffer->capacity = capacity;
        }
    }
    if (result && bytes.size != 0)
    {
        memcpy(buffer->data + buffer->size, bytes.data, bytes.size);
        buffer->size = needed;
    }
    return result;
}

bool perf_buffer_byte(PerfBuffer *buffer, unsigned char byte)
{
    PerfBytes bytes = {
        .data = &byte,
        .size = 1
    };
    bool result = perf_buffer_append(buffer, bytes);
    return result;
}

bool perf_utf8(PerfBytes text)
{
    bool result = true;
    for (size_t i = 0; i < text.size && result;)
    {
        unsigned int first = text.data[i++];
        unsigned int width = first < 0x80 ? 0 : first >= 0xc2 && first <= 0xdf ? 1 : first >= 0xe0 && first <= 0xef ? 2 : first >= 0xf0 && first <= 0xf4 ? 3 : 4;
        uint32_t point = first & (width == 1 ? 31 : width == 2 ? 15 : width == 3 ? 7 : 127);
        result = width <= 3 && width <= text.size - i;
        for (unsigned int c = 0; c < width && result; ++c)
        {
            unsigned char next = text.data[i++];
            result = (next & 0xc0) == 0x80;
            point = (point << 6) | (next & 63);
        }
        result = result && (width == 0 || point >= (width == 1 ? 0x80u : width == 2 ? 0x800u : 0x10000u)) && point <= 0x10ffff && (point < 0xd800 || point > 0xdfff);
    }
    return result;
}

bool perf_json_quote(PerfBuffer *buffer, PerfBytes text)
{
    static const char hex[] = "0123456789abcdef";
    bool result = perf_utf8(text) && perf_buffer_byte(buffer, '"');
    for (size_t i = 0; i < text.size && result; ++i)
    {
        unsigned char byte = text.data[i];
        if (byte == '"' || byte == '\\')
        {
            result = perf_buffer_byte(buffer, '\\') && perf_buffer_byte(buffer, byte);
        }
        else if (byte < 32)
        {
            unsigned char escaped[] = {'\\', 'u', '0', '0', (unsigned char)hex[byte >> 4], (unsigned char)hex[byte & 15]};
            result = perf_buffer_append(buffer, (PerfBytes){.data = escaped, .size = sizeof(escaped)});
        }
        else
        {
            result = perf_buffer_byte(buffer, byte);
        }
    }
    result = result && perf_buffer_byte(buffer, '"');
    return result;
}
