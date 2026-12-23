// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The record of one check of one object (#5837): what wf_objcheck and buster-wf-opt --opt-verify=FILE (#6014) hand to
// #5630's report and to the linker's checks. It is one line of JSON, joined to other records on object_sha256;
// docs/commands/wavefront-checks.md has the fields. A record says what its tool checked and nothing about whether the program runs correctly.
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define BUSTER_WF_RECORD_FORMAT "buster-object-check/1"
#define BUSTER_WF_RECORD_REASONS 8u
// Room for a record's text: two paths of 4,096 bytes, all escaped, and the rest.
#define BUSTER_WF_RECORD_TEXT (UINT32_C(1) << 17)

typedef struct WfRecordFallback WfRecordFallback;
struct WfRecordFallback
{
    char reason[96];
    char first[96]; // the first function it happened in
    uint32_t count;
};

typedef struct WfRecord WfRecord;
struct WfRecord
{
    char object_sha256[65];
    char rule[32]; // the first failure's, or empty: the verdict is pass
    char function[96];
    char detail[256];
    uint64_t offset; // in .text, or in the file for a rule about the file
    uint32_t functions;
    uint32_t checked;
    uint32_t reason_count;
    WfRecordFallback fallbacks[BUSTER_WF_RECORD_REASONS]; // the last one collects the reasons that don't fit
};

// What every record of one run shares.
typedef struct WfRecordRun WfRecordRun;
struct WfRecordRun
{
    const char* tool;
    char tool_sha256[65];
    const char* rules;
    const char* producer; // a path, or NULL when the caller did not say
    char producer_sha256[65];
    const char* mode;
};

typedef struct WfSha256 WfSha256;
struct WfSha256
{
    uint32_t state[8];
};

// FIPS 180-4's round constants, the fractional parts of the first 64 primes' cube roots.
static const uint32_t wf_sha256_k[64] = {
    0x428A2F98u, 0x71374491u, 0xB5C0FBCFu, 0xE9B5DBA5u, 0x3956C25Bu, 0x59F111F1u, 0x923F82A4u, 0xAB1C5ED5u,
    0xD807AA98u, 0x12835B01u, 0x243185BEu, 0x550C7DC3u, 0x72BE5D74u, 0x80DEB1FEu, 0x9BDC06A7u, 0xC19BF174u,
    0xE49B69C1u, 0xEFBE4786u, 0x0FC19DC6u, 0x240CA1CCu, 0x2DE92C6Fu, 0x4A7484AAu, 0x5CB0A9DCu, 0x76F988DAu,
    0x983E5152u, 0xA831C66Du, 0xB00327C8u, 0xBF597FC7u, 0xC6E00BF3u, 0xD5A79147u, 0x06CA6351u, 0x14292967u,
    0x27B70A85u, 0x2E1B2138u, 0x4D2C6DFCu, 0x53380D13u, 0x650A7354u, 0x766A0ABBu, 0x81C2C92Eu, 0x92722C85u,
    0xA2BFE8A1u, 0xA81A664Bu, 0xC24B8B70u, 0xC76C51A3u, 0xD192E819u, 0xD6990624u, 0xF40E3585u, 0x106AA070u,
    0x19A4C116u, 0x1E376C08u, 0x2748774Cu, 0x34B0BCB5u, 0x391C0CB3u, 0x4ED8AA4Au, 0x5B9CCA4Fu, 0x682E6FF3u,
    0x748F82EEu, 0x78A5636Fu, 0x84C87814u, 0x8CC70208u, 0x90BEFFFAu, 0xA4506CEBu, 0xBEF9A3F7u, 0xC67178F2u,
};

static inline uint32_t wf_sha256_rotr(uint32_t x, uint32_t n)
{
    return (x >> n) | (x << (32u - n));
}

