// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The tests of `arena`, on the calling thread:
//   - Arenas: a push at every power-of-two alignment from 1 to 2 MB after a push that misaligns the arena; invalid
//     alignments; a push that fills the arena exactly, and one more byte, which fails and leaves the arena as it was;
//     sizes and counts whose arithmetic overflows; pop_to; arenas that couldn't be reserved; a 64 GB reservation of which
//     only the touched page is committed (mincore); and the page sizes asked for, read back from /proc/self/smaps: base
//     pages up to base + BUSTER_ARENA_SMALL_BYTES, which is on a huge page boundary, and huge pages from there, the same
//     where 2 MB or more of base pages are mapped MAP_STACK as where they are advised (#1444). An arena of tables
//     (#1128): its tables zero, writable, apart and each in the pages an arena of its own would have, and in a pool for
//     the same tables alone; for random tables, a layout that maps no more than their own arenas; and tables refused
//     for their size under RLIMIT_AS, which past 64 MB switch the thread to compact reservations.

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <buster/arena_internal.h>
#include <tests/paths.h>
#include <tests/test.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/utsname.h>
#include <sys/vfs.h>
#include <sys/wait.h>
#include <unistd.h>

// The arenas: the large reservation, and how much of /proc/self/smaps is read.
#define BUSTER_LANE_TEST_LARGE_ARENA (64ull << 30)
#define BUSTER_LANE_TEST_SMAPS_BYTES (16ull << 20)

// ---------------------------------------------------------------------------------------------------------------------
// Arenas

typedef struct LaneTestTally LaneTestTally;
struct LaneTestTally
{
    uint64_t checks;
    uint64_t failures;
};

static void lane_test_expect(LaneTestTally* tally, bool condition, const char* what)
{
    tally->checks += 1;
    if (!condition)
    {
        tally->failures += 1;
        printf("  arenas: %s\n", what);
    }
}
// Lowercase hexadecimal digits from `text`, as /proc/self/smaps writes addresses. Returns the end of the digits.
static const char* lane_test_parse_hex(const char* text, const char* end, uint64_t* value)
{
    uint64_t result = 0;
    const char* p = text;
    while (p < end && ((*p >= '0' && *p <= '9') || (*p >= 'a' && *p <= 'f')))
    {
        result = result * 16 + (uint64_t)(*p <= '9' ? *p - '0' : *p - 'a' + 10);
        p += 1;
    }
    *value = result;
    return p;
}

// Whether the VmFlags of the mapping that holds `address`, in /proc/self/smaps, include `flag` (two letters: "hg" for
// MADV_HUGEPAGE, "nh" for MADV_NOHUGEPAGE, "wr" for writable). Sets *found if the mapping and its flags were found, and
// *first and *last to the mapping's bounds.
static bool lane_test_vm_flag_in(uintptr_t address, const char* flag, bool* found, uint64_t* first, uint64_t* last)
{
    bool result = false;
    *found = false;
    Scratch scratch = scratch_begin(0);
    char* buffer = arena_push(scratch.arena, BUSTER_LANE_TEST_SMAPS_BYTES, 1);
    const int fd = open("/proc/self/smaps", O_RDONLY | O_CLOEXEC);
    uint64_t length = 0;
    bool reading = buffer != 0 && fd >= 0;
    while (reading)
    {
        const ssize_t got = read(fd, buffer + length, BUSTER_LANE_TEST_SMAPS_BYTES - length);
        length += got > 0 ? (uint64_t)got : 0;
        reading = got > 0 && length < BUSTER_LANE_TEST_SMAPS_BYTES;
    }
    // A mapping's first line is "begin-end perms ...", and its VmFlags line is "VmFlags: rd wr mr mw me ac nh".
    const char* end = buffer + length;
    const char* line = buffer;
    bool inside = false;
    while (buffer != 0 && line < end && !*found)
    {
        const char* newline = memchr(line, '\n', (size_t)(end - line));
        const char* line_end = newline != 0 ? newline : end;
        uint64_t begin = 0;
        uint64_t stop = 0;
        const char* dash = lane_test_parse_hex(line, line_end, &begin);
        const bool header = dash > line && dash < line_end && *dash == '-' && lane_test_parse_hex(dash + 1, line_end, &stop) > dash + 1;
        if (header)
        {
            inside = begin <= address && address < stop;
            *first = inside ? begin : *first;
            *last = inside ? stop : *last;
        }
        else if (inside && line_end - line >= 8 && memcmp(line, "VmFlags:", 8) == 0)
        {
            *found = true;
            for (const char* p = line + 8; p + 2 <= line_end; p += 1)
            {
                result = result || (p[-1] == ' ' && p[0] == flag[0] && p[1] == flag[1] && (p + 2 == line_end || p[2] == ' '));
            }
        }
        line = line_end + 1;
    }
    if (fd >= 0)
    {
        close(fd);
    }
    scratch_end(scratch);
    return result;
}

static bool lane_test_vm_flag(uintptr_t address, const char* flag, bool* found)
{
    uint64_t first = 0;
    uint64_t last = 0;
    return lane_test_vm_flag_in(address, flag, found, &first, &last);
}

// Whether the kernel may back the page at `address` with a huge page (#652): its mapping is writable, isn't advised
// MADV_NOHUGEPAGE, and covers the whole huge page that holds it. Sets *found as lane_test_vm_flag does.
static bool lane_test_huge_capable(uintptr_t address, bool* found)
{
    uint64_t first = 0;
    uint64_t last = 0;
    const bool writable = lane_test_vm_flag_in(address, "wr", found, &first, &last);
    const bool refused = lane_test_vm_flag(address, "nh", found);
    const uint64_t page = address & ~(uintptr_t)(BUSTER_ARENA_HUGE_PAGE_BYTES - 1);
    return writable && !refused && page >= first && page + BUSTER_ARENA_HUGE_PAGE_BYTES <= last;
}
// Whether the page at `address` is resident.
static bool lane_test_resident(const uint8_t* address)
{
    unsigned char vector = 0;
    return mincore((void*)address, BUSTER_ARENA_PAGE_BYTES, &vector) == 0 && (vector & 1) != 0;
}

// A busy host's arena with medium pages (arena_pages_medium, #2536): advised as an idle host's, its huge pages `hg`, but
// the first page of each 2 MB of them that a commit has reached, a mapping of its own advised base pages (`nh`), so that
// no mapping covers a whole 2 MB there; none past its commits; and an arena of tables left base pages, as a busy
// host's. And the knob's readings arena_medium_offered takes.
static void lane_test_medium_pages(LaneTestTally* tally)
{
    // A knob's text, how many of its bytes were read, the word asked for, and whether it is the one in brackets.
    static const struct
    {
        const char* text;
        uint64_t length;
        const char* word;
        bool selects;
    } knobs[] = {
        { "always inherit [madvise] never\n", 31, "madvise", true }, { "always inherit [madvise] never\n", 31, "always", false },
        { "[always] inherit madvise never\n", 31, "always", true },  { "always [inherit] madvise never\n", 31, "inherit", true },
        { "always inherit madvise [never]\n", 31, "madvise", false }, { "always inherit madvise [never]\n", 31, "never", true },
        { "", 0, "always", false },                                   { "[madvis", 7, "madvise", false },
        { "[madvise", 8, "madvise", false },                          { "x[madvise]", 10, "madvise", true },
        { "[madvise]", 8, "madvise", false },                         { "[madvise]", 9, "madvise", true },
        { " madvise] [never]", 17, "madvise", false },                { "[madvise never]", 15, "madvise", false },
    };
    for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(knobs); i += 1)
    {
        lane_test_expect(tally, arena_knob_selects(knobs[i].text, knobs[i].length, knobs[i].word) == knobs[i].selects, "a huge page knob's text was misread");
    }
    const bool was_busy = arena_pages_busy;
    const bool was_medium = arena_pages_medium;
    const uint32_t were_split = arena_medium_splits;
    // The policy's choice: whether the host is busy, whether it gives medium pages, and the two flags.
    static const bool choices[][4] = {
        { false, false, false, false },
        { false, true, false, false },
        { true, false, true, false },
        { true, true, false, true },
    };
    for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(choices); i += 1)
    {
        arena_pages_choose(choices[i][0], choices[i][1]);
        lane_test_expect(tally, arena_pages_busy == choices[i][2] && arena_pages_medium == choices[i][3], "a host's page policy was chosen wrong");
    }
    arena_pages_busy = false;
    arena_pages_medium = true;
    arena_medium_splits = 0;
    bool found = false;
    uint64_t first = 0;
    uint64_t last = 0;
    Arena medium = arena_reserve(BUSTER_LANE_TEST_LARGE_ARENA);
    // Past its base pages, into the fourth 2 MB of its huge pages: whatever its commits took beyond, three boundaries are
    // inside them.
    const uint64_t pushed = medium.small + 3 * BUSTER_ARENA_HUGE_PAGE_BYTES + 1;
    const bool reached = medium.base != 0 && arena_push(&medium, pushed, 1) == medium.base;
    // (Read before the checks below, whose scratch arena commits too.)
    const uint32_t split_first = arena_medium_splits;
    bool split = reached && medium.huge;
    for (uint32_t block = 0; split && block < 3; block += 1)
    {
        const uintptr_t boundary = (uintptr_t)medium.base + medium.small + block * BUSTER_ARENA_HUGE_PAGE_BYTES;
        split = (boundary & (BUSTER_ARENA_HUGE_PAGE_BYTES - 1)) == 0 && lane_test_vm_flag_in(boundary, "nh", &found, &first, &last) && found && first == boundary &&
                last == boundary + BUSTER_ARENA_PAGE_BYTES && lane_test_vm_flag(boundary + BUSTER_ARENA_PAGE_BYTES, "hg", &found) && found &&
                lane_test_vm_flag(boundary + BUSTER_ARENA_HUGE_PAGE_BYTES - 1, "hg", &found) && found;
    }
    lane_test_expect(tally, split, "an arena with medium pages didn't keep the first page of each 2 MB of its huge pages a base page");
    // Past what it committed, the reservation is one mapping, advised huge pages and inaccessible.
    const uintptr_t committed_end = medium.base != 0 ? (uintptr_t)medium.base - medium.mapping_offset + medium.committed : 0;
    const bool rest = reached && lane_test_vm_flag_in(committed_end, "hg", &found, &first, &last) && found && first == committed_end &&
                      last > committed_end + 8 * BUSTER_ARENA_HUGE_PAGE_BYTES;
    lane_test_expect(tally, rest, "an arena with medium pages split its reservation past its commits");
    // One of the budget for each 2 MB its commits reached, and for no 2 MB twice as they go on.
    const uint64_t huge_begin = medium.base != 0 ? (uintptr_t)medium.base + medium.small : 0;
    const bool counted = reached && split_first == (committed_end - huge_begin) / BUSTER_ARENA_HUGE_PAGE_BYTES;
    const uint32_t split_before = arena_medium_splits;
    const bool more = counted && arena_push(&medium, medium.committed, 1) != 0;
    const uint32_t split_more = arena_medium_splits - split_before;
    const uintptr_t more_end = medium.base != 0 ? (uintptr_t)medium.base - medium.mapping_offset + medium.committed : 0;
    const bool recounted = more && more_end > committed_end && split_more == (more_end - committed_end) / BUSTER_ARENA_HUGE_PAGE_BYTES &&
                           lane_test_vm_flag_in(more_end - BUSTER_ARENA_HUGE_PAGE_BYTES, "nh", &found, &first, &last) && found &&
                           first == more_end - BUSTER_ARENA_HUGE_PAGE_BYTES && last == first + BUSTER_ARENA_PAGE_BYTES;
    lane_test_expect(tally, counted && recounted, "an arena with medium pages didn't count each 2 MB of its commits once");
    arena_release(&medium);
    // The split itself, from inside a 2 MB (a commit the kernel refused past what was needed ends there): the 2 MB that
    // start in its bytes alone, not the one it starts in.
    uint8_t* const raw = mmap(0, 5 * BUSTER_ARENA_HUGE_PAGE_BYTES, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    if (raw != MAP_FAILED)
    {
        uint8_t* const aligned = (uint8_t*)(((uintptr_t)raw + BUSTER_ARENA_HUGE_PAGE_BYTES - 1) & ~(uintptr_t)(BUSTER_ARENA_HUGE_PAGE_BYTES - 1));
        arena_medium_splits = 0;
        arena_medium_split(aligned, 3 * BUSTER_ARENA_PAGE_BYTES, 3 * BUSTER_ARENA_HUGE_PAGE_BYTES + 5);
        const uint32_t inside = arena_medium_splits;
        const bool started = !lane_test_vm_flag((uintptr_t)aligned, "nh", &found) && found;
        bool later = true;
        for (uint32_t block = 1; later && block < 4; block += 1)
        {
            later = lane_test_vm_flag((uintptr_t)aligned + block * BUSTER_ARENA_HUGE_PAGE_BYTES, "nh", &found) && found;
        }
        lane_test_expect(tally, inside == 3 && started && later, "a split from inside a 2 MB took the wrong pages");
        munmap(raw, 5 * BUSTER_ARENA_HUGE_PAGE_BYTES);
    }
    lane_test_expect(tally, raw != MAP_FAILED, "the split's mapping couldn't be made");
    // An arena with 8 MB of base pages keeps them whole: its commits count the 2 MB past them alone.
    const uint64_t wide_small = 4 * BUSTER_ARENA_HUGE_PAGE_BYTES;
    arena_medium_splits = 0;
    Arena wide = arena_reserve_small(BUSTER_LANE_TEST_LARGE_ARENA, wide_small);
    const bool wide_pushed = wide.base != 0 && arena_push(&wide, BUSTER_ARENA_HUGE_PAGE_BYTES, 1) == wide.base && arena_push(&wide, wide_small + 1, 1) != 0;
    const uint32_t wide_split = arena_medium_splits;
    const uint64_t wide_past = wide.base != 0 ? wide.committed - wide.mapping_offset - wide.small : 0;
    lane_test_expect(tally, wide_pushed && wide_past != 0 && wide_split == wide_past / BUSTER_ARENA_HUGE_PAGE_BYTES, "an arena with medium pages split its base pages");
    arena_release(&wide);
#if BUSTER_ARENA_GROWTH
    // An arena that grows its mapping in place (arena_extend) keeps each stretch it maps out of 2 MB pages as well.
    // In steps, most of which start inside a 2 MB an earlier one split; and one with 8 MB of base pages, as above.
    arena_medium_splits = 0;
    Arena growing = arena_reserve_growing(1ull << 30, 1ull << 30, BUSTER_ARENA_SMALL_BYTES);
    bool grown = growing.base != 0 && arena_push(&growing, growing.small + 1, 1) == growing.base;
    for (uint32_t step = 0; grown && step < 12; step += 1)
    {
        grown = arena_push(&growing, BUSTER_ARENA_HUGE_PAGE_BYTES / 4, 1) != 0;
    }
    const uint32_t grown_count = arena_medium_splits;
    const uint64_t grown_past = growing.base != 0 ? growing.committed - growing.mapping_offset - growing.small : 0;
    grown = grown && growing.huge && grown_past >= 3 * BUSTER_ARENA_HUGE_PAGE_BYTES + 1 &&
            grown_count == (grown_past + BUSTER_ARENA_HUGE_PAGE_BYTES - 1) / BUSTER_ARENA_HUGE_PAGE_BYTES;
    arena_medium_splits = 0;
    Arena growing_wide = arena_reserve_growing(1ull << 30, 1ull << 30, wide_small);
    const bool wide_grown = growing_wide.base != 0 && arena_push(&growing_wide, BUSTER_ARENA_HUGE_PAGE_BYTES, 1) == growing_wide.base &&
                            arena_push(&growing_wide, wide_small + 1, 1) != 0;
    const uint32_t wide_grown_count = arena_medium_splits;
    const uint64_t wide_grown_past = growing_wide.base != 0 ? growing_wide.committed - growing_wide.mapping_offset - growing_wide.small : 0;
    lane_test_expect(tally, growing_wide.base == 0 || (wide_grown && wide_grown_past != 0 &&
                                                       wide_grown_count == (wide_grown_past + BUSTER_ARENA_HUGE_PAGE_BYTES - 1) / BUSTER_ARENA_HUGE_PAGE_BYTES),
                     "a growing arena with medium pages split its base pages");
    arena_release(&growing_wide);
    bool grown_split = grown;
    for (uint32_t block = 0; grown_split && block < 3; block += 1)
    {
        const uintptr_t boundary = (uintptr_t)growing.base + growing.small + block * BUSTER_ARENA_HUGE_PAGE_BYTES;
        grown_split = (boundary & (BUSTER_ARENA_HUGE_PAGE_BYTES - 1)) == 0 && lane_test_vm_flag_in(boundary, "nh", &found, &first, &last) && found && first == boundary &&
                      last == boundary + BUSTER_ARENA_PAGE_BYTES && lane_test_vm_flag(boundary + BUSTER_ARENA_PAGE_BYTES, "hg", &found) && found;
    }
    lane_test_expect(tally, growing.base == 0 || grown_split, "a growing arena with medium pages didn't keep the first page of each 2 MB a base page");
    arena_release(&growing);
#endif
    // With one left of the process's budget of them, the first 2 MB alone is kept out of huge pages.
    arena_medium_splits = BUSTER_ARENA_MEDIUM_SPLITS - 1;
    Arena budgeted = arena_reserve(BUSTER_LANE_TEST_LARGE_ARENA);
    const uintptr_t budgeted_huge = (uintptr_t)budgeted.base + budgeted.small;
    const bool spent = budgeted.base != 0 && arena_push(&budgeted, pushed, 1) == budgeted.base && lane_test_vm_flag(budgeted_huge, "nh", &found) && found &&
                       lane_test_vm_flag_in(budgeted_huge + BUSTER_ARENA_HUGE_PAGE_BYTES, "hg", &found, &first, &last) && found &&
                       first == budgeted_huge + BUSTER_ARENA_PAGE_BYTES && last >= budgeted_huge + 3 * BUSTER_ARENA_HUGE_PAGE_BYTES;
    lane_test_expect(tally, spent, "an arena with medium pages didn't stop at the process's budget of them");
    arena_release(&budgeted);
    ArenaTable tables[] = {
        { .bytes = 3 * BUSTER_ARENA_HUGE_PAGE_BYTES, .small = BUSTER_ARENA_HUGE_PAGE_BYTES },
    };
    Arena table_arena = arena_reserve_tables(tables, 1);
    const bool base_pages = table_arena.base != 0 && !lane_test_vm_flag((uintptr_t)tables[0].base + 2 * BUSTER_ARENA_HUGE_PAGE_BYTES, "hg", &found) && found;
    lane_test_expect(tally, base_pages, "an arena of tables took huge pages' advice with medium pages");
    arena_release(&table_arena);
    arena_pages_busy = was_busy;
    arena_pages_medium = was_medium;
    arena_medium_splits = were_split;
}

