// SPDX-License-Identifier: MIT
// Copyright (c) Epic Games Tools. Local modifications Copyright (c) 2026 David Gonzalez Martin.
// This file, including local changes, uses MIT. Retain LICENSES/RAD-Debugger.txt; see THIRD_PARTY_NOTICES.md.

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "exit_helper_internal.h"
#include "os.h"
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/auxv.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <time.h>

_Alignas(64) uint8_t lane_exit_stack[4096];
pid_t lane_exit_caller;

// A raw system call of up to four arguments, the helper's only way into the kernel.
long lane_exit_syscall(long number, long first, long second, long third, long fourth)
{
    long result = number;
    register long fourth_register __asm__("r10") = fourth;
    __asm__ volatile("syscall" : "+a"(result) : "D"(first), "S"(second), "d"(third), "r"(fourth_register) : "rcx", "r11", "memory");
    return result;
}

// The marks of build/compiler's start order's link script, which is gone since its units are (#6269), so that no link has them: the first byte of
// the code it places, 128 KB of padding no code is in (two of BUSTER_LANE_EXIT_WINDOW_BYTES), and the end of that code.
extern const char buster_start_probe[] __attribute__((weak));
extern const char buster_start_end[] __attribute__((weak));

LaneExitExecutable lane_exit_executable;

// The segments of the program headers `headers`, loaded `bias` bytes from their addresses, that the kernel can map by
// huge pages: each that is loaded read-only (code, read-only data) as far from its place in the file as a multiple of
// 2 MB, by its whole 2 MB ranges, where it has any. Returns how many, at most BUSTER_LANE_EXIT_SEGMENTS.
uint32_t lane_exit_segments(const Elf64_Phdr* headers, uint64_t count, uint64_t bias, LaneExitSegment* segments)
{
    uint32_t result = 0;
    for (uint64_t i = 0; i < count && result < BUSTER_LANE_EXIT_SEGMENTS; i += 1)
    {
        const Elf64_Phdr* header = &headers[i];
        const bool aligned = ((bias + header->p_vaddr - header->p_offset) & (BUSTER_ARENA_HUGE_PAGE_BYTES - 1)) == 0;
        const uint64_t first = bias + header->p_vaddr;
        const uint64_t last = (first + header->p_filesz + BUSTER_ARENA_PAGE_BYTES - 1) & ~(uint64_t)(BUSTER_ARENA_PAGE_BYTES - 1);
        const uint64_t begin = (first + BUSTER_ARENA_HUGE_PAGE_BYTES - 1) & ~(uint64_t)(BUSTER_ARENA_HUGE_PAGE_BYTES - 1);
        const uint64_t end = last & ~(uint64_t)(BUSTER_ARENA_HUGE_PAGE_BYTES - 1);
        if (header->p_type == PT_LOAD && (header->p_flags & PF_W) == 0 && aligned && begin < end)
        {
            segments[result] = (LaneExitSegment){
                .begin = begin,
                .end = end,
            };
            result += 1;
        }
    }
    return result;
}

// This process's own executable's segments (lane_exit_segments), from the program headers the kernel gave it.
uint32_t lane_exit_executable_segments(LaneExitSegment* segments)
{
    const Elf64_Phdr* headers = (const Elf64_Phdr*)(uintptr_t)getauxval(AT_PHDR);
    const uint64_t count = headers != 0 && getauxval(AT_PHENT) == sizeof(Elf64_Phdr) ? getauxval(AT_PHNUM) : 0;
    // The headers' own address, which a program header gives, says how far the image is from its file's addresses.
    uint64_t bias = 0;
    for (uint64_t i = 0; i < count; i += 1)
    {
        bias = headers[i].p_type == PT_PHDR ? (uint64_t)(uintptr_t)headers - headers[i].p_vaddr : bias;
    }
    return lane_exit_segments(headers, count, bias, segments);
}

// The ticks of the time-stamp counter between a reading before a read of `page`'s first byte and one after it. Where
// the page isn't mapped the read faults, and retires only once the kernel has returned from the fault, so the second
// reading, which follows it, is taken after the fault. Where it is mapped, the second reading may be taken while the
// read still waits for its byte: the ticks are the readings' own. A sanitizer would first read its shadow of the page,
// and that can fault too.
BUSTER_NO_SANITIZER_INSTRUMENTATION
uint64_t lane_exit_touch(const char* page)
{
    const uint64_t before = __rdtsc();
    const char byte = *(const volatile char*)page;
    const uint64_t after = __rdtsc();
    BUSTER_UNUSED(byte);
    return after - before;
}

