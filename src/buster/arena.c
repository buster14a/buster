// SPDX-License-Identifier: MIT
// Copyright (c) Epic Games Tools. Local modifications Copyright (c) 2026 David Gonzalez Martin.
// Adapted interface/base-layer patterns from RAD Debugger; locally implemented allocation.
// This file, including local changes, uses MIT. Retain LICENSES/RAD-Debugger.txt; see THIRD_PARTY_NOTICES.md.

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "arena_internal.h"
#include "os.h"
#include <cpuid.h>
#include <elf.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/auxv.h>
#include <sys/file.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/uio.h>
#include <sys/utsname.h>
#include <time.h>
#include <unistd.h>

_Thread_local uint64_t arena_small_floor;

_Thread_local ArenaPool* arena_pool;

bool arena_pages_busy;

bool arena_pages_medium;

uint32_t arena_medium_splits;

bool arena_executable_huge_pages;

bool arena_stack_base_pages;

bool arena_pages_unadvised;

ArenaWarm arena_warm;

_Thread_local bool arena_compact;
_Thread_local bool arena_commit_refused;
_Thread_local ArenaFailure arena_failure;

ArenaLimits arena_limits;

ArenaSlots arena_slots;

ArenaRegions arena_regions;

#if BUSTER_SANITIZER_RESOURCES
ArenaTestResources arena_test_resources;
#endif

// The bytes arena_reserve maps for `capacity`: whole pages, and past BUSTER_ARENA_SMALL_BYTES room to align the huge
// pages, or else an inaccessible page on each side of them.
uint64_t arena_mapping_bytes(uint64_t capacity)
{
    const uint64_t pages = (capacity + BUSTER_ARENA_PAGE_BYTES - 1) & ~(BUSTER_ARENA_PAGE_BYTES - 1);
    return capacity > BUSTER_ARENA_SMALL_BYTES ? pages + BUSTER_ARENA_HUGE_PAGE_BYTES : pages + 2 * BUSTER_ARENA_PAGE_BYTES;
}

// The share of a finite RLIMIT_AS that one arena admits, or BUSTER_ARENA_MAX_CAPACITY.
uint64_t arena_address_share(void)
{
    struct rlimit limit;
    uint64_t result = BUSTER_ARENA_MAX_CAPACITY;
    if (os_getrlimit(RLIMIT_AS, &limit) == 0 && limit.rlim_cur != RLIM_INFINITY)
    {
        const uint64_t share = (uint64_t)limit.rlim_cur / BUSTER_ARENA_LIMIT_SHARE;
        result = share < result ? share : result;
    }
    return result;
}

// Whether the writable pages a pooled arena keeps take nothing another reservation may need: the kernel charges a
// private mapping's writable pages against a limit only under strict overcommit (vm.overcommit_memory 2) or a finite
// RLIMIT_DATA. False if the mode can't be read.
bool arena_commit_unbounded(void)
{
    struct rlimit data;
    char mode = 0;
    bool result = os_getrlimit(RLIMIT_DATA, &data) == 0 && data.rlim_cur == RLIM_INFINITY;
    const int file = result ? os_open("/proc/sys/vm/overcommit_memory", O_RDONLY | O_CLOEXEC, 0) : -1;
    result = file >= 0 && os_read(file, &mode, 1) == 1 && mode != '2';
    if (file >= 0)
    {
        os_close(file);
    }
    return result;
}

// What the pool's thread reads once rather than at each of its units' reservations and releases (about 66 a unit of
// Lua's, #1128): only a setrlimit, or a change of the kernel's policy, changes them while the pool's owner runs.
void arena_pool_limits(ArenaPool* pool)
{
    if (!pool->limits)
    {
        pool->address_share = arena_limits.fixed ? arena_limits.address_share : arena_address_share();
        pool->keeps_commits = arena_limits.fixed ? arena_limits.commit_unbounded : arena_commit_unbounded();
        pool->limits = true;
    }
}

void arena_limits_fix(void)
{
    arena_limits = (ArenaLimits){
        .fixed = true,
        .address_share = arena_address_share(),
        .commit_unbounded = arena_commit_unbounded(),
    };
}

uint64_t arena_reservation_limit(void)
{
    ArenaPool* pool = arena_pool;
    uint64_t share = BUSTER_ARENA_MAX_CAPACITY;
    if (pool != 0)
    {
        arena_pool_limits(pool);
        share = pool->address_share;
    }
    else
    {
        share = arena_limits.fixed ? arena_limits.address_share : arena_address_share();
    }
    uint64_t result = arena_compact ? BUSTER_ARENA_COMPACT_BYTES : BUSTER_ARENA_MAX_CAPACITY;
    result = share < result ? share : result;
    return result & ~(BUSTER_ARENA_PAGE_BYTES - 1);
}

// " under an address-space limit (...) of N MiB" where RLIMIT_AS is finite, for a reservation's failure to name the limit
// that refused it (#1118), or else an empty string.
void arena_limit_text(char* text, uint64_t size)
{
    struct rlimit space;
    text[0] = 0;
    if (os_getrlimit(RLIMIT_AS, &space) == 0 && space.rlim_cur != RLIM_INFINITY)
    {
        snprintf(text, size, " under an address-space limit (RLIMIT_AS, ulimit -v) of %llu MiB", (unsigned long long)((uint64_t)space.rlim_cur >> 20));
    }
}

void arena_report_failure(FILE* stream, const char* operation, uint64_t requested)
{
    const ArenaFailure failure = arena_failure;
    char limit[96] = "";
    if (!failure.commit)
    {
        arena_limit_text(limit, sizeof(limit));
    }
    fprintf(stream, "fatal error: can't %s memory for %s (%llu bytes requested): %s%s\n",
            failure.commit ? "commit" : "reserve", operation,
            (unsigned long long)(failure.bytes != 0 ? failure.bytes : requested), strerror(failure.error != 0 ? failure.error : ENOMEM), limit);
}

// Finish the pending suffix. The kernel may stop within a range. Repeat that entire discard and each
// subsequent one while the pool still owns them. Only a completely reset mapping becomes reusable.
void arena_pool_finish_discards(ArenaPool* pool, uint64_t advised)
{
    const uint32_t first = pool->count;
    for (uint32_t i = 0; i < pool->pending; i += 1)
    {
        const struct iovec range = pool->ranges[i];
        const bool done = advised >= range.iov_len;
        advised = done ? advised - range.iov_len : 0;
        const Arena* arena = &pool->arenas[first + i];
        if (done || os_madvise(range.iov_base, range.iov_len, MADV_DONTNEED) == 0)
        {
            if (pool->count != first + i)
            {
                pool->arenas[pool->count] = *arena;
                pool->released[pool->count] = pool->released[first + i];
            }
            pool->resident[pool->count] = 0;
            pool->count += 1;
        }
        else
        {
            os_munmap(arena->base - arena->mapping_offset, arena->mapping_bytes);
        }
    }
    pool->pending = 0;
    pool->pending_bytes = 0;
}

// A seccomp filter may terminate the process for either optional syscall. Read the current thread's
// mode before trying them. If procfs cannot confirm that it is unfiltered, use ordinary madvise.
int arena_pool_open_pidfd(void)
{
    const int file = os_open("/proc/thread-self/status", O_RDONLY | O_CLOEXEC, 0);
    char status[4096];
    const long size = file >= 0 ? os_read(file, status, sizeof(status) - 1) : -1;
    if (file >= 0)
    {
        os_close(file);
    }
    status[size > 0 ? size : 0] = 0;
    return strstr(status, "\nSeccomp:\t0\n") != 0 ? os_pidfd_open(os_getpid()) : -1;
}

void arena_pool_flush(ArenaPool* pool)
{
    if (pool != 0 && pool->pending != 0)
    {
        long advised = 0;
        if (pool->pending > 1)
        {
            if (!pool->tried_pidfd)
            {
                pool->pidfd = arena_pool_open_pidfd();
                pool->tried_pidfd = true;
            }
            if (pool->pidfd >= 0)
            {
                advised = os_process_madvise(pool->pidfd, pool->ranges, pool->pending, MADV_DONTNEED);
                // Linux before 6.13 does not accept this advice for self. A sandbox can deny the call too.
                if (advised == -EINVAL || advised == -ENOSYS || advised == -EPERM || advised == -EACCES || advised == -EOPNOTSUPP)
                {
                    os_close(pool->pidfd);
                    pool->pidfd = -1;
                }
            }
        }
        arena_pool_finish_discards(pool, advised > 0 ? (uint64_t)advised : 0);
    }
}

// The pooled arena a reservation of `capacity` bytes, `small` of them base pages, takes, or BUSTER_ARENA_POOL_SLOTS for
// none: of those with the same base pages and page layout, huge pages past `small` or none, the same tables' layout
// (Arena.layout) and room for the capacity, the smallest, released last.
uint32_t arena_pool_choose(ArenaPool* pool, uint64_t capacity, uint64_t small, uint64_t layout)
{
    arena_pool_flush(pool);
    const uint32_t count = pool != 0 ? pool->count : 0;
    const bool huge = capacity > small;
    uint32_t slot = BUSTER_ARENA_POOL_SLOTS;
    for (uint32_t i = 0; i < count; i += 1)
    {
        const Arena* pooled = pool->arenas + i;
        const Arena* best = pool->arenas + (slot != BUSTER_ARENA_POOL_SLOTS ? slot : i);
        const bool match = pooled->layout == layout && pooled->small == small && (pooled->reserved > small) == huge && pooled->reserved >= capacity;
        const bool better = slot == BUSTER_ARENA_POOL_SLOTS || pooled->reserved < best->reserved ||
                            (pooled->reserved == best->reserved && pool->released[i] > pool->released[slot]);
        slot = match && better ? i : slot;
    }
    return slot;
}