// The reservations that keep 2 MB or more in base pages (#1444), mapped VM_NOHUGEPAGE (arena_stack_base_pages:
// MAP_STACK) where the kernel maps MAP_STACK so, and advised MADV_NOHUGEPAGE by a call of their own elsewhere: the same
// pages either way. An arena with 8 MB of base pages, before its first commit and as it commits past them; a busy host's
// arena (arena_pages_busy); and an arena of tables, a table of base pages throughout beside one with huge pages past
// its first 2 MB. MAP_STACK splits no mapping: before its first commit, the wide arena's base pages are one mapping with
// the rest of its reservation, where the advice split them off. And the kernel releases arena_page_policy reads.
static void lane_test_stack_base_pages(LaneTestTally* tally)
{
    static const struct
    {
        const char* release;
        bool maps;
    } releases[] = {
        { "6.18.50-2-lts", true }, { "6.7.0", true }, { "6.7", true }, { "6.07.1", true }, { "7.0.0", true }, { "10.1", true },
        { "6.6.69", false },       { "5.15.0-91-generic", false }, { "6", false }, { "6.", false }, { "6.x", false },
        { "", false },             { "abc", false }, { "16000000000.1", false },
    };
    for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(releases); i += 1)
    {
        lane_test_expect(tally, arena_kernel_maps_stack_base_pages(releases[i].release) == releases[i].maps, "a kernel's release was misread");
    }
    struct utsname kernel;
    const bool supported = uname(&kernel) == 0 && arena_kernel_maps_stack_base_pages(kernel.release);
    const bool was_stack = arena_stack_base_pages;
    const bool was_busy = arena_pages_busy;
    for (uint32_t mode = 0; mode < (supported ? 2u : 1u); mode += 1)
    {
        arena_stack_base_pages = mode == 1;
        bool found = false;
        uint64_t first = 0;
        uint64_t last = 0;
        const uint64_t wide_small = 4 * BUSTER_ARENA_HUGE_PAGE_BYTES;
        Arena wide = arena_reserve_small(BUSTER_LANE_TEST_LARGE_ARENA, wide_small);
        if (wide.base != 0)
        {
            const bool head = lane_test_vm_flag_in((uintptr_t)wide.base, "nh", &found, &first, &last) && found;
            const bool whole = last > (uintptr_t)wide.base + wide_small;
            lane_test_expect(tally, head && whole == arena_stack_base_pages, "an arena's 8 MB of base pages weren't mapped or advised as asked");
            const bool pushed = arena_push(&wide, wide_small, 1) == wide.base;
            const bool base_pages = lane_test_vm_flag((uintptr_t)wide.base + wide_small - 1, "nh", &found) && found &&
                                    !(lane_test_huge_capable((uintptr_t)wide.base + wide_small / 2, &found) || !found);
            const bool past = arena_push(&wide, 1, 1) != 0 && lane_test_vm_flag((uintptr_t)wide.base + wide_small, "hg", &found) && found &&
                              lane_test_vm_flag((uintptr_t)wide.base + BUSTER_LANE_TEST_LARGE_ARENA - 1, "hg", &found) && found;
            const bool kept = lane_test_vm_flag((uintptr_t)wide.base, "nh", &found) && found;
            lane_test_expect(tally, pushed && base_pages && past && kept && wide.huge, "an arena with 8 MB of base pages took other pages than it asked for");
        }
        lane_test_expect(tally, wide.base != 0, "an arena with 8 MB of base pages couldn't be reserved");
        arena_release(&wide);
        arena_pages_busy = true;
        Arena busy = arena_reserve(BUSTER_LANE_TEST_LARGE_ARENA);
        const bool busy_pushed = busy.base != 0 && arena_push(&busy, 3 * BUSTER_ARENA_HUGE_PAGE_BYTES, 1) == busy.base;
        const bool busy_base = busy_pushed && lane_test_vm_flag((uintptr_t)busy.base, "nh", &found) && found &&
                               lane_test_vm_flag((uintptr_t)busy.base + 2 * BUSTER_ARENA_HUGE_PAGE_BYTES, "nh", &found) && found &&
                               lane_test_vm_flag((uintptr_t)busy.base + BUSTER_LANE_TEST_LARGE_ARENA - 1, "nh", &found) && found &&
                               !(lane_test_huge_capable((uintptr_t)busy.base + 2 * BUSTER_ARENA_HUGE_PAGE_BYTES, &found) || !found) && !busy.huge;
        lane_test_expect(tally, busy_base, "a busy host's arena may take huge pages");
        arena_release(&busy);
        arena_pages_busy = was_busy;
        ArenaTable tables[] = {
            { .bytes = 2 * BUSTER_ARENA_HUGE_PAGE_BYTES + 5, .small = 4 * BUSTER_ARENA_HUGE_PAGE_BYTES },
            { .bytes = 3 * BUSTER_ARENA_HUGE_PAGE_BYTES, .small = BUSTER_ARENA_HUGE_PAGE_BYTES },
        };
        Arena held = arena_reserve_tables(tables, BUSTER_ARRAY_LENGTH(tables));
        if (held.base != 0)
        {
            const uintptr_t plain = (uintptr_t)tables[0].base;
            const uintptr_t split = (uintptr_t)tables[1].base;
            const bool plain_base = lane_test_vm_flag(plain, "nh", &found) && found && lane_test_vm_flag(plain + tables[0].bytes - 1, "nh", &found) && found &&
                                    !(lane_test_huge_capable(plain + BUSTER_ARENA_HUGE_PAGE_BYTES, &found) || !found);
            const bool split_head = lane_test_vm_flag(split, "nh", &found) && found && !(lane_test_huge_capable(split, &found) || !found);
            const bool split_tail = (split + BUSTER_ARENA_HUGE_PAGE_BYTES) % BUSTER_ARENA_HUGE_PAGE_BYTES == 0 &&
                                    lane_test_vm_flag(split + BUSTER_ARENA_HUGE_PAGE_BYTES, "hg", &found) && found &&
                                    lane_test_huge_capable(split + BUSTER_ARENA_HUGE_PAGE_BYTES, &found) && found;
            lane_test_expect(tally, plain_base && split_head && split_tail, "an arena of tables' pages aren't each table's own arena's");
        }
        lane_test_expect(tally, held.base != 0, "an arena of tables couldn't be reserved");
        arena_release(&held);
    }
    arena_stack_base_pages = was_stack;
}

// Whether [mapping, mapping + bytes) is in the stretch that reservations are taken from together (arena_regions), in
// its lower half (`down` 1) or its upper one (0). A mapping of a reservation's own can be there too, in the hole a
// released arena left: lane_test_carved says which.
static bool lane_test_in_region(uint32_t down, uintptr_t mapping, uint64_t bytes)
{
    const uintptr_t middle = __atomic_load_n(&arena_regions.middle, __ATOMIC_ACQUIRE);
    const bool mapped = middle > BUSTER_ARENA_REGION_REFUSED;
    return mapped && (down != 0 ? mapping >= middle - BUSTER_ARENA_REGION_BYTES && mapping + bytes <= middle : mapping >= middle && mapping + bytes <= middle + BUSTER_ARENA_REGION_BYTES);
}

// The bytes carved so far from the stretch's lower half (`down` 1) or upper half (0).
static uint64_t lane_test_carved(uint32_t down)
{
    return __atomic_load_n(&arena_regions.carved[down], __ATOMIC_RELAXED);
}

// Reservations taken together (#2873: arena_reservation_map). With the limits fixed and the address space unlimited,
// as a compile's command has them: two arenas reserved one after the other are next to each other in the stretch's
// upper half, each zero-filled and writable where it pushed, as an arena of its own mapping is, and advised huge pages
// past its base pages from its reservation; a release without a pool leaves a small arena mapped and unmaps a large
// one, and unmaps small ones too once BUSTER_ARENA_KEPT_COUNT have been kept, or where commit is charged
// (arena_release_keeps); an arena
// of base pages and an arena of tables come from the lower half, each right below the one before, with their
// mappings' flags; a pool takes a released arena and gives the same one back; commits take an arena's base pages at
// once and then four times what is committed where the kernel charges none, 64 KB and then twice where it does
// (arena_commit); and a region with no room left, a thread
// switched to compact reservations and limits that aren't fixed each leave a reservation a mapping of its own, in no
// region. Where the build has no regions (a sanitizer's) or the kernel refused one, every reservation has its own. In
// a process of its own (lane_test_arena_regions), since a region's bytes count against the address-space limit that
// the checks after this one lower.
static void lane_test_arena_regions_child(LaneTestTally* tally)
{
    static ArenaPool pool;
    const ArenaLimits was_limits = arena_limits;
    const bool was_compact = arena_compact;
    ArenaPool* was_pool = arena_pool;
    arena_pool = 0;
    arena_compact = false;
    arena_limits = (ArenaLimits){
        .fixed = true,
        .address_share = BUSTER_ARENA_MAX_CAPACITY,
        .commit_unbounded = true,
    };
    Arena first = arena_reserve(BUSTER_LANE_TEST_LARGE_ARENA);
    Arena second = arena_reserve(BUSTER_LANE_TEST_LARGE_ARENA);
    const uintptr_t first_mapping = (uintptr_t)first.base - first.mapping_offset;
    const uintptr_t second_mapping = (uintptr_t)second.base - second.mapping_offset;
    const bool regions = BUSTER_ARENA_REGIONS && lane_test_in_region(0, first_mapping, first.mapping_bytes);
    const bool together = lane_test_in_region(0, second_mapping, second.mapping_bytes) && second_mapping == first_mapping + first.mapping_bytes;
    lane_test_expect(tally, first.base != 0 && second.base != 0 && (!regions || together), "two reservations weren't next to each other in a region");
    lane_test_expect(tally, BUSTER_ARENA_REGIONS || !lane_test_in_region(0, first_mapping, first.mapping_bytes), "a build without regions took a reservation from one");
    uint8_t* first_bytes = first.base != 0 ? arena_push(&first, 3 * BUSTER_ARENA_PAGE_BYTES, 1) : 0;
    uint8_t* second_bytes = second.base != 0 ? arena_push(&second, BUSTER_ARENA_SMALL_BYTES + BUSTER_ARENA_HUGE_PAGE_BYTES, 1) : 0;
    bool zero = first_bytes != 0 && second_bytes != 0;
    for (uint64_t i = 0; zero && i < 3 * BUSTER_ARENA_PAGE_BYTES; i += 1)
    {
        zero = first_bytes[i] == 0 && second_bytes[i] == 0;
    }
    if (first_bytes != 0 && second_bytes != 0)
    {
        memset(first_bytes, 0x5a, 3 * BUSTER_ARENA_PAGE_BYTES);
        memset(second_bytes, 0xa5, BUSTER_ARENA_SMALL_BYTES + BUSTER_ARENA_HUGE_PAGE_BYTES);
    }
    lane_test_expect(tally, zero, "a reservation from a region wasn't zero-filled where it pushed");
    // The region of mappings without flags is advised huge pages whole, so its arena needs no advice of its own: its
    // pages past its base pages are advised, and those could be mapped by a huge page.
    bool flagged = false;
    const bool advised = second_bytes != 0 && second.huge && lane_test_vm_flag((uintptr_t)second.base + BUSTER_ARENA_SMALL_BYTES, "hg", &flagged) && flagged &&
                         lane_test_huge_capable((uintptr_t)second.base + BUSTER_ARENA_SMALL_BYTES, &flagged) && flagged;
    const bool base_pages = second_bytes != 0 && !(lane_test_huge_capable((uintptr_t)second.base, &flagged) || !flagged);
    lane_test_expect(tally, !regions || (advised && base_pages), "a region's arena wasn't advised huge pages past its base pages, or its base pages could be huge");
    // Releases without a pool (arena_release_keeps). The first, which pushed three pages, stays mapped; the second,
    // which pushed more than BUSTER_ARENA_KEPT_BYTES, is unmapped: the kernel has no page there. Then small arenas
    // until BUSTER_ARENA_KEPT_COUNT have been kept: the next one's release unmaps it, small as it is.
    const uint8_t* first_page = (const uint8_t*)((uintptr_t)first.base & ~(uintptr_t)(BUSTER_ARENA_PAGE_BYTES - 1));
    const uint8_t* second_page = (const uint8_t*)((uintptr_t)second.base & ~(uintptr_t)(BUSTER_ARENA_PAGE_BYTES - 1));
    const bool neighbour = second_bytes != 0 && second_bytes[0] == 0xa5 && second_bytes[BUSTER_ARENA_SMALL_BYTES + BUSTER_ARENA_HUGE_PAGE_BYTES - 1] == 0xa5;
    arena_release(&first);
    arena_release(&second);
    unsigned char vector = 0;
    const bool first_mapped = first_page != 0 && mincore((void*)first_page, BUSTER_ARENA_PAGE_BYTES, &vector) == 0;
    const bool second_unmapped = second_page != 0 && mincore((void*)second_page, BUSTER_ARENA_PAGE_BYTES, &vector) != 0 && errno == ENOMEM;
    lane_test_expect(tally, neighbour && first.base == 0 && second_unmapped && (!regions || first_mapped), "a small arena's release unmapped it, or a large one's didn't");
    bool every_kept = true;
    uint32_t releases = 1;
    for (; regions && releases < BUSTER_ARENA_KEPT_COUNT; releases += 1)
    {
        Arena small = arena_reserve(BUSTER_LANE_TEST_LARGE_ARENA);
        const uint8_t* page = small.base != 0 && arena_push(&small, 1, 1) != 0 ? (const uint8_t*)((uintptr_t)small.base & ~(uintptr_t)(BUSTER_ARENA_PAGE_BYTES - 1)) : 0;
        arena_release(&small);
        every_kept = every_kept && page != 0 && mincore((void*)page, BUSTER_ARENA_PAGE_BYTES, &vector) == 0;
    }
    Arena past = arena_reserve(BUSTER_LANE_TEST_LARGE_ARENA);
    const uint8_t* past_page = past.base != 0 && arena_push(&past, 1, 1) != 0 ? (const uint8_t*)((uintptr_t)past.base & ~(uintptr_t)(BUSTER_ARENA_PAGE_BYTES - 1)) : 0;
    arena_release(&past);
    const bool past_unmapped = past_page != 0 && mincore((void*)past_page, BUSTER_ARENA_PAGE_BYTES, &vector) != 0 && errno == ENOMEM;
    lane_test_expect(tally, every_kept && past_unmapped, "a process's releases kept more small arenas mapped than they may, or fewer");
    // Where commit is charged, a small arena's release unmaps it, whatever has been kept: with the count as it was
    // before any release.
    const uint32_t kept_count = __atomic_exchange_n(&arena_regions.kept, 0, __ATOMIC_RELAXED);
    arena_limits.commit_unbounded = false;
    Arena charged_small = arena_reserve(BUSTER_LANE_TEST_LARGE_ARENA);
    const uint8_t* charged_page = charged_small.base != 0 && arena_push(&charged_small, 1, 1) != 0 ? (const uint8_t*)((uintptr_t)charged_small.base & ~(uintptr_t)(BUSTER_ARENA_PAGE_BYTES - 1)) : 0;
    arena_release(&charged_small);
    const bool charged_unmapped = charged_page != 0 && mincore((void*)charged_page, BUSTER_ARENA_PAGE_BYTES, &vector) != 0 && errno == ENOMEM;
    lane_test_expect(tally, charged_unmapped && __atomic_load_n(&arena_regions.kept, __ATOMIC_RELAXED) == 0, "a small arena's release stayed mapped where commit is charged");
    arena_limits.commit_unbounded = true;
    __atomic_store_n(&arena_regions.kept, kept_count, __ATOMIC_RELAXED);
    // The other flags' regions: base pages of 2 MB or more (MAP_STACK where the kernel maps them so), and tables.
    Arena wide = arena_reserve_small(BUSTER_LANE_TEST_LARGE_ARENA, 4 * BUSTER_ARENA_HUGE_PAGE_BYTES);
    ArenaTable tables[] = {
        { .bytes = 3 * BUSTER_ARENA_HUGE_PAGE_BYTES, .small = BUSTER_ARENA_HUGE_PAGE_BYTES },
        { .bytes = BUSTER_ARENA_SMALL_BYTES, .small = BUSTER_ARENA_SMALL_BYTES },
    };
    Arena held = arena_reserve_tables(tables, BUSTER_ARRAY_LENGTH(tables));
    const uint32_t wide_down = arena_stack_base_pages ? 1 : 0;
    const uintptr_t wide_mapping = (uintptr_t)wide.base - wide.mapping_offset;
    const uintptr_t held_mapping = (uintptr_t)held.base - held.mapping_offset;
    const bool wide_placed = wide.base != 0 && (!regions || lane_test_in_region(wide_down, wide_mapping, wide.mapping_bytes));
    const bool held_placed = held.base != 0 && (!regions || (lane_test_in_region(1, held_mapping, held.mapping_bytes) && (wide_down == 0 || held_mapping + held.mapping_bytes == wide_mapping)));
    bool found = false;
    const bool uncharged = held.base != 0 && lane_test_vm_flag((uintptr_t)tables[0].base, "nr", &found) && found;
    const bool tabled = held.base != 0 && ((uint8_t*)tables[0].base)[0] == 0 && ((uint8_t*)tables[1].base)[BUSTER_ARENA_SMALL_BYTES - 1] == 0;
    lane_test_expect(tally, wide_placed && held_placed && uncharged && tabled, "an arena of base pages or of tables wasn't in the half of its mapping's flags");
    arena_release(&wide);
    arena_release(&held);
    // A pool takes a released arena of a region and gives the same one back.
    arena_pool = &pool;
    Arena pooled = arena_reserve(BUSTER_LANE_TEST_LARGE_ARENA);
    const uint8_t* pooled_base = pooled.base;
    uint8_t* pooled_bytes = pooled.base != 0 ? arena_push(&pooled, BUSTER_ARENA_SMALL_BYTES, 1) : 0;
    const bool pooled_pushed = pooled_bytes != 0;
    if (pooled_pushed)
    {
        memset(pooled_bytes, 0x77, BUSTER_ARENA_SMALL_BYTES);
    }
    arena_release(&pooled);
    Arena again = arena_reserve(BUSTER_LANE_TEST_LARGE_ARENA);
    const uint8_t* again_bytes = again.base != 0 ? arena_push(&again, BUSTER_ARENA_PAGE_BYTES, 1) : 0;
    lane_test_expect(tally, pooled_pushed && again.base == pooled_base && again_bytes != 0 && again_bytes[0] == 0, "a pool didn't give a region's arena back, emptied");
    arena_release(&again);
    arena_pool_release(&pool);
    arena_pool = 0;
    // Commits where the kernel charges none (arena_commit): an arena's base pages at once, up to
    // BUSTER_ARENA_COMMIT_BYTES of them, then BUSTER_ARENA_COMMIT_GROWTH times what is committed; and where it charges,
    // 64 KB first, whatever the arena's base pages.
    for (uint32_t charged = 0; charged < 2; charged += 1)
    {
        arena_limits.commit_unbounded = charged == 0;
        Arena based = arena_reserve_small(8 * BUSTER_ARENA_HUGE_PAGE_BYTES, BUSTER_ARENA_HUGE_PAGE_BYTES + BUSTER_ARENA_SMALL_BYTES);
        Arena widest = arena_reserve_small(BUSTER_LANE_TEST_LARGE_ARENA, 2 * BUSTER_ARENA_COMMIT_BYTES);
        Arena plain = arena_reserve(BUSTER_LANE_TEST_LARGE_ARENA);
        const bool pushed = based.base != 0 && widest.base != 0 && plain.base != 0 && arena_push(&based, 1, 1) != 0 && arena_push(&widest, 1, 1) != 0 && arena_push(&plain, 1, 1) != 0;
        const uint64_t based_first = pushed ? based.committed - based.mapping_offset : 0;
        const uint64_t widest_first = pushed ? widest.committed - widest.mapping_offset : 0;
        const uint64_t plain_first = pushed ? plain.committed - plain.mapping_offset : 0;
        const bool first_commits = charged == 0 ? based_first == BUSTER_ARENA_HUGE_PAGE_BYTES + BUSTER_ARENA_SMALL_BYTES && widest_first == BUSTER_ARENA_COMMIT_BYTES && plain_first == BUSTER_ARENA_SMALL_BYTES :
                                                  based_first == BUSTER_ARENA_SMALL_BYTES && widest_first == BUSTER_ARENA_SMALL_BYTES && plain_first == BUSTER_ARENA_SMALL_BYTES;
        // Past what is committed: four times it where nothing is charged, twice where it is (the plain arena's to its
        // next huge page boundary, at least).
        const bool more = pushed && arena_push(&widest, widest_first, 1) != 0 && arena_push(&plain, plain_first, 1) != 0;
        const uint64_t widest_second = more ? widest.committed - widest.mapping_offset : 0;
        const uint64_t plain_second = more ? plain.committed - plain.mapping_offset : 0;
        // Where commit is charged, a commit past the first 64 KB takes what its push needs, within twice what was
        // committed.
        const bool widest_grew = charged == 0 ? widest_second == BUSTER_ARENA_COMMIT_GROWTH * widest_first : widest_second > widest_first && widest_second <= 2 * widest_first + BUSTER_ARENA_PAGE_BYTES;
        const uint64_t factor = charged == 0 ? BUSTER_ARENA_COMMIT_GROWTH : 2;
        const bool second_commits = widest_grew && plain_second >= factor * plain_first && plain_second < factor * plain_first + BUSTER_ARENA_HUGE_PAGE_BYTES;
        if (!pushed || !first_commits || !more || !second_commits)
        {
            printf("  arenas: with commit %s, first commits of %llu, %llu and %llu bytes, then %llu and %llu\n", charged == 0 ? "uncharged" : "charged", (unsigned long long)based_first,
                   (unsigned long long)widest_first, (unsigned long long)plain_first, (unsigned long long)widest_second, (unsigned long long)plain_second);
        }
        lane_test_expect(tally, pushed && first_commits && more && second_commits, "an arena's commits weren't its base pages and then a multiple of what it had committed");
        arena_release(&based);
        arena_release(&widest);
        arena_release(&plain);
    }
    // No room left in the region, compact reservations, and limits that aren't fixed: a mapping of the reservation's own,
    // which carves nothing.
    arena_limits.commit_unbounded = true;
    const uint64_t carved = lane_test_carved(0);
    __atomic_store_n(&arena_regions.carved[0], BUSTER_ARENA_REGION_BYTES - BUSTER_ARENA_PAGE_BYTES, __ATOMIC_RELAXED);
    Arena full = arena_reserve(BUSTER_LANE_TEST_LARGE_ARENA);
    const bool full_own = lane_test_carved(0) == BUSTER_ARENA_REGION_BYTES - BUSTER_ARENA_PAGE_BYTES;
    __atomic_store_n(&arena_regions.carved[0], carved, __ATOMIC_RELAXED);
    arena_compact = true;
    Arena compact = arena_reserve(BUSTER_ARENA_SMALL_BYTES);
    arena_compact = false;
    arena_limits = (ArenaLimits){ 0 };
    Arena unfixed = arena_reserve(BUSTER_LANE_TEST_LARGE_ARENA);
    const bool own = full.base != 0 && compact.base != 0 && unfixed.base != 0 && arena_push(&full, 1, 1) != 0 && arena_push(&compact, 1, 1) != 0 && arena_push(&unfixed, 1, 1) != 0 &&
                     full_own && lane_test_carved(0) == carved;
    lane_test_expect(tally, own, "a reservation that a region can't take didn't map its own");
    // With the limits fixed again, the next one is carved where the last one ended.
    arena_limits = (ArenaLimits){
        .fixed = true,
        .address_share = BUSTER_ARENA_MAX_CAPACITY,
        .commit_unbounded = true,
    };
    Arena next = arena_reserve(BUSTER_LANE_TEST_LARGE_ARENA);
    lane_test_expect(tally, next.base != 0 && (!regions || lane_test_carved(0) == carved + next.mapping_bytes), "a reservation after those wasn't carved from the region");
    arena_release(&next);
    arena_release(&full);
    arena_release(&compact);
    arena_release(&unfixed);
    arena_limits = was_limits;
    arena_compact = was_compact;
    arena_pool = was_pool;
}