// Whether the kernel has `page` mapped in this process: move_pages as a query, which maps nothing and answers the
// page's node, or an error where no page is mapped there.
bool lane_exit_mapped(const char* page)
{
    const void* pages[1] = { page };
    int node = -1;
    return os_page_nodes(pages, sizeof(pages) / sizeof(pages[0]), &node) == 0 && node >= 0;
}

// Whether process `process` is one that looks whatever its probe says, one in 2^BUSTER_LANE_EXIT_SAMPLE_BITS: by a hash
// of its ID, since a build's compiles may have every other ID, or every fourth.
bool lane_exit_sampled(uint64_t process)
{
    return (process * UINT64_C(0x9e3779b97f4a7c15)) >> (64 - BUSTER_LANE_EXIT_SAMPLE_BITS) == 0;
}

// The caller's probe, as it exits: what its helper has to look at, written to `executable`. Nothing, for a process that
// may not ask (arena_executable_huge_pages, BUSTER_EXECUTABLE_HUGE_PAGES=0), and for one whose probe's page a huge page
// maps, unless it is one that looks all the same (lane_exit_sampled). Where the link has the probe and its page isn't
// mapped, the helper asks for the placed code whole.
void lane_exit_probe(LaneExitExecutable* executable, pid_t process)
{
    const char* setting = getenv("BUSTER_EXECUTABLE_HUGE_PAGES");
    const bool allowed = arena_executable_huge_pages && !(setting != 0 && strcmp(setting, "0") == 0);
    const char* probe = buster_start_probe;
    const bool marked = allowed && probe != 0;
    const bool mapped = marked && (lane_exit_touch(probe) < BUSTER_LANE_EXIT_FAULT_TICKS || lane_exit_mapped(probe + BUSTER_LANE_EXIT_WINDOW_BYTES));
    const bool placing = marked && !mapped;
    const bool looking = allowed && (placing || lane_exit_sampled((uint64_t)process));
    executable->count = looking ? lane_exit_executable_segments(executable->segments) : 0;
    executable->probe = placing ? (uint64_t)(uintptr_t)probe : 0;
    executable->placed_end = placing ? (uint64_t)(uintptr_t)buster_start_end : 0;
}

// Adds to `pages`, a count for each 2 MB range of `segment` (BUSTER_LANE_EXIT_RANGES of them at most), the pages of
// `regions`, a scan's answer, that are mapped by 4 KB pages, and sets in *huge the bit of each range a region mapped by
// a huge page starts in or covers.
void lane_exit_count(const LaneExitRegion* regions, uint64_t count, LaneExitSegment segment, uint16_t* pages, uint64_t* huge)
{
    for (uint64_t r = 0; r < count; r += 1)
    {
        const bool by_huge = (regions[r].categories & BUSTER_LANE_EXIT_PAGE_HUGE) != 0;
        uint64_t at = regions[r].start > segment.begin ? regions[r].start : segment.begin;
        const uint64_t end = regions[r].end < segment.end ? regions[r].end : segment.end;
        while (at < end)
        {
            const uint64_t range = (at - segment.begin) / BUSTER_ARENA_HUGE_PAGE_BYTES;
            const uint64_t range_end = segment.begin + (range + 1) * BUSTER_ARENA_HUGE_PAGE_BYTES;
            const uint64_t part_end = end < range_end ? end : range_end;
            if (range < BUSTER_LANE_EXIT_RANGES && by_huge)
            {
                *huge |= UINT64_C(1) << range;
            }
            else if (range < BUSTER_LANE_EXIT_RANGES)
            {
                pages[range] += (uint16_t)((part_end - at) / BUSTER_ARENA_PAGE_BYTES);
            }
            at = part_end;
        }
    }
}

