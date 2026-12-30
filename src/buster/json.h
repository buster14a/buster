// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Reads JSON (RFC 8259) into flat arrays: a node for each value, with the source slice of a number and the decoded UTF-8 of a string. Duplicate keys
// and malformed Unicode fail.
#pragma once

#include "string.h"

#define BUSTER_PERF_NODE_LIMIT 262144u
#define BUSTER_PERF_DEPTH_LIMIT 128u

typedef enum PerfJsonKind PerfJsonKind;
enum PerfJsonKind
{
    PERF_JSON_NULL,
    PERF_JSON_BOOLEAN,
    PERF_JSON_NUMBER,
    PERF_JSON_STRING,
    PERF_JSON_ARRAY,
    PERF_JSON_OBJECT
};

typedef struct PerfJsonNode PerfJsonNode;
struct PerfJsonNode
{
    PerfJsonKind kind;
    uint32_t next;
    uint32_t children;
    uint32_t text_offset;
    uint32_t text_size;
    uint32_t raw_offset;
    uint32_t raw_size;
    bool boolean;
};

typedef struct PerfJson PerfJson;
struct PerfJson
{
    PerfBuffer source;
    PerfBuffer strings;
    PerfJsonNode *nodes;
    size_t node_count;
    size_t node_capacity;
    size_t error_offset;
};

PerfBytes perf_json_text(const PerfJson *json, uint32_t index);

bool perf_json_is(const PerfJson *json, uint32_t index, const char *text);

uint32_t perf_json_find_bytes(const PerfJson *json, uint32_t object, PerfBytes name);

uint32_t perf_json_find(const PerfJson *json, uint32_t object, const char *name);

int perf_json_key_compare(const void *left, const void *right);

bool perf_json_parse(PerfJson *json, PerfBytes input);

void perf_json_free(PerfJson *json);
