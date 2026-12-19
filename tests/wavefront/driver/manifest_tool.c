// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Test helper for the wavefront manifest protocol (#5307), compiled by tests/wavefront/driver/check.sh.
//   manifest_tool write FILE          reads five tab-separated fields per line (src, obj, dep, target, id)
//                                     and writes a WFMAN001 length-delimited binary manifest to FILE.
//   manifest_tool report FILE         validates a WFREP001 report and prints "request<TAB>status<TAB>diagnostic"
//                                     per job; exits nonzero on malformed framing or trailing bytes.
#define _POSIX_C_SOURCE 200809L
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>

typedef struct ToolJob ToolJob;
struct ToolJob
{
    char* source;
    char* object;
    char* dep;
    char* target;
    char* request;
    uint32_t len[5];
};

static void put_u32(FILE* out, uint32_t value)
{
    unsigned char bytes[4];
    bytes[0] = (unsigned char)(value & 255u);
    bytes[1] = (unsigned char)((value >> 8) & 255u);
    bytes[2] = (unsigned char)((value >> 16) & 255u);
    bytes[3] = (unsigned char)((value >> 24) & 255u);
    fwrite(bytes, 1u, 4u, out);
}

static uint32_t get_u32(const unsigned char* bytes)
{
    return (uint32_t)bytes[0] | ((uint32_t)bytes[1] << 8) | ((uint32_t)bytes[2] << 16) | ((uint32_t)bytes[3] << 24);
}

static int write_manifest(const char* path)
{
    ToolJob* jobs = NULL;
    size_t count = 0u;
    size_t capacity = 0u;
    char* line = NULL;
    size_t line_cap = 0u;
    ssize_t got;
    int result = 0;
    while (result == 0 && (got = getline(&line, &line_cap, stdin)) > 0)
    {
        while (got > 0 && (line[got - 1] == '\n' || line[got - 1] == '\r'))
        {
            got -= 1;
        }
        line[got] = '\0';
        if (got == 0)
        {
            continue;
        }
        char* fields[5];
        uint32_t lens[5];
        size_t at = 0u;
        uint32_t field = 0u;
        fields[0] = line;
        for (size_t i = 0u; i <= (size_t)got; i += 1u)
        {
            if (i == (size_t)got || line[i] == '\t')
            {
                if (field < 5u)
                {
                    lens[field] = (uint32_t)(i - at);
                    line[i] = '\0';
                    field += 1u;
                    at = i + 1u;
                    if (field < 5u)
                    {
                        fields[field] = line + at;
                    }
                }
            }
        }
        if (field != 5u)
        {
            fprintf(stderr, "manifest_tool: expected five tab-separated fields\n");
            result = 1;
        }
        else if (count == capacity)
        {
            capacity = capacity == 0u ? 16u : capacity * 2u;
            ToolJob* grown = (ToolJob*)realloc(jobs, capacity * sizeof(*jobs));
            if (grown == NULL)
            {
                fprintf(stderr, "manifest_tool: out of memory\n");
                result = 1;
            }
            else
            {
                jobs = grown;
            }
        }
        if (result == 0)
        {
            for (uint32_t f = 0u; f < 5u; f += 1u)
            {
                char* copy = (char*)malloc((size_t)lens[f] + 1u);
                if (copy == NULL)
                {
                    fprintf(stderr, "manifest_tool: out of memory\n");
                    result = 1;
                }
                else
                {
                    memcpy(copy, fields[f], lens[f]);
                    copy[lens[f]] = '\0';
                    if (f == 0u) jobs[count].source = copy;
                    else if (f == 1u) jobs[count].object = copy;
                    else if (f == 2u) jobs[count].dep = copy;
                    else if (f == 3u) jobs[count].target = copy;
                    else jobs[count].request = copy;
                    jobs[count].len[f] = lens[f];
                }
            }
            count += 1u;
        }
    }
    free(line);
    if (result != 0)
    {
        fprintf(stderr, "manifest_tool: failed to read jobs\n");
    }
    FILE* out = result == 0 ? fopen(path, "wb") : NULL;
    if (result == 0 && out == NULL)
    {
        fprintf(stderr, "manifest_tool: cannot open %s\n", path);
        result = 1;
    }
    if (out != NULL)
    {
        fwrite("WFMAN001", 1u, 8u, out);
        put_u32(out, (uint32_t)count);
        put_u32(out, 0u);
        for (size_t i = 0u; i < count; i += 1u)
        {
            uint32_t body = 0u;
            for (uint32_t f = 0u; f < 5u; f += 1u)
            {
                body += 4u + jobs[i].len[f];
            }
            put_u32(out, body);
            const char* const values[5] = { jobs[i].source, jobs[i].object, jobs[i].dep, jobs[i].target, jobs[i].request };
            for (uint32_t f = 0u; f < 5u; f += 1u)
            {
                put_u32(out, jobs[i].len[f]);
                if (jobs[i].len[f] != 0u)
                {
                    fwrite(values[f], 1u, jobs[i].len[f], out);
                }
            }
        }
        if (ferror(out) || fclose(out) != 0)
        {
            fprintf(stderr, "manifest_tool: cannot write %s\n", path);
            result = 1;
        }
    }
    for (size_t i = 0u; i < count; i += 1u)
    {
        free(jobs[i].source);
        free(jobs[i].object);
        free(jobs[i].dep);
        free(jobs[i].target);
        free(jobs[i].request);
    }
    free(jobs);
    return result;
}