// The ranges to ask huge pages for by what the process mapped of them, a bit each: those of the first `ranges` with
// BUSTER_LANE_EXIT_HOT_PAGES or more of `pages`, the pages mapped by 4 KB pages (lane_exit_count).
uint64_t lane_exit_asked(const uint16_t* pages, uint64_t ranges)
{
    uint64_t result = 0;
    for (uint64_t i = 0; i < ranges; i += 1)
    {
        result |= (uint64_t)(pages[i] >= BUSTER_LANE_EXIT_HOT_PAGES) << i;
    }
    return result;
}

// The code the start order places past its probe's range: the whole 2 MB ranges of `segment` after the one `probe` is
// in that hold any of the code, which ends at `placed_end`. Empty (0 to 0) where the probe isn't in the segment or the
// code ends in the probe's range.
LaneExitSegment lane_exit_placed(LaneExitSegment segment, uint64_t probe, uint64_t placed_end)
{
    const bool inside = probe >= segment.begin && probe < segment.end;
    const uint64_t begin = (probe & ~(uint64_t)(BUSTER_ARENA_HUGE_PAGE_BYTES - 1)) + BUSTER_ARENA_HUGE_PAGE_BYTES;
    const uint64_t rounded = (placed_end + BUSTER_ARENA_HUGE_PAGE_BYTES - 1) & ~(uint64_t)(BUSTER_ARENA_HUGE_PAGE_BYTES - 1);
    const uint64_t end = rounded < segment.end ? rounded : segment.end;
    const bool any = inside && begin < end;
    return (LaneExitSegment){
        .begin = any ? begin : 0,
        .end = any ? end : 0,
    };
}

// The helper's first asking where the probe's page wasn't mapped: the placed code past the probe's range
// (lane_exit_placed), in one call, before anything is read of what the process mapped. 0, also where there is none to
// ask for, or the kernel's refusal, a negative error.
long lane_exit_collapse_placed(const LaneExitExecutable* executable)
{
    long result = 0;
    for (uint32_t s = 0; s < executable->count; s += 1)
    {
        const LaneExitSegment placed = lane_exit_placed(executable->segments[s], executable->probe, executable->placed_end);
        if (placed.begin < placed.end)
        {
            result = lane_exit_syscall(SYS_madvise, (long)placed.begin, (long)(placed.end - placed.begin), BUSTER_LANE_EXIT_MADV_COLLAPSE, 0);
        }
    }
    return result;
}

// The helper's look at one segment through `file`, /proc/self/pagemap: its ranges' pages counted (lane_exit_count), then
// each run of the ranges to ask for (lane_exit_asked) collapsed in one call, but the range `probe` is in, where it is in
// the segment: that one is asked for last, alone and whatever was mapped of it, so that its huge page says the others
// were made. 0, or the first refusal, of a scan or of a collapse, a negative error, which ends the segment's asking.
long lane_exit_collapse_segment(long file, LaneExitSegment segment, uint64_t probe)
{
    // On the stack, under half of the helper's page: statics of their own would be two more pages of .bss to fault in.
    // Zeroed, so that a sanitizer, which doesn't see the kernel fill them, takes what is read of them for written.
    _Static_assert(sizeof(LaneExitRegion) * BUSTER_LANE_EXIT_REGIONS + sizeof(uint16_t) * BUSTER_LANE_EXIT_RANGES + sizeof(LaneExitScan) <= sizeof(lane_exit_stack) / 2,
                   "the exit helper's scan fits half of its stack");
    LaneExitRegion regions[BUSTER_LANE_EXIT_REGIONS] = { 0 };
    uint16_t pages[BUSTER_LANE_EXIT_RANGES] = { 0 };
    uint64_t huge = 0;
    const uint64_t ranges = (segment.end - segment.begin) / BUSTER_ARENA_HUGE_PAGE_BYTES < BUSTER_LANE_EXIT_RANGES ?
                                (segment.end - segment.begin) / BUSTER_ARENA_HUGE_PAGE_BYTES : BUSTER_LANE_EXIT_RANGES;
    const uint64_t end = segment.begin + ranges * BUSTER_ARENA_HUGE_PAGE_BYTES;
    long result = 0;
    uint64_t at = segment.begin;
    while (result == 0 && at < end)
    {
        LaneExitScan scan = {
            .size = sizeof(scan),
            .start = at,
            .end = end,
            .vector = (uint64_t)(uintptr_t)regions,
            .vector_length = BUSTER_LANE_EXIT_REGIONS,
            .category_mask = BUSTER_LANE_EXIT_PAGE_PRESENT,
            .return_mask = BUSTER_LANE_EXIT_PAGE_PRESENT | BUSTER_LANE_EXIT_PAGE_HUGE,
        };
        const long found = lane_exit_syscall(SYS_ioctl, file, (long)BUSTER_LANE_EXIT_PAGEMAP_SCAN, (long)&scan, 0);
        // A scan that filled its regions stopped short of the end, and the next goes on from there.
        result = found < 0 ? found : scan.walk_end > at ? 0 : -EIO;
        if (result == 0)
        {
            lane_exit_count(regions, (uint64_t)found, segment, pages, &huge);
            at = scan.walk_end;
        }
    }
    const uint64_t asked = result == 0 ? lane_exit_asked(pages, ranges) : 0;
    const uint64_t last = probe >= segment.begin && probe < end ? (probe - segment.begin) / BUSTER_ARENA_HUGE_PAGE_BYTES : ranges;
    uint64_t first = 0;
    while (result == 0 && first < ranges)
    {
        uint64_t run = first;
        while (run < ranges && run != last && ((asked >> run) & 1) != 0)
        {
            run += 1;
        }
        if (run > first)
        {
            result = lane_exit_syscall(SYS_madvise, (long)(segment.begin + first * BUSTER_ARENA_HUGE_PAGE_BYTES), (long)((run - first) * BUSTER_ARENA_HUGE_PAGE_BYTES),
                                       BUSTER_LANE_EXIT_MADV_COLLAPSE, 0);
        }
        first = run + 1;
    }
    if (result == 0 && last < ranges)
    {
        result = lane_exit_syscall(SYS_madvise, (long)(segment.begin + last * BUSTER_ARENA_HUGE_PAGE_BYTES), BUSTER_ARENA_HUGE_PAGE_BYTES, BUSTER_LANE_EXIT_MADV_COLLAPSE, 0);
    }
    return result;
}

