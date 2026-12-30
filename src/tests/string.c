// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The tests of `string`: slices and a buffer that grows, well-formed UTF-8 against the table of the Unicode standard, and JSON's quoting.

#include <buster/string.h>
#include <tests/test.h>
#include <stdlib.h>
#include <string.h>

BUSTER_TEST(string_slices)
{
    const PerfBytes empty = perf_literal("");
    const PerfBytes text = perf_literal("text");
    BUSTER_CHECK(empty.size == 0 && text.size == 4 && memcmp(text.data, "text", 4) == 0);
    BUSTER_CHECK(perf_bytes_equal(text, perf_literal("text")));
    BUSTER_CHECK(!perf_bytes_equal(text, perf_literal("test")));
    BUSTER_CHECK(!perf_bytes_equal(text, perf_literal("texts")));
    BUSTER_CHECK(perf_bytes_equal(empty, (PerfBytes){ 0 }));
}

BUSTER_TEST(string_buffer_grows)
{
    PerfBuffer buffer = { 0 };
    bool added = true;
    for (uint32_t i = 0; i < 100000; i += 1)
    {
        added = perf_buffer_byte(&buffer, (unsigned char)(i * 7)) && added;
    }
    added = perf_buffer_append(&buffer, perf_literal("the end")) && added;
    added = perf_buffer_append(&buffer, perf_literal("")) && added;
    BUSTER_CHECK(added && buffer.size == 100007 && buffer.capacity >= buffer.size);
    const PerfBytes bytes = perf_buffer_bytes(&buffer);
    uint32_t wrong = 0;
    for (uint32_t i = 0; i < 100000 && bytes.size == 100007; i += 1)
    {
        wrong += bytes.data[i] != (unsigned char)(i * 7) ? 1 : 0;
    }
    BUSTER_CHECK(wrong == 0 && bytes.size == 100007 && memcmp(bytes.data + 100000, "the end", 7) == 0);
    free(buffer.data);
}

// What would pass the limit is refused, and the buffer stays as it was.
BUSTER_TEST(string_buffer_limit)
{
    unsigned char byte = 'x';
    PerfBuffer full = {
        .data = &byte,
        .size = BUSTER_PERF_BYTE_LIMIT,
        .capacity = BUSTER_PERF_BYTE_LIMIT,
    };
    BUSTER_CHECK(!perf_buffer_byte(&full, 'y'));
    full.size = BUSTER_PERF_BYTE_LIMIT - 3;
    BUSTER_CHECK(!perf_buffer_append(&full, perf_literal("four")));
    BUSTER_CHECK(!perf_buffer_append(&full, (PerfBytes){ .data = &byte, .size = SIZE_MAX }));
    BUSTER_CHECK(full.data == &byte && full.size == BUSTER_PERF_BYTE_LIMIT - 3 && byte == 'x');
}

// The Unicode standard's table 3-7, "Well-Formed UTF-8 Byte Sequences": the ranges of the first and the second byte. The others are 80 to BF.
typedef struct StringTestForm StringTestForm;
struct StringTestForm
{
    unsigned char first[2];
    unsigned char second[2];
    uint32_t bytes;
};

static const StringTestForm string_test_forms[] = {
    { { 0x00, 0x7f }, { 0x00, 0x00 }, 1 },
    { { 0xc2, 0xdf }, { 0x80, 0xbf }, 2 },
    { { 0xe0, 0xe0 }, { 0xa0, 0xbf }, 3 },
    { { 0xe1, 0xec }, { 0x80, 0xbf }, 3 },
    { { 0xed, 0xed }, { 0x80, 0x9f }, 3 },
    { { 0xee, 0xef }, { 0x80, 0xbf }, 3 },
    { { 0xf0, 0xf0 }, { 0x90, 0xbf }, 4 },
    { { 0xf1, 0xf3 }, { 0x80, 0xbf }, 4 },
    { { 0xf4, 0xf4 }, { 0x80, 0x8f }, 4 },
};