// The bytes of the mapping of `bytes` at `mapping` that can hold a page, from its start (#3070): `committed`, which the
// arena committed, or past it the end of the last writable mapping (VMA) the kernel has that starts within it, where a
// copy of the arena committed further; `bytes` where the kernel can't say. Where commit isn't charged a pooled arena's
// pages are in the prefix of its mapping that it or a copy of it committed, which only grows (arena_commit; a release
// that failed to reprotect never pools its arena), so a release frees that prefix alone. A release of the whole mapping,
// up to 64 GB, made the kernel walk the page tables of each gigabyte of it that had been touched a 2 MB entry at a time
// (unmap_page_range, a fifth of an empty unit's cycles in one command on the 9700X: about 5,500 ticks a release, where
// 16 MB take 2,400 and this query 340). The query is from the arena's commit on, so one answers where no copy committed
// past it, and a kernel without it fails every query of the pool's.
uint64_t arena_pool_writable(ArenaPool* pool, uint8_t* mapping, uint64_t bytes, uint64_t committed)
{
    if (!pool->opened)
    {
        pool->maps = os_open("/proc/self/maps", O_RDONLY | O_CLOEXEC, 0);
        pool->opened = true;
    }
    const uint64_t start = (uint64_t)(uintptr_t)mapping;
    const uint64_t end = start + bytes;
    uint64_t result = committed < bytes ? committed : bytes;
    uint64_t at = start + result;
    bool valid = pool->maps >= 0;
    while (valid && at < end)
    {
        ProcmapQuery query = {
            .size = sizeof(query),
            .query_flags = BUSTER_PROCMAP_QUERY_WRITABLE | BUSTER_PROCMAP_QUERY_COVERING_OR_NEXT,
            .query_address = at,
        };
        const long error = os_ioctl(pool->maps, BUSTER_PROCMAP_QUERY, &query);
        const bool answered = error == 0;
        // No writable mapping at or past `at` (ENOENT) ends the walk, as one past the arena's mapping does.
        valid = (answered && query.end > at && query.end > query.start) || error == -ENOENT;
        const bool inside = answered && valid && query.start < end;
        result = inside ? (query.end < end ? query.end : end) - start : result;
        at = inside ? query.end : end;
        // A kernel without the query refuses it as an ioctl it doesn't know: no later release of the pool's asks again.
        if (error == -ENOTTY || error == -EINVAL)
        {
            os_close(pool->maps);
            pool->maps = -1;
        }
    }
    return valid ? result : bytes;
}

// Takes the arena in `slot` out of the pool, with the reservation's capacity, as a fresh arena's would be, whatever its
// mapping holds.
Arena arena_pool_take(ArenaPool* pool, uint32_t slot, uint64_t capacity, uint64_t requested)
{
    Arena result = pool->arenas[slot];
    result.capacity = capacity;
    result.requested_capacity = requested;
    pool->count -= 1;
    pool->resident_bytes -= pool->resident[slot];
    pool->arenas[slot] = pool->arenas[pool->count];
    pool->released[slot] = pool->released[pool->count];
    pool->resident[slot] = pool->resident[pool->count];
    return result;
}

// The flags of the mapping (`mapping_bytes`) that reserves an arena of `capacity` bytes, the first `small` of them base
// pages: with arena_stack_base_pages, MAP_STACK, which maps it VM_NOHUGEPAGE throughout, where arena_reserve_policy
// would advise MADV_NOHUGEPAGE (base pages of 2 MB or more, or a busy host's arena of 2 MB or more). Its huge pages past
// `small`, if any, are advised MADV_HUGEPAGE by the first commit that reaches them (arena_commit), as without it: until
// then they are inaccessible, whatever their advice.
int arena_reservation_flags(uint64_t capacity, uint64_t small, uint64_t mapping_bytes)
{
    const uint64_t base_pages = capacity > small ? small : mapping_bytes;
    const bool advised = (arena_pages_busy && mapping_bytes >= BUSTER_ARENA_HUGE_PAGE_BYTES) || base_pages >= BUSTER_ARENA_HUGE_PAGE_BYTES;
    // Huge pages past base pages taken unadvised (arena_pages_unadvised): the base pages are advised instead.
    const bool unadvised = arena_pages_unadvised && capacity > small;
    return MAP_PRIVATE | MAP_ANONYMOUS | (advised && arena_stack_base_pages && !unadvised ? MAP_STACK : 0);
}