// The refusals' file of user `user` (BUSTER_LANE_EXIT_REFUSALS and the user's number), written to `path`, which holds
// BUSTER_LANE_EXIT_REFUSALS_BYTES.
void lane_exit_refusal_path(char* path, uint32_t user)
{
    static const char prefix[] = BUSTER_LANE_EXIT_REFUSALS;
    _Static_assert(sizeof(prefix) + 10 <= BUSTER_LANE_EXIT_REFUSALS_BYTES, "the refusals' file's name fits with any user's number");
    // The number's digits, last first.
    char digits[10];
    uint32_t count = 0;
    for (uint32_t value = user; count == 0 || value != 0; value /= 10)
    {
        digits[count] = (char)('0' + value % 10);
        count += 1;
    }
    for (uint32_t i = 0; i < sizeof(prefix) - 1; i += 1)
    {
        path[i] = prefix[i];
    }
    for (uint32_t i = 0; i < count; i += 1)
    {
        path[sizeof(prefix) - 1 + i] = digits[count - 1 - i];
    }
    path[sizeof(prefix) - 1 + count] = 0;
}

// Whether the kernel refused a look for want of memory less than BUSTER_LANE_EXIT_REFUSAL_SECONDS before `now`
// (CLOCK_REALTIME's seconds): by when `path`, the refusals' file, last changed. A change after `now` (a clock set back)
// counts as none.
bool lane_exit_refusal_recent(const char* path, int64_t now)
{
    // Zeroed, so that a sanitizer, which doesn't see the kernel fill it, takes what is read of it for written.
    struct stat status = { 0 };
    const long found = lane_exit_syscall(SYS_newfstatat, AT_FDCWD, (long)path, (long)&status, AT_SYMLINK_NOFOLLOW);
    const int64_t changed = (int64_t)status.st_mtim.tv_sec;
    return found == 0 && changed <= now && now - changed < BUSTER_LANE_EXIT_REFUSAL_SECONDS;
}

