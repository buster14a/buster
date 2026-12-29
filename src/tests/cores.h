// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Which CPUs share a core, by /proc/cpuinfo: for tests, beside what the compiler reads from /sys.
#pragma once

#include <buster/lane.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/syscall.h>
#include <unistd.h>

// /proc/cpuinfo's cores (#905), an oracle of lane_cores' that doesn't read sysfs' sibling lists, for this file's tests
// and the drivers' (test-check-lanes, test-foreign, test-parallel). A line's key is what comes before its colon, but
// blanks, and only the processor, physical id and core id lines' values are read (#933's review: the flags line's
// digits, read as one number, overflowed a signed one): each value is one decimal below UINT32_MAX, between blanks, so
// that no package and core pack into the sentinel, UINT64_MAX. Whether `line` (`length` bytes) is `key`'s.
static bool lane_test_cpuinfo_key(const char* line, size_t length, const char* key)
{
    const size_t key_length = strlen(key);
    const char* colon = memchr(line, ':', length);
    bool matches = colon != 0 && (size_t)(colon - line) >= key_length && memcmp(line, key, key_length) == 0;
    for (const char* c = line + key_length; matches && c < colon; c += 1)
    {
        matches = *c == ' ' || *c == '\t';
    }
    return matches;
}

// The value of a line (`length` bytes) that lane_test_cpuinfo_key matched, or -1 where it isn't one decimal below
// UINT32_MAX between blanks; the conversion stops before its value could pass the bound.
static int64_t lane_test_cpuinfo_value(const char* line, size_t length)
{
    const char* end = line + length;
    const char* colon = memchr(line, ':', length);
    const char* c = colon != 0 ? colon + 1 : end;
    while (c < end && (*c == ' ' || *c == '\t'))
    {
        c += 1;
    }
    uint64_t value = 0;
    bool valid = c < end && *c >= '0' && *c <= '9';
    while (valid && c < end && *c >= '0' && *c <= '9')
    {
        const uint64_t digit = (uint64_t)(*c - '0');
        valid = value <= (UINT32_MAX - 1 - digit) / 10;
        value = valid ? value * 10 + digit : value;
        c += 1;
    }
    while (c < end && (*c == ' ' || *c == '\t' || *c == '\n'))
    {
        c += 1;
    }
    return valid && c == end ? (int64_t)value : -1;
}

// lane_test_cpuinfo's reading of `file` (null for none): each processor's physical id and core id as one number,
// package << 32 | core, in `cores` (BUSTER_LANE_CPU_MASK_WORDS * 64 entries, UINT64_MAX for a processor it doesn't list
// with both). A processor line starts a processor and forgets the package, and a line of one of the three keys whose
// value doesn't read leaves its field unknown. Returns how many processors it lists with both.
static uint32_t lane_test_cpuinfo_read(FILE* file, uint64_t* cores)
{
    const uint32_t room = BUSTER_LANE_CPU_MASK_WORDS * 64;
    for (uint32_t cpu = 0; cpu < room; cpu += 1)
    {
        cores[cpu] = UINT64_MAX;
    }
    char* line = 0;
    size_t size = 0;
    int64_t processor = -1;
    int64_t package = -1;
    uint32_t listed = 0;
    ssize_t length = file != 0 ? getline(&line, &size, file) : -1;
    while (length > 0)
    {
        const bool processor_line = lane_test_cpuinfo_key(line, (size_t)length, "processor");
        const bool package_line = lane_test_cpuinfo_key(line, (size_t)length, "physical id");
        const bool core_line = lane_test_cpuinfo_key(line, (size_t)length, "core id");
        const int64_t value = processor_line || package_line || core_line ? lane_test_cpuinfo_value(line, (size_t)length) : -1;
        processor = processor_line ? value : processor;
        package = processor_line ? -1 : package_line ? value : package;
        if (core_line && processor >= 0 && processor < room && package >= 0 && value >= 0 && cores[processor] == UINT64_MAX)
        {
            cores[processor] = (uint64_t)package << 32 | (uint64_t)value;
            listed += 1;
        }
        length = getline(&line, &size, file);
    }
    free(line);
    return listed;
}

// /proc/cpuinfo's cores, by lane_test_cpuinfo_read.
static uint32_t lane_test_cpuinfo(uint64_t* cores)
{
    FILE* file = fopen("/proc/cpuinfo", "r");
    const uint32_t listed = lane_test_cpuinfo_read(file, cores);
    if (file != 0)
    {
        fclose(file);
    }
    return listed;
}