static inline void wf_sha256_block(WfSha256* h, const uint8_t* p)
{
    uint32_t w[64];
    for (uint32_t i = 0u; i < 16u; i += 1u)
    {
        w[i] = ((uint32_t)p[4u * i] << 24) | ((uint32_t)p[4u * i + 1u] << 16) | ((uint32_t)p[4u * i + 2u] << 8) | p[4u * i + 3u];
    }
    for (uint32_t i = 16u; i < 64u; i += 1u)
    {
        const uint32_t s0 = wf_sha256_rotr(w[i - 15u], 7u) ^ wf_sha256_rotr(w[i - 15u], 18u) ^ (w[i - 15u] >> 3);
        const uint32_t s1 = wf_sha256_rotr(w[i - 2u], 17u) ^ wf_sha256_rotr(w[i - 2u], 19u) ^ (w[i - 2u] >> 10);
        w[i] = w[i - 16u] + s0 + w[i - 7u] + s1;
    }
    uint32_t v[8];
    memcpy(v, h->state, sizeof(v));
    for (uint32_t i = 0u; i < 64u; i += 1u)
    {
        const uint32_t s1 = wf_sha256_rotr(v[4], 6u) ^ wf_sha256_rotr(v[4], 11u) ^ wf_sha256_rotr(v[4], 25u);
        const uint32_t t1 = v[7] + s1 + ((v[4] & v[5]) ^ (~v[4] & v[6])) + wf_sha256_k[i] + w[i];
        const uint32_t s0 = wf_sha256_rotr(v[0], 2u) ^ wf_sha256_rotr(v[0], 13u) ^ wf_sha256_rotr(v[0], 22u);
        const uint32_t t2 = s0 + ((v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]));
        memmove(v + 1, v, 7u * sizeof(v[0]));
        v[4] += t1;
        v[0] = t1 + t2;
    }
    for (uint32_t i = 0u; i < 8u; i += 1u)
    {
        h->state[i] += v[i];
    }
}

static inline void wf_sha256_hex(const uint8_t* data, uint64_t bytes, char out[65])
{
    WfSha256 h = {
        .state = { 0x6A09E667u, 0xBB67AE85u, 0x3C6EF372u, 0xA54FF53Au, 0x510E527Fu, 0x9B05688Cu, 0x1F83D9ABu, 0x5BE0CD19u },
    };
    uint64_t at = 0u;
    for (; bytes - at >= 64u; at += 64u)
    {
        wf_sha256_block(&h, data + at);
    }
    // The rest, a one bit, zeros and the length in bits.
    uint8_t tail[128] = { 0 };
    const uint32_t rest = (uint32_t)(bytes - at);
    const uint32_t end = rest < 56u ? 64u : 128u;
    memcpy(tail, data + at, rest);
    tail[rest] = 0x80u;
    for (uint32_t i = 0u; i < 8u; i += 1u)
    {
        tail[end - 1u - i] = (uint8_t)((bytes * 8u) >> (8u * i));
    }
    wf_sha256_block(&h, tail);
    if (end == 128u)
    {
        wf_sha256_block(&h, tail + 64);
    }
    for (uint32_t i = 0u; i < 8u; i += 1u)
    {
        snprintf(out + 8u * i, 9u, "%08x", h.state[i]);
    }
}

// A record's text, for a writer that has a file descriptor and no stdio: buster-wf-opt compiles before glibc has started.
typedef struct WfRecordText WfRecordText;
struct WfRecordText
{
    char* data;
    size_t cap;
    size_t used;
    bool full; // something didn't fit, so the text is no record
};

static inline void wf_record_put(WfRecordText* t, const char* s)
{
    const size_t n = strlen(s);
    t->full = t->full || n > t->cap - t->used;
    if (!t->full)
    {
        memcpy(t->data + t->used, s, n);
        t->used += n;
    }
}

static inline void wf_record_number(WfRecordText* t, const char* name, uint64_t value)
{
    char text[32];
    snprintf(text, sizeof(text), "%llu", (unsigned long long)value);
    wf_record_put(t, name);
    wf_record_put(t, text);
}