// lane_test_arena_regions_child in a process of its own: one check here, that every check of its passed.
static void lane_test_arena_regions(LaneTestTally* tally)
{
    fflush(stdout);
    const pid_t child = fork();
    if (child == 0)
    {
        LaneTestTally own = { 0 };
        lane_test_arena_regions_child(&own);
        fflush(stdout);
        _exit(own.failures == 0 && own.checks != 0 ? 0 : 1);
    }
    int status = 0;
    const bool waited = child > 0 && waitpid(child, &status, 0) == child;
    lane_test_expect(tally, waited && WIFEXITED(status) && WEXITSTATUS(status) == 0, "the checks of reservations taken together failed in their process");
}

// A compile's reservations taken together where huge pages are taken unadvised (arena_pages_unadvised, #1213), in a
// process of its own with a region of its own, mapped unadvised: an arena with huge pages past its base pages, and one
// with 8 MB of base pages, are carved from the upper half, neither advised huge pages nor against them past their base
// pages; an arena of tables with huge pages is carved from the upper half too, its tables' base pages advised against
// huge pages and their huge pages neither, where the lower half, mapped MAP_STACK and so VM_NOHUGEPAGE whole, would keep
// them base pages (as it did until this check); an arena of tables of base pages alone comes from the lower half. A
// units lane's (a thread with a pool) arenas the same, but its arena of tables stays base pages, in the lower half,
// advised huge pages nowhere.
static void lane_test_arena_regions_unadvised_child(LaneTestTally* tally)
{
    ArenaPool lane_pool = { 0 };
    arena_pool = 0;
    arena_compact = false;
    arena_pages_unadvised = true;
    arena_pages_busy = false;
    arena_pages_medium = false;
    arena_regions.middle = 0;
    arena_regions.carved[0] = 0;
    arena_regions.carved[1] = 0;
    arena_limits = (ArenaLimits){
        .fixed = true,
        .address_share = BUSTER_ARENA_MAX_CAPACITY,
        .commit_unbounded = true,
    };
    bool found = false;
    for (uint32_t pooled = 0; pooled < 2; pooled += 1)
    {
        arena_pool = pooled != 0 ? &lane_pool : 0;
        Arena plain = arena_reserve(BUSTER_LANE_TEST_LARGE_ARENA);
        const uint64_t wide_small = 4 * BUSTER_ARENA_HUGE_PAGE_BYTES;
        Arena wide = arena_reserve_small(BUSTER_LANE_TEST_LARGE_ARENA, wide_small);
        const bool pushed = plain.base != 0 && wide.base != 0 && arena_push(&plain, BUSTER_ARENA_SMALL_BYTES + BUSTER_ARENA_HUGE_PAGE_BYTES, 1) != 0 &&
                            arena_push(&wide, wide_small + 1, 1) != 0;
        const bool regions = BUSTER_ARENA_REGIONS && __atomic_load_n(&arena_regions.middle, __ATOMIC_ACQUIRE) > BUSTER_ARENA_REGION_REFUSED;
        bool arenas = false;
        if (pushed)
        {
            const uintptr_t plain_huge = (uintptr_t)plain.base + BUSTER_ARENA_SMALL_BYTES;
            const uintptr_t wide_huge = (uintptr_t)wide.base + wide_small;
            const bool upper = lane_test_in_region(0, (uintptr_t)plain.base - plain.mapping_offset, plain.mapping_bytes) &&
                               lane_test_in_region(0, (uintptr_t)wide.base - wide.mapping_offset, wide.mapping_bytes);
            const bool plain_ok = lane_test_huge_capable(plain_huge, &found) && found && !lane_test_vm_flag(plain_huge, "hg", &found) && found;
            const bool wide_ok = lane_test_vm_flag((uintptr_t)wide.base, "nh", &found) && found && lane_test_huge_capable(wide_huge, &found) && found &&
                                 !lane_test_vm_flag(wide_huge, "hg", &found) && found;
            arenas = (!regions || upper) && plain_ok && wide_ok;
        }
        lane_test_expect(tally, pushed && arenas, "an unadvised compile's arena wasn't carved from the upper half, or its huge pages aren't as an advised one's");
        ArenaTable tables[] = {
            { .bytes = 3 * BUSTER_ARENA_HUGE_PAGE_BYTES, .small = BUSTER_ARENA_HUGE_PAGE_BYTES / 2 },
            { .bytes = 64, .small = BUSTER_ARENA_SMALL_BYTES },
            { .bytes = 3 * BUSTER_ARENA_HUGE_PAGE_BYTES, .small = 2 * BUSTER_ARENA_HUGE_PAGE_BYTES },
        };
        Arena held = arena_reserve_tables(tables, BUSTER_ARRAY_LENGTH(tables));
        ArenaTable based_tables[] = {
            { .bytes = 2 * BUSTER_ARENA_HUGE_PAGE_BYTES, .small = 2 * BUSTER_ARENA_HUGE_PAGE_BYTES },
            { .bytes = 2 * BUSTER_ARENA_HUGE_PAGE_BYTES, .small = 2 * BUSTER_ARENA_HUGE_PAGE_BYTES },
        };
        Arena based = arena_reserve_tables(based_tables, BUSTER_ARRAY_LENGTH(based_tables));
        bool placed = false;
        if (held.base != 0 && based.base != 0)
        {
            const uintptr_t first = (uintptr_t)tables[0].base;
            const uintptr_t last = (uintptr_t)tables[2].base;
            const bool upper = lane_test_in_region(0, (uintptr_t)held.base - held.mapping_offset, held.mapping_bytes);
            const bool lower = lane_test_in_region(1, (uintptr_t)based.base - based.mapping_offset, based.mapping_bytes);
            const bool lane_lower = lane_test_in_region(1, (uintptr_t)held.base - held.mapping_offset, held.mapping_bytes);
            const bool capable = lane_test_huge_capable(first + BUSTER_ARENA_HUGE_PAGE_BYTES / 2, &found) && found &&
                                 lane_test_huge_capable(last + 2 * BUSTER_ARENA_HUGE_PAGE_BYTES, &found) && found;
            const bool advised = (lane_test_vm_flag(first + tables[0].bytes - 1, "hg", &found) || !found) ||
                                 (lane_test_vm_flag(last + tables[2].bytes - 1, "hg", &found) || !found);
            const bool base = lane_test_vm_flag(first, "nh", &found) && found && lane_test_vm_flag(last, "nh", &found) && found &&
                              !(lane_test_huge_capable((uintptr_t)based_tables[0].base + BUSTER_ARENA_HUGE_PAGE_BYTES, &found) || !found);
            placed = pooled != 0 ? (!regions || (lane_lower && lower)) && !capable && !advised && base
                                 : (!regions || (upper && lower)) && capable && !advised && base;
        }
        lane_test_expect(tally, placed, pooled != 0 ? "an unadvised compile's lane's arena of tables may take huge pages, or is advised them"
                                                    : "an unadvised compile's arena of tables was carved from the lower half, whose VM_NOHUGEPAGE keeps its huge pages base pages");
        arena_release(&held);
        arena_release(&based);
        arena_release(&plain);
        arena_release(&wide);
    }
    arena_pool = 0;
    arena_pool_release(&lane_pool);
}

// lane_test_arena_regions_unadvised_child in a process of its own: one check here, that every check of its passed.
static void lane_test_arena_regions_unadvised(LaneTestTally* tally)
{
    fflush(stdout);
    const pid_t child = fork();
    if (child == 0)
    {
        LaneTestTally own = { 0 };
        lane_test_arena_regions_unadvised_child(&own);
        fflush(stdout);
        _exit(own.failures == 0 && own.checks != 0 ? 0 : 1);
    }
    int status = 0;
    const bool waited = child > 0 && waitpid(child, &status, 0) == child;
    lane_test_expect(tally, waited && WIFEXITED(status) && WEXITSTATUS(status) == 0, "the checks of an unadvised compile's reservations failed in their process");
}

// Whether `count` bytes at `bytes` are all zero.
static bool lane_test_zero(const uint8_t* bytes, uint64_t count)
{
    bool zero = bytes != 0;
    for (uint64_t i = 0; zero && i < count; i += 1)
    {
        zero = bytes[i] == 0;
    }
    return zero;
}

// Whether the kernel's release (uname's) is `major`.`minor` or later.
static bool lane_test_kernel_at_least(uint64_t major, uint64_t minor)
{
    struct utsname kernel;
    uint64_t numbers[2] = { 0, 0 };
    const bool named = uname(&kernel) == 0;
    const char* at = kernel.release;
    for (uint32_t part = 0; named && part < 2; part += 1)
    {
        while (*at >= '0' && *at <= '9')
        {
            numbers[part] = numbers[part] * 10 + (uint64_t)(*at - '0');
            at += 1;
        }
        at += *at == '.' ? 1 : 0;
    }
    return named && (numbers[0] > major || (numbers[0] == major && numbers[1] >= minor));
}

// A reservation during teardown must see completed resets. Exercise a short return within the second
// range and a refused fallback as well: the latter mapping must disappear without losing its neighbour.
static void lane_test_pool_discards(LaneTestTally* tally, ArenaPool* pool)
{
    const uint64_t bytes = 2 * BUSTER_ARENA_PAGE_BYTES;
    for (uint32_t pass = 0; pass < 3; pass += 1)
    {
        Arena arenas[3];
        uint8_t* data[3];
        bool ready = true;
        for (uint32_t i = 0; i < 3; i += 1)
        {
            arenas[i] = arena_reserve(bytes);
            data[i] = arena_push(&arenas[i], bytes, 1);
            if (data[i] != NULL)
            {
                memset(data[i], 0x5a, bytes);
            }
            ready &= data[i] != NULL;
        }
        pool->batching = true;
        for (uint32_t i = 0; i < 3; i += 1)
        {
            arena_release(&arenas[i]);
        }
        ready &= pool->count == 0 && pool->pending == 3;
        lane_test_expect(tally, ready, "a pending discard was published before reset");
        if (ready && pass == 1)
        {
            const struct iovec first = pool->ranges[0];
            const bool prefix = madvise(first.iov_base, first.iov_len, MADV_DONTNEED) == 0 &&
                                madvise(pool->ranges[1].iov_base, BUSTER_ARENA_PAGE_BYTES, MADV_DONTNEED) == 0;
            lane_test_expect(tally, prefix, "could not set up a short batch discard");
            arena_pool_finish_discards(pool, prefix ? first.iov_len + BUSTER_ARENA_PAGE_BYTES : 0);
        }
        if (ready && pass == 2)
        {
            // madvise refuses an unaligned address; the arena's original mapping is still owned.
            pool->ranges[1].iov_base = data[1] + 1;
            arena_pool_finish_discards(pool, 0);
            unsigned char resident;
            lane_test_expect(tally, pool->count == 2 && mincore(data[1], BUSTER_ARENA_PAGE_BYTES, &resident) < 0 && errno == ENOMEM,
                             "a failed reset kept its mapping");
        }
        const uint32_t expected = pass == 2 ? 2 : 3;
        for (uint32_t i = 0; ready && i < expected; i += 1)
        {
            arenas[i] = arena_reserve(bytes);
            const uint32_t source = pass == 2 && i == 1 ? 0 : 2 - i;
            lane_test_expect(tally, arenas[i].base == data[source] && lane_test_zero(arena_push(&arenas[i], bytes, 1), bytes),
                             "a batched mapping was reused out of order or before its pages were zero");
        }
        pool->batching = false;
        for (uint32_t i = 0; i < 3; i += 1)
        {
            arena_release(&arenas[i]);
        }
        arena_pool_release(pool);
    }
    // Without a writable-prefix query these two ranges exceed MAX_RW_COUNT together, and the third
    // exceeds it on its own. Only one page per mapping needs backing.
    Arena wide[3];
    uint8_t* first[3];
    for (uint32_t i = 0; i < 3; i += 1)
    {
        wide[i] = arena_reserve((i == 2 ? 3ull : 1ull) << 30);
        first[i] = arena_push(&wide[i], 1, 1);
        if (first[i] != NULL)
        {
            first[i][0] = 0xa5;
        }
    }
    pool->opened = true;
    pool->maps = -1;
    pool->batching = true;
    arena_release(&wide[0]);
    arena_release(&wide[1]);
    lane_test_expect(tally, pool->count == 1 && pool->pending == 1 && pool->pending_bytes <= BUSTER_ARENA_DISCARD_BYTES,
                     "two large ranges overfilled the discard vector");
    arena_release(&wide[2]);
    lane_test_expect(tally, pool->count == 3 && pool->pending == 0, "an oversized range entered the discard vector");
    for (uint32_t i = 0; i < 3; i += 1)
    {
        lane_test_expect(tally, first[i] != NULL && !lane_test_resident(first[i]), "a large mapping kept its written page");
    }
    arena_pool_release(pool);
}