// The distinct cores of the CPUs in `mask` (BUSTER_LANE_CPU_MASK_WORDS words) by lane_test_cpuinfo's `cores`, and in
// *unlisted how many of those CPUs it doesn't list, for which it is no oracle.
static uint32_t lane_test_cpuinfo_cores(const uint64_t* cores, const uint64_t* mask, uint32_t* unlisted)
{
    uint32_t distinct = 0;
    *unlisted = 0;
    for (uint32_t cpu = 0; cpu < BUSTER_LANE_CPU_MASK_WORDS * 64; cpu += 1)
    {
        if (((mask[cpu / 64] >> (cpu % 64)) & 1) != 0)
        {
            bool seen = false;
            for (uint32_t earlier = 0; earlier < cpu; earlier += 1)
            {
                seen = seen || (((mask[earlier / 64] >> (earlier % 64)) & 1) != 0 && cores[earlier] == cores[cpu]);
            }
            distinct += cores[cpu] != UINT64_MAX && !seen ? 1 : 0;
            *unlisted += cores[cpu] == UINT64_MAX ? 1 : 0;
        }
    }
    return distinct;
}
_Static_assert(BUSTER_LANE_CPU_MASK_WORDS * 64 == 1024, "lane_test_cpuinfo_controls' texts name the room's last processor and the next");

// The cores of the CPUs this process may run on by /proc/cpuinfo (lane_test_cpuinfo), or 0 where it doesn't list every
// one of them.
static BUSTER_MAYBE_UNUSED uint32_t lane_test_process_cores(void)
{
    uint64_t* cores = malloc(BUSTER_LANE_CPU_MASK_WORDS * 64 * sizeof(uint64_t));
    uint64_t mask[BUSTER_LANE_CPU_MASK_WORDS] = { 0 };
    const bool known = cores != 0 && syscall(SYS_sched_getaffinity, 0, sizeof(mask), mask) > 0;
    uint32_t unlisted = 0;
    const uint32_t distinct = known && lane_test_cpuinfo(cores) != 0 ? lane_test_cpuinfo_cores(cores, mask, &unlisted) : 0;
    free(cores);
    return unlisted == 0 ? distinct : 0;
}

// Among the CPUs this process may run on, by /proc/cpuinfo (lane_test_cpuinfo), which must list each: a core's two
// siblings, into `siblings`, and the first of them with a CPU of another core, into `apart` (BUSTER_LANE_CPU_MASK_WORDS
// words each). Returns whether it found both.
static BUSTER_MAYBE_UNUSED bool lane_test_sibling_masks(uint64_t* siblings, uint64_t* apart)
{
    uint64_t* ids = malloc(BUSTER_LANE_CPU_MASK_WORDS * 64 * sizeof(uint64_t));
    uint64_t allowed[BUSTER_LANE_CPU_MASK_WORDS] = { 0 };
    const bool known = ids != 0 && syscall(SYS_sched_getaffinity, 0, sizeof(allowed), allowed) > 0 && lane_test_cpuinfo(ids) != 0;
    uint32_t unlisted = 0;
    const bool listed = known && lane_test_cpuinfo_cores(ids, allowed, &unlisted) != 0 && unlisted == 0;
    uint32_t first = UINT32_MAX;
    uint32_t sibling = UINT32_MAX;
    uint32_t other = UINT32_MAX;
    for (uint32_t a = 0; listed && first == UINT32_MAX && a < BUSTER_LANE_CPU_MASK_WORDS * 64; a += 1)
    {
        for (uint32_t b = a + 1; ((allowed[a / 64] >> (a % 64)) & 1) != 0 && first == UINT32_MAX && b < BUSTER_LANE_CPU_MASK_WORDS * 64; b += 1)
        {
            const bool both = ((allowed[b / 64] >> (b % 64)) & 1) != 0 && ids[a] == ids[b];
            first = both ? a : first;
            sibling = both ? b : sibling;
        }
    }
    for (uint32_t c = 0; first != UINT32_MAX && other == UINT32_MAX && c < BUSTER_LANE_CPU_MASK_WORDS * 64; c += 1)
    {
        other = ((allowed[c / 64] >> (c % 64)) & 1) != 0 && ids[c] != ids[first] ? c : other;
    }
    const bool found = first != UINT32_MAX && other != UINT32_MAX;
    memset(siblings, 0, BUSTER_LANE_CPU_MASK_WORDS * sizeof(uint64_t));
    memset(apart, 0, BUSTER_LANE_CPU_MASK_WORDS * sizeof(uint64_t));
    if (found)
    {
        siblings[first / 64] |= UINT64_C(1) << (first % 64);
        siblings[sibling / 64] |= UINT64_C(1) << (sibling % 64);
        apart[first / 64] |= UINT64_C(1) << (first % 64);
        apart[other / 64] |= UINT64_C(1) << (other % 64);
    }
    free(ids);
    return found;
}