static bool string_test_well_formed(const unsigned char* text, uint32_t length)
{
    bool good = true;
    for (uint32_t at = 0; good && at < length;)
    {
        uint32_t bytes = 0;
        for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(string_test_forms); i += 1)
        {
            const StringTestForm* form = &string_test_forms[i];
            const bool first = text[at] >= form->first[0] && text[at] <= form->first[1];
            const bool second = form->bytes == 1 || (at + 1 < length && text[at + 1] >= form->second[0] && text[at + 1] <= form->second[1]);
            bytes = first && second ? form->bytes : bytes;
        }
        good = bytes != 0 && bytes <= length - at;
        for (uint32_t i = 2; good && i < bytes; i += 1)
        {
            good = text[at + i] >= 0x80 && text[at + i] <= 0xbf;
        }
        at += bytes;
    }
    return good;
}

BUSTER_TEST(string_utf8)
{
    // Every two bytes, and every three from the first lead byte on.
    uint64_t wrong = 0;
    for (uint32_t i = 0; i < 0x10000; i += 1)
    {
        const unsigned char text[] = { (unsigned char)(i >> 8), (unsigned char)i };
        wrong += perf_utf8((PerfBytes){ .data = text, .size = 2 }) != string_test_well_formed(text, 2) ? 1 : 0;
        wrong += perf_utf8((PerfBytes){ .data = text, .size = 1 }) != string_test_well_formed(text, 1) ? 1 : 0;
    }
    test_checks(0x20000, wrong);
    wrong = 0;
    for (uint32_t i = 0xc00000; i < 0x1000000; i += 1)
    {
        const unsigned char text[] = { (unsigned char)(i >> 16), (unsigned char)(i >> 8), (unsigned char)i };
        wrong += perf_utf8((PerfBytes){ .data = text, .size = 3 }) != string_test_well_formed(text, 3) ? 1 : 0;
    }
    test_checks(0x400000, wrong);
    // Four, where the last two are at the edges.
    static const unsigned char edges[] = { 0x00, 0x7f, 0x80, 0xbf, 0xc0, 0xff };
    wrong = 0;
    for (uint32_t i = 0xef00; i < 0x10000; i += 1)
    {
        for (uint32_t k = 0; k < BUSTER_ARRAY_LENGTH(edges) * BUSTER_ARRAY_LENGTH(edges); k += 1)
        {
            const unsigned char text[] = { (unsigned char)(i >> 8), (unsigned char)i, edges[k / BUSTER_ARRAY_LENGTH(edges)], edges[k % BUSTER_ARRAY_LENGTH(edges)] };
            wrong += perf_utf8((PerfBytes){ .data = text, .size = 4 }) != string_test_well_formed(text, 4) ? 1 : 0;
        }
    }
    test_checks(0x1100 * 36, wrong);
}

BUSTER_TEST(string_json_quote)
{
    static const struct
    {
        const char* text;
        const char* quoted;
    } texts[] = {
        { "", "\"\"" },
        { "plain", "\"plain\"" },
        { "a \"b\" \\", "\"a \\\"b\\\" \\\\\"" },
        { "\n\t\x01\x1f\x7f", "\"\\u000a\\u0009\\u0001\\u001f\x7f\"" },
        { "\xe5\xa4\xa7", "\"\xe5\xa4\xa7\"" },
    };
    for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(texts); i += 1)
    {
        PerfBuffer buffer = { 0 };
        BUSTER_CHECK(perf_json_quote(&buffer, perf_literal(texts[i].text)));
        BUSTER_CHECK(perf_bytes_equal(perf_buffer_bytes(&buffer), perf_literal(texts[i].quoted)));
        free(buffer.data);
    }
    PerfBuffer buffer = { 0 };
    BUSTER_CHECK(!perf_json_quote(&buffer, perf_literal("\xc0\x80")));
    free(buffer.data);
}