// A pool's releases free the pages of their arenas' writable prefixes alone (#3070, arena_pool_writable), where commit
// isn't charged. The prefix is the arena's commit where no copy of it committed further, which one query answers; a
// released arena's pages there are freed, and it is taken again zero. A copy that commits past the arena's commit and
// writes there: the query finds the writable mapping it made, the release frees the copy's page, and reuse reads zero
// there. Without the query (a kernel before Linux 6.11), the release frees the whole mapping's pages, and reuse reads
// zero all the same. arena_pool_release closes the pool's /proc/self/maps. In a process of its own
// (lane_test_arena_pool_writable), as the regions' checks are: its reservations' regions count against the
// address-space limit that later checks lower.
static void lane_test_arena_pool_writable_child(LaneTestTally* tally)
{
    const uint64_t page = BUSTER_ARENA_PAGE_BYTES;
    const bool queries = lane_test_kernel_at_least(6, 11);
    arena_limits = (ArenaLimits){
        .fixed = true,
        .address_share = BUSTER_ARENA_MAX_CAPACITY,
        .commit_unbounded = true,
    };
    static ArenaPool pool;
    arena_pool = &pool;
    lane_test_pool_discards(tally, &pool);
    for (uint32_t asked = 0; asked < 2; asked += 1)
    {
        // The second round's pool can't ask, as on a kernel without PROCMAP_QUERY.
        if (asked == 1)
        {
            if (pool.opened && pool.maps >= 0)
            {
                close(pool.maps);
            }
            pool.opened = true;
            pool.maps = -1;
        }
        const bool asks = asked == 0 && queries;
        Arena arena = arena_reserve(BUSTER_LANE_TEST_LARGE_ARENA);
        uint8_t* const bytes = arena.base != 0 ? arena_push(&arena, 3 * page, page) : 0;
        uint8_t* const mapping = arena.base - arena.mapping_offset;
        if (bytes != 0)
        {
            memset(bytes, 0x5a, 3 * page);
        }
        const uint64_t writable = bytes != 0 ? arena_pool_writable(&pool, mapping, arena.mapping_bytes, arena.committed) : 0;
        lane_test_expect(tally, bytes != 0 && writable == (asks ? arena.committed : arena.mapping_bytes) && (asked == 1 || !queries || pool.maps >= 0),
                         "a pooled arena's writable prefix wasn't its commit, or the whole mapping without the query");
        const uint8_t* const base = arena.base;
        arena_release(&arena);
        lane_test_expect(tally, pool.count == 1 && !lane_test_resident(bytes) && !lane_test_resident(bytes + 2 * page), "a pooled arena's written pages weren't freed");
        // Taken again zero; then a copy commits past its commit and writes at the end of what it pushed.
        arena = arena_reserve(BUSTER_LANE_TEST_LARGE_ARENA);
        const uint8_t* const again = arena.base == base && base != 0 ? arena_push(&arena, 3 * page, page) : 0;
        lane_test_expect(tally, again == bytes && lane_test_zero(again, 3 * page), "a pooled arena wasn't taken again zero");
        const uint64_t arena_end = again != 0 ? arena.committed - arena.mapping_offset : 0;
        Arena copy = arena;
        uint8_t* const far = again != 0 ? arena_push(&copy, arena_end + 8 * page, page) : 0;
        const bool past = far != 0 && copy.committed > arena.committed;
        uint8_t* const far_page = past ? far + arena_end + 7 * page : 0;
        if (past)
        {
            *far_page = 0x55;
        }
        const uint64_t copied = past ? arena_pool_writable(&pool, mapping, arena.mapping_bytes, arena.committed) : 0;
        lane_test_expect(tally, past && (asks ? copied >= copy.committed && copied < arena.mapping_bytes : copied == arena.mapping_bytes),
                         "a pooled arena's writable prefix didn't reach what its copy committed");
        arena_release(&arena);
        lane_test_expect(tally, past && !lane_test_resident((const uint8_t*)((uintptr_t)far_page & ~(uintptr_t)(page - 1))), "a copy's page past its arena's commit wasn't freed");
        arena = arena_reserve(BUSTER_LANE_TEST_LARGE_ARENA);
        const uint8_t* const reused = arena.base == base && past ? arena_push(&arena, 2 * arena_end + 16 * page, page) : 0;
        lane_test_expect(tally, reused != 0 && reused[(uint64_t)(far_page - bytes)] == 0, "a pooled arena whose copy committed past it wasn't taken again zero there");
        arena_release(&arena);
    }
    arena_pool = 0;
    arena_pool_release(&pool);
    lane_test_expect(tally, !pool.opened && pool.count == 0, "a released pool kept its /proc/self/maps");
}

// lane_test_arena_pool_writable_child in a process of its own: one check here, that every check of its passed.
static void lane_test_arena_pool_writable(LaneTestTally* tally)
{
    fflush(stdout);
    const pid_t child = fork();
    if (child == 0)
    {
        LaneTestTally own = { 0 };
        lane_test_arena_pool_writable_child(&own);
        fflush(stdout);
        _exit(own.failures == 0 && own.checks != 0 ? 0 : 1);
    }
    int status = 0;
    const bool waited = child > 0 && waitpid(child, &status, 0) == child;
    lane_test_expect(tally, waited && WIFEXITED(status) && WEXITSTATUS(status) == 0, "the checks of a pool's writable prefixes failed in their process");
}

// arena_clear and arena_rewind (#3070), for memory its owner keeps and knows the written extent of: a short stretch is
// zero again with its pages kept and the bytes on each side of it as they were; of a stretch longer than
// BUSTER_ARENA_CLEAR_BYTES, the first of them are cleared in place and the whole pages past them given back, with the
// bytes on each side, in pages of their own or the stretch's, as they were; and a rewound arena has its length, the
// bytes before it and nothing past it, with its peak at its length.
static void lane_test_arena_clear(LaneTestTally* tally)
{
    const uint64_t page = BUSTER_ARENA_PAGE_BYTES;
    const uint64_t long_bytes = BUSTER_ARENA_CLEAR_BYTES + 37 * page + 123;
    const uint64_t bytes = long_bytes + 4 * page;
    Arena arena = arena_reserve_small(BUSTER_LANE_TEST_LARGE_ARENA, 64 * BUSTER_ARENA_CLEAR_BYTES);
    uint8_t* const memory = arena_push(&arena, bytes, page);
    lane_test_expect(tally, memory != 0, "the cleared arena couldn't be reserved");
    if (memory != 0)
    {
        // A short stretch that starts and ends inside pages.
        memset(memory, 0x5a, bytes);
        arena_clear(memory + 100, 3 * page + 11);
        bool kept = true;
        for (uint64_t i = 0; i < bytes; i += 1)
        {
            const bool cleared = i >= 100 && i < 100 + 3 * page + 11;
            kept = kept && memory[i] == (cleared ? 0 : 0x5a);
        }
        lane_test_expect(tally, kept && lane_test_resident(memory + page) && lane_test_resident(memory + 2 * page),
                         "a short stretch wasn't cleared in place, alone");
        // A long one: its first bytes in place, and the whole pages past them back to the kernel.
        memset(memory, 0x5a, bytes);
        uint8_t* const begin = memory + page + 77;
        arena_clear(begin, long_bytes);
        kept = true;
        for (uint64_t i = 0; i < bytes; i += 1)
        {
            const bool cleared = i >= page + 77 && i < page + 77 + long_bytes;
            kept = kept && memory[i] == (cleared ? 0 : 0x5a);
        }
        lane_test_expect(tally, kept, "a long stretch wasn't cleared, alone");
        // Reading them above mapped the zero page: cleared again, the pages past the first megabyte are the kernel's.
        memset(memory, 0x5a, bytes);
        arena_clear(begin, long_bytes);
        uint8_t* const first_page = (uint8_t*)(((uintptr_t)begin + BUSTER_ARENA_CLEAR_BYTES + page - 1) & ~(uintptr_t)(page - 1));
        uint8_t* const last_page = (uint8_t*)(((uintptr_t)begin + long_bytes) & ~(uintptr_t)(page - 1));
        // (The page of the stretch's middle that is cleared in place: its start, as mincore asks for.)
        const uint8_t* const middle_page = (const uint8_t*)(((uintptr_t)begin + BUSTER_ARENA_CLEAR_BYTES / 2) & ~(uintptr_t)(page - 1));
        lane_test_expect(tally, lane_test_resident(middle_page) && !lane_test_resident(first_page) && !lane_test_resident(last_page - page) &&
                                    lane_test_resident(last_page) && last_page[page - 1] == 0x5a && begin[-1] == 0x5a,
                         "a long stretch didn't keep its first pages and give back the whole ones past them");
        // Rewound: the bytes before the length stay, those up to the peak are zero, and the next pushes start there.
        memset(memory, 0x5a, bytes);
        arena_pop_to(&arena, 5 * page);
        arena_rewind(&arena, 2 * page + 9);
        bool rewound = arena.length == 2 * page + 9 && arena.peak == 2 * page + 9;
        for (uint64_t i = 0; i < bytes; i += 1)
        {
            rewound = rewound && memory[i] == (i < 2 * page + 9 ? 0x5a : 0);
        }
        const uint8_t* const next = arena_push(&arena, 16, 1);
        lane_test_expect(tally, rewound && next == memory + 2 * page + 9 && lane_test_zero(next, 16), "a rewound arena didn't keep its bytes to its length and none past it");
    }
    arena_release(&arena);
}

// Whether each of `count` bytes is `value`.
static bool lane_test_bytes(const uint8_t* bytes, uint64_t count, uint8_t value)
{
    bool result = true;
    for (uint64_t i = 0; i < count; i += 1)
    {
        result = result && bytes[i] == value;
    }
    return result;
}

// Whether each base page of [bytes, bytes + count) is mapped in the process's page table (bit 63 of its
// /proc/self/pagemap entry): a discard that gave the pages back would have unmapped them, and only a fault maps them
// again. The page table says so where the process's count of its faults can't: a sanitizer's runtime faults in its own
// memory (MemorySanitizer maps a large range's shadow afresh when the range is written whole, and the reads that
// check the range fault that shadow in).
static bool lane_test_mapped(const uint8_t* bytes, uint64_t count)
{
    uint64_t entries[512];
    const uint64_t batch = sizeof(entries) / sizeof(entries[0]);
    const uint64_t first = (uintptr_t)bytes / BUSTER_ARENA_PAGE_BYTES;
    const uint64_t end = ((uintptr_t)bytes + count + BUSTER_ARENA_PAGE_BYTES - 1) / BUSTER_ARENA_PAGE_BYTES;
    const int pagemap = open("/proc/self/pagemap", O_RDONLY | O_CLOEXEC);
    bool result = pagemap >= 0 && count != 0;
    for (uint64_t page = first; result && page < end; page += batch)
    {
        const uint64_t wanted = end - page < batch ? end - page : batch;
        result = pread(pagemap, entries, wanted * sizeof(uint64_t), (off_t)(page * sizeof(uint64_t))) == (ssize_t)(wanted * sizeof(uint64_t));
        for (uint64_t i = 0; result && i < wanted; i += 1)
        {
            result = (entries[i] >> 63) != 0;
        }
    }
    if (pagemap >= 0)
    {
        close(pagemap);
    }
    return result;
}

#define BUSTER_LANE_TEST_WARM_CAPACITY (64ull << 20)

// A process whose warm arenas are a file's (#2850, arena_reserve_warm), `directory` a tmpfs's: the claim and its lock;
// what a warm reservation is, and which are ordinary ones; commits, in whole huge pages allocated in the file; clears in
// place and discards that do nothing; a slot's next arena, which finds the bytes its last one left; a refused
// allocation, past which the arena is the process's own memory; another process's claim, of the next file; and the
// claim's end.
static void lane_test_arena_warm_file_child(LaneTestTally* tally, const char* directory)
{
    const uint64_t page = BUSTER_ARENA_PAGE_BYTES;
    const uint64_t huge = BUSTER_ARENA_HUGE_PAGE_BYTES;
    const uint64_t bytes = 3 * huge + 123;
    char path[PATH_MAX];
    char next_path[PATH_MAX];
    snprintf(path, sizeof(path), "%s/buster-arena-0", directory);
    snprintf(next_path, sizeof(next_path), "%s/buster-arena-1", directory);
    // A call with neither a directory nor the fill begins nothing; the first with one does, and a later one changes
    // nothing while it stands.
    const bool begun = !arena_warm_begin(0, BUSTER_ARENA_WARM_BASE_PAGES) && arena_warm.state == 0 && arena_warm_begin(directory, BUSTER_ARENA_WARM_BASE_PAGES) &&
                       !arena_warm_begin(0, BUSTER_ARENA_WARM_FILL);
    Arena arena = arena_reserve_warm(BUSTER_LANE_TEST_WARM_CAPACITY, 2);
    const ArenaWarmSlot* slot = arena_warm.slots + 2;
    struct stat status = { 0 };
    const bool claimed = begun && stat(path, &status) == 0 && (status.st_mode & 0777) == 0600 && !arena_warm.fill && arena_warm.pid == getpid();
    lane_test_expect(tally, claimed && arena.warm == 3 && ((uintptr_t)arena.base & (huge - 1)) == 0 && arena.capacity == BUSTER_LANE_TEST_WARM_CAPACITY && !arena_untouched(&arena) &&
                                arena_warm_holds(arena.base) && arena_warm_holds(arena.base + BUSTER_LANE_TEST_WARM_CAPACITY - 1) && !arena_warm_holds(arena.base - 1) &&
                                !arena_warm_holds(arena.base + BUSTER_LANE_TEST_WARM_CAPACITY) && slot->place == 2 * BUSTER_ARENA_WARM_SLOT_BYTES && !slot->own,
                     "a warm arena wasn't its slot's part of the claimed file, from a huge page's boundary and never untouched");
    // What another process's claim would meet: a second description of the file, which can't be locked.
    const int second = open(path, O_RDWR | O_CLOEXEC);
    lane_test_expect(tally, second >= 0 && flock(second, LOCK_EX | LOCK_NB) != 0 && errno == EWOULDBLOCK, "the claimed file wasn't held");
    // Ordinary arenas: the slot's second, one of no slot, and one that its base pages hold.
    Arena again = arena_reserve_warm(BUSTER_LANE_TEST_WARM_CAPACITY, 2);
    Arena past = arena_reserve_warm(BUSTER_LANE_TEST_WARM_CAPACITY, BUSTER_ARENA_WARM_SLOTS);
    Arena little = arena_reserve_warm(BUSTER_ARENA_SMALL_BYTES, 3);
    lane_test_expect(tally, again.base != 0 && again.warm == 0 && arena_untouched(&again) && past.base != 0 && past.warm == 0 && little.base != 0 && little.warm == 0 &&
                                arena_warm.taken == 4,
                     "a taken slot's reservation, one past the slots or one of base pages alone wasn't an ordinary arena");
    arena_release(&again);
    arena_release(&past);
    arena_release(&little);
    // A commit: whole huge pages, allocated in the file. On a busy host that gives medium pages (#2536), the file's are
    // still the mount's: none of them is split (arena_medium_split).
    const bool was_medium = arena_pages_medium;
    arena_pages_medium = true;
    arena_medium_splits = 0;
    uint8_t* memory = arena_push(&arena, bytes, 1);
    arena_pages_medium = was_medium;
    const bool allocated = memory == arena.base && arena.committed == 4 * huge && slot->allocated == 4 * huge && fstat(arena_warm.file, &status) == 0 &&
                           (uint64_t)status.st_blocks * 512 >= 4 * huge && arena_medium_splits == 0;
    lane_test_expect(tally, allocated, "a warm arena's commit wasn't whole huge pages, allocated in its file");
    if (allocated)
    {
        // A long stretch is cleared in place, alone: given back, a file's pages return as they were.
        memset(memory, 0x5a, bytes);
        const uint64_t cleared = BUSTER_ARENA_CLEAR_BYTES + 5 * page + 9;
        arena_clear(memory + 77, cleared);
        lane_test_expect(tally, lane_test_bytes(memory, 77, 0x5a) && lane_test_zero(memory + 77, cleared) && lane_test_bytes(memory + 77 + cleared, bytes - 77 - cleared, 0x5a),
                         "a long stretch of a warm arena wasn't cleared, alone");
        // A discard leaves its pages mapped: each is in the page table after it, as before (lane_test_mapped), and holds
        // what it held.
        memset(memory, 0x5a, bytes);
        arena_pop_to(&arena, huge);
        const bool mapped = lane_test_mapped(memory, bytes);
        arena_discard(&arena);
        arena_discard_huge(&arena);
        lane_test_expect(tally, mapped && lane_test_mapped(memory, bytes) && lane_test_bytes(memory, bytes, 0x5a), "a warm arena's discard unmapped its pages");
        // A rewind clears to the peak in place, and the arena is as little untouched as before.
        arena_rewind(&arena, page + 9);
        lane_test_expect(tally, arena.length == page + 9 && lane_test_bytes(memory, page + 9, 0x5a) && lane_test_zero(memory + page + 9, bytes - page - 9) && !arena_untouched(&arena),
                         "a rewound warm arena didn't keep its bytes to its length and none past it, or was untouched");
        // The slot's next arena finds the bytes its last one left, at their places.
        memset(memory, 0x5a, bytes);
        memory[huge + 3] = 0x77;
    }
    arena_release(&arena);
    lane_test_expect(tally, arena.base == 0 && arena_warm.taken == 0 && slot->mapping == 0 && !arena_warm_holds(memory), "a released warm arena kept its slot");
    arena = arena_reserve_warm(BUSTER_LANE_TEST_WARM_CAPACITY, 2);
    memory = arena_push(&arena, bytes, 1);
    lane_test_expect(tally, allocated && arena.warm == 3 && memory != 0 && lane_test_bytes(memory, huge + 3, 0x5a) && memory[huge + 3] == 0x77 &&
                                lane_test_bytes(memory + huge + 4, bytes - huge - 4, 0x5a),
                     "a slot's next arena didn't find the bytes its last one left");
    // An allocation the file system refuses (here a descriptor in the file's place, which has none): the arena goes on
    // in the process's own memory past what the file holds of it, which stays. That memory takes an ordinary arena's
    // pages: on a busy host that gives medium pages, each 2 MB of it is split, 6 of them, from the 4 the file holds.
    const int file = arena_warm.file;
    const int null = open("/dev/null", O_RDWR | O_CLOEXEC);
    arena_warm.file = null;
    arena_pages_medium = true;
    arena_medium_splits = 0;
    uint8_t* more = memory != 0 && null >= 0 ? arena_push(&arena, 6 * huge, 1) : 0;
    arena_pages_medium = was_medium;
    arena_warm.file = file;
    const bool own = more != 0 && slot->own && slot->allocated == 4 * huge && arena.committed == 10 * huge && lane_test_zero(memory + 4 * huge, 5 * huge + 123) &&
                     arena_medium_splits == 6;
    lane_test_expect(tally, own, "a warm arena whose allocation was refused didn't go on in the process's own memory");
    if (own)
    {
        memset(more, 0x33, 6 * huge);
        // The file holds what was written before the refusal, and nothing of what was written after it.
        uint8_t held = 0;
        uint8_t past = 0xff;
        const bool read = pread(file, &held, 1, (off_t)(slot->place + huge + 3)) == 1 && pread(file, &past, 1, (off_t)(slot->place + 5 * huge)) == 1;
        lane_test_expect(tally, lane_test_bytes(memory, huge + 3, 0x5a) && memory[huge + 3] == 0x77 && lane_test_bytes(memory + huge + 4, bytes - huge - 4, 0x5a) &&
                                    lane_test_bytes(more, 6 * huge, 0x33) && read && held == 0x77 && past == 0,
                         "a warm arena that went on in the process's own memory lost its bytes, or wrote the file's");
    }
    arena_release(&arena);
    // A file that can't be mapped (the same descriptor, a device's): the reservation is an ordinary arena, its slot free.
    arena_warm.file = null;
    Arena unmapped = null >= 0 ? arena_reserve_warm(BUSTER_LANE_TEST_WARM_CAPACITY, 2) : (Arena){ 0 };
    arena_warm.file = file;
    lane_test_expect(tally, unmapped.base != 0 && unmapped.warm == 0 && arena_untouched(&unmapped) && arena_warm.taken == 0,
                     "a reservation whose file couldn't be mapped wasn't an ordinary arena, or kept its slot");
    arena_release(&unmapped);
    if (null >= 0)
    {
        close(null);
    }
    // Another process's claim: the next file, this one's being held.
    fflush(stdout);
    const pid_t other = fork();
    if (other == 0)
    {
        // The process this one forked has its descriptor and not its claim: an ordinary arena, until it has ended what
        // it inherited and begun for itself, which claims the next file.
        Arena inherited = arena_reserve_warm(BUSTER_LANE_TEST_WARM_CAPACITY, 0);
        const bool ordinary = inherited.base != 0 && inherited.warm == 0 && !arena_warm_begin(directory, BUSTER_ARENA_WARM_BASE_PAGES);
        arena_release(&inherited);
        arena_warm_end();
        const bool again = arena_warm.state == 0 && arena_warm_begin(directory, BUSTER_ARENA_WARM_BASE_PAGES);
        Arena its = arena_reserve_warm(BUSTER_LANE_TEST_WARM_CAPACITY, 0);
        const bool next = its.warm == 1 && arena_warm.file >= 0 && fstat(arena_warm.file, &status) == 0 && stat(next_path, &status) == 0 && arena_push(&its, 16, 1) != 0;
        _exit(ordinary && again && next ? 0 : 1);
    }
    int ended = 0;
    lane_test_expect(tally, other > 0 && waitpid(other, &ended, 0) == other && WIFEXITED(ended) && WEXITSTATUS(ended) == 0,
                     "a forked process took its parent's file, or didn't claim the next one for itself");
    // Unlocked, the file is free for the next process, and the claim stands.
    arena_warm_unlock();
    lane_test_expect(tally, second >= 0 && flock(second, LOCK_EX | LOCK_NB) == 0 && flock(second, LOCK_UN) == 0 && arena_warm.state == 2, "the unlocked file stayed held");
    // The end does nothing while a warm arena is reserved; after it, the process begins again, by other flags.
    arena = arena_reserve_warm(BUSTER_LANE_TEST_WARM_CAPACITY, 5);
    arena_warm_end();
    const bool standing = arena.warm == 6 && arena_warm.state == 2 && arena_warm.file == file;
    arena_release(&arena);
    arena_warm_end();
    const bool ended_claim = arena_warm.state == 0 && arena_warm.file == -1 && fcntl(file, F_GETFD) == -1;
    Arena ordinary = arena_reserve_warm(BUSTER_LANE_TEST_WARM_CAPACITY, 2);
    const bool none = ordinary.base != 0 && ordinary.warm == 0;
    arena_release(&ordinary);
    const bool anew = arena_warm_begin(directory, BUSTER_ARENA_WARM_BASE_PAGES | BUSTER_ARENA_WARM_FILL) && arena_warm.state == 2 && arena_warm.fill && arena_warm.file >= 0;
    arena = arena_reserve_warm(BUSTER_LANE_TEST_WARM_CAPACITY, 2);
    memory = arena_push(&arena, 16, 1);
    lane_test_expect(tally, standing && ended_claim && none && anew && arena.warm == 3 && memory != 0 && lane_test_bytes(memory, 16, BUSTER_ARENA_WARM_PATTERN),
                     "a claim ended under a reserved arena, or its end didn't close the file and let the process begin again");
    arena_release(&arena);
    arena_warm_end();
    if (second >= 0)
    {
        close(second);
    }
    unlink(path);
    unlink(next_path);
}