// Notes a refusal for want of memory: `path`, the refusals' file, made where there is none (the user's alone, and
// never through a link), and its times set to the kernel's now.
void lane_exit_refusal_note(const char* path)
{
    const long file = lane_exit_syscall(SYS_open, (long)path, O_WRONLY | O_CREAT | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC, 0600, 0);
    if (file >= 0)
    {
        // utimensat of the descriptor itself (no path) and no times: both now, as futimens(file, 0).
        lane_exit_syscall(SYS_utimensat, file, 0, 0, 0);
        lane_exit_syscall(SYS_close, file, 0, 0, 0);
    }
}

// A look at `executable` (lane_exit_look's), raw system calls alone, with `refusals` the refusals' file and `now`
// CLOCK_REALTIME's seconds: nothing where the kernel refused one for want of memory lately (lane_exit_refusal_recent).
// Otherwise the placed code first, where the caller's probe asked for it (lane_exit_collapse_placed), then each segment
// in the file's order (lane_exit_collapse_segment), which has the code's last and the probe's range last of it. A
// refusal ends it, but one outright (EINVAL) of a segment the probe isn't in, which is passed over; one for want of
// memory (ENOMEM) is noted (lane_exit_refusal_note).
void lane_exit_look_at(const LaneExitExecutable* executable, const char* refusals, int64_t now)
{
    static const char path[] = "/proc/self/pagemap";
    const bool held = lane_exit_refusal_recent(refusals, now);
    const long placed = held ? 0 : lane_exit_collapse_placed(executable);
    const long file = !held && placed == 0 ? lane_exit_syscall(SYS_open, (long)path, O_RDONLY | O_CLOEXEC, 0, 0) : -1;
    long last = placed;
    bool asking = file >= 0;
    for (uint32_t s = 0; asking && s < executable->count; s += 1)
    {
        const LaneExitSegment segment = executable->segments[s];
        const bool coded = executable->probe >= segment.begin && executable->probe < segment.end;
        const long refused = lane_exit_collapse_segment(file, segment, executable->probe);
        asking = refused == 0 || (refused == -EINVAL && !coded);
        last = refused != 0 ? refused : last;
    }
    if (file >= 0)
    {
        lane_exit_syscall(SYS_close, file, 0, 0, 0);
    }
    if (last == -ENOMEM)
    {
        lane_exit_refusal_note(refusals);
    }
}

// The helper's look at the executable (lane_exit_executable, lane_exit_look_at), with this user's refusals' file. Out of
// line: a helper that doesn't look runs none of it, on the stack it had before.
__attribute__((noinline)) void lane_exit_look(void)
{
    char refusals[BUSTER_LANE_EXIT_REFUSALS_BYTES];
    lane_exit_refusal_path(refusals, (uint32_t)lane_exit_syscall(SYS_getuid, 0, 0, 0, 0));
    struct timespec now = { 0 };
    lane_exit_syscall(SYS_clock_gettime, CLOCK_REALTIME, (long)&now, 0, 0);
    lane_exit_look_at(&lane_exit_executable, refusals, (int64_t)now.tv_sec);
}

// The helper: every signal blocked, it ends with its caller, by the SIGKILL PR_SET_PDEATHSIG sends as the caller exits,
// or at once where the caller had gone before the request took (its parent no longer the caller). With segments of the
// executable to look at (lane_exit_probe), it outlives the caller by that look (lane_exit_look): the caller's end is
// then a signal it waits for, blocked as the others are, so that no compile waits for the look and it sees all the
// compile mapped.
__attribute__((noreturn)) void lane_exit_helper_main(void)
{
    const uint64_t blocked = UINT64_MAX;
    const uint64_t gone = UINT64_C(1) << (BUSTER_LANE_EXIT_GONE - 1);
    const bool looking = lane_exit_executable.count != 0;
    lane_exit_syscall(SYS_rt_sigprocmask, SIG_SETMASK, (long)&blocked, 0, sizeof(blocked));
    lane_exit_syscall(SYS_prctl, PR_SET_PDEATHSIG, looking ? BUSTER_LANE_EXIT_GONE : SIGKILL, 0, 0);
    while (lane_exit_syscall(SYS_getppid, 0, 0, 0, 0) == lane_exit_caller)
    {
        if (looking)
        {
            lane_exit_syscall(SYS_rt_sigtimedwait, (long)&gone, 0, 0, sizeof(gone));
        }
        else
        {
            lane_exit_syscall(SYS_pause, 0, 0, 0, 0);
        }
    }
    if (looking)
    {
        lane_exit_look();
    }
    while (true)
    {
        lane_exit_syscall(SYS_exit, 0, 0, 0, 0);
    }
}