static int show_report(const char* path)
{
    FILE* in = fopen(path, "rb");
    unsigned char* data = NULL;
    long size = 0;
    int result = 1;
    if (in != NULL)
    {
        if (fseek(in, 0, SEEK_END) == 0)
        {
            size = ftell(in);
            if (size >= 0 && fseek(in, 0, SEEK_SET) == 0)
            {
                data = (unsigned char*)malloc((size_t)size + 1u);
                if (data != NULL && fread(data, 1u, (size_t)size, in) == (size_t)size)
                {
                    result = 0;
                }
            }
        }
        fclose(in);
    }
    if (result == 0 && ((size_t)size < 12u || memcmp(data, "WFREP001", 8u) != 0))
    {
        fprintf(stderr, "manifest_tool: bad report header\n");
        result = 1;
    }
    if (result == 0)
    {
        const uint32_t count = get_u32(data + 8u);
        size_t at = 12u;
        for (uint32_t i = 0u; result == 0 && i < count; i += 1u)
        {
            if (at + 4u > (size_t)size)
            {
                result = 1;
            }
            else
            {
                const uint32_t body_len = get_u32(data + at);
                at += 4u;
                const size_t end = at + body_len;
                if (end > (size_t)size || body_len < 12u)
                {
                    result = 1;
                }
                else
                {
                    const uint32_t id_len = get_u32(data + at);
                    at += 4u;
                    if (at + id_len + 8u > end)
                    {
                        result = 1;
                    }
                    else
                    {
                        fwrite(data + at, 1u, id_len, stdout);
                        at += id_len;
                        const uint32_t status = get_u32(data + at);
                        const uint32_t diag_len = get_u32(data + at + 4u);
                        at += 8u;
                        if (at + diag_len != end || status > 2u)
                        {
                            result = 1;
                        }
                        else
                        {
                            const char* const status_name = status == 0u ? "ok" : (status == 1u ? "failed" : "unstarted");
                            printf("\t%s\t", status_name);
                            fwrite(data + at, 1u, diag_len, stdout);
                            printf("\n");
                            at += diag_len;
                        }
                    }
                }
            }
        }
        if (result == 0 && at != (size_t)size)
        {
            result = 1;
        }
    }
    if (result != 0)
    {
        fprintf(stderr, "manifest_tool: malformed report %s\n", path);
    }
    free(data);
    return result;
}

int main(int argc, char** argv)
{
    int result = 2;
    if (argc == 3 && strcmp(argv[1], "write") == 0)
    {
        result = write_manifest(argv[2]);
    }
    else if (argc == 3 && strcmp(argv[1], "report") == 0)
    {
        result = show_report(argv[2]);
    }
    else
    {
        fprintf(stderr, "usage: manifest_tool write FILE | report FILE\n");
    }
    return result;
}