// A process whose claim finds no file to take: a directory that isn't there (`refusal` 0), a file of the directory's that
// is open to others (1), a directory that is no tmpfs's (2), one of a tmpfs's that gives its files base pages, which
// only the tests' flag takes (3), and a file that is another user's, which only root can make (4). Its warm
// reservations are ordinary arenas.
static void lane_test_arena_warm_refused_child(LaneTestTally* tally, const char* directory, uint32_t refusal)
{
    char path[PATH_MAX];
    snprintf(path, sizeof(path), "%s/%s", directory, refusal == 0 ? "missing" : "buster-arena-0");
    const int open_file = refusal == 1 || refusal == 4 ? open(path, O_RDWR | O_CREAT | O_CLOEXEC, 0600) : -1;
    const bool prepared = (refusal != 1 || (open_file >= 0 && fchmod(open_file, 0644) == 0)) && (refusal != 4 || (open_file >= 0 && fchown(open_file, 65534, (gid_t)-1) == 0));
    arena_warm_begin(refusal == 0 ? path : directory, refusal == 3 ? 0 : BUSTER_ARENA_WARM_BASE_PAGES);
    Arena arena = arena_reserve_warm(BUSTER_LANE_TEST_WARM_CAPACITY, 0);
    static const char* const refusals[] = {
        "a directory that isn't there gave a warm arena",
        "a file that is open to others was claimed",
        "a file of no tmpfs was claimed",
        "a file of a tmpfs's base pages was claimed unasked",
        "another user's file was claimed",
    };
    lane_test_expect(tally, prepared && arena_warm.state == 3 && arena_warm.file == -1 && arena.base != 0 && arena.warm == 0 && arena_untouched(&arena) && arena_warm.taken == 0,
                     refusals[refusal]);
    arena_release(&arena);
    // The end of a claim that took no file lets the process begin again.
    arena_warm_end();
    lane_test_expect(tally, arena_warm.state == 0 && arena_warm_begin(0, BUSTER_ARENA_WARM_FILL) && arena_warm.state == 2, "a claim that took no file didn't end");
    if (open_file >= 0)
    {
        close(open_file);
    }
    if (refusal != 0)
    {
        unlink(path);
    }
}

// A process whose warm arenas are filled, without a file: each commit's bytes are the pattern before a push returns
// them, once, whichever copy of the arena commits.
static void lane_test_arena_warm_fill_child(LaneTestTally* tally)
{
    const uint64_t huge = BUSTER_ARENA_HUGE_PAGE_BYTES;
    arena_warm_begin(0, BUSTER_ARENA_WARM_FILL);
    Arena arena = arena_reserve_warm(BUSTER_LANE_TEST_WARM_CAPACITY, 1);
    const ArenaWarmSlot* slot = arena_warm.slots + 1;
    // The process's own memory from the start, without a file to allocate in, which takes an ordinary arena's pages: on
    // a busy host that gives medium pages (#2536), each 2 MB of its first commit is split.
    const bool own = arena.warm == 2 && arena_warm.file == -1 && slot->own && !arena_untouched(&arena);
    const bool was_medium = arena_pages_medium;
    arena_pages_medium = true;
    arena_medium_splits = 0;
    uint8_t* memory = arena_push(&arena, huge + 5, 1);
    arena_pages_medium = was_medium;
    const bool filled = own && memory != 0 && arena.committed == 2 * huge && slot->filled == 2 * huge && lane_test_bytes(memory, 2 * huge, BUSTER_ARENA_WARM_PATTERN) &&
                        arena_medium_splits == 2;
    lane_test_expect(tally, filled, "a filled warm arena's first commit wasn't the pattern");
    if (filled)
    {
        memset(memory, 0x11, huge + 5);
        // A copy commits past the arena, and writes there; the arena's next commit, from where its own ended, fills only
        // what no commit has.
        Arena copy = arena;
        uint8_t* copied = arena_push(&copy, 3 * huge, 1);
        const bool through = copied != 0 && copy.committed == 5 * huge && arena.committed == 2 * huge && lane_test_bytes(copied + huge - 5, 3 * huge, BUSTER_ARENA_WARM_PATTERN);
        if (through)
        {
            memset(copied, 0x22, 3 * huge);
        }
        uint8_t* next = through ? arena_push(&arena, 5 * huge, 1) : 0;
        lane_test_expect(tally, next == copied && next != 0 && arena.committed == 7 * huge && slot->filled == 7 * huge && lane_test_bytes(memory, huge + 5, 0x11) &&
                                    lane_test_bytes(next, 3 * huge, 0x22) && lane_test_bytes(next + 3 * huge, 2 * huge, BUSTER_ARENA_WARM_PATTERN),
                         "a commit after a copy's filled what the copy wrote, or left bytes of its own unfilled");
        // A commit takes a quarter more than is committed, in whole huge pages, where the push needs less: 9 after 7.
        const bool full = next != 0 && arena_push(&arena, 7 * huge - arena.length, 1) != 0 && arena.committed == 7 * huge;
        lane_test_expect(tally, full && arena_push(&arena, 16, 1) != 0 && arena.committed == 9 * huge && slot->filled == 9 * huge,
                         "a warm arena's commit didn't grow by a quarter of what was committed");
    }
    arena_release(&arena);
}

// The warm arenas' cases, each in a process of its own, as a process claims once: `kind` 0 is the file's, 1 to 5 the
// refusals and 6 the fill's. One check here, that every check of the case passed.
static void lane_test_arena_warm_case(LaneTestTally* tally, const char* directory, uint32_t kind)
{
    fflush(stdout);
    const pid_t child = fork();
    if (child == 0)
    {
        LaneTestTally own = { 0 };
        if (kind == 0)
        {
            lane_test_arena_warm_file_child(&own, directory);
        }
        else if (kind < 6)
        {
            lane_test_arena_warm_refused_child(&own, directory, kind - 1);
        }
        else
        {
            lane_test_arena_warm_fill_child(&own);
        }
        fflush(stdout);
        _exit(own.failures == 0 && own.checks != 0 ? 0 : 1);
    }
    int status = 0;
    const bool waited = child > 0 && waitpid(child, &status, 0) == child;
    lane_test_expect(tally, waited && WIFEXITED(status) && WEXITSTATUS(status) == 0, "the checks of a process's warm arenas failed in their process");
}