// clone3 of `arguments`: in the caller, the helper's process ID or a negative error; the helper starts in `entry`, on the
// arguments' stack, which it never returns from.
long lane_exit_clone(const LaneExitCloneArguments* arguments, void (*entry)(void))
{
    long result = BUSTER_LANE_EXIT_SYS_CLONE3;
    __asm__ volatile("syscall\n\t"
                     "testq %%rax, %%rax\n\t"
                     "jnz 1f\n\t"
                     "callq *%%rdx\n\t"
                     "ud2\n"
                     "1:"
                     : "+a"(result)
                     : "D"(arguments), "S"(sizeof(*arguments)), "d"(entry)
                     : "rcx", "r11", "memory");
    return result;
}

// /proc/1/stat's fields 32 to 34, the signals PID 1 blocks, ignores and catches, in decimal, after its command's
// parenthesis (which may hold spaces) and its state (field 3, a letter).
bool lane_exit_reaped(void)
{
    char text[1024];
    const int fd = os_open("/proc/1/stat", O_RDONLY | O_CLOEXEC, 0);
    const long length = fd >= 0 ? os_read(fd, text, sizeof(text) - 1) : -1;
    if (fd >= 0)
    {
        os_close(fd);
    }
    text[length > 0 ? length : 0] = 0;
    const char* parenthesis = length > 0 ? strrchr(text, ')') : 0;
    const char* at = parenthesis != 0 ? parenthesis + 1 : 0;
    uint64_t handled = 0;
    uint32_t parsed = 0;
    // Each field from 3 on follows one space: past a number's digits, or for the state, at the next space.
    for (uint32_t field = 3; at != 0 && *at == ' ' && field <= 34; field += 1)
    {
        at += 1;
        char* after = 0;
        const unsigned long long value = strtoull(at, &after, 10);
        const bool number = after != at;
        handled |= field >= 32 && number ? (uint64_t)value : 0;
        parsed += field >= 32 && number ? 1 : 0;
        at = number ? after : strchr(at, ' ');
    }
    return parsed == 3 && (handled & (UINT64_C(1) << (SIGCHLD - 1))) != 0;
}

void lane_exit_helper_start(void)
{
    const char* setting = getenv("BUSTER_EXIT_HELPER");
    const bool forced = setting != 0 && strcmp(setting, "1") == 0;
    const bool refused = setting != 0 && strcmp(setting, "0") == 0;
    const bool wanted = !BUSTER_SANITIZER_RESOURCES && __atomic_load_n(&lane_process.threads_created, __ATOMIC_RELAXED) == 0 && !refused &&
                        (forced || lane_exit_reaped());
    if (wanted)
    {
        fflush(0);
        // The helper shares the address space, in which a warm arena's mapping would hold its file's lock.
        arena_warm_unlock();
        const bool closed = os_close_range(0u, ~0u) == 0;
        lane_exit_caller = os_getpid();
        // What the helper looks at of the executable once this process has gone: nothing, where a huge page maps its code.
        lane_exit_probe(&lane_exit_executable, lane_exit_caller);
        const LaneExitCloneArguments arguments = {
            .flags = BUSTER_LANE_EXIT_CLONE_VM | BUSTER_LANE_EXIT_CLONE_CLEAR_SIGHAND,
            .stack = (uint64_t)(uintptr_t)lane_exit_stack,
            .stack_size = sizeof(lane_exit_stack),
        };
        const long helper = closed ? lane_exit_clone(&arguments, lane_exit_helper_main) : -1;
        // A test's hook (test-check-lanes): the caller waits this many milliseconds after the helper's start, so that a
        // reader of its output can see that output end while both still run.
        const char* pause = helper > 0 ? getenv("BUSTER_TEST_EXIT_HELPER_PAUSE") : 0;
        const long milliseconds = pause != 0 ? strtol(pause, 0, 10) : 0;
        if (milliseconds > 0)
        {
            const struct timespec wait = {
                .tv_sec = milliseconds / 1000,
                .tv_nsec = (milliseconds % 1000) * 1000000,
            };
            os_sleep(&wait);
        }
    }
}
