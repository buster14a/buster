// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "os.h"
#include <time.h>

// With their values here. buster-cc names a section for both (app/cc.c), so that they are in front of its large arrays, on a page that it writes in any
// case. In a program that never writes them clang drops what asks for them.
#if defined(BUSTER_WF_LATE_SECTION)
bool wf_libc_late __attribute__((used, section(BUSTER_WF_LATE_SECTION))) = false;
char** wf_libc_late_environment __attribute__((section(BUSTER_WF_LATE_SECTION))) = NULL;
#else
bool wf_libc_late = false;
char** wf_libc_late_environment = NULL;
#endif
void (*wf_libc_late_init)(void);

// A program's build date needs little of glibc, whose start-up costs as much as 5,000 lines of C: the clock, and the zone's file.

static uint32_t wf_os_big32(const uint8_t* at)
{
    uint32_t value;
    memcpy(&value, at, sizeof(value));
    return __builtin_bswap32(value);
}

static int64_t wf_os_big64(const uint8_t* at)
{
    uint64_t value;
    memcpy(&value, at, sizeof(value));
    return (int64_t)__builtin_bswap64(value);
}

// The counts in the header of one of a zone file's two parts, and how many bytes the part has with times of WIDTH bytes.
typedef struct WfZonePart WfZonePart;
struct WfZonePart
{
    uint32_t leaps;
    uint32_t changes;
    uint32_t types;
    uint64_t size;
};

#define BUSTER_WF_ZONE_HEADER 44u

static WfZonePart wf_os_zone_part(const uint8_t* header, uint32_t width)
{
    WfZonePart part = {
        .leaps = wf_os_big32(header + 28),
        .changes = wf_os_big32(header + 32),
        .types = wf_os_big32(header + 36),
    };
    part.size = BUSTER_WF_ZONE_HEADER + (uint64_t)part.changes * (width + 1u) + (uint64_t)part.types * 6u + wf_os_big32(header + 40) + (uint64_t)part.leaps * (width + 4u) +
                wf_os_big32(header + 24) + wf_os_big32(header + 20);
    return part;
}

bool wf_os_zone_offset(const uint8_t* zone, size_t size, int64_t now, int32_t* offset)
{
    bool known = size >= BUSTER_WF_ZONE_HEADER && memcmp(zone, "TZif", 4) == 0 && zone[4] >= '2';
    const uint64_t start = known ? wf_os_zone_part(zone, 4u).size : 0u; // the second part has times of 64 bits
    known = known && start + BUSTER_WF_ZONE_HEADER <= size && memcmp(zone + start, "TZif", 4) == 0;
    if (known)
    {
        const WfZonePart part = wf_os_zone_part(zone + start, 8u);
        const uint8_t* const times = zone + start + BUSTER_WF_ZONE_HEADER;
        const uint8_t* const types = times + (size_t)part.changes * 8u;
        const uint64_t end = start + part.size;
        known = end <= size && part.leaps == 0u && part.types != 0u;
        uint32_t below = 0u; // the changes up to NOW
        uint32_t above = known ? part.changes : 0u;
        while (below < above)
        {
            const uint32_t middle = below + (above - below) / 2u;
            const bool past = wf_os_big64(times + (size_t)middle * 8u) <= now;
            below = past ? middle + 1u : below;
            above = past ? above : middle;
        }
        // Behind the last change a rule may go on, which has a comma. Without a change there is one type for all times.
        const bool has_rule = known && memchr(zone + end, ',', size - end) != NULL;
        known = known && (part.changes == 0u ? part.types == 1u && !has_rule : below != 0u && (below < part.changes || !has_rule));
        const uint32_t type = known && below != 0u ? types[below - 1u] : 0u;
        known = known && type < part.types;
        *offset = known ? (int32_t)wf_os_big32(types + part.changes + (size_t)type * 6u) : 0;
    }
    return known;
}

WfLocalTime wf_os_calendar(int64_t seconds)
{
    const int64_t of_day = ((seconds % 86400) + 86400) % 86400;
    // Years that start in March, so that a leap day is a year's last one, in rounds of 400 years.
    const int64_t days = (seconds - of_day) / 86400 + 719468;
    const int64_t round = (days >= 0 ? days : days - 146096) / 146097;
    const uint32_t day_of_round = (uint32_t)(days - round * 146097);
    const uint32_t year = (day_of_round - day_of_round / 1460u + day_of_round / 36524u - day_of_round / 146096u) / 365u;
    const uint32_t day_of_year = day_of_round - (365u * year + year / 4u - year / 100u);
    const uint32_t month = (5u * day_of_year + 2u) / 153u; // March is 0
    return (WfLocalTime){
        .year = (int32_t)(round * 400 + year + (month >= 10u ? 1 : 0)),
        .month = month < 10u ? month + 2u : month - 10u,
        .day = day_of_year - (153u * month + 2u) / 5u + 1u,
        .hour = (uint32_t)(of_day / 3600),
        .minute = (uint32_t)(of_day / 60 % 60),
        .second = (uint32_t)(of_day % 60),
    };
}

int64_t wf_os_now(void)
{
    struct timespec now = { 0 };
    if (wf_libc_late)
    {
        (void)wf_sys_call3(SYS_clock_gettime, CLOCK_REALTIME_COARSE, (long)&now, 0); // what time() reads, too
    }
    else
    {
        now.tv_sec = (time)(NULL); // not the engine's macro of that name (os_names.h)
    }
    return now.tv_sec;
}

bool wf_os_local_time(int64_t now, WfLocalTime* out)
{
    bool known = wf_libc_late && wf_libc_late_environment != NULL;
    for (char** entry = wf_libc_late_environment; known && *entry != NULL; entry += 1)
    {
        known = strncmp(*entry, "TZ=", 3) != 0;
    }
    if (known)
    {
        uint8_t zone[8192]; // twice the largest of the zones that there are
        const long file = wf_sys_call6(SYS_openat, AT_FDCWD, (long)"/etc/localtime", O_RDONLY | O_CLOEXEC, 0, 0, 0);
        const long size = file >= 0 ? wf_sys_call3(SYS_read, file, (long)zone, sizeof(zone)) : -1;
        int32_t offset = 0;
        known = size > 0 && size < (long)sizeof(zone) && wf_os_zone_offset(zone, (size_t)size, now, &offset);
        if (file >= 0)
        {
            (void)wf_sys_call3(SYS_close, file, 0, 0);
        }
        *out = wf_os_calendar(now + offset);
    }
    return known;
}