// Warm arenas (#2850). The file's cases need a tmpfs the tests may write: /dev/shm, or the user's runtime directory.
// The case of a directory that is no tmpfs's takes the tests' temporary directory, where that is none.
static void lane_test_arena_warm(LaneTestTally* tally)
{
    char directory[PATH_MAX];
    const char* runtime = getenv("XDG_RUNTIME_DIR");
    struct statfs system = { 0 };
    snprintf(directory, sizeof(directory), "/dev/shm/buster-warm-XXXXXX");
    bool made = mkdtemp(directory) != 0;
    if (!made && runtime != 0 && runtime[0] != 0)
    {
        snprintf(directory, sizeof(directory), "%s/buster-warm-XXXXXX", runtime);
        made = mkdtemp(directory) != 0;
    }
    if (made && statfs(directory, &system) == 0 && (uint64_t)system.f_type == BUSTER_ARENA_WARM_TMPFS)
    {
        lane_test_arena_warm_case(tally, directory, 0);
        lane_test_arena_warm_case(tally, directory, 1);
        lane_test_arena_warm_case(tally, directory, 2);
        // Where the tmpfs gives a file base pages, which the file's block size says, no claim takes it unasked.
        char probe[PATH_MAX];
        struct stat status = { 0 };
        snprintf(probe, sizeof(probe), "%s/probe", directory);
        const int probed = open(probe, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
        const bool base_pages = probed >= 0 && fstat(probed, &status) == 0 && (uint64_t)status.st_blksize < BUSTER_ARENA_HUGE_PAGE_BYTES;
        if (probed >= 0)
        {
            close(probed);
            unlink(probe);
        }
        if (base_pages)
        {
            lane_test_arena_warm_case(tally, directory, 4);
        }
        if (geteuid() == 0)
        {
            lane_test_arena_warm_case(tally, directory, 5);
        }
    }
    else
    {
        printf("  arenas: no tmpfs to write a file in: the warm arenas' file checks are skipped\n");
    }
    if (made)
    {
        rmdir(directory);
    }
    char other[PATH_MAX];
    snprintf(other, sizeof(other), "%s/buster-warm-XXXXXX", oracle_temporary_directory());
    if (mkdtemp(other) != 0)
    {
        if (statfs(other, &system) == 0 && (uint64_t)system.f_type != BUSTER_ARENA_WARM_TMPFS)
        {
            lane_test_arena_warm_case(tally, other, 3);
        }
        rmdir(other);
    }
    lane_test_arena_warm_case(tally, directory, 6);
}

static bool lane_test_arenas(void)
{
    LaneTestTally tally = { 0 };
    // The checks choose the arenas' page policy themselves, from an idle host's: the process may have started on a busy
    // one, with either of its policies (arena_pages_busy, arena_pages_medium).
    const bool started_busy = arena_pages_busy;
    const bool started_medium = arena_pages_medium;
    arena_pages_busy = false;
    arena_pages_medium = false;
    lane_test_stack_base_pages(&tally);
    lane_test_medium_pages(&tally);
    lane_test_arena_regions(&tally);
    lane_test_arena_regions_unadvised(&tally);
    lane_test_arena_pool_writable(&tally);
    lane_test_arena_clear(&tally);
    lane_test_arena_warm(&tally);

    // /proc/loadavg's runnable tasks, which arena_host_busy compares with the CPUs online (#672).
    static const struct
    {
        const char* text;
        uint64_t runnable;
    } loads[] = {
        { "0.52 0.58 0.59 8/1234 56789\n", 8 },
        { "12.00 9.50 7.25 1/987 4321\n", 1 },
        { "0.00 0.00 0.00 15/15 1", 15 },
        { "0.00 0.00 0.00 99999999999/5 1\n", UINT32_MAX },
        { "0.00 0.00 0.00 /5 1\n", 0 },
        { "no slash here\n", 0 },
        { "", 0 },
    };
    for (uint64_t i = 0; i < BUSTER_ARRAY_LENGTH(loads); i += 1)
    {
        lane_test_expect(&tally, arena_loadavg_runnable(loads[i].text, strlen(loads[i].text)) == loads[i].runnable,
                         "/proc/loadavg's runnable tasks were misread");
    }
    // Text cut before the slash says nothing.
    lane_test_expect(&tally, arena_loadavg_runnable(loads[0].text, 15) == 0, "/proc/loadavg cut before its slash was read");

    // Every power-of-two alignment, each after a 1-byte push that leaves the arena misaligned.
    Arena arena = arena_reserve(64ull << 20);
    lane_test_expect(&tally, arena.base != 0 && arena.capacity == 64ull << 20, "a 64 MB arena couldn't be reserved");
    for (uint64_t alignment = 1; arena.base != 0 && alignment <= BUSTER_ARENA_HUGE_PAGE_BYTES; alignment *= 2)
    {
        arena_pop_to(&arena, 0);
        const uint8_t* first = arena_push(&arena, 1, 1);
        const uint8_t* aligned = arena_push(&arena, 100, alignment);
        const uintptr_t expected = ((uintptr_t)arena.base + 1 + alignment - 1) & ~(alignment - 1);
        lane_test_expect(&tally, first == arena.base && (uintptr_t)aligned == expected && arena.length == expected - (uintptr_t)arena.base + 100,
                         "a push isn't at the first aligned address after the last");
    }

    // Invalid alignments fail and leave the arena as it was.
    static const uint64_t invalid_alignments[] = { 0, 3, 12, 48, 1000, (1ull << 20) + 1 };
    for (uint64_t i = 0; i < BUSTER_ARRAY_LENGTH(invalid_alignments); i += 1)
    {
        const uint64_t length = arena.length;
        lane_test_expect(&tally, arena_push(&arena, 1, invalid_alignments[i]) == 0 && arena.length == length, "an alignment that isn't a power of two was accepted");
    }
    arena_release(&arena);
    lane_test_expect(&tally, arena.base == 0 && arena.capacity == 0 && arena.length == 0, "a released arena keeps its memory");

    // arena_discard (#628): past the length, from the first huge page boundary after it, the bytes read zero again, and a
    // push there takes them so; below that boundary they keep what was written, and the length and the peak stay. At a
    // length on a boundary, every byte past it goes. Borrowed storage keeps every byte.
    const uint64_t written_bytes = 3 * BUSTER_ARENA_HUGE_PAGE_BYTES + 100;
    static const uint64_t discard_lengths[] = { BUSTER_ARENA_HUGE_PAGE_BYTES / 2 + 7, 0, BUSTER_ARENA_PAGE_BYTES };
    for (uint64_t l = 0; l < BUSTER_ARRAY_LENGTH(discard_lengths); l += 1)
    {
        Arena discarded = arena_reserve(64ull << 20);
        uint8_t* bytes = discarded.base != 0 ? arena_push(&discarded, written_bytes, 64) : 0;
        lane_test_expect(&tally, bytes == discarded.base && bytes != 0, "an arena to discard couldn't be pushed");
        if (bytes != 0)
        {
            memset(bytes, 0x5a, written_bytes);
            const uint64_t length = discard_lengths[l];
            arena_pop_to(&discarded, length);
            const uint64_t peak = discarded.peak;
            arena_discard(&discarded);
            const uintptr_t boundary = ((uintptr_t)bytes + length + BUSTER_ARENA_HUGE_PAGE_BYTES - 1) & ~(uintptr_t)(BUSTER_ARENA_HUGE_PAGE_BYTES - 1);
            const uint64_t cut = boundary - (uintptr_t)bytes;
            bool kept = true;
            bool zeroed = true;
            for (uint64_t i = 0; i < written_bytes; i += 1)
            {
                kept &= i >= cut || bytes[i] == 0x5a;
                zeroed &= i < cut || bytes[i] == 0;
            }
            lane_test_expect(&tally, kept && zeroed && discarded.length == length && discarded.peak == peak,
                             "a discard changed the bytes below the boundary past the length, left those past it, or moved the length or the peak");
            const uint8_t* again = arena_push(&discarded, written_bytes - length, 1);
            bool fresh = again == bytes + length;
            for (uint64_t i = cut; fresh && i < written_bytes; i += 1)
            {
                fresh = bytes[i] == 0;
            }
            lane_test_expect(&tally, fresh, "a push past a discard didn't take its pages again, zero");
        }
        arena_release(&discarded);
    }
    // arena_discard_huge (#777): the same from the first huge page boundary past the length, but only to the last one at or
    // below the peak, so that no huge page is freed in part: the bytes past it keep what was written, the length and the
    // peak stay, and a push past the length takes the freed pages again, zero.
    for (uint64_t l = 0; l < BUSTER_ARRAY_LENGTH(discard_lengths); l += 1)
    {
        Arena discarded = arena_reserve(64ull << 20);
        uint8_t* bytes = discarded.base != 0 ? arena_push(&discarded, written_bytes, 64) : 0;
        lane_test_expect(&tally, bytes == discarded.base && bytes != 0, "an arena to discard in whole huge pages couldn't be pushed");
        if (bytes != 0)
        {
            memset(bytes, 0x5a, written_bytes);
            const uint64_t length = discard_lengths[l];
            arena_pop_to(&discarded, length);
            const uint64_t peak = discarded.peak;
            arena_discard_huge(&discarded);
            const uintptr_t boundary = ((uintptr_t)bytes + length + BUSTER_ARENA_HUGE_PAGE_BYTES - 1) & ~(uintptr_t)(BUSTER_ARENA_HUGE_PAGE_BYTES - 1);
            const uintptr_t last = ((uintptr_t)bytes + peak) & ~(uintptr_t)(BUSTER_ARENA_HUGE_PAGE_BYTES - 1);
            const uint64_t cut = boundary - (uintptr_t)bytes;
            const uint64_t stop = last > boundary ? last - (uintptr_t)bytes : cut;
            bool kept = true;
            bool zeroed = true;
            for (uint64_t i = 0; i < written_bytes; i += 1)
            {
                const bool freed = i >= cut && i < stop;
                kept &= freed || bytes[i] == 0x5a;
                zeroed &= !freed || bytes[i] == 0;
            }
            lane_test_expect(&tally, stop > cut && kept && zeroed && discarded.length == length && discarded.peak == peak,
                             "a discard in whole huge pages freed part of one, missed a whole one, or moved the length or the peak");
            const uint8_t* again = arena_push(&discarded, stop - length, 1);
            bool fresh = again == bytes + length;
            for (uint64_t i = cut; fresh && i < stop; i += 1)
            {
                fresh = bytes[i] == 0;
            }
            lane_test_expect(&tally, fresh, "a push past a discard in whole huge pages didn't take its pages again, zero");
        }
        arena_release(&discarded);
    }
    uint8_t borrowed_bytes[2 * BUSTER_ARENA_PAGE_BYTES];
    memset(borrowed_bytes, 0x77, sizeof(borrowed_bytes));
    Arena borrowed = { .base = borrowed_bytes, .capacity = sizeof(borrowed_bytes), .peak = sizeof(borrowed_bytes) };
    arena_discard(&borrowed);
    bool borrowed_kept = true;
    for (uint64_t i = 0; i < sizeof(borrowed_bytes); i += 1)
    {
        borrowed_kept &= borrowed_bytes[i] == 0x77;
    }
    lane_test_expect(&tally, borrowed_kept, "a discard touched borrowed storage");

    // The driver's arenas start with arena_small_floor's 16 MB of base pages: a discard at a length inside them goes from
    // the next huge page boundary after it there, across the region's end into its huge pages, and one past the region
    // as in any other arena.
    const uint64_t small_region = 16ull << 20;
    const uint64_t small_written = small_region + 3 * BUSTER_ARENA_HUGE_PAGE_BYTES + 100;
    const uint64_t small_lengths[] = { 3 * BUSTER_ARENA_HUGE_PAGE_BYTES + 7, small_region - 1, small_region + BUSTER_ARENA_PAGE_BYTES };
    for (uint64_t l = 0; l < BUSTER_ARRAY_LENGTH(small_lengths); l += 1)
    {
        Arena discarded = arena_reserve_small(64ull << 20, small_region);
        uint8_t* bytes = discarded.base != 0 ? arena_push(&discarded, small_written, 64) : 0;
        lane_test_expect(&tally, bytes == discarded.base && bytes != 0 && discarded.small == small_region, "an arena with base pages to discard couldn't be pushed");
        if (bytes != 0)
        {
            memset(bytes, 0x5a, small_written);
            const uint64_t length = small_lengths[l];
            arena_pop_to(&discarded, length);
            const uint64_t peak = discarded.peak;
            arena_discard(&discarded);
            const uintptr_t boundary = ((uintptr_t)bytes + length + BUSTER_ARENA_HUGE_PAGE_BYTES - 1) & ~(uintptr_t)(BUSTER_ARENA_HUGE_PAGE_BYTES - 1);
            const uint64_t cut = boundary - (uintptr_t)bytes;
            bool kept = true;
            bool zeroed = true;
            for (uint64_t i = 0; i < small_written; i += 1)
            {
                kept &= i >= cut || bytes[i] == 0x5a;
                zeroed &= i < cut || bytes[i] == 0;
            }
            lane_test_expect(&tally, kept && zeroed && discarded.length == length && discarded.peak == peak,
                             "a discard in an arena's base pages changed the bytes below the boundary, left those past it, or moved the length or the peak");
        }
        arena_release(&discarded);
    }

    // An arena whose writable extent is unknown (arena_unaccounted) keeps every byte.
    Arena unknown = arena_reserve(64ull << 20);
    uint8_t* unknown_bytes = unknown.base != 0 ? arena_push(&unknown, written_bytes, 64) : 0;
    lane_test_expect(&tally, unknown_bytes != 0, "an unaccounted arena couldn't be pushed");
    if (unknown_bytes != 0)
    {
        memset(unknown_bytes, 0x3c, written_bytes);
        arena_unaccounted(&unknown, unknown.committed);
        arena_pop_to(&unknown, 0);
        arena_discard(&unknown);
        bool unknown_kept = true;
        for (uint64_t i = 0; i < written_bytes; i += 1)
        {
            unknown_kept &= unknown_bytes[i] == 0x3c;
        }
        lane_test_expect(&tally, unknown.unaccounted && unknown_kept, "a discard touched an unaccounted arena");
    }
    arena_release(&unknown);

    // Commits run ahead of the peak (to the next huge page boundary here), and the discard stops at the peak's page: what
    // lies past it, which no push wrote, it leaves alone.
    Arena ahead = arena_reserve(64ull << 20);
    const uint64_t ahead_peak = 2 * BUSTER_ARENA_HUGE_PAGE_BYTES + 100;
    uint8_t* ahead_bytes = ahead.base != 0 ? arena_push(&ahead, ahead_peak, 64) : 0;
    const uint64_t ahead_written = ahead.committed - ahead.mapping_offset;
    const uint64_t ahead_page = (ahead_peak + BUSTER_ARENA_PAGE_BYTES - 1) & ~(BUSTER_ARENA_PAGE_BYTES - 1);
    lane_test_expect(&tally, ahead_bytes != 0 && ahead_written > ahead_page + BUSTER_ARENA_PAGE_BYTES, "an arena's commit didn't run ahead of its peak");
    if (ahead_bytes != 0 && ahead_written > ahead_page + BUSTER_ARENA_PAGE_BYTES)
    {
        memset(ahead_bytes, 0x5a, ahead_written);
        arena_pop_to(&ahead, 0);
        arena_discard(&ahead);
        const uintptr_t boundary = ((uintptr_t)ahead_bytes + BUSTER_ARENA_HUGE_PAGE_BYTES - 1) & ~(uintptr_t)(BUSTER_ARENA_HUGE_PAGE_BYTES - 1);
        const uint64_t cut = boundary - (uintptr_t)ahead_bytes;
        bool ahead_zeroed = true;
        bool ahead_kept = true;
        for (uint64_t i = 0; i < ahead_written; i += 1)
        {
            const bool discarded = i >= cut && i < ahead_page;
            ahead_zeroed &= !discarded || ahead_bytes[i] == 0;
            ahead_kept &= discarded || ahead_bytes[i] == 0x5a;
        }
        lane_test_expect(&tally, ahead_zeroed && ahead_kept && ahead.peak == ahead_peak, "a discard went past its arena's peak, or stopped short of it");
    }
    arena_release(&ahead);

    // Filled exactly, then one more byte, which fails without changing the arena.
    const uint64_t small_capacity = 3 * BUSTER_ARENA_PAGE_BYTES + 100;
    Arena small = arena_reserve(small_capacity);
    uint8_t* all = arena_push(&small, small_capacity, 1);
    lane_test_expect(&tally, small.capacity == small_capacity && all == small.base && small.length == small_capacity, "a push of the whole capacity failed");
    lane_test_expect(&tally, arena_push(&small, 1, 1) == 0 && small.length == small_capacity, "a push past the capacity was accepted");
    lane_test_expect(&tally, arena_push(&small, 0, 1) == small.base + small_capacity && small.length == small_capacity, "an empty push at the end failed");
    if (all != 0)
    {
        // Every byte of the reservation can be written.
        memset(all, 0xab, small_capacity);
        lane_test_expect(&tally, all[0] == 0xab && all[small_capacity - 1] == 0xab, "the arena's bytes can't be written");
    }

    // Sizes and counts whose arithmetic overflows fail.
    arena_pop_to(&small, 10);
    lane_test_expect(&tally, arena_push(&small, UINT64_MAX, 1) == 0 && arena_push(&small, UINT64_MAX - 5, 1) == 0 && small.length == 10, "an enormous push was accepted");
    lane_test_expect(&tally, arena_push(&small, small_capacity - 9, 1) == 0 && small.length == 10, "a push one byte too large was accepted");
    lane_test_expect(&tally, arena_push(&small, 16, 1ull << 63) == 0 && small.length == 10, "a push aligned past the address space was accepted");
    lane_test_expect(&tally, arena_push_array(&small, 1ull << 62, 8, 8) == 0 && arena_push_array(&small, UINT64_MAX, UINT64_MAX, 1) == 0 && small.length == 10,
                     "an array whose size overflows was accepted");
    const uint64_t* words = BUSTER_ARENA_PUSH_ARRAY(&small, uint64_t, (small_capacity - 16) / 8);
    lane_test_expect(&tally, words == (const uint64_t*)(small.base + 16) && small.length == 16 + (small_capacity - 16) / 8 * 8, "an array that fits was refused");

    // A measuring arena takes, push for push, what an arena reserved at a page boundary takes, from a base past the user's
    // addresses, and refuses what the capacity doesn't hold.
    Arena measure = arena_measure();
    Arena reserved = arena_reserve_small(8ull << 20, 8ull << 20);
    bool alike = reserved.base != 0 && ((uintptr_t)reserved.base & (BUSTER_ARENA_PAGE_BYTES - 1)) == 0;
    uint64_t random = 0x9e3779b97f4a7c15ull;
    for (uint32_t i = 0; alike && i < 1000; i += 1)
    {
        random = random * 6364136223846793005ull + 1442695040888963407ull;
        const uint64_t size = (random >> 33) % 3000;
        const uint64_t alignment = 1ull << ((random >> 20) % 13);
        const uint8_t* counted = arena_push(&measure, size, alignment);
        const uint8_t* held = arena_push(&reserved, size, alignment);
        // As integers: a measuring arena's addresses are in no object, so subtracting them as pointers is undefined.
        alike = counted != 0 && held != 0 && measure.length == reserved.length &&
                (uintptr_t)counted - (uintptr_t)measure.base == (uintptr_t)held - (uintptr_t)reserved.base;
    }
    lane_test_expect(&tally, alike, "a measuring arena's pushes take other room than a reserved arena's");
    lane_test_expect(&tally, (uintptr_t)measure.base >= BUSTER_ARENA_MAX_CAPACITY && arena_push(&measure, BUSTER_ARENA_MAX_CAPACITY, 1) == 0,
                     "a measuring arena's base is a user's address, or it takes more than its capacity");
    // Its 8 MB of base pages could hold huge pages: advised against them.
    bool found = false;
    const bool advised = lane_test_vm_flag((uintptr_t)reserved.base, "nh", &found) && found;
    lane_test_expect(&tally, advised && !lane_test_huge_capable((uintptr_t)reserved.base, &found) && found, "an arena of 8 MB of base pages may take huge pages");
    arena_release(&reserved);

    // pop_to frees what was pushed since, and the next push gets the same memory.
    arena_pop_to(&small, 10);
    const uint8_t* again = arena_push(&small, 100, 1);
    lane_test_expect(&tally, again == small.base + 10, "a push after pop_to doesn't reuse the memory");
    lane_test_expect(&tally, !lane_test_huge_capable((uintptr_t)small.base, &found) && found, "a small arena isn't kept in base pages");
    arena_release(&small);

    // Arenas that couldn't be reserved have no capacity, and every push fails.
    Arena empty = arena_reserve(0);
    Arena enormous = arena_reserve(1ull << 62);
    lane_test_expect(&tally, empty.base == 0 && empty.capacity == 0 && enormous.base == 0 && enormous.capacity == 0, "an impossible reservation succeeded");
    lane_test_expect(&tally, arena_push(&empty, 1, 1) == 0 && arena_push(&enormous, 1, 1) == 0 && BUSTER_ARENA_PUSH_ARRAY(&empty, uint32_t, 1) == 0,
                     "a push into an arena without capacity was accepted");
    arena_release(&empty);
    arena_release(&enormous);

    // A large reservation: only touched pages are committed, base pages up to base + BUSTER_ARENA_SMALL_BYTES and huge
    // pages from there, which are advised so only once a commit reaches them (#652).
    Arena large = arena_reserve(BUSTER_LANE_TEST_LARGE_ARENA);
    lane_test_expect(&tally, large.base != 0 && large.capacity == BUSTER_LANE_TEST_LARGE_ARENA, "a 64 GB arena couldn't be reserved");
    if (large.base != 0)
    {
        uint8_t* first = arena_push(&large, 1, 1);
        lane_test_expect(&tally, first != 0, "a large arena could not commit its first page");
        if (first != 0)
        {
            first[0] = 1;
        }
        lane_test_expect(&tally, lane_test_resident(large.base), "a touched page isn't committed");
        lane_test_expect(&tally, !lane_test_resident(large.base + BUSTER_ARENA_SMALL_BYTES - BUSTER_ARENA_PAGE_BYTES), "the first touch committed more than its page");
        lane_test_expect(&tally, !lane_test_resident(large.base + (BUSTER_LANE_TEST_LARGE_ARENA / 2)), "an untouched page is committed");
        lane_test_expect(&tally, ((uintptr_t)large.base + BUSTER_ARENA_SMALL_BYTES) % BUSTER_ARENA_HUGE_PAGE_BYTES == 0, "the huge pages don't start on a huge page boundary");
        bool head = !lane_test_huge_capable((uintptr_t)large.base, &found) && found;
        bool head_end = !lane_test_huge_capable((uintptr_t)large.base + BUSTER_ARENA_SMALL_BYTES - 1, &found) && found;
        bool head_huge = lane_test_vm_flag((uintptr_t)large.base, "hg", &found);
        lane_test_expect(&tally, head && head_end && !head_huge, "the start of an arena isn't kept in base pages");
        const bool early = lane_test_vm_flag((uintptr_t)large.base + BUSTER_ARENA_SMALL_BYTES, "hg", &found) || !found;
        lane_test_expect(&tally, !early && !large.huge, "an arena asked for huge pages before a commit reached them");
        // A push past the base pages commits the first huge page, and asks for huge pages from there to the end.
        const uint8_t* past = arena_push(&large, BUSTER_ARENA_SMALL_BYTES, 1);
        lane_test_expect(&tally, past == large.base + 1, "a large arena could not commit past its base pages");
        const bool tail = lane_test_vm_flag((uintptr_t)large.base + BUSTER_ARENA_SMALL_BYTES, "hg", &found) && found;
        const bool tail_end = lane_test_vm_flag((uintptr_t)large.base + BUSTER_LANE_TEST_LARGE_ARENA - 1, "hg", &found) && found;
        lane_test_expect(&tally, tail && tail_end && large.huge, "an arena doesn't ask for huge pages past its start");
        head = !lane_test_huge_capable((uintptr_t)large.base, &found) && found;
        head_end = !lane_test_huge_capable((uintptr_t)large.base + BUSTER_ARENA_SMALL_BYTES - 1, &found) && found;
        head_huge = lane_test_vm_flag((uintptr_t)large.base, "hg", &found);
        lane_test_expect(&tally, head && head_end && !head_huge, "the start of an arena takes huge pages once its pushes go past it");
    }
    arena_release(&large);

    // On a busy host (arena_pages_busy, #672) an arena is advised against huge pages throughout, and its commits past its
    // base pages advise none; so is an arena of tables. The process's own setting (PR_SET_THP_DISABLE) stays as it was,
    // for the processes it starts.
    const bool was_busy = arena_pages_busy;
    const int was_disabled = prctl(PR_GET_THP_DISABLE, 0, 0, 0, 0);
    arena_pages_busy = true;
    Arena busy = arena_reserve(BUSTER_LANE_TEST_LARGE_ARENA);
    const uint8_t* busy_past = busy.base != 0 ? arena_push(&busy, 3 * BUSTER_ARENA_HUGE_PAGE_BYTES, 1) : 0;
    lane_test_expect(&tally, busy_past == busy.base && busy.base != 0, "a busy host's arena couldn't be pushed past its base pages");
    if (busy_past != 0)
    {
        const bool busy_head = lane_test_vm_flag((uintptr_t)busy.base, "nh", &found) && found;
        const bool busy_tail = lane_test_vm_flag((uintptr_t)busy.base + 2 * BUSTER_ARENA_HUGE_PAGE_BYTES, "nh", &found) && found;
        const bool busy_end = lane_test_vm_flag((uintptr_t)busy.base + BUSTER_LANE_TEST_LARGE_ARENA - 1, "nh", &found) && found;
        const bool busy_huge = lane_test_vm_flag((uintptr_t)busy.base + 2 * BUSTER_ARENA_HUGE_PAGE_BYTES, "hg", &found);
        const bool busy_capable = lane_test_huge_capable((uintptr_t)busy.base + 2 * BUSTER_ARENA_HUGE_PAGE_BYTES, &found) || !found;
        lane_test_expect(&tally, busy_head && busy_tail && busy_end && !busy_huge && !busy_capable && !busy.huge,
                         "a busy host's arena may take huge pages");
    }
    arena_release(&busy);
    ArenaTable busy_tables[] = {
        { .bytes = 8 * BUSTER_ARENA_HUGE_PAGE_BYTES, .small = BUSTER_ARENA_SMALL_BYTES },
        { .bytes = 8 * BUSTER_ARENA_HUGE_PAGE_BYTES, .small = BUSTER_ARENA_SMALL_BYTES },
    };
    Arena busy_arena = arena_reserve_tables(busy_tables, BUSTER_ARRAY_LENGTH(busy_tables));
    if (busy_arena.base != 0)
    {
        const uintptr_t inside = (uintptr_t)busy_tables[1].base + 4 * BUSTER_ARENA_HUGE_PAGE_BYTES;
        const bool tables_refused = lane_test_vm_flag(inside, "nh", &found) && found;
        const bool tables_capable = lane_test_huge_capable(inside, &found) || !found;
        lane_test_expect(&tally, tables_refused && !tables_capable, "a busy host's arena of tables may take huge pages");
    }
    lane_test_expect(&tally, busy_arena.base != 0, "a busy host's arena of tables couldn't be reserved");
    arena_release(&busy_arena);
    arena_pages_busy = was_busy;
    lane_test_expect(&tally, prctl(PR_GET_THP_DISABLE, 0, 0, 0, 0) == was_disabled, "a busy host's arenas changed the process's huge pages");

    // An arena with 2 MB or more of base pages (a units lane's floor, #152) is advised against huge pages there, and
    // asks for them past.
    const uint64_t wide_small = 4 * BUSTER_ARENA_HUGE_PAGE_BYTES;
    Arena wide = arena_reserve_small(BUSTER_LANE_TEST_LARGE_ARENA, wide_small);
    lane_test_expect(&tally, wide.base != 0 && arena_push(&wide, wide_small, 1) == wide.base, "an arena with 8 MB of base pages couldn't be pushed");
    if (wide.base != 0)
    {
        const bool wide_head = lane_test_vm_flag((uintptr_t)wide.base, "nh", &found) && found;
        const bool wide_end = lane_test_vm_flag((uintptr_t)wide.base + wide_small - 1, "nh", &found) && found;
        const bool wide_capable = lane_test_huge_capable((uintptr_t)wide.base + wide_small / 2, &found) || !found;
        lane_test_expect(&tally, wide_head && wide_end && !wide_capable && !wide.huge, "an arena's 8 MB of base pages may take huge pages");
        const bool wide_tail = arena_push(&wide, 1, 1) != 0 && lane_test_vm_flag((uintptr_t)wide.base + wide_small, "hg", &found) && found;
        lane_test_expect(&tally, wide_tail && wide.huge, "an arena with 8 MB of base pages doesn't ask for huge pages past them");
    }
    // Through a pool, which frees its pages with MADV_DONTNEED and hands it out again: the advice of both parts stays
    // with the mapping, and Arena.huge with the arena, so that its next commit past the base pages advises nothing again.
    ArenaPool* const saved_pool = arena_pool;
    ArenaPool pool = { 0 };
    arena_pool = &pool;
    const uint8_t* const wide_base = wide.base;
    arena_release(&wide);
    lane_test_expect(&tally, wide_base == 0 || pool.count == 1, "a released arena didn't go to the pool");
    wide = arena_reserve_small(BUSTER_LANE_TEST_LARGE_ARENA, wide_small);
    lane_test_expect(&tally, wide.base == wide_base && pool.count == 0 && wide.length == 0, "a reservation didn't take the pool's arena");
    if (wide.base != 0 && wide.base == wide_base)
    {
        const bool pooled_huge = wide.huge;
        const bool pushed = arena_push(&wide, wide_small + 1, 1) == wide.base;
        const bool pooled_head = lane_test_vm_flag((uintptr_t)wide.base, "nh", &found) && found;
        const bool pooled_tail = lane_test_vm_flag((uintptr_t)wide.base + wide_small, "hg", &found) && found;
        const bool pooled_capable = lane_test_huge_capable((uintptr_t)wide.base + wide_small / 2, &found) || !found;
        lane_test_expect(&tally, pooled_huge && pushed && pooled_head && pooled_tail && !pooled_capable,
                         "a pooled arena lost Arena.huge or its pages' advice");
    }
    arena_pool = saved_pool;
    arena_release(&wide);
    arena_pool_release(&pool);

    // A compile's arenas where the host gives every mapping huge pages (arena_pages_unadvised, #1213): no MADV_HUGEPAGE,
    // and huge pages still where an advised arena has them. An arena with 8 MB of base pages and huge pages past them
    // isn't mapped MAP_STACK, whose VM_NOHUGEPAGE only that advice lifts: its base pages are advised `nh` by a call of
    // their own, and its huge pages aren't. An arena of tables advises its base pages around its tables' huge pages,
    // which no advice covers (the region's lower half, MAP_NORESERVE, has none), whether the region's upper half was
    // advised (as this test's process, a test's, did as it started) or not (a compile's). No pool: these arenas'
    // advice isn't an advised process's.
    {
        ArenaPool* const unadvised_pool = arena_pool;
        arena_pool = 0;
        const bool was_unadvised = arena_pages_unadvised;
        arena_pages_unadvised = true;
        const uint64_t unadvised_small = 4 * BUSTER_ARENA_HUGE_PAGE_BYTES;
        Arena unadvised = arena_reserve_small(BUSTER_LANE_TEST_LARGE_ARENA, unadvised_small);
        const bool unadvised_pushed = unadvised.base != 0 && arena_push(&unadvised, unadvised_small + 1, 1) == unadvised.base;
        lane_test_expect(&tally, unadvised_pushed, "an unadvised arena with 8 MB of base pages couldn't be pushed past them");
        if (unadvised_pushed)
        {
            const bool head = lane_test_vm_flag((uintptr_t)unadvised.base, "nh", &found) && found &&
                              lane_test_vm_flag((uintptr_t)unadvised.base + unadvised_small - 1, "nh", &found) && found;
            const bool head_capable = lane_test_huge_capable((uintptr_t)unadvised.base + unadvised_small / 2, &found) || !found;
            const bool tail_refused = lane_test_vm_flag((uintptr_t)unadvised.base + unadvised_small, "nh", &found) || !found;
            lane_test_expect(&tally, head && !head_capable && !tail_refused && unadvised.huge,
                             "an unadvised arena's base pages may take huge pages, or its huge pages may not");
        }
        arena_release(&unadvised);
        ArenaTable unadvised_tables[] = {
            { .bytes = 3 * BUSTER_ARENA_HUGE_PAGE_BYTES, .small = BUSTER_ARENA_HUGE_PAGE_BYTES / 2 },
            { .bytes = 64, .small = BUSTER_ARENA_SMALL_BYTES },
            { .bytes = 3 * BUSTER_ARENA_HUGE_PAGE_BYTES, .small = 2 * BUSTER_ARENA_HUGE_PAGE_BYTES },
        };
        Arena unadvised_arena = arena_reserve_tables(unadvised_tables, BUSTER_ARRAY_LENGTH(unadvised_tables));
        lane_test_expect(&tally, unadvised_arena.base != 0, "an unadvised arena of tables couldn't be reserved");
        if (unadvised_arena.base != 0)
        {
            const uintptr_t first = (uintptr_t)unadvised_tables[0].base;
            const uintptr_t last = (uintptr_t)unadvised_tables[2].base;
            const bool first_head = lane_test_vm_flag(first, "nh", &found) && found;
            const bool first_tail = lane_test_huge_capable(first + BUSTER_ARENA_HUGE_PAGE_BYTES / 2, &found) && found &&
                                    !lane_test_vm_flag(first + unadvised_tables[0].bytes - 1, "hg", &found) && found;
            const bool middle = !lane_test_huge_capable((uintptr_t)unadvised_tables[1].base, &found) && found;
            const bool last_head = lane_test_vm_flag(last, "nh", &found) && found && lane_test_vm_flag(last + 2 * BUSTER_ARENA_HUGE_PAGE_BYTES - 1, "nh", &found) && found;
            const bool last_tail = lane_test_huge_capable(last + 2 * BUSTER_ARENA_HUGE_PAGE_BYTES, &found) && found &&
                                   !lane_test_vm_flag(last + unadvised_tables[2].bytes - 1, "hg", &found) && found;
            lane_test_expect(&tally, first_head && first_tail && middle && last_head && last_tail,
                             "an unadvised arena of tables' pages aren't an advised one's, or are advised huge");
        }
        arena_release(&unadvised_arena);
        arena_pages_unadvised = was_unadvised;
        arena_pool = unadvised_pool;
    }

    // An arena of tables (arena_reserve_tables, #1128): each table zero, writable, on a page and apart from the others, in
    // the pages an arena of its own would have: base pages alone for a small table, advised against huge pages; base pages
    // to a huge-page boundary then huge pages for a larger one, with 2 MB or more of base pages advised against them. In a
    // pool it serves only a reservation of the same tables, which takes it zero again and with its advice; neither another
    // layout, nor the same tables under a units lane's floor, nor an ordinary reservation of its size.
    ArenaTable tables[] = {
        { .bytes = 3 * BUSTER_ARENA_PAGE_BYTES + 5, .small = BUSTER_ARENA_SMALL_BYTES },
        { .bytes = 3 * BUSTER_ARENA_HUGE_PAGE_BYTES, .small = BUSTER_ARENA_HUGE_PAGE_BYTES / 2 },
        { .bytes = 64, .small = BUSTER_ARENA_SMALL_BYTES },
        { .bytes = 3 * BUSTER_ARENA_HUGE_PAGE_BYTES, .small = 2 * BUSTER_ARENA_HUGE_PAGE_BYTES },
    };
    const uint32_t table_count = BUSTER_ARRAY_LENGTH(tables);
    Arena held = arena_reserve_tables(tables, table_count);
    bool apart = held.base != 0 && held.length == held.capacity;
    for (uint32_t i = 0; apart && i < table_count; i += 1)
    {
        uint8_t* bytes = tables[i].base;
        apart = bytes != 0 && (uintptr_t)bytes % BUSTER_ARENA_PAGE_BYTES == 0 && bytes >= held.base && bytes + tables[i].bytes <= held.base + held.capacity &&
                (i == 0 || (uint8_t*)tables[i - 1].base + tables[i - 1].bytes <= bytes) && bytes[0] == 0 && bytes[tables[i].bytes - 1] == 0;
        if (apart)
        {
            memset(bytes, 0xff, tables[i].bytes);
        }
    }
    lane_test_expect(&tally, apart, "an arena of tables' tables aren't zero, writable and apart");
    uint8_t* const split = tables[1].base;
    uint8_t* const wide_table = tables[3].base;
    if (apart)
    {
        const bool small_tables = !lane_test_huge_capable((uintptr_t)tables[0].base, &found) && found && !lane_test_huge_capable((uintptr_t)tables[2].base, &found) && found;
        const bool split_head = ((uintptr_t)split + BUSTER_ARENA_HUGE_PAGE_BYTES / 2) % BUSTER_ARENA_HUGE_PAGE_BYTES == 0 && !lane_test_vm_flag((uintptr_t)split, "hg", &found) && found;
        const bool split_tail = lane_test_huge_capable((uintptr_t)split + BUSTER_ARENA_HUGE_PAGE_BYTES / 2, &found) && found &&
                                lane_test_vm_flag((uintptr_t)split + tables[1].bytes - 1, "hg", &found) && found;
        const bool wide_head = lane_test_vm_flag((uintptr_t)wide_table, "nh", &found) && found &&
                               lane_test_vm_flag((uintptr_t)wide_table + 2 * BUSTER_ARENA_HUGE_PAGE_BYTES - 1, "nh", &found) && found;
        const bool wide_tail = ((uintptr_t)wide_table + 2 * BUSTER_ARENA_HUGE_PAGE_BYTES) % BUSTER_ARENA_HUGE_PAGE_BYTES == 0 &&
                               lane_test_huge_capable((uintptr_t)wide_table + 2 * BUSTER_ARENA_HUGE_PAGE_BYTES, &found) && found;
        lane_test_expect(&tally, small_tables && split_head && split_tail && wide_head && wide_tail, "an arena of tables' pages aren't each table's own arena's");
    }
    arena_pool = &pool;
    const uint8_t* const held_base = held.base;
    arena_release(&held);
    Arena plain = arena_reserve(held_base != 0 ? (uint64_t)(wide_table - held_base) + tables[3].bytes : BUSTER_ARENA_HUGE_PAGE_BYTES);
    lane_test_expect(&tally, held_base != 0 && pool.count == 1 && plain.base != 0 && plain.base != held_base, "an ordinary reservation took an arena of tables");
    held = arena_reserve_tables(tables, table_count);
    bool reused = held.base == held_base && held_base != 0 && tables[1].base == split && tables[3].base == wide_table && pool.count == 0;
    for (uint32_t i = 0; reused && i < table_count; i += 1)
    {
        const uint8_t* bytes = tables[i].base;
        reused = bytes[0] == 0 && bytes[tables[i].bytes - 1] == 0;
    }
    reused = reused && lane_test_vm_flag((uintptr_t)split + tables[1].bytes - 1, "hg", &found) && found && lane_test_vm_flag((uintptr_t)wide_table, "nh", &found) && found;
    lane_test_expect(&tally, reused, "a pooled arena of tables wasn't taken again, zero and with its advice");
    arena_release(&held);
    tables[0].bytes += BUSTER_ARENA_PAGE_BYTES;
    Arena other = arena_reserve_tables(tables, table_count);
    tables[0].bytes -= BUSTER_ARENA_PAGE_BYTES;
    const uint64_t saved_floor = arena_small_floor;
    arena_small_floor = 16ull << 20;
    Arena floored = arena_reserve_tables(tables, table_count);
    const bool floored_base = floored.base != 0 && !lane_test_huge_capable((uintptr_t)tables[1].base + BUSTER_ARENA_HUGE_PAGE_BYTES / 2, &found) && found;
    arena_small_floor = saved_floor;
    lane_test_expect(&tally, other.base != 0 && other.base != held_base && floored.base != 0 && floored.base != held_base && floored_base && pool.count == 1,
                     "an arena of tables served another layout, or the floor's");
    Arena* const tables_held[] = { &plain, &other, &floored };
    for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(tables_held); i += 1)
    {
        arena_release(tables_held[i]);
    }
    arena_pool = saved_pool;
    arena_pool_release(&pool);
    // An arena of tables maps no more than its tables did as arenas of their own (arena_mapping_bytes each), but for a
    // page with one table, which a finite RLIMIT_AS bounds (#1203's review: the preprocessor's tables and token columns,
    // grouped, outgrew what a 512 MB limit left a unit's replay for its expansion history). Laid out for sets of 1 to 8
    // tables of a page to 64 MB, of each base-page size the callers ask for: each table in its own pages, in order, and
    // its huge pages, past its base pages, on a huge-page boundary where the arena's base is at the layout's phase.
    uint64_t state = 0x9e3779b97f4a7c15ull;
    bool bounded = true;
    for (uint32_t set = 0; bounded && set < 4096; set += 1)
    {
        ArenaTable laid[8];
        const uint32_t laid_count = 1 + (uint32_t)(lane_test_random(&state) % BUSTER_ARRAY_LENGTH(laid));
        const uint64_t smalls_asked[] = { BUSTER_ARENA_SMALL_BYTES, 4 * BUSTER_ARENA_SMALL_BYTES, BUSTER_ARENA_HUGE_PAGE_BYTES / 2, 2 * BUSTER_ARENA_HUGE_PAGE_BYTES };
        uint64_t separate = 0;
        for (uint32_t i = 0; i < laid_count; i += 1)
        {
            const uint64_t random = lane_test_random(&state);
            laid[i] = (ArenaTable){
                .bytes = 1 + (random >> 8) % ((BUSTER_ARENA_PAGE_BYTES << (random % 15)) + 64),
                .small = smalls_asked[(random >> 4) % BUSTER_ARRAY_LENGTH(smalls_asked)],
            };
            separate += arena_mapping_bytes(laid[i].bytes);
        }
        uint64_t starts[8];
        uint64_t smalls[8];
        uint64_t ends[8];
        uint64_t phase = 0;
        bool huge = false;
        uint64_t layout = 0;
        const uint64_t span = arena_tables_layout(laid, laid_count, starts, smalls, ends, &phase, &huge, &layout);
        bounded = arena_tables_mapping_bytes(span, huge) <= separate + (laid_count == 1 ? BUSTER_ARENA_PAGE_BYTES : 0) && phase < BUSTER_ARENA_HUGE_PAGE_BYTES &&
                  starts[0] == 0 && ends[laid_count - 1] == span;
        for (uint32_t i = 0; bounded && i < laid_count; i += 1)
        {
            const uint64_t pages = (laid[i].bytes + BUSTER_ARENA_PAGE_BYTES - 1) & ~(BUSTER_ARENA_PAGE_BYTES - 1);
            bounded = ends[i] - starts[i] == pages && starts[i] % BUSTER_ARENA_PAGE_BYTES == 0 && (i == 0 || starts[i] >= ends[i - 1]) && smalls[i] <= ends[i] &&
                      (smalls[i] == ends[i] || (phase + smalls[i]) % BUSTER_ARENA_HUGE_PAGE_BYTES == 0);
        }
    }
    lane_test_expect(&tally, bounded, "an arena of tables mapped more than its tables' own arenas, or laid them out wrong");
    // A mapping of tables refused for its size (#1203's review), in a child whose address space may grow 32 MB past what
    // it has: tables of 8 MB map; tables of 48 MB can't, which leaves every table null and records the failure without
    // switching the thread to compact reservations; and tables of 80 MB, past BUSTER_ARENA_COMPACT_BYTES, switch it, so
    // that pp_initialize retries with smaller tables. A sanitizer build injects the refusal instead
    // (arena_test_reservation_allowed), which never switches it, as an arena's injected failure doesn't.
    fflush(stdout);
    const pid_t refusing = fork();
    if (refusing == 0)
    {
        arena_pool = 0;
        arena_compact = false;
        uint64_t pages = 0;
        FILE* statm = fopen("/proc/self/statm", "r");
        const bool sized = statm != NULL && fscanf(statm, "%llu", (unsigned long long*)&pages) == 1;
        if (statm != NULL)
        {
            fclose(statm);
        }
#if BUSTER_SANITIZER_RESOURCES
        lane_test_resources.arena_limited = true;
        lane_test_resources.arena_limit = 32ull << 20;
        const bool limited = sized;
#else
        struct rlimit space;
        bool limited = sized && getrlimit(RLIMIT_AS, &space) == 0;
        space.rlim_cur = pages * BUSTER_ARENA_PAGE_BYTES + (32ull << 20);
        limited = limited && space.rlim_cur <= space.rlim_max && setrlimit(RLIMIT_AS, &space) == 0;
#endif
        ArenaTable fits[] = { { .bytes = 4ull << 20, .small = BUSTER_ARENA_SMALL_BYTES }, { .bytes = 4ull << 20, .small = BUSTER_ARENA_SMALL_BYTES } };
        Arena fitted = limited ? arena_reserve_tables(fits, BUSTER_ARRAY_LENGTH(fits)) : (Arena){ 0 };
        const bool mapped = fitted.base != 0 && fits[1].base != 0 && !arena_compact;
        arena_release(&fitted);
        ArenaTable under[] = { { .bytes = 24ull << 20, .small = BUSTER_ARENA_SMALL_BYTES }, { .bytes = 24ull << 20, .small = BUSTER_ARENA_SMALL_BYTES } };
        const Arena refused_under = mapped ? arena_reserve_tables(under, BUSTER_ARRAY_LENGTH(under)) : (Arena){ .base = (uint8_t*)1 };
        const bool kept = refused_under.base == 0 && under[0].base == 0 && under[1].base == 0 && arena_failure.bytes >= (48ull << 20) && !arena_compact;
        ArenaTable over[] = { { .bytes = 40ull << 20, .small = BUSTER_ARENA_SMALL_BYTES }, { .bytes = 40ull << 20, .small = BUSTER_ARENA_SMALL_BYTES } };
        const Arena refused_over = kept ? arena_reserve_tables(over, BUSTER_ARRAY_LENGTH(over)) : (Arena){ .base = (uint8_t*)1 };
        const bool switched = refused_over.base == 0 && over[0].base == 0 && over[1].base == 0 && arena_compact == !BUSTER_SANITIZER_RESOURCES;
        _exit(switched ? 0 : 1);
    }
    int refusing_status = 0;
    const bool refusals_waited = refusing > 0 && waitpid(refusing, &refusing_status, 0) == refusing;
    lane_test_expect(&tally, refusals_waited && WIFEXITED(refusing_status) && WEXITSTATUS(refusing_status) == 0,
                     "an arena of tables refused for its size didn't fail cleanly, or switched to compact reservations wrongly");
#if !BUSTER_SANITIZER_RESOURCES
    // Tables larger than a host's RAM and swap (#1521), 2 TiB, in a child: heuristic overcommit refused their commit as
    // one request before their mapping was MAP_NORESERVE, as it refused the preprocessor's 10 GB on a host of 8 GB, which
    // then took every later arena of the thread to 64 MB. Where commit charge isn't bounded (arena_commit_unbounded) they
    // commit, writable at both ends and uncharged ("nr" in VmFlags); where it is, a refusal leaves both bases null and
    // sets arena_commit_refused. Neither switches the thread to compact reservations. An address space too small for
    // the mapping skips the check. A sanitizer build, whose runtime lays out the address space itself, leaves it out.
    fflush(stdout);
    const pid_t uncharged = fork();
    if (uncharged == 0)
    {
        arena_pool = 0;
        arena_compact = false;
        arena_commit_refused = false;
        arena_failure = (ArenaFailure){ 0 };
        const bool unbounded = arena_commit_unbounded();
        ArenaTable large[] = {
            { .bytes = 1ull << 40, .small = 1ull << 40 },
            { .bytes = 1ull << 40, .small = 1ull << 40 },
        };
        Arena committed = arena_reserve_tables(large, BUSTER_ARRAY_LENGTH(large));
        const bool mapped = committed.base != 0 || arena_failure.commit;
        bool valid = !mapped;
        if (committed.base != 0)
        {
            uint8_t* first = large[0].base;
            uint8_t* last = (uint8_t*)large[1].base + large[1].bytes - 1;
            first[0] = 0x5a;
            last[0] = 0xa5;
            bool found = false;
            const bool flagged = lane_test_vm_flag((uintptr_t)first, "nr", &found) && found;
            valid = first[0] == 0x5a && last[0] == 0xa5 && !arena_compact && !arena_commit_refused && (flagged || !unbounded);
        }
        else if (mapped)
        {
            valid = !unbounded && large[0].base == 0 && large[1].base == 0 && arena_commit_refused && !arena_compact;
        }
        arena_release(&committed);
        _exit(valid ? 0 : 1);
    }
    int uncharged_status = 0;
    const bool uncharged_waited = uncharged > 0 && waitpid(uncharged, &uncharged_status, 0) == uncharged;
    lane_test_expect(&tally, uncharged_waited && WIFEXITED(uncharged_status) && WEXITSTATUS(uncharged_status) == 0,
                     "tables past the host's memory were refused where commit charge isn't bounded, or a refusal switched the thread");
    // A refused commit (#1521), in a child whose RLIMIT_DATA admits 64 MB more than its data has: tables of 96 MB are
    // refused whole, which sets arena_commit_refused and leaves arena_compact as it was; so is an ordinary arena's push of
    // 96 MB, which leaves the arena as it was. A reservation of 64 GiB after them keeps its capacity, and pushes within
    // the limit, while arena_capacity_shift gives the compact shape to the tables committed whole.
    fflush(stdout);
    const pid_t bounded_commit = fork();
    if (bounded_commit == 0)
    {
        arena_pool = 0;
        arena_compact = false;
        arena_commit_refused = false;
        arena_failure = (ArenaFailure){ 0 };
        uint64_t data = 0;
        FILE* status = fopen("/proc/self/status", "r");
        char line[256];
        while (status != NULL && data == 0 && fgets(line, sizeof(line), status) != NULL)
        {
            unsigned long long kilobytes = 0;
            data = sscanf(line, "VmData: %llu kB", &kilobytes) == 1 ? (uint64_t)kilobytes << 10 : 0;
        }
        if (status != NULL)
        {
            fclose(status);
        }
        struct rlimit limit;
        bool valid = data != 0 && getrlimit(RLIMIT_DATA, &limit) == 0;
        limit.rlim_cur = (rlim_t)(data + (64ull << 20));
        valid = valid && limit.rlim_cur <= limit.rlim_max && setrlimit(RLIMIT_DATA, &limit) == 0;
        const uint32_t full_shift = arena_capacity_shift(1ull << 30);
        ArenaTable over[] = {
            { .bytes = 48ull << 20, .small = 48ull << 20 },
            { .bytes = 48ull << 20, .small = 48ull << 20 },
        };
        Arena refused_tables = valid ? arena_reserve_tables(over, BUSTER_ARRAY_LENGTH(over)) : (Arena){ .base = (uint8_t*)1 };
        valid = valid && refused_tables.base == 0 && over[0].base == 0 && over[1].base == 0 && arena_failure.commit && arena_commit_refused && !arena_compact;
        arena_commit_refused = false;
        Arena ordinary = arena_reserve(64ull << 30);
        const Arena before = ordinary;
        valid = valid && ordinary.capacity == (64ull << 30) && arena_push(&ordinary, 96ull << 20, 64) == 0 && ordinary.length == before.length &&
                ordinary.peak == before.peak && arena_commit_refused && !arena_compact;
        Arena later = arena_reserve(64ull << 30);
        uint8_t* pushed = arena_push(&later, 16ull << 20, 64);
        valid = valid && later.capacity == (64ull << 30) && pushed != 0 && arena_reservation_limit() > BUSTER_ARENA_COMPACT_BYTES;
        if (pushed != 0)
        {
            pushed[(16ull << 20) - 1] = 1;
        }
        valid = valid && full_shift == 0 && arena_capacity_shift(1ull << 30) == 5;
        arena_release(&later);
        arena_release(&ordinary);
        _exit(valid ? 0 : 1);
    }
    int bounded_status = 0;
    const bool bounded_waited = bounded_commit > 0 && waitpid(bounded_commit, &bounded_status, 0) == bounded_commit;
    lane_test_expect(&tally, bounded_waited && WIFEXITED(bounded_status) && WEXITSTATUS(bounded_status) == 0,
                     "a refused commit switched the thread to compact reservations, or didn't shrink the tables committed whole");
#endif
    ArenaTable none[] = { { .bytes = 0, .small = 0, .base = (void*)1 } };
    const Arena refused = arena_reserve_tables(none, 1);
    const Arena empty_tables = arena_reserve_tables(tables, 0);
    lane_test_expect(&tally, refused.base == 0 && none[0].base == 0 && empty_tables.base == 0, "an arena of tables reserved a table of no bytes, or no tables");

    // The limits a compile fixes for its process (arena_limits_fix, #652), in a child: before it fixes them, each
    // reservation's share follows RLIMIT_AS as it is lowered; after, it stays the share of the limit it fixed while the
    // limit goes back to what it was. Only the shares are read, so that a sanitizer build, whose address space is past
    // any such limit already, checks them too.
    fflush(stdout);
    const pid_t fixing = fork();
    if (fixing == 0)
    {
        arena_pool = 0;
        arena_compact = false;
        struct rlimit space;
        bool limited = getrlimit(RLIMIT_AS, &space) == 0;
        const struct rlimit before = space;
        const uint64_t lowered = space.rlim_max != RLIM_INFINITY && space.rlim_max < (128ull << 30) ? (uint64_t)space.rlim_max : 128ull << 30;
        const uint64_t share = (lowered / BUSTER_ARENA_LIMIT_SHARE) & ~(BUSTER_ARENA_PAGE_BYTES - 1);
        space.rlim_cur = lowered;
        limited = limited && setrlimit(RLIMIT_AS, &space) == 0;
        const bool followed = limited && arena_reservation_limit() == share;
        arena_limits_fix();
        const bool restored = setrlimit(RLIMIT_AS, &before) == 0;
        const bool changed = (uint64_t)before.rlim_cur == lowered || arena_address_share() != arena_limits.address_share;
        const bool kept = restored && changed && arena_limits.fixed && arena_reservation_limit() == share;
        _exit(followed && kept ? 0 : 1);
    }
    int fixing_status = 0;
    const bool fixing_waited = fixing > 0 && waitpid(fixing, &fixing_status, 0) == fixing;
    lane_test_expect(&tally, fixing_waited && WIFEXITED(fixing_status) && WEXITSTATUS(fixing_status) == 0,
                     "a reservation's share didn't follow RLIMIT_AS before the limits were fixed, or changed after");
    lane_test_expect(&tally, !arena_limits.fixed, "the tests' process has its limits fixed");

#if BUSTER_ARENA_GROWTH
    // Growing reservations (#1118), in a child whose RLIMIT_AS admits 256 MiB past what it maps: a 64 GiB reservation,
    // past its share, grows in a slot of its own, its base fixed, to 96 MiB and past; a copy of it grows it further, which
    // the arena then finds rather than mapping over; a push past the limit is refused as a reservation (ENOMEM) and leaves
    // the arena and its bytes as they were; its release frees its slot. A reservation within its share doesn't grow.
    fflush(stdout);
    const pid_t growing = fork();
    if (growing == 0)
    {
        arena_pool = 0;
        arena_compact = false;
        arena_failure = (ArenaFailure){ 0 };
        uint64_t pages = 0;
        FILE* statm = fopen("/proc/self/statm", "r");
        bool valid = statm != NULL && fscanf(statm, "%llu", (unsigned long long*)&pages) == 1;
        if (statm != NULL)
        {
            fclose(statm);
        }
        struct rlimit space;
        valid = valid && getrlimit(RLIMIT_AS, &space) == 0;
        space.rlim_cur = pages * BUSTER_ARENA_PAGE_BYTES + (256ull << 20);
        valid = valid && (space.rlim_max == RLIM_INFINITY || space.rlim_cur <= space.rlim_max) && setrlimit(RLIMIT_AS, &space) == 0;
        Arena arena = valid ? arena_reserve(64ull << 30) : (Arena){ 0 };
        uint8_t* const base = arena.base;
        const uintptr_t mapping = (uintptr_t)arena.base - arena.mapping_offset;
        const uint32_t slot = arena_slot_of((const uint8_t*)mapping);
        valid = valid && arena.grows && mapping >= BUSTER_ARENA_SLOT_REGION && slot < BUSTER_ARENA_SLOT_COUNT && arena.capacity > arena_reservation_limit() &&
                arena.capacity <= BUSTER_ARENA_GROWTH_CAPACITY;
        uint8_t* first = valid ? arena_push(&arena, 1, 1) : 0;
        uint8_t* large = first != 0 ? arena_push(&arena, 96ull << 20, 64) : 0;
        valid = valid && large != 0 && arena.base == base;
        if (large != 0)
        {
            first[0] = 0x5a;
            large[0] = 0xa5;
            large[(96ull << 20) - 1] = 0x3c;
        }
        Arena copy = arena;
        uint8_t* copied = valid ? arena_push(&copy, 32ull << 20, 64) : 0;
        uint8_t* after = copied != 0 ? arena_push(&arena, 48ull << 20, 64) : 0;
        valid = valid && after == copied && arena.committed >= copy.committed;
        if (after != 0)
        {
            after[(48ull << 20) - 1] = 0x77;
        }
        const Arena before = arena;
        arena_failure = (ArenaFailure){ 0 };
        const uint8_t* refused = valid ? arena_push(&arena, 512ull << 20, 64) : (uint8_t*)1;
        valid = valid && refused == 0 && arena.length == before.length && arena.peak == before.peak && arena_failure.error == ENOMEM && !arena_failure.commit &&
                first[0] == 0x5a && large[0] == 0xa5 && large[(96ull << 20) - 1] == 0x3c && after[(48ull << 20) - 1] == 0x77;
        arena_release(&arena);
        valid = valid && __atomic_load_n(&arena_slots.bytes[slot], __ATOMIC_RELAXED) == 0;
        Arena within = arena_reserve(1ull << 20);
        valid = valid && within.base != 0 && !within.grows;
        arena_release(&within);
        _exit(valid ? 0 : 1);
    }
    int growing_status = 0;
    const bool growing_waited = growing > 0 && waitpid(growing, &growing_status, 0) == growing;
    lane_test_expect(&tally, growing_waited && WIFEXITED(growing_status) && WEXITSTATUS(growing_status) == 0,
                     "an arena past its share of RLIMIT_AS didn't grow in place, or a refusal changed it");
#endif

    // The executable's .bss in base pages (arena_static_base_pages): a static of this file's there, and its last page. The
    // static is page-aligned so that its page is a whole page of .bss whatever the linker's layout; the advice leaves out
    // .bss's first page when that holds .data's last bytes.
    static uint8_t bss_probe[64] __attribute__((aligned(BUSTER_ARENA_PAGE_BYTES)));
    extern char _end[];
    arena_static_base_pages();
    const bool probe_advised = lane_test_vm_flag((uintptr_t)bss_probe, "nh", &found) && found;
    const bool end_advised = lane_test_vm_flag((uintptr_t)_end - 1, "nh", &found) && found;
    lane_test_expect(&tally, probe_advised && end_advised && bss_probe[0] == 0, "the executable's .bss may take huge pages");

    // The small state of a compile (#2886) must share a base page and remain inside the bounds the advice covers.
    // The marks are absent when another linker places the subsection or the build is dynamic.
    extern char buster_start_data_begin[] __attribute__((weak));
    extern char buster_start_data_end[] __attribute__((weak));
    extern char __bss_start[];
    const uintptr_t start_data_begin = (uintptr_t)buster_start_data_begin;
    const uintptr_t start_data_end = (uintptr_t)buster_start_data_end;
    if (start_data_begin != 0)
    {
        const struct
        {
            const void* address;
            uint64_t bytes;
        } objects[] = {
            { &arena_pages_busy, sizeof(arena_pages_busy) },
            { &arena_pages_medium, sizeof(arena_pages_medium) },
            { &arena_medium_splits, sizeof(arena_medium_splits) },
            { &arena_executable_huge_pages, sizeof(arena_executable_huge_pages) },
            { &arena_stack_base_pages, sizeof(arena_stack_base_pages) },
            { &arena_pages_unadvised, sizeof(arena_pages_unadvised) },
            { &arena_warm, sizeof(arena_warm) },
            { &arena_limits, sizeof(arena_limits) },
            { &arena_regions, sizeof(arena_regions) },
            { &lane_exit_caller, sizeof(lane_exit_caller) },
            { &lane_exit_executable, sizeof(lane_exit_executable) },
        };
        bool packed = start_data_begin >= (uintptr_t)__bss_start && start_data_end <= (uintptr_t)_end && start_data_end > start_data_begin &&
                      (start_data_begin & (BUSTER_ARENA_PAGE_BYTES - 1)) == 0 && start_data_end - start_data_begin <= BUSTER_ARENA_PAGE_BYTES;
        for (uint32_t i = 0; i < sizeof(objects) / sizeof(objects[0]); i += 1)
        {
            const uintptr_t address = (uintptr_t)objects[i].address;
            packed &= address >= start_data_begin && address <= start_data_end && objects[i].bytes <= start_data_end - address &&
                      (address & (BUSTER_LANE_CACHE_LINE_BYTES - 1)) == 0;
        }
        const bool start_data_advised = lane_test_vm_flag(start_data_begin, "nh", &found) && found;
        lane_test_expect(&tally, packed, "the compile's small writable state is not together in one page of .bss");
        lane_test_expect(&tally, start_data_advised, "the compile's small writable state's page may take huge pages");
    }

    printf("arenas: %lu checks, %lu failed\n", (unsigned long)tally.checks, (unsigned long)tally.failures);
    arena_pages_busy = started_busy;
    arena_pages_medium = started_medium;
    return tally.failures == 0;
}
