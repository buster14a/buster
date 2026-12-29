// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The tests of `json`: texts that RFC 8259 allows and texts that it doesn't, and what a caller reads of a tree.

#include <buster/json.h>
#include <tests/test.h>
#include <stdio.h>
#include <string.h>

BUSTER_TEST(json_valid)
{
    static const char* const texts[] = {
        "\"\"",
        "{\"\":\"\"}",
        "null",
        "true",
        "false",
        "[null,true,false,0,-0,1.25,1e+20,-1E-9]",
        "{\"a\":[],\"b\":{},\"c\":{\"d\":[1,2,3]}}",
        "{\"大\":\"\\uD83D\\uDE00\",\"zero\":\"\\u0000\"}",
        " \t\n {\"x\":18446744073709551615,\"y\":1.250000} \r\n",
    };
    for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(texts); i += 1)
    {
        PerfJson json = { 0 };
        if (!BUSTER_CHECK(perf_json_parse(&json, perf_literal(texts[i]))))
        {
            fprintf(stderr, "  refused at %zu: %s\n", json.error_offset, texts[i]);
        }
        perf_json_free(&json);
    }
}

BUSTER_TEST(json_invalid)
{
    static const char* const texts[] = {
        "",
        " ",
        "nul",
        "null null",
        "truex",
        "[1,]",
        "{\"x\":1,}",
        "{x:1}",
        "{\"x\" 1}",
        "[1 2]",
        "[1",
        "{\"x\":1,\"x\":2}",
        "{\"x\":1,\"\\u0078\":2}",
        "01",
        "-01",
        "+1",
        "1.",
        "1e",
        "1e+",
        "NaN",
        "Infinity",
        "\"\\x12\"",
        "\"\\uD800\"",
        "\"\\uDC00\"",
        "\"\\uD800\\u0041\"",
        "\"\xc0\x80\"",
        "\"\xed\xa0\x80\"",
        "\"\xf4\x90\x80\x80\"",
        "\"line\nfeed\"",
    };
    for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(texts); i += 1)
    {
        PerfJson json = { 0 };
        if (!BUSTER_CHECK(!perf_json_parse(&json, perf_literal(texts[i]))))
        {
            fprintf(stderr, "  accepted: %s\n", texts[i]);
        }
        perf_json_free(&json);
    }
}

// Numbers keep their source, however many digits they have.
BUSTER_TEST(json_tree)
{
    PerfJson json = { 0 };
    BUSTER_CHECK(perf_json_parse(&json, perf_literal("{\"n\":18446744073709551615,\"d\":1.250000,\"a\":[],\"b\":[{},1],\"s\":\"x\\u0041\\n\",\"t\":true}")));
    BUSTER_CHECK(perf_json_is(&json, perf_json_find(&json, 0, "n"), "18446744073709551615"));
    BUSTER_CHECK(perf_json_is(&json, perf_json_find(&json, 0, "d"), "1.250000"));
    BUSTER_CHECK(perf_json_is(&json, perf_json_find(&json, 0, "s"), "xA\n"));
    const uint32_t list = perf_json_find(&json, 0, "b");
    if (BUSTER_CHECK(list < json.node_count))
    {
        BUSTER_CHECK(json.nodes[list].kind == PERF_JSON_ARRAY && json.nodes[list].children == 2);
        BUSTER_CHECK(json.nodes[list + 1].kind == PERF_JSON_OBJECT && json.nodes[list + 1].children == 0);
        BUSTER_CHECK(perf_json_is(&json, json.nodes[list + 1].next, "1"));
    }
    const uint32_t truth = perf_json_find(&json, 0, "t");
    BUSTER_CHECK(truth < json.node_count && json.nodes[truth].kind == PERF_JSON_BOOLEAN && json.nodes[truth].boolean);
    // A name that isn't there, and a node that is no object.
    BUSTER_CHECK(perf_json_find(&json, 0, "x") == UINT32_MAX);
    BUSTER_CHECK(perf_json_find(&json, list, "n") == UINT32_MAX);
    perf_json_free(&json);
}

// Arrays inside of each other, up to the limit and one more.
BUSTER_TEST(json_depth)
{
    for (uint32_t depth = BUSTER_PERF_DEPTH_LIMIT; depth <= BUSTER_PERF_DEPTH_LIMIT + 1; depth += 1)
    {
        unsigned char text[2 * (BUSTER_PERF_DEPTH_LIMIT + 1)];
        memset(text, '[', depth);
        memset(text + depth, ']', depth);
        PerfJson json = { 0 };
        BUSTER_CHECK(perf_json_parse(&json, (PerfBytes){ .data = text, .size = 2 * depth }) == (depth <= BUSTER_PERF_DEPTH_LIMIT));
        perf_json_free(&json);
    }
}

BUSTER_TEST(json_key_order)
{
    const PerfBytes keys[] = { perf_literal(""), perf_literal("a"), perf_literal("aa"), perf_literal("b"), perf_literal("\xc3\xa9") };
    for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(keys); i += 1)
    {
        for (uint32_t k = 0; k < BUSTER_ARRAY_LENGTH(keys); k += 1)
        {
            const int order = perf_json_key_compare(&keys[i], &keys[k]);
            BUSTER_CHECK((order < 0) == (i < k) && (order > 0) == (i > k));
        }
    }
}