// `bytes` of inaccessible address space for a reservation that would map them with `flags`: from the stretch above,
// mapped at its first reservation (its lower half for MAP_STACK's and, where huge pages are advised, MAP_NORESERVE's
// mappings, its upper half for the
// others), or else by an mmap of the reservation's own, whose address or error is the result (os_failed). `pool`
// is the reserving thread's, or null: its limits are read here if they haven't been, as its releases read them. *huge
// is whether the bytes are advised huge pages already, as the upper half's are: an arena's base pages stay base pages
// there as anywhere, by where they are (the 2 MB that hold them start in bytes that are never writable).
long arena_reservation_map(uint64_t bytes, int flags, ArenaPool* pool, bool* huge)
{
    long result = -ENOMEM;
    *huge = false;
    if (pool != 0)
    {
        arena_pool_limits(pool);
    }
    const bool together = BUSTER_ARENA_REGIONS && arena_limits.fixed && arena_limits.address_share == BUSTER_ARENA_MAX_CAPACITY && !arena_compact &&
                          (pool == 0 || pool->keeps_commits) && bytes <= BUSTER_ARENA_REGION_BYTES;
    if (together)
    {
        // Where huge pages are taken unadvised (arena_pages_unadvised), a mapping without MAP_STACK takes the upper half
        // whatever its flags: the lower half is mapped MAP_STACK, and so VM_NOHUGEPAGE whole, which only MADV_HUGEPAGE
        // would lift for a part of it (#1213: an arena of tables carved there kept its huge pages base pages).
        const bool stack = (flags & MAP_STACK) != 0;
        const uint32_t down = stack || ((flags & MAP_NORESERVE) != 0 && !arena_pages_unadvised) ? 1 : 0;
        uintptr_t middle = __atomic_load_n(&arena_regions.middle, __ATOMIC_ACQUIRE);
        if (middle == 0)
        {
            // The first reservation maps the stretch and its lower half over it; of two threads' at once, one keeps
            // its own.
            const int plain = MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE;
            const long stretch = os_mmap(0, 2 * BUSTER_ARENA_REGION_BYTES, PROT_NONE, plain, -1, 0);
            uint8_t* mapped = os_failed(stretch) ? 0 : (uint8_t*)stretch;
            const bool halved = mapped != 0 && os_mmap(mapped, BUSTER_ARENA_REGION_BYTES, PROT_NONE, plain | MAP_STACK | MAP_FIXED, -1, 0) == stretch;
            if (halved && !arena_pages_unadvised)
            {
                os_madvise(mapped + BUSTER_ARENA_REGION_BYTES, BUSTER_ARENA_REGION_BYTES, MADV_HUGEPAGE);
            }
            const uintptr_t made = halved ? (uintptr_t)mapped + BUSTER_ARENA_REGION_BYTES : BUSTER_ARENA_REGION_REFUSED;
            if (__atomic_compare_exchange_n(&arena_regions.middle, &middle, made, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
            {
                middle = made;
            }
            if (mapped != 0 && middle != (uintptr_t)mapped + BUSTER_ARENA_REGION_BYTES)
            {
                os_munmap(mapped, 2 * BUSTER_ARENA_REGION_BYTES);
            }
        }
        uint64_t carved = __atomic_load_n(&arena_regions.carved[down], __ATOMIC_RELAXED);
        bool taken = false;
        while (middle != BUSTER_ARENA_REGION_REFUSED && !taken && bytes <= BUSTER_ARENA_REGION_BYTES - carved)
        {
            taken = __atomic_compare_exchange_n(&arena_regions.carved[down], &carved, carved + bytes, true, __ATOMIC_RELAXED, __ATOMIC_RELAXED);
        }
        if (taken)
        {
            result = (long)(down != 0 ? middle - carved - bytes : middle + carved);
            *huge = down == 0;
        }
    }
    if (os_failed(result))
    {
        result = os_mmap(0, bytes, PROT_NONE, flags, -1, 0);
    }
    return result;
}

// A free slot of the growing arenas', claimed (1), or BUSTER_ARENA_SLOT_COUNT for none.
uint32_t arena_slot_claim(void)
{
    uint32_t result = BUSTER_ARENA_SLOT_COUNT;
    const uint32_t start = __atomic_fetch_add(&arena_slots.cursor, 1, __ATOMIC_RELAXED);
    for (uint32_t i = 0; result == BUSTER_ARENA_SLOT_COUNT && i < BUSTER_ARENA_SLOT_COUNT; i += 1)
    {
        const uint32_t slot = (start + i) % BUSTER_ARENA_SLOT_COUNT;
        uint64_t expected = 0;
        const bool free = __atomic_load_n(&arena_slots.bytes[slot], __ATOMIC_RELAXED) == 0;
        result = free && __atomic_compare_exchange_n(&arena_slots.bytes[slot], &expected, 1, false, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED) ? slot : result;
    }
    return result;
}

// The slot of a growing arena's mapping.
uint32_t arena_slot_of(const uint8_t* mapping)
{
    return (uint32_t)(((uintptr_t)mapping - BUSTER_ARENA_SLOT_REGION) / BUSTER_ARENA_SLOT_BYTES);
}

// A growing arena of `capacity` bytes (at most BUSTER_ARENA_GROWTH_CAPACITY), `small` of them base pages, for a reservation
// of `requested`: its base placed in its slot as arena_reserve_policy places it in a mapping of its own, so that base +
// small is on a huge-page boundary, and its mapping its first page, inaccessible, below the base. The rest of the slot is
// mapped as its pushes reach it (arena_grow). Returns an arena without capacity where no slot can take it.
Arena arena_reserve_growing(uint64_t capacity, uint64_t requested, uint64_t small)
{
    Arena result = { 0 };
    const uint64_t offset = capacity > small ? ((BUSTER_ARENA_PAGE_BYTES + small + BUSTER_ARENA_HUGE_PAGE_BYTES - 1) & ~(BUSTER_ARENA_HUGE_PAGE_BYTES - 1)) - small :
                                               BUSTER_ARENA_PAGE_BYTES;
    bool done = false;
    for (uint32_t tries = 0; !done && tries < BUSTER_ARENA_SLOT_TRIES; tries += 1)
    {
        const uint32_t slot = arena_slot_claim();
        uint8_t* wanted = slot < BUSTER_ARENA_SLOT_COUNT ? (uint8_t*)(uintptr_t)(BUSTER_ARENA_SLOT_REGION + slot * BUSTER_ARENA_SLOT_BYTES + offset - BUSTER_ARENA_PAGE_BYTES) : 0;
        const long mapped = wanted != 0 ? os_mmap(wanted, BUSTER_ARENA_PAGE_BYTES, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0) : -ENOMEM;
        const bool refused = os_failed(mapped);
        if (!refused && (uint8_t*)mapped == wanted)
        {
            __atomic_store_n(&arena_slots.bytes[slot], BUSTER_ARENA_PAGE_BYTES, __ATOMIC_RELEASE);
            result = (Arena){
                .base = wanted + BUSTER_ARENA_PAGE_BYTES,
                .capacity = capacity,
                .mapping_offset = BUSTER_ARENA_PAGE_BYTES,
                .small = small,
                .grows = true,
                .mapping_bytes = BUSTER_ARENA_PAGE_BYTES,
                .committed = BUSTER_ARENA_PAGE_BYTES,
                .requested_capacity = requested,
                .reserved = capacity,
            };
            done = true;
        }
        else if (wanted != 0)
        {
            // A kernel that took the address as a hint (MAP_FIXED_NOREPLACE is Linux 4.17's) placed it elsewhere.
            if (!refused)
            {
                os_munmap((uint8_t*)mapped, BUSTER_ARENA_PAGE_BYTES);
            }
            // A slot something else holds stays claimed, and the next is tried; the address space refused for its size
            // ends the reservation, which then takes its share; anything else ends every later one's growth too.
            const bool held = mapped == -EEXIST;
            if (!held)
            {
                __atomic_store_n(&arena_slots.bytes[slot], 0, __ATOMIC_RELEASE);
                done = true;
            }
            if (!held && mapped != -ENOMEM)
            {
                __atomic_store_n(&arena_slots.refused, true, __ATOMIC_RELAXED);
            }
        }
        else
        {
            done = true;
        }
    }
    return result;
}

// Keeps the huge-advised bytes [from, to) of `mapping` out of 2 MB pages (arena_pages_medium): the first page of each
// 2 MB that starts in them, from a huge-page boundary, is advised a base page. The kernel takes a 2 MB page only where
// one mapping covers all of it, and the advice splits the mapping there, so the largest page it gives the rest is the
// next size the host has enabled. Within the process's budget of them (BUSTER_ARENA_MEDIUM_SPLITS), which any thread
// may draw on.
void arena_medium_split(uint8_t* mapping, uint64_t from, uint64_t to)
{
    uintptr_t at = ((uintptr_t)mapping + from + BUSTER_ARENA_HUGE_PAGE_BYTES - 1) & ~(uintptr_t)(BUSTER_ARENA_HUGE_PAGE_BYTES - 1);
    const uintptr_t end = (uintptr_t)mapping + to;
    while (at < end && __atomic_load_n(&arena_medium_splits, __ATOMIC_RELAXED) < BUSTER_ARENA_MEDIUM_SPLITS)
    {
        __atomic_fetch_add(&arena_medium_splits, 1, __ATOMIC_RELAXED);
        os_madvise((void*)at, BUSTER_ARENA_PAGE_BYTES, MADV_NOHUGEPAGE);
        at += BUSTER_ARENA_HUGE_PAGE_BYTES;
    }
}

// Maps [from, to) of a growing arena's mapping, writable, in place, with the page advice its reservation would give
// those bytes (arena_reserve_policy, arena_commit): huge past its base pages, unless the host is busy, and base pages
// below them where those are 2 MB or more. Returns 0, or the kernel's error.
long arena_extend(Arena* arena, uint8_t* mapping, uint64_t from, uint64_t to)
{
    uint8_t* at = mapping + from;
    const uint64_t small_end = arena->mapping_offset + arena->small;
    const bool base_pages = arena_pages_busy || to <= small_end;
    const bool advised = arena_pages_busy || arena->small >= BUSTER_ARENA_HUGE_PAGE_BYTES;
    const int flags = MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE | (base_pages && advised && arena_stack_base_pages ? MAP_STACK : 0);
    const long mapped = os_mmap(at, to - from, PROT_READ | PROT_WRITE, flags, -1, 0);
    const bool refused = os_failed(mapped);
    const bool placed = !refused && (uint8_t*)mapped == at;
    if (!refused && !placed)
    {
        os_munmap((uint8_t*)mapped, to - from);
    }
    if (placed)
    {
        if (advised && !(base_pages && arena_stack_base_pages))
        {
            const uint64_t end = arena_pages_busy || to < small_end ? to : small_end;
            if (end > from)
            {
                os_madvise(at, end - from, MADV_NOHUGEPAGE);
            }
        }
        if (!arena_pages_busy && to > small_end)
        {
            const uint64_t begin = from > small_end ? from : small_end;
            if (!arena_pages_unadvised)
            {
                os_madvise(mapping + begin, to - begin, MADV_HUGEPAGE);
            }
            arena->huge = true;
            if (arena_pages_medium)
            {
                arena_medium_split(mapping, begin, to);
            }
        }
        __atomic_store_n(&arena_slots.bytes[arena_slot_of(mapping)], to, __ATOMIC_RELEASE);
    }
    return placed ? 0 : refused ? mapped : -ENOMEM;
}

// arena_commit for a growing arena: its mapping reaches past `end` bytes from its base, extended by a quarter of what it
// maps or BUSTER_ARENA_SMALL_BYTES, whichever is more, or else to `end` alone, and once more after the thread's pool,
// whose arenas no one uses, is unmapped. Not doubled, as arena_commit's commits are: what a growing arena maps past its
// pushes is address space the limit then denies the others, and its extensions are a few dozen syscalls even for the
// largest arena of a unit (126 MiB in about 34). A copy of the arena may have grown it already: the slot says how far.
bool arena_grow(Arena* arena, uint64_t end)
{
    const uint64_t offset = arena->mapping_offset;
    uint8_t* mapping = arena->base - offset;
    const uint64_t needed = (offset + end + BUSTER_ARENA_PAGE_BYTES - 1) & ~(BUSTER_ARENA_PAGE_BYTES - 1);
    const uint64_t slot_bytes = __atomic_load_n(&arena_slots.bytes[arena_slot_of(mapping)], __ATOMIC_ACQUIRE);
    const uint64_t mapped = slot_bytes > arena->mapping_bytes ? slot_bytes : arena->mapping_bytes;
    bool result = needed <= mapped;
    uint64_t reached = mapped;
    if (!result)
    {
        const uint64_t used = mapped - offset;
        uint64_t grown = used + (used / 4 > BUSTER_ARENA_SMALL_BYTES ? used / 4 : BUSTER_ARENA_SMALL_BYTES);
        grown = grown > end ? grown : end;
        grown = grown < arena->capacity ? grown : arena->capacity;
        uint64_t target = (offset + grown + BUSTER_ARENA_PAGE_BYTES - 1) & ~(BUSTER_ARENA_PAGE_BYTES - 1);
        const uint64_t limit = (offset + arena->capacity + BUSTER_ARENA_PAGE_BYTES - 1) & ~(BUSTER_ARENA_PAGE_BYTES - 1);
        if (grown > arena->small)
        {
            const uint64_t huge = (((uintptr_t)mapping + target + BUSTER_ARENA_HUGE_PAGE_BYTES - 1) & ~(BUSTER_ARENA_HUGE_PAGE_BYTES - 1)) - (uintptr_t)mapping;
            target = huge < limit ? huge : limit;
        }
        target = target > needed ? target : needed;
        long error = arena_extend(arena, mapping, mapped, target);
        reached = error == 0 ? target : reached;
        if (error != 0 && target > needed)
        {
            error = arena_extend(arena, mapping, mapped, needed);
            reached = error == 0 ? needed : reached;
        }
        ArenaPool* pool = arena_pool;
        if (error == -ENOMEM && pool != 0 && pool->count != 0)
        {
            arena_pool_release(pool);
            error = arena_extend(arena, mapping, mapped, needed);
            reached = error == 0 ? needed : reached;
        }
        result = error == 0;
        if (!result)
        {
            arena_failure = (ArenaFailure){ .bytes = needed - mapped, .error = (int)-error };
        }
    }
    arena->mapping_bytes = reached;
    arena->committed = reached;
    return result;
}

// Past the first `small` bytes, base is placed so that base + small starts on a huge-page boundary, a page or more past
// the mapping's start. The reservation itself is inaccessible and uncharged under strict overcommit; arena_push makes
// only its used prefix writable.
//
// So the layout decides most of the page sizes, and the advice is only where it doesn't (#652): the kernel takes a huge
// page only where one writable mapping covers its whole 2 MB from a huge-page boundary. Below base + small, the writable
// bytes start at base, past inaccessible ones, and end at that boundary, where the huge pages' differently advised
// mapping starts: fewer than 2 MB of them hold no huge page, nor can they join a writable neighbour's mapping. An arena
// of BUSTER_ARENA_SMALL_BYTES or less, base pages alone, has inaccessible pages on both sides for that. From 2 MB,
// MADV_NOHUGEPAGE keeps them base pages. Past base + small, the first commit that reaches there advises MADV_HUGEPAGE
// (arena_commit), which a host whose transparent huge pages are `madvise` needs; a compile's on a host whose are
// `always` gives none (arena_pages_unadvised), and maps no arena with huge pages MAP_STACK. An arena that stays in its
// base pages, as most of a small unit's 70 do, takes one mmap and one mprotect, without the two madvise calls, which
// also split its mapping in three, that each reservation made before.
Arena arena_reserve_policy(uint64_t capacity, uint64_t small, bool bounded)
{
    Arena result = { 0 };
    const uint64_t requested = capacity;
    const uint64_t limit = bounded ? arena_reservation_limit() : BUSTER_ARENA_MAX_CAPACITY;
    capacity = capacity < limit ? capacity : limit;
    // At least BUSTER_ARENA_SMALL_BYTES, past which arena_mapping_bytes leaves room to align the huge pages.
    small = small > BUSTER_ARENA_SMALL_BYTES ? small : BUSTER_ARENA_SMALL_BYTES;
    small = arena_small_floor > small ? arena_small_floor : small;
    ArenaPool* pool = arena_pool;
    // A reservation its share would cut short grows instead, from a slot of its own (arena_reserve_growing, #1118), or else
    // where none can take it, takes its share as before. A growing arena is never pooled (arena_release).
    const bool growing = BUSTER_ARENA_GROWTH && requested > limit && requested <= BUSTER_ARENA_MAX_CAPACITY && !__atomic_load_n(&arena_slots.refused, __ATOMIC_RELAXED);
    if (growing)
    {
        result = arena_reserve_growing(requested < BUSTER_ARENA_GROWTH_CAPACITY ? requested : BUSTER_ARENA_GROWTH_CAPACITY, requested, small);
    }
    const uint32_t slot = result.base == 0 ? arena_pool_choose(pool, capacity, small, 0) : BUSTER_ARENA_POOL_SLOTS;
    if (result.base == 0 && requested != 0 && requested <= BUSTER_ARENA_MAX_CAPACITY && capacity != 0 && slot != BUSTER_ARENA_POOL_SLOTS)
    {
        result = arena_pool_take(pool, slot, capacity, requested);
    }
    else if (result.base == 0 && requested != 0 && requested <= BUSTER_ARENA_MAX_CAPACITY)
    {
        uint64_t mapping_bytes = arena_mapping_bytes(capacity);
        bool allowed = capacity != 0;
#if BUSTER_SANITIZER_RESOURCES
        allowed = allowed && arena_test_reservation_allowed(arena_mapping_bytes(requested));
#endif
        bool advised_huge = false;
        long reserved = allowed ? arena_reservation_map(mapping_bytes, arena_reservation_flags(capacity, small, mapping_bytes), pool, &advised_huge) : -ENOMEM;
        // Do not evade an injected failure. Valgrind may reject a valid oversized mapping with EINVAL rather than
        // ENOMEM. Both layout refusals get a bounded retry, never a greedy half-limit map.
        if (bounded && allowed && (reserved == -ENOMEM || reserved == -EINVAL) && capacity > BUSTER_ARENA_COMPACT_BYTES)
        {
            arena_compact = true;
            capacity = BUSTER_ARENA_COMPACT_BYTES;
            mapping_bytes = arena_mapping_bytes(capacity);
            reserved = arena_reservation_map(mapping_bytes, arena_reservation_flags(capacity, small, mapping_bytes), pool, &advised_huge);
        }
        if (!os_failed(reserved))
        {
            uint8_t* mapping = (uint8_t*)reserved;
            // An arena of base pages alone starts at its mapping's start (a lane's slices of it may rely on that), or
            // within BUSTER_ARENA_SMALL_BYTES a page past it, with a page past its end too.
            uint64_t offset = capacity <= BUSTER_ARENA_SMALL_BYTES ? BUSTER_ARENA_PAGE_BYTES : 0;
            if (capacity > small)
            {
                const uintptr_t huge_begin = ((uintptr_t)mapping + BUSTER_ARENA_PAGE_BYTES + small + BUSTER_ARENA_HUGE_PAGE_BYTES - 1) & ~(BUSTER_ARENA_HUGE_PAGE_BYTES - 1);
                offset = huge_begin - small - (uintptr_t)mapping;
            }
            const uint64_t base_pages = capacity > small ? small : mapping_bytes;
            // Where arena_reservation_flags mapped it VM_NOHUGEPAGE (arena_stack_base_pages), the mapping needs no advice.
            const bool mapped = (arena_reservation_flags(capacity, small, mapping_bytes) & MAP_STACK) != 0;
            if (!mapped && arena_pages_busy && mapping_bytes >= BUSTER_ARENA_HUGE_PAGE_BYTES)
            {
                // A busy host's arenas are base pages throughout: arena_commit advises none of them huge.
                os_madvise(mapping, mapping_bytes, MADV_NOHUGEPAGE);
            }
            else if (!mapped && base_pages >= BUSTER_ARENA_HUGE_PAGE_BYTES)
            {
                os_madvise(mapping, offset + base_pages, MADV_NOHUGEPAGE);
            }
            result.base = mapping + offset;
            result.capacity = capacity;
            result.mapping_offset = offset;
            result.small = small;
            // Its region's advice is its own already, but a busy host's arena, advised base pages above.
            result.huge = advised_huge && !arena_pages_busy;
            result.mapping_bytes = mapping_bytes;
            result.committed = offset & ~(BUSTER_ARENA_PAGE_BYTES - 1);
            result.requested_capacity = requested;
            result.reserved = capacity;
        }
        else
        {
            arena_failure = (ArenaFailure){ .bytes = requested, .error = (int)-reserved };
        }
    }
    return result;
}

Arena arena_reserve_small(uint64_t capacity, uint64_t small)
{
    return arena_reserve_policy(capacity, small, true);
}

// arena_reserve_tables' layout, from the first table's start: each table's start, the end of its base pages and its
// end, in whole pages. A table larger than its base pages starts where they end on a huge-page boundary, as an arena of
// its own lays them out (arena_reserve_policy); one of base pages alone starts at the previous table's end, as does the
// first with huge pages, which sets `phase`, where in a huge page the arena's base must be. So each table takes its
// bytes and, but for the first with huge pages, at most a huge page less a page before it: the tables' mapping
// (arena_tables_mapping_bytes) is at most a page larger than their own arenas' (arena_mapping_bytes: their bytes and a
// huge page each), and no larger for two tables or more, which a finite RLIMIT_AS bounds (#1203's review). Returns the
// bytes the tables span, in `huge` whether any has huge pages, and in `layout` a hash of their sizes and base pages,
// never 0.
uint64_t arena_tables_layout(const ArenaTable* tables, uint32_t count, uint64_t* starts, uint64_t* smalls, uint64_t* ends, uint64_t* phase, bool* huge,
                                    uint64_t* layout)
{
    uint64_t at = 0;
    uint64_t hash = 0xcbf29ce484222325ull ^ count;
    *phase = 0;
    *huge = false;
    for (uint32_t i = 0; i < count; i += 1)
    {
        const uint64_t bytes = (tables[i].bytes + BUSTER_ARENA_PAGE_BYTES - 1) & ~(BUSTER_ARENA_PAGE_BYTES - 1);
        uint64_t small = (tables[i].small + BUSTER_ARENA_PAGE_BYTES - 1) & ~(BUSTER_ARENA_PAGE_BYTES - 1);
        small = small > BUSTER_ARENA_SMALL_BYTES ? small : BUSTER_ARENA_SMALL_BYTES;
        small = arena_small_floor > small ? arena_small_floor : small;
        const bool pages = bytes > small;
        const uint64_t into = (at + small) & (BUSTER_ARENA_HUGE_PAGE_BYTES - 1);
        *phase = pages && !*huge ? (BUSTER_ARENA_HUGE_PAGE_BYTES - into) & (BUSTER_ARENA_HUGE_PAGE_BYTES - 1) : *phase;
        *huge = *huge || pages;
        const uint64_t start = pages ? ((at + small + *phase + BUSTER_ARENA_HUGE_PAGE_BYTES - 1) & ~(BUSTER_ARENA_HUGE_PAGE_BYTES - 1)) - *phase - small : at;
        starts[i] = start;
        smalls[i] = start + (pages ? small : bytes);
        ends[i] = start + bytes;
        at = ends[i];
        hash = (hash ^ bytes) * 0x100000001b3ull;
        hash = (hash ^ small) * 0x100000001b3ull;
    }
    *layout = hash | 1;
    return at;
}

// The bytes arena_reserve_tables maps for tables that span `bytes`: an inaccessible page on each side, and where any of
// them has huge pages, room to place the arena's base at its phase within a huge page.
uint64_t arena_tables_mapping_bytes(uint64_t bytes, bool huge)
{
    return huge ? bytes + BUSTER_ARENA_HUGE_PAGE_BYTES + BUSTER_ARENA_PAGE_BYTES : bytes + 2 * BUSTER_ARENA_PAGE_BYTES;
}

// The tables' mapping starts its first table a page or more past its start, at the layout's phase in a huge page,
// and ends an inaccessible page or more past their end. All of it is base pages but the tables' huge pages (#652's
// advice where the layout doesn't decide): one MADV_NOHUGEPAGE for the mapping and one MADV_HUGEPAGE for each table with
// huge pages, which stay advised while the pool keeps the mapping. Pushing the arena full commits it in one mprotect. A
// mapping refused for its size (ENOMEM, or Valgrind's EINVAL) past BUSTER_ARENA_COMPACT_BYTES switches the thread to
// compact reservations as arena_reserve_policy's does, and a refused commit sets arena_commit_refused (arena_commit), so
// that a caller that sizes its tables by arena_capacity_shift (pp_initialize) can try smaller ones.
//
// The mapping is MAP_NORESERVE (#1521). Its commit makes the tables writable whole, but they are written sparsely, where
// their units reach: the preprocessor's, about 10 GB in their full shape, take a few pages of each for a small unit. The
// kernel's heuristic overcommit (vm.overcommit_memory 0, the default) refuses a single commit larger than its RAM and
// swap, whatever is touched, so a host of 8 GB refused the preprocessor's at every unit's start. Uncharged, their commit
// isn't refused there, and their pages are allocated as they are first written, as every arena's are. Where commit
// charge is bounded the kernel ignores MAP_NORESERVE (strict overcommit) or RLIMIT_DATA still counts the writable
// mapping, so the commit is charged and may be refused, as before.
Arena arena_reserve_tables(ArenaTable* tables, uint32_t count)
{
    Arena result = { 0 };
    uint64_t starts[BUSTER_ARENA_TABLES];
    uint64_t smalls[BUSTER_ARENA_TABLES];
    uint64_t ends[BUSTER_ARENA_TABLES];
    uint64_t phase = 0;
    bool huge = false;
    uint64_t layout = 0;
    bool valid = count != 0 && count <= BUSTER_ARENA_TABLES;
    for (uint32_t i = 0; valid && i < count; i += 1)
    {
        valid = tables[i].bytes != 0 && tables[i].bytes <= BUSTER_ARENA_MAX_CAPACITY / BUSTER_ARENA_TABLES;
    }
    const uint64_t bytes = valid ? arena_tables_layout(tables, count, starts, smalls, ends, &phase, &huge, &layout) : 0;
    ArenaPool* pool = arena_pool;
    // An arena of tables' base pages are its capacity (as `small`), so that its commit takes it whole and advises nothing.
    const uint32_t slot = valid ? arena_pool_choose(pool, bytes, bytes, layout) : BUSTER_ARENA_POOL_SLOTS;
    if (slot != BUSTER_ARENA_POOL_SLOTS)
    {
        result = arena_pool_take(pool, slot, bytes, bytes);
    }
    else if (valid)
    {
        const uint64_t mapping_bytes = arena_tables_mapping_bytes(bytes, huge);
        bool allowed = true;
#if BUSTER_SANITIZER_RESOURCES
        allowed = arena_test_reservation_allowed(mapping_bytes);
#endif
        // Base pages but where a table's huge pages are advised below: from 2 MB, by the mapping itself
        // (arena_stack_base_pages: MAP_STACK) or else by advice. Where huge pages are taken unadvised
        // (arena_pages_unadvised), a thread without a pool's tables with huge pages have their base pages advised around
        // them instead, and a units lane's stay base pages, as on a busy host: a lane's tables are written sparsely and
        // given back after each unit, and taking 2 MB pages for them cost musl's units 0.2% to 0.8% more time and 2% to 5%
        // more peak RSS on the 9700X, where they won sqlite3.c's compile 1.6% (#1213).
        const bool advised = bytes >= BUSTER_ARENA_HUGE_PAGE_BYTES;
        const bool lane = arena_pages_unadvised && arena_pool != 0;
        const bool unadvised = huge && arena_pages_unadvised && !lane;
        const int flags = MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE | (advised && arena_stack_base_pages && !unadvised ? MAP_STACK : 0);
        bool advised_huge = false;
        const long reserved = allowed ? arena_reservation_map(mapping_bytes, flags, pool, &advised_huge) : -ENOMEM;
        if (!os_failed(reserved))
        {
            uint8_t* mapping = (uint8_t*)reserved;
            // The base, `phase` past a huge-page boundary, a page or more past the mapping's start (and so at most a huge
            // page past it).
            const uintptr_t after_guard = (uintptr_t)mapping + BUSTER_ARENA_PAGE_BYTES;
            const uint64_t offset = BUSTER_ARENA_PAGE_BYTES + (huge ? (phase - after_guard) & (BUSTER_ARENA_HUGE_PAGE_BYTES - 1) : 0);
            if (advised && !arena_stack_base_pages && !unadvised)
            {
                os_madvise(mapping + offset, bytes, MADV_NOHUGEPAGE);
            }
            // Unadvised, the base pages from the tables' start to each table's huge pages and past the last, each a
            // call; advised, each table's huge pages.
            uint64_t cursor = 0;
            for (uint32_t i = 0; !arena_pages_busy && !arena_pages_medium && !lane && i < count; i += 1)
            {
                if (ends[i] > smalls[i] && unadvised)
                {
                    if (smalls[i] > cursor)
                    {
                        os_madvise(mapping + offset + cursor, smalls[i] - cursor, MADV_NOHUGEPAGE);
                    }
                    cursor = ends[i];
                }
                else if (ends[i] > smalls[i])
                {
                    os_madvise(mapping + offset + smalls[i], ends[i] - smalls[i], MADV_HUGEPAGE);
                }
            }
            if (unadvised && bytes > cursor)
            {
                os_madvise(mapping + offset + cursor, bytes - cursor, MADV_NOHUGEPAGE);
            }
            result = (Arena){
                .base = mapping + offset,
                .capacity = bytes,
                .mapping_offset = offset,
                .small = bytes,
                .mapping_bytes = mapping_bytes,
                .committed = offset,
                .requested_capacity = bytes,
                .reserved = bytes,
                .layout = layout,
            };
        }
        else
        {
            arena_failure = (ArenaFailure){ .bytes = bytes, .error = (int)-reserved };
            arena_compact = arena_compact || (allowed && (reserved == -ENOMEM || reserved == -EINVAL) && bytes > BUSTER_ARENA_COMPACT_BYTES);
        }
    }
    uint8_t* base = result.base != 0 ? arena_push(&result, bytes, BUSTER_ARENA_PAGE_BYTES) : 0;
    if (base == 0)
    {
        arena_release(&result);
    }
    for (uint32_t i = 0; i < count; i += 1)
    {
        tables[i].base = base != 0 ? base + starts[i] : 0;
    }
    return result;
}

// Powers-of-two table capacities keep their hashing invariants. Ten reductions still leave 1024 file records and
// contexts, more than the fixed include-depth limit. If even that shape cannot be admitted, initialization fails. Once
// a commit of the thread's has been refused (arena_commit_refused), the shape is the compact one, as with compact
// reservations: these tables are committed whole.
uint32_t arena_capacity_shift(uint64_t largest)
{
    const uint64_t reservation = arena_reservation_limit();
    const uint64_t limit = arena_commit_refused && reservation > BUSTER_ARENA_COMPACT_BYTES ? BUSTER_ARENA_COMPACT_BYTES : reservation;
    uint32_t shift = 0;
    while (shift < 10 && (largest >> shift) + 64 > limit)
    {
        shift += 1;
    }
    return shift;
}

Arena arena_reserve(uint64_t capacity)
{
    return arena_reserve_small(capacity, BUSTER_ARENA_SMALL_BYTES);
}

// The tasks runnable that `length` bytes of /proc/loadavg say ("LOAD1 LOAD5 LOAD15 RUNNABLE/TASKS LAST": the digits
// before the slash), at most UINT32_MAX; 0 for text that doesn't say.
uint64_t arena_loadavg_runnable(const char* text, uint64_t length)
{
    const char* slash = length > 0 ? memchr(text, '/', length) : 0;
    const char* digits = slash;
    while (digits != 0 && digits > text && digits[-1] >= '0' && digits[-1] <= '9')
    {
        digits -= 1;
    }
    uint64_t runnable = 0;
    for (const char* digit = digits; digit != 0 && digit < slash; digit += 1)
    {
        runnable = runnable * 10 + (uint64_t)(*digit - '0');
        runnable = runnable < UINT32_MAX ? runnable : UINT32_MAX;
    }
    return runnable;
}

// Whether the host is busy: other processes run beside this one on enough of its cores that their memory traffic, more
// than their faults, may bound what each does (#672). In that issue's exploratory record (unpaired rounds in a fixed
// order), independent compiles of the frozen sqlite3.c on the 9700X, one per core (8 cores, 15 CPUs online), had
// observed medians of 269.7 MB/s of source with base pages against 233.2 with huge pages on 8, about the same on 4,
// and lower on 2 and 1 (104.8 against 117.8, 56.4 against 67.0). A huge page's first touch clears 2 MB at once, which
// an arena may use little of, and which the other cores' traffic can evict before the arena writes it; a base page is
// cleared as it is first written. Reads two small files, the second only where more than this process runs.
bool arena_host_busy(void)
{
    const char* forced = getenv("BUSTER_TEST_HOST_BUSY");
    bool result = forced != 0 && strcmp(forced, "1") == 0;
    char text[128];
    const int file = forced == 0 ? os_open("/proc/loadavg", O_RDONLY | O_CLOEXEC, 0) : -1;
    const long length = file >= 0 ? os_read(file, text, sizeof(text)) : -1;
    if (file >= 0)
    {
        os_close(file);
    }
    const uint64_t runnable = length > 0 ? arena_loadavg_runnable(text, (uint64_t)length) : 0;
    if (forced == 0 && runnable >= 2)
    {
        const long online = sysconf(_SC_NPROCESSORS_ONLN);
        result = online > 0 && runnable * BUSTER_ARENA_BUSY_SHARE >= (uint64_t)online;
    }
    return result;
}

// Whether `length` bytes of a transparent huge page knob's text ("always inherit [madvise] never") select `word`.
bool arena_knob_selects(const char* text, uint64_t length, const char* word)
{
    const uint64_t size = strlen(word);
    bool result = false;
    for (uint64_t i = 0; !result && i + size + 2 <= length; i += 1)
    {
        result = text[i] == '[' && memcmp(text + i + 1, word, size) == 0 && text[i + 1 + size] == ']';
    }
    return result;
}

// Whether the host gives a mapping advised huge pages, where no page of 2 MB fits, pages of BUSTER_ARENA_MEDIUM_PAGE_KB
// (Linux 6.8's sizes between a base page and 2 MB): its knob for that size,
// /sys/kernel/mm/transparent_hugepage/hugepages-64kB/enabled, says `always` or `madvise`, or `inherit` where the knob
// for every size (enabled) doesn't say `never`. A kernel without the knob gives none. BUSTER_TEST_MEDIUM_PAGES ("1" or
// "0") decides instead, for tests. Read only on a busy host, a file or two.
bool arena_medium_offered(void)
{
    const char* forced = getenv("BUSTER_TEST_MEDIUM_PAGES");
    bool result = forced != 0 && strcmp(forced, "1") == 0;
    if (forced == 0)
    {
        char text[64];
        char path[96];
        snprintf(path, sizeof(path), "/sys/kernel/mm/transparent_hugepage/hugepages-%ukB/enabled", (unsigned)BUSTER_ARENA_MEDIUM_PAGE_KB);
        int file = os_open(path, O_RDONLY | O_CLOEXEC, 0);
        long length = file >= 0 ? os_read(file, text, sizeof(text)) : -1;
        if (file >= 0)
        {
            os_close(file);
        }
        const uint64_t size = length > 0 ? (uint64_t)length : 0;
        result = arena_knob_selects(text, size, "always") || arena_knob_selects(text, size, "madvise");
        if (arena_knob_selects(text, size, "inherit"))
        {
            file = os_open("/sys/kernel/mm/transparent_hugepage/enabled", O_RDONLY | O_CLOEXEC, 0);
            length = file >= 0 ? os_read(file, text, sizeof(text)) : -1;
            if (file >= 0)
            {
                os_close(file);
            }
            const uint64_t every = length > 0 ? (uint64_t)length : 0;
            result = arena_knob_selects(text, every, "always") || arena_knob_selects(text, every, "madvise");
        }
    }
    return result;
}

// Whether the host gives every mapping huge pages, so that a compile's arenas may take them unadvised
// (arena_pages_unadvised): /sys/kernel/mm/transparent_hugepage/enabled says `always`. BUSTER_TEST_HUGE_ADVICE decides
// instead, for tests: "0" leaves the advice out, "1" keeps it. A host whose file can't be read keeps it.
bool arena_unadvised_offered(void)
{
    const char* forced = getenv("BUSTER_TEST_HUGE_ADVICE");
    bool result = forced != 0 && strcmp(forced, "0") == 0;
    if (forced == 0)
    {
        char text[64];
        const int file = os_open("/sys/kernel/mm/transparent_hugepage/enabled", O_RDONLY | O_CLOEXEC, 0);
        const long length = file >= 0 ? os_read(file, text, sizeof(text)) : -1;
        if (file >= 0)
        {
            os_close(file);
        }
        result = arena_knob_selects(text, length > 0 ? (uint64_t)length : 0, "always");
    }
    return result;
}

// A busy host's arenas take medium pages where the host gives them (`offered`), and base pages elsewhere; an idle
// host's, neither.
void arena_pages_choose(bool busy, bool offered)
{
    arena_pages_medium = busy && offered;
    arena_pages_busy = busy && !offered;
}

// Whether `release`, the kernel's (uname's), is Linux 6.7 or later, whose MAP_STACK maps a region VM_NOHUGEPAGE: its
// major and minor numbers, compared in order. A release that doesn't start with them is taken for an older kernel.
bool arena_kernel_maps_stack_base_pages(const char* release)
{
    uint64_t numbers[2] = { 0, 0 };
    uint32_t at = 0;
    bool valid = true;
    for (uint32_t part = 0; valid && part < 2; part += 1)
    {
        const uint32_t start = at;
        while (release[at] >= '0' && release[at] <= '9' && at - start < 9)
        {
            numbers[part] = numbers[part] * 10 + (uint64_t)(release[at] - '0');
            at += 1;
        }
        valid = at > start && (part == 1 || release[at] == '.');
        at += part == 0 && valid ? 1 : 0;
    }
    return valid && (numbers[0] > 6 || (numbers[0] == 6 && numbers[1] >= 7));
}

// A huge page's first touch on a virtual machine made the host back all of it, whatever the arena used of it: on #1109's
// 4-core VM a fault took about 1 ms, and the C driver's checking of main.c ran 2 to 4 times as long as with base pages, a
// small unit 30% longer at the median and up to 7 times at the tail. On the 9700X a huge page clears in about 40 µs, and
// a large unit's arenas fill theirs (translation-units.md's "Memory", a guide #5156 deleted), but not where the other cores are busy
// (arena_host_busy): then the arenas alone take base pages (arena_pages_busy), by their own advice, which no process this
// one starts inherits. A process started with them off keeps them off.
void arena_page_policy(const char* setting, bool compiles)
{
    struct utsname kernel;
    // Linux 6.7 or later: MAP_STACK's base pages, and PAGEMAP_SCAN, which the exit helper's look at the executable needs.
    const bool recent = os_uname(&kernel) == 0 && arena_kernel_maps_stack_base_pages(kernel.release);
    arena_stack_base_pages = recent;
    uint32_t eax = 0;
    uint32_t ebx = 0;
    uint32_t ecx = 0;
    uint32_t edx = 0;
    const bool virtual_machine = __get_cpuid(1, &eax, &ebx, &ecx, &edx) != 0 && (ecx & (1u << 31)) != 0;
    const bool off = setting != 0 && strcmp(setting, "0") == 0;
    const bool on = setting != 0 && strcmp(setting, "1") == 0;
    // Asked only where neither the setting nor the machine decides: off as the process was started.
    const bool inherited = !off && !on && !virtual_machine && os_prctl(PR_GET_THP_DISABLE, 0) != 0;
    const bool busy = !off && !on && !virtual_machine && !inherited && arena_host_busy();
    arena_pages_choose(busy, busy && arena_medium_offered());
    arena_executable_huge_pages = recent && !off && !(virtual_machine && !on) && !inherited;
    // Huge pages on for the process and its arenas, as an idle host's.
    const bool huge = !off && !(virtual_machine && !on) && !inherited && !busy;
    arena_pages_unadvised = compiles && huge && arena_unadvised_offered();
    if (off || (virtual_machine && !on))
    {
        os_prctl(PR_SET_THP_DISABLE, 1);
    }
    else if (on)
    {
        os_prctl(PR_SET_THP_DISABLE, 0);
    }
}

Arena arena_measure(void)
{
    return (Arena){
        .base = (uint8_t*)(uintptr_t)BUSTER_ARENA_MAX_CAPACITY,
        .capacity = BUSTER_ARENA_MAX_CAPACITY,
    };
}

// Whether a release without a pool leaves `arena`, whose mapping starts at `mapping`, mapped (above).
bool arena_release_keeps(const Arena* arena, const uint8_t* mapping)
{
    const uintptr_t middle = __atomic_load_n(&arena_regions.middle, __ATOMIC_ACQUIRE);
    const bool taken = BUSTER_ARENA_REGIONS && middle > BUSTER_ARENA_REGION_REFUSED && (uintptr_t)mapping >= middle - BUSTER_ARENA_REGION_BYTES &&
                       (uintptr_t)mapping < middle + BUSTER_ARENA_REGION_BYTES;
    // Not where commit is charged: an arena left mapped would keep its charge until the exit (#1521).
    const bool small = taken && arena_limits.fixed && arena_limits.commit_unbounded && !arena->unaccounted && arena->peak <= BUSTER_ARENA_KEPT_BYTES;
    return small && __atomic_fetch_add(&arena_regions.kept, 1, __ATOMIC_RELAXED) < BUSTER_ARENA_KEPT_COUNT;
}

void arena_release(Arena* arena)
{
    if (arena->base != 0 && arena->grows)
    {
        // Its mapping as far as its slot says a copy of it may have grown it, unmapped whole, and its slot freed: under the
        // finite RLIMIT_AS that made it grow, a pooled arena would hold address space another needs.
        uint8_t* mapping = arena->base - arena->mapping_offset;
        const uint32_t slot = arena_slot_of(mapping);
        const uint64_t slot_bytes = __atomic_load_n(&arena_slots.bytes[slot], __ATOMIC_ACQUIRE);
        os_munmap(mapping, slot_bytes > arena->mapping_bytes ? slot_bytes : arena->mapping_bytes);
        __atomic_store_n(&arena_slots.bytes[slot], 0, __ATOMIC_RELEASE);
    }
    else if (arena->base != 0 && arena->warm != 0)
    {
        // Unmapped, its pages left in the file, and its slot freed for the process's next reservation of it.
        ArenaWarmSlot* slot = arena_warm.slots + (arena->warm - 1);
        os_munmap(arena->base - arena->mapping_offset, arena->mapping_bytes);
        __atomic_store_n(&slot->mapping, 0, __ATOMIC_RELEASE);
        __atomic_fetch_and(&arena_warm.taken, ~(1u << (arena->warm - 1)), __ATOMIC_RELEASE);
    }
    else if (arena->base != 0 && arena->mapping_bytes != 0)
    {
        ArenaPool* pool = arena_pool;
        uint8_t* mapping = arena->base - arena->mapping_offset;
        const uint64_t bytes = arena->mapping_bytes;
        const uint64_t begin = arena->mapping_offset & ~(BUSTER_ARENA_PAGE_BYTES - 1);
        // What stays writable for the arena's next user: its committed prefix, or none where commit charge is bounded.
        uint64_t committed = begin;
        if (pool != 0)
        {
            arena_pool_limits(pool);
            committed = pool->keeps_commits ? arena->committed : begin;
        }
        const bool protected = pool != 0 && !arena->unaccounted &&
                               (arena->committed == committed || os_mprotect(mapping + begin, arena->committed - begin, PROT_NONE) == 0);
        // Where the prefix stays writable, its pages alone (#3070), and elsewhere the whole mapping's.
        uint64_t extent = bytes;
        if (protected && pool->keeps_commits)
        {
            // A full reservation, in particular a group of fixed tables, cannot be pushed further by a copy.
            extent = arena->committed >= arena->mapping_offset + arena->reserved ? arena->committed :
                     arena_pool_writable(pool, mapping, bytes, arena->committed);
        }
        // Bytes before begin have never been writable. Even an arena with no pushes can have a nonzero guard.
        const uint64_t length = extent > begin ? extent - begin : 0;
        const bool zero_in_place = protected && pool->zero_small && pool->keeps_commits && length != 0 &&
                                   length <= BUSTER_ARENA_ZERO_SMALL_MAX && begin == arena->mapping_offset &&
                                   extent == arena->committed && extent <= arena->mapping_offset + arena->reserved &&
                                   pool->resident_bytes + length <= BUSTER_ARENA_ZERO_SMALL_BUDGET;
        const bool batchable = !zero_in_place && protected && pool->batching && pool->keeps_commits && (!pool->tried_pidfd || pool->pidfd >= 0) &&
                               length != 0 && length <= BUSTER_ARENA_DISCARD_BYTES;
        // A direct release or eviction must preserve release order. A large range takes one ordinary madvise.
        if (pool != 0 && pool->pending != 0 && (!batchable || pool->count + pool->pending == BUSTER_ARENA_POOL_SLOTS ||
            pool->pending == BUSTER_ARENA_DISCARD_RANGES || length > BUSTER_ARENA_DISCARD_BYTES - pool->pending_bytes))
        {
            arena_pool_flush(pool);
        }
        if (zero_in_place)
        {
            memset(mapping + begin, 0, length);
        }
        const bool queued = batchable && pool->count < BUSTER_ARENA_POOL_SLOTS && (!pool->tried_pidfd || pool->pidfd >= 0);
        const bool pooled = protected && (zero_in_place || queued || length == 0 || os_madvise(mapping + begin, length, MADV_DONTNEED) == 0);
        if (pooled)
        {
            // A free slot, or else the one whose arena was released longest ago, which is unmapped.
            uint32_t slot = pool->count + pool->pending;
            if (queued)
            {
                pool->ranges[pool->pending++] = (struct iovec){
                    .iov_base = mapping + begin,
                    .iov_len = length,
                };
                pool->pending_bytes += length;
            }
            else if (pool->count == BUSTER_ARENA_POOL_SLOTS)
            {
                slot = 0;
                for (uint32_t i = 1; i < pool->count; i += 1)
                {
                    slot = pool->released[i] < pool->released[slot] ? i : slot;
                }
                const Arena* old = pool->arenas + slot;
                pool->resident_bytes -= pool->resident[slot];
                os_munmap(old->base - old->mapping_offset, old->mapping_bytes);
            }
            else
            {
                pool->count += 1;
            }
            pool->clock += 1;
            pool->released[slot] = pool->clock;
            pool->resident[slot] = zero_in_place ? (uint32_t)length : 0u;
            pool->resident_bytes += pool->resident[slot];
            pool->arenas[slot] = (Arena){
                .base = arena->base,
                .capacity = arena->capacity,
                .mapping_offset = arena->mapping_offset,
                .small = arena->small,
                .huge = arena->huge,
                .mapping_bytes = bytes,
                .committed = committed,
                .requested_capacity = arena->requested_capacity,
                .reserved = arena->reserved,
                .layout = arena->layout,
            };
        }
        else if (pool != 0 || !arena_release_keeps(arena, mapping))
        {
            os_munmap(mapping, bytes);
        }
    }
    *arena = (Arena){ 0 };
}

void arena_pool_release(ArenaPool* pool)
{
    for (uint32_t i = 0; i < pool->count + pool->pending; i += 1)
    {
        os_munmap(pool->arenas[i].base - pool->arenas[i].mapping_offset, pool->arenas[i].mapping_bytes);
    }
    if (pool->opened && pool->maps >= 0)
    {
        os_close(pool->maps);
    }
    if (pool->tried_pidfd && pool->pidfd >= 0)
    {
        os_close(pool->pidfd);
    }
    pool->tried_pidfd = false;
    pool->batching = false;
    pool->pending = 0;
    pool->pending_bytes = 0;
    pool->resident_bytes = 0;
    pool->zero_small = false;
    pool->count = 0;
    pool->limits = false;
    pool->opened = false;
}

// Undoes a commit attempt that may have applied to a leading part of [committed, target) before refusing across a
// VMA boundary: PROT_NONE every page of it, halving a range that refuses until it applies or is one page. PROT_NONE
// only removes access, so retried parts stay correct; a single-page failure ends the walk, with the pages before it
// certainly inaccessible again — [at, target) may still be writable, which the caller accounts for.
uint64_t arena_reprotect(uint8_t* mapping, uint64_t committed, uint64_t target)
{
    uint64_t at = committed;
    while (at < target)
    {
        uint64_t span = target - at;
        bool applied = os_mprotect(mapping + at, span, PROT_NONE) == 0;
        while (!applied && span > BUSTER_ARENA_PAGE_BYTES)
        {
            span = (span >> 1) & ~(uint64_t)(BUSTER_ARENA_PAGE_BYTES - 1);
            applied = os_mprotect(mapping + at, span, PROT_NONE) == 0;
        }
        if (!applied)
        {
            break;
        }
        at += span;
    }
    return at;
}

// An attempt's residue `at` could not be removed: clamp capacity below it, so that no push's writes reach it, and
// flag the descriptor — arena_release never pools it and unmaps the whole reservation instead.
void arena_unaccounted(Arena* arena, uint64_t at)
{
    arena->unaccounted = true;
    const uint64_t room = at > arena->mapping_offset ? at - arena->mapping_offset : 0;
    arena->capacity = room < arena->capacity ? room : arena->capacity;
}

// Whether `bytes` are in a warm arena's mapping.
bool arena_warm_holds(const uint8_t* bytes)
{
    bool result = false;
    for (uint32_t taken = __atomic_load_n(&arena_warm.taken, __ATOMIC_ACQUIRE); taken != 0; taken &= taken - 1)
    {
        const ArenaWarmSlot* slot = arena_warm.slots + __builtin_ctz(taken);
        const uintptr_t mapping = (uintptr_t)__atomic_load_n(&slot->mapping, __ATOMIC_ACQUIRE);
        result |= mapping != 0 && (uintptr_t)bytes - mapping < slot->bytes;
    }
    return result;
}

bool arena_warm_begin(const char* directory, uint32_t flags)
{
    bool result = false;
    const bool fill = (flags & BUSTER_ARENA_WARM_FILL) != 0;
    // The block size a file must state: a huge page's on a tmpfs that gives the file huge pages.
    const uint64_t block = (flags & BUSTER_ARENA_WARM_BASE_PAGES) != 0 ? BUSTER_ARENA_PAGE_BYTES : BUSTER_ARENA_HUGE_PAGE_BYTES;
    uint32_t state = 0;
    if ((directory != 0 || fill) && __atomic_compare_exchange_n(&arena_warm.state, &state, 1, false, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED))
    {
        const off_t size = (off_t)(BUSTER_ARENA_WARM_SLOTS * BUSTER_ARENA_WARM_SLOT_BYTES);
        int file = -1;
        // A file another process holds is passed over. One that can't be taken for another reason ends the search: the
        // directory's others would be refused for it too.
        bool held = true;
        for (uint32_t i = 0; directory != 0 && file < 0 && held && i < BUSTER_ARENA_WARM_FILES; i += 1)
        {
            char path[PATH_MAX];
            const int length = snprintf(path, sizeof(path), "%s/buster-arena-%u", directory, i);
            const int opened = length > 0 && (size_t)length < sizeof(path) ? os_open(path, O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600) : -1;
            const int lock = opened >= 0 ? os_flock(opened, LOCK_EX | LOCK_NB) : opened;
            const bool locked = lock == 0;
            held = lock == -EWOULDBLOCK;
            struct stat status;
            struct statfs system;
            const bool own = locked && os_fstat(opened, &status) == 0 && S_ISREG(status.st_mode) && status.st_uid == os_geteuid() && (status.st_mode & 077) == 0 &&
                             (uint64_t)status.st_blksize >= block && os_fstatfs(opened, &system) == 0 && (uint64_t)system.f_type == BUSTER_ARENA_WARM_TMPFS;
            // Every slot's offsets are in the file, which holds only the pages that are written.
            const bool sized = own && (status.st_size == size || os_ftruncate(opened, size) == 0);
            if (sized)
            {
                file = opened;
            }
            else if (opened >= 0)
            {
                os_close(opened);
            }
        }
        arena_warm.file = file;
        arena_warm.pid = os_getpid();
        arena_warm.fill = fill;
        __atomic_store_n(&arena_warm.state, file >= 0 || fill ? 2 : 3, __ATOMIC_RELEASE);
        result = true;
    }
    return result;
}

void arena_warm_end(void)
{
    uint32_t state = __atomic_load_n(&arena_warm.state, __ATOMIC_ACQUIRE);
    if ((state == 2 || state == 3) && __atomic_load_n(&arena_warm.taken, __ATOMIC_ACQUIRE) == 0 &&
        __atomic_compare_exchange_n(&arena_warm.state, &state, 1, false, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED))
    {
        if (arena_warm.file >= 0)
        {
            os_close(arena_warm.file);
        }
        arena_warm.file = -1;
        __atomic_store_n(&arena_warm.state, 0, __ATOMIC_RELEASE);
    }
}

void arena_warm_unlock(void)
{
    if (__atomic_load_n(&arena_warm.state, __ATOMIC_ACQUIRE) == 2 && arena_warm.file >= 0)
    {
        os_flock(arena_warm.file, LOCK_UN);
    }
}

Arena arena_reserve_warm(uint64_t capacity, uint32_t slot)
{
    Arena result = { 0 };
    ArenaWarm* warm = &arena_warm;
    // Not the file of a process that forked this one: its pages are that process's arenas' too.
    const bool served = __atomic_load_n(&warm->state, __ATOMIC_ACQUIRE) == 2 && (warm->file < 0 || warm->pid == os_getpid()) && slot < BUSTER_ARENA_WARM_SLOTS &&
                        capacity > BUSTER_ARENA_SMALL_BYTES && capacity <= arena_reservation_limit() &&
                        capacity <= BUSTER_ARENA_WARM_SLOT_BYTES - BUSTER_ARENA_HUGE_PAGE_BYTES;
    const uint32_t bit = served ? 1u << slot : 0;
    const bool taken = served && (__atomic_fetch_or(&warm->taken, bit, __ATOMIC_ACQ_REL) & bit) == 0;
    if (taken)
    {
        // Whole huge pages from a huge page's boundary, as the file's are from its slot's first offset: reserved with one
        // to spare, cut to them, and then the file's in their place.
        const uint64_t bytes = (capacity + BUSTER_ARENA_HUGE_PAGE_BYTES - 1) & ~(BUSTER_ARENA_HUGE_PAGE_BYTES - 1);
        const uint64_t place = (uint64_t)slot * BUSTER_ARENA_WARM_SLOT_BYTES;
        const bool own = warm->file < 0;
        const long reserved = os_mmap(0, bytes + BUSTER_ARENA_HUGE_PAGE_BYTES, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
        uint8_t* mapping = 0;
        if (!os_failed(reserved))
        {
            uint8_t* region = (uint8_t*)reserved;
            mapping = (uint8_t*)(((uintptr_t)region + BUSTER_ARENA_HUGE_PAGE_BYTES - 1) & ~(uintptr_t)(BUSTER_ARENA_HUGE_PAGE_BYTES - 1));
            const uint64_t before = (uint64_t)(mapping - region);
            if (before != 0)
            {
                os_munmap(region, before);
            }
            os_munmap(mapping + bytes, BUSTER_ARENA_HUGE_PAGE_BYTES - before);
            if (!own && os_mmap(mapping, bytes, PROT_NONE, MAP_SHARED | MAP_NORESERVE | MAP_FIXED, warm->file, (off_t)place) != (long)mapping)
            {
                os_munmap(mapping, bytes);
                mapping = 0;
            }
        }
        if (mapping != 0)
        {
            // The file's pages are huge where its mount gives them, or gives them to a mapping that asks; the process's
            // own follow its arenas' (arena_pages_busy, and arena_pages_medium's splits as they are committed). A compile
            // that takes huge pages unadvised asks for neither: a file is taken only where its mount gives them.
            if ((!own || !arena_pages_busy) && !arena_pages_unadvised)
            {
                os_madvise(mapping, bytes, MADV_HUGEPAGE);
            }
            warm->slots[slot] = (ArenaWarmSlot){
                .bytes = bytes,
                .place = place,
                .own = own,
            };
            __atomic_store_n(&warm->slots[slot].mapping, mapping, __ATOMIC_RELEASE);
            result = (Arena){
                .base = mapping,
                .capacity = capacity,
                .small = BUSTER_ARENA_SMALL_BYTES,
                .huge = true,
                .mapping_bytes = bytes,
                .warm = (uint8_t)(slot + 1),
                .requested_capacity = capacity,
                .reserved = capacity,
            };
        }
        else
        {
            __atomic_fetch_and(&warm->taken, ~bit, __ATOMIC_RELEASE);
        }
    }
    if (result.base == 0)
    {
        result = arena_reserve(capacity);
    }
    return result;
}

// A warm arena's commit (above): whole huge pages, a quarter more than are committed or what the push needs, allocated
// in the file before they are made writable.
bool arena_warm_commit(Arena* arena, uint64_t end)
{
    ArenaWarm* warm = &arena_warm;
    ArenaWarmSlot* slot = warm->slots + (arena->warm - 1);
    uint8_t* mapping = arena->base - arena->mapping_offset;
    const uint64_t offset = arena->mapping_offset;
    const uint64_t committed = arena->committed;
    const uint64_t used = committed > offset ? committed - offset : 0;
    uint64_t grown = used + used / BUSTER_ARENA_WARM_GROWTH;
    grown = grown > end ? grown : end;
    uint64_t target = (offset + grown + BUSTER_ARENA_HUGE_PAGE_BYTES - 1) & ~(BUSTER_ARENA_HUGE_PAGE_BYTES - 1);
    target = target < arena->mapping_bytes ? target : arena->mapping_bytes;
    long error = 0;
    if (!slot->own && target > slot->allocated)
    {
        int refused = 0;
        do
        {
            refused = os_fallocate(warm->file, 0, (off_t)(slot->place + slot->allocated), (off_t)(target - slot->allocated));
        } while (refused == -EINTR);
        if (refused == 0)
        {
            slot->allocated = target;
        }
        else
        {
            // The file system has no room for them: from what the file holds of the arena on, the process's own pages
            // take the file's place. No push has been given a byte there, since every commit allocates first.
            uint8_t* own = mapping + slot->allocated;
            const uint64_t own_bytes = slot->bytes - slot->allocated;
            slot->own = true;
            const long mapped = os_mmap(own, own_bytes, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE | MAP_FIXED, -1, 0);
            error = os_failed(mapped) ? mapped : 0;
            if (error == 0 && !arena_pages_busy && !arena_pages_unadvised)
            {
                os_madvise(own, own_bytes, MADV_HUGEPAGE);
            }
        }
    }
    error = error == 0 ? os_mprotect(mapping + committed, target - committed, PROT_READ | PROT_WRITE) : error;
    const bool result = error == 0;
    if (result)
    {
        arena->committed = target;
        // The process's own memory, past what the file holds of the arena, takes an ordinary arena's pages: on a busy
        // host that gives medium pages (#2536), none of 2 MB. The file's are the mount's.
        if (slot->own && arena_pages_medium)
        {
            arena_medium_split(mapping, committed > slot->allocated ? committed : slot->allocated, target);
        }
        if (warm->fill && target > slot->filled)
        {
            memset(mapping + slot->filled, BUSTER_ARENA_WARM_PATTERN, target - slot->filled);
            slot->filled = target;
        }
    }
    else
    {
        arena_failure = (ArenaFailure){ .bytes = target - committed, .error = (int)-error, .commit = true };
        arena_commit_refused = true;
    }
    return result;
}

// Cold path: amortize protection changes geometrically, keeping tiny arenas in base pages and the huge-page region
// aligned. The descriptor is published only after mprotect succeeds: a failed push changes neither length nor peak.
//
// How much a commit takes past what its push needs is a matter of system calls alone where the kernel charges no
// commit (arena_limits.commit_unbounded, #2873): writable pages that are never written cost nothing, and each
// mprotect about 6,000 kernel cycles on the 9700X. There the first commit takes all of the arena's base pages, up to
// BUSTER_ARENA_COMMIT_BYTES (an arena of a few megabytes of base pages committed 64 KB, then a page, then doubled: six
// calls for 800 KB), and later ones BUSTER_ARENA_COMMIT_GROWTH times what is committed. A core dump walks a written
// mapping whole, so what is committed stays a small multiple of what is used. Where commit is charged (strict
// overcommit, a finite RLIMIT_DATA) or the limits aren't fixed, a commit takes 64 KB at first and then doubles, as
// before, so that the charge stays within twice the use (#1521). So it does on a thread with a pool: the pool keeps
// what its arenas committed, so their commits are few already (0.15 a unit of musl's as one command), and its
// releases discard each arena's pages, which frees the page tables of every whole 2 MB they cover: with larger commits
// each unit built them again, 37,000 kernel cycles a unit.
bool arena_commit(Arena* arena, uint64_t end)
{
    const uint64_t offset = arena->mapping_offset;
    const uint64_t needed = (offset + end + BUSTER_ARENA_PAGE_BYTES - 1) & ~(BUSTER_ARENA_PAGE_BYTES - 1);
    const uint64_t committed = arena->committed;
    bool result = true;
    if (arena->grows && needed > committed)
    {
        result = arena_grow(arena, end);
    }
    else if (arena->warm != 0 && needed > committed)
    {
        result = arena_warm_commit(arena, end);
    }
    else if (arena->mapping_bytes != 0 && needed > committed)
    {
        const uint64_t used = committed > offset ? committed - offset : 0;
        const bool unbounded = arena_limits.fixed && arena_limits.commit_unbounded && arena_pool == 0;
        const uint64_t base_pages = arena->small < BUSTER_ARENA_COMMIT_BYTES ? arena->small : BUSTER_ARENA_COMMIT_BYTES;
        const uint64_t charged = used > BUSTER_ARENA_SMALL_BYTES ? used * 2 : BUSTER_ARENA_SMALL_BYTES;
        const uint64_t free = used < base_pages ? base_pages : used * BUSTER_ARENA_COMMIT_GROWTH;
        uint64_t grown = unbounded ? free : charged;
        grown = grown > end ? grown : end;
        grown = grown < arena->capacity ? grown : arena->capacity;
        uint64_t target = (offset + grown + BUSTER_ARENA_PAGE_BYTES - 1) & ~(BUSTER_ARENA_PAGE_BYTES - 1);
        if (grown > arena->small && target < arena->mapping_bytes)
        {
            const uintptr_t mapping = (uintptr_t)arena->base - offset;
            const uint64_t huge = ((mapping + target + BUSTER_ARENA_HUGE_PAGE_BYTES - 1) & ~(BUSTER_ARENA_HUGE_PAGE_BYTES - 1)) - mapping;
            target = huge < arena->mapping_bytes ? huge : arena->mapping_bytes;
        }
        uint8_t* mapping = arena->base - offset;
        // The most an attempt could have made writable: an mprotect that refuses across a VMA boundary may still have
        // applied to the leading VMAs, leaving [committed, x) writable and charged for some x at most `applied`. Any
        // such residue is undone before the result is decided (arena_reprotect); what cannot be is accounted for.
        const uint64_t applied = target;
        int error = os_mprotect(mapping + committed, target - committed, PROT_READ | PROT_WRITE);
        if (error != 0 && target > needed)
        {
            target = needed;
            error = os_mprotect(mapping + committed, target - committed, PROT_READ | PROT_WRITE);
        }
        result = error == 0;
        if (result)
        {
            // A successful retry commits only to `needed`; an earlier attempt's residue may run past it, so the undo
            // covers what the attempts touched beyond the commit, never the published prefix [begin, committed).
            if (applied > target)
            {
                const uint64_t at = arena_reprotect(mapping, target, applied);
                if (at < applied)
                {
                    arena_unaccounted(arena, at);
                }
            }
            arena->committed = target;
            // The pages past the base pages, advised huge as the first commit reaches them, before a push returns any
            // of their bytes (arena_reserve_policy).
            const uint64_t small_end = offset + arena->small;
            if (!arena->huge && !arena_pages_busy && arena->capacity > arena->small && target > small_end)
            {
                if (!arena_pages_unadvised)
                {
                    os_madvise(mapping + small_end, arena->mapping_bytes - small_end, MADV_HUGEPAGE);
                }
                arena->huge = true;
            }
            if (arena_pages_medium && arena->capacity > arena->small && target > small_end)
            {
                arena_medium_split(mapping, committed > small_end ? committed : small_end, target);
            }
        }
        else
        {
            const uint64_t at = arena_reprotect(mapping, committed, applied);
            if (at < applied)
            {
                arena_unaccounted(arena, at);
            }
            // A refused commit charges nothing less in a smaller reservation, so it leaves the thread's reservations as
            // they were (#1521) and only its tables that are committed whole shrink (arena_commit_refused).
            arena_failure = (ArenaFailure){ .bytes = target - committed, .error = -error, .commit = true };
            arena_commit_refused = true;
        }
    }
    return result;
}

void* arena_push(Arena* arena, uint64_t size, uint64_t alignment)
{
    void* result = 0;
    const uintptr_t base = (uintptr_t)arena->base;
    const uintptr_t position = base + arena->length;
    const uintptr_t aligned = (position + alignment - 1) & ~(alignment - 1);
    const uint64_t begin = aligned - base;
    const uint64_t capacity = arena->capacity;
    if (base != 0 && alignment != 0 && (alignment & (alignment - 1)) == 0 && aligned >= position && begin <= capacity && size <= capacity - begin)
    {
        const uint64_t end = begin + size;
        if (arena->mapping_bytes == 0 || arena->mapping_offset + end <= arena->committed || arena_commit(arena, end))
        {
            result = (void*)aligned;
            arena->length = end;
            arena->peak = end > arena->peak ? end : arena->peak;
        }
    }
    else if (arena->mapping_bytes != 0 && size > capacity - (begin < capacity ? begin : capacity))
    {
        arena_failure = (ArenaFailure){ .bytes = size, .error = ENOMEM };
    }
    return result;
}

void* arena_push_array(Arena* arena, uint64_t count, uint64_t element_bytes, uint64_t alignment)
{
    void* result = 0;
    uint64_t size = 0;
    if (!__builtin_mul_overflow(count, element_bytes, &size))
    {
        result = arena_push(arena, size, alignment);
    }
    return result;
}

void arena_pop_to(Arena* arena, uint64_t length)
{
    assert(length <= arena->length);
    arena->length = length;
}

void arena_clear(uint8_t* bytes, uint64_t size)
{
    const uint64_t kept = size < BUSTER_ARENA_CLEAR_BYTES ? size : BUSTER_ARENA_CLEAR_BYTES;
    // The whole pages past the bytes cleared in place: given back, with the part of a page on each side of them cleared.
    const uintptr_t begin = ((uintptr_t)bytes + kept + BUSTER_ARENA_PAGE_BYTES - 1) & ~(uintptr_t)(BUSTER_ARENA_PAGE_BYTES - 1);
    const uintptr_t end = ((uintptr_t)bytes + size) & ~(uintptr_t)(BUSTER_ARENA_PAGE_BYTES - 1);
    // A warm arena's pages are its file's, which the advice would leave as they are.
    const bool discarded = size > kept && end > begin && !arena_warm_holds(bytes) && os_madvise((void*)begin, end - begin, MADV_DONTNEED) == 0;
    if (discarded)
    {
        memset(bytes, 0, begin - (uintptr_t)bytes);
        memset((void*)end, 0, (uintptr_t)bytes + size - end);
    }
    else
    {
        memset(bytes, 0, size);
    }
}

void arena_rewind(Arena* arena, uint64_t length)
{
    const uint64_t peak = arena->peak;
    if (arena->base != 0 && peak > length)
    {
        arena_clear(arena->base + length, peak - length);
    }
    arena->length = length;
    arena->peak = peak < length ? peak : length;
}

bool arena_untouched(const Arena* arena)
{
    return arena->base != 0 && arena->mapping_bytes != 0 && !arena->unaccounted && arena->warm == 0 && arena->peak <= arena->length;
}

// The pages arena_discard gives back, past the length from the first huge page boundary past it: to the peak's page, or
// with `whole` to the last huge page boundary at or below the peak (arena_discard_huge).
void arena_discard_to(Arena* arena, uint64_t from, bool whole)
{
    if (arena->base != 0 && arena->mapping_bytes != 0 && !arena->unaccounted && arena->warm == 0)
    {
        const uintptr_t base = (uintptr_t)arena->base;
        const uint64_t kept = from > arena->length ? from : arena->length;
        const uintptr_t begin = (base + kept + BUSTER_ARENA_HUGE_PAGE_BYTES - 1) & ~(uintptr_t)(BUSTER_ARENA_HUGE_PAGE_BYTES - 1);
        const uint64_t written = arena->committed > arena->mapping_offset ? arena->committed - arena->mapping_offset : 0;
        const uintptr_t last = base + (arena->peak < written ? arena->peak : written);
        const uintptr_t end = whole ? last & ~(uintptr_t)(BUSTER_ARENA_HUGE_PAGE_BYTES - 1) :
                                      (last + BUSTER_ARENA_PAGE_BYTES - 1) & ~(uintptr_t)(BUSTER_ARENA_PAGE_BYTES - 1);
        if (end > begin)
        {
            os_madvise((void*)begin, end - begin, MADV_DONTNEED);
        }
    }
}

void arena_discard(Arena* arena)
{
    arena_discard_to(arena, 0, false);
}

void arena_discard_huge(Arena* arena)
{
    arena_discard_to(arena, 0, true);
}

void arena_static_base_pages(void)
{
#if !defined(__FTLC__) // whose linker gives no bounds: the kernel may take huge pages there
    // The linker's bounds of .bss; its first page may hold .data's last bytes, which are file-backed.
    extern char __bss_start[];
    extern char _end[];
    const uintptr_t begin = ((uintptr_t)__bss_start + BUSTER_ARENA_PAGE_BYTES - 1) & ~(uintptr_t)(BUSTER_ARENA_PAGE_BYTES - 1);
    const uintptr_t end = ((uintptr_t)_end + BUSTER_ARENA_PAGE_BYTES - 1) & ~(uintptr_t)(BUSTER_ARENA_PAGE_BYTES - 1);
    if (end > begin)
    {
        os_madvise((void*)begin, end - begin, MADV_NOHUGEPAGE);
    }
#endif
}

#if BUSTER_SANITIZER_RESOURCES
bool arena_test_reservation_allowed(uint64_t bytes)
{
    return !arena_test_resources.limited || bytes <= arena_test_resources.limit;
}
#endif