static inline void wf_record_string(WfRecordText* t, const char* s)
{
    wf_record_put(t, "\"");
    for (; *s != '\0'; s += 1)
    {
        const unsigned char c = (unsigned char)*s;
        char text[8] = { (char)c };
        if (c == '"' || c == '\\')
        {
            text[0] = '\\';
            text[1] = (char)c;
        }
        else if (c < 0x20u)
        {
            snprintf(text, sizeof(text), "\\u%04x", c);
        }
        wf_record_put(t, text);
    }
    wf_record_put(t, "\"");
}

static inline void wf_record_field(WfRecordText* t, const char* name, const char* value)
{
    wf_record_put(t, ",\"");
    wf_record_put(t, name);
    wf_record_put(t, "\":");
    if (value != NULL && value[0] != '\0')
    {
        wf_record_string(t, value);
    }
    else
    {
        wf_record_put(t, "null");
    }
}

// Counts a function that was not checked in full.
static inline void wf_record_fallback(WfRecord* r, const char* function, const char* reason)
{
    uint32_t i = 0u;
    while (i < r->reason_count && i + 1u < BUSTER_WF_RECORD_REASONS && strcmp(r->fallbacks[i].reason, reason) != 0)
    {
        i += 1u;
    }
    WfRecordFallback* const b = &r->fallbacks[i];
    if (i == r->reason_count)
    {
        snprintf(b->reason, sizeof(b->reason), "%s", i + 1u < BUSTER_WF_RECORD_REASONS ? reason : "other reasons");
        snprintf(b->first, sizeof(b->first), "%s", function);
        r->reason_count += 1u;
    }
    b->count += 1u;
}

// Writes R's line at the CAP bytes of OUT. Returns its length, or 0 when it doesn't fit.
static inline size_t wf_record_text(char* out, size_t cap, const WfRecordRun* run, const char* object, const WfRecord* r)
{
    WfRecordText t = {
        .data = out,
        .cap = cap,
    };
    wf_record_put(&t, "{\"format\":\"" BUSTER_WF_RECORD_FORMAT "\"");
    wf_record_field(&t, "object_sha256", r->object_sha256);
    wf_record_field(&t, "object", object);
    wf_record_field(&t, "producer", run->producer);
    wf_record_field(&t, "producer_sha256", run->producer_sha256);
    wf_record_field(&t, "mode", run->mode);
    wf_record_field(&t, "tool", run->tool);
    wf_record_field(&t, "tool_sha256", run->tool_sha256);
    wf_record_field(&t, "rules", run->rules);
    wf_record_field(&t, "verdict", r->rule[0] != '\0' ? "fail" : "pass");
    if (r->rule[0] != '\0')
    {
        wf_record_put(&t, ",\"first_failure\":{\"rule\":");
        wf_record_string(&t, r->rule);
        wf_record_field(&t, "function", r->function);
        wf_record_number(&t, ",\"offset\":", r->offset);
        wf_record_field(&t, "detail", r->detail);
        wf_record_put(&t, "}");
    }
    else
    {
        wf_record_put(&t, ",\"first_failure\":null");
    }
    wf_record_number(&t, ",\"functions\":", r->functions);
    wf_record_number(&t, ",\"checked\":", r->checked);
    wf_record_put(&t, ",\"fallbacks\":[");
    for (uint32_t i = 0u; i < r->reason_count; i += 1u)
    {
        wf_record_number(&t, i != 0u ? ",{\"count\":" : "{\"count\":", r->fallbacks[i].count);
        wf_record_field(&t, "reason", r->fallbacks[i].reason);
        wf_record_field(&t, "first_function", r->fallbacks[i].first);
        wf_record_put(&t, "}");
    }
    wf_record_put(&t, "]}\n");
    return t.full ? 0u : t.used;
}
