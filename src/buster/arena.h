// SPDX-License-Identifier: MIT
// Copyright (c) Epic Games Tools. Local modifications Copyright (c) 2026 David Gonzalez Martin.
// Adapted interface/base-layer patterns from RAD Debugger; locally implemented allocation.
// This file, including local changes, uses MIT. Retain LICENSES/RAD-Debugger.txt; see THIRD_PARTY_NOTICES.md.
//
// Arenas: Arena, arena_reserve, arena_release, arena_push, arena_push_array (BUSTER_ARENA_PUSH_ARRAY) and arena_pop_to. An arena
// reserves inaccessible address space up front, committing its prefix as pushes need it. A push that doesn't fit returns 0 and
// leaves the arena as it was: nothing is ever truncated. A thread's ArenaPool (arena_pool) keeps the arenas it releases for its next
// reservations, which take them zero-filled, their committed prefixes still writable unless commit charge is bounded, and their
// mappings perhaps larger than the capacity asked for. arena_reserve_tables lays out tables of fixed sizes that are reserved and
// released together in one arena, each in the pages an arena of its own would have. arena_reserve_warm gives an arena whose pages
// are a file's, which the next process finds as this one left them (warm arenas, #2850).
#pragma once

#include "base.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/uio.h>

// Where the driver's unit of build/compiler puts its small zero-initialized state: it defines this in front of the modules (app/main.c).
#ifndef BUSTER_START_DATA
#define BUSTER_START_DATA
#endif

// Resource-exhaustion fixtures must leave sanitizer runtimes free to allocate
// memory for diagnostics, map shadow/fake-stack memory and start their threads.
// Even standalone UBSan can need allocations to report a forced stack overflow.
// Inject compiler-owned reservation/start failures rather than limiting the OS.
#if __has_feature(address_sanitizer) || __has_feature(undefined_behavior_sanitizer) || __has_feature(thread_sanitizer) || __has_feature(memory_sanitizer)
#define BUSTER_SANITIZER_RESOURCES 1
#else
#define BUSTER_SANITIZER_RESOURCES 0
#endif

// ---------------------------------------------------------------------------------------------------------------------
// Arenas

// x86-64's base page and its transparent huge page.
#define BUSTER_ARENA_PAGE_BYTES (4ull << 10)
#define BUSTER_ARENA_HUGE_PAGE_BYTES (2ull << 20)
// The start of every arena, which stays in base pages; past it, an arena asks for huge pages. On the 9700X the first
// touch of a huge page costs 15.1 µs, since the kernel clears all 2 MB, against 0.75 µs for a base page and 4.7 µs for
// all sixteen base pages here (benchmark-lanes), so an arena that is used for a few kilobytes is far cheaper in base
// pages. Past them huge pages win: they fault faster per byte and tear down 10 times faster
// (docs/object-writer-and-linker.md, "The floors").
#define BUSTER_ARENA_SMALL_BYTES (64ull << 10)

typedef struct Arena Arena;
struct Arena
{
    // capacity bytes from base, of which length are in use: the next push starts at the first suitably aligned address
    // from base + length. Logical length and capacity are separate, and a push never takes more than capacity.
    uint8_t* base;
    uint64_t length;
    uint64_t capacity;
    // Where base is in its mapping, which starts that much earlier (see arena_reserve).
    uint64_t mapping_offset;
    // The most bytes from base that pushes have taken since the arena was reserved: no byte past it has been written.
    uint64_t peak;
    // The bytes at its start that are base pages (arena_reserve_small's `small`, with the floor).
    uint64_t small;
    // Whether its pages past `small` have been advised huge: by arena_commit, as the first commit reaches them, or from
    // its reservation, by the advice of the region it was taken from (arena_reservation_map).
    bool huge;
    // Owned mapping size and writable end, measured from base - mapping_offset. Zero mapping_bytes denotes borrowed
    // storage (including arena_measure); its owner has already made the bytes writable. Neither follows logical
    // capacity when a bounded view/test temporarily narrows it.
    uint64_t mapping_bytes;
    uint64_t committed;
    // Set when a failed commit left pages past `committed` whose protection could not be verified or restored: the
    // arena is never pooled (its writable extent is unknown); capacity is clamped below them, so no push reaches
    // them, and release unmaps the whole reservation.
    bool unaccounted;
    // Whether the arena grows its mapping in place as its pushes reach past it (#1118: arena_reserve_growing), in a slot of
    // the address space that is its own: then its mapping_bytes are all writable but its first page, and equal committed.
    bool grows;
    // For a warm arena (arena_reserve_warm), its slot's number and one; 0 for any other. Its bytes are never promised
    // zero (arena_untouched), its pages are its file's to keep (arena_discard, arena_clear), and it is never pooled.
    uint8_t warm;
    // The requested ceiling can exceed capacity after a constrained-address-space reservation.
    uint64_t requested_capacity;
    // For an owned mapping, the capacity it was laid out for, at least capacity (0 for borrowed storage, including
    // arena_measure): its pages past `small` are huge only if this is past it, and a reservation from the pool takes
    // the arena for any capacity up to it (arena_reserve_policy).
    uint64_t reserved;
    // For an arena of arena_reserve_tables, its tables' layout (arena_tables_layout), never 0; 0 for any other. The pool
    // gives an arena only to a reservation of the same layout.
    uint64_t layout;
};

// Reserves up to `capacity` bytes (less under address-space constraints), zero-filled. A fresh mapping is initially
// inaccessible; an arena from the thread's pool (arena_pool) may keep the prefix its last pushes made writable (unless
// commit charge is bounded: arena_commit_unbounded), and its mapping may be larger than its capacity (Arena.reserved).
// Pushes make their prefix writable; the kernel allocates physical pages on first touch: the first
// BUSTER_ARENA_SMALL_BYTES in base pages, and the rest in huge pages. Returns an arena without capacity, in which every
// push fails, if the address space can't be reserved.
Arena arena_reserve(uint64_t capacity);
// arena_reserve with the first `small` bytes in base pages (a multiple of BUSTER_ARENA_PAGE_BYTES, at least
// BUSTER_ARENA_SMALL_BYTES), for a table that usually stays below what a huge page is worth: the kernel clears a huge
// page whole when it is first touched, which costs as much as about 750 KB of base pages on the 9700X. The thread's
// arena_small_floor, if larger, takes the place of `small`.
Arena arena_reserve_small(uint64_t capacity, uint64_t small);
// One of the tables arena_reserve_tables lays out: its `bytes`, of which the first `small` (with the minimum and the floor
// of arena_reserve_small's) are base pages and the rest huge pages, as in an arena of its own from arena_reserve_small.
// The reservation sets `base`, or leaves it null if it fails.
typedef struct ArenaTable ArenaTable;
struct ArenaTable
{
    uint64_t bytes;
    uint64_t small;
    void* base;
};

// Reserves one arena for `count` tables of fixed sizes, at most BUSTER_ARENA_TABLES, each zero-filled, writable, starting
// on a page and in base and huge pages as an arena of its own would be (#1128). A group of tables that are reserved and
// released together, as a unit's preprocessor's are, so takes one mapping, one commit and one discard rather than one of
// each per table, every one of which takes the address space's lock or sends the other lanes a TLB flush. The arena is
// pushed full and released as one (arena_release); the thread's pool gives it again only to a reservation of the same
// tables. Its commit is charged only where commit charge is bounded (#1521: strict overcommit or a finite RLIMIT_DATA),
// as the kernel ignores the mapping's MAP_NORESERVE there. Returns an arena without capacity, and the bases null, if the
// address space can't be reserved or the commit is refused (which sets arena_commit_refused).
Arena arena_reserve_tables(ArenaTable* tables, uint32_t count);

// The arenas a thread keeps, emptied, for its next reservations (#152). Reusing a mapping avoids repeating its
// allocation, alignment and page advice, and keeping its committed prefix writable avoids repeating its commits (#1128):
// each of those calls takes the address space's lock for writing, which the other lanes' reservations, commits and
// faults wait for. Release frees the pages with MADV_DONTNEED, which takes the lock only for reading, so that reuse finds
// them zero: those of the writable prefix of the mapping alone, where that is all that can hold any (#3070,
// arena_pool_writable). Where commit charge is bounded (arena_commit_unbounded), release reprotects the prefix first,
// returning its charge, frees the whole mapping's pages, and reuse starts inaccessible. A reservation takes the arena of
// the smallest mapping that holds its capacity with the same base pages and page layout, the latest released of those; a
// full pool evicts its oldest arena.
#define BUSTER_ARENA_POOL_SLOTS 256
#define BUSTER_ARENA_DISCARD_RANGES 16

typedef struct ArenaPool ArenaPool;
struct ArenaPool
{
    uint32_t count;
    // Read at the pool's first reservation or release, and again after arena_pool_release (arena_pool_limits): the
    // RLIMIT_AS share each reservation admits (arena_reservation_limit), and whether its arenas keep their committed
    // prefixes writable.
    bool limits;
    bool keeps_commits;
    // When enabled by a units lane, small arenas with exact committed extent are zeroed in place instead of discarded.
    bool zero_small;
    // /proc/self/maps, which the pool's releases ask where their arenas' writable prefixes end (arena_pool_writable),
    // opened at the first such release (`opened`): -1 where it can't be or the kernel has no PROCMAP_QUERY, and then each
    // release frees its whole mapping's pages, as before. Closed by arena_pool_release.
    bool opened;
    int maps;
    uint64_t address_share;
    // During unit teardown the next pending slots past count belong to the pool, but are not yet zero.
    // Their ranges are flushed before any slot is taken, evicted, or the lane gives back its memory.
    bool batching;
    bool tried_pidfd;
    int pidfd;
    uint32_t pending;
    uint64_t pending_bytes;
    uint64_t resident_bytes;
    struct iovec ranges[BUSTER_ARENA_DISCARD_RANGES];
    // The releases so far, and the one that put each arena here.
    uint64_t clock;
    uint64_t released[BUSTER_ARENA_POOL_SLOTS];
    uint32_t resident[BUSTER_ARENA_POOL_SLOTS];
    Arena arenas[BUSTER_ARENA_POOL_SLOTS];
};

// Unmaps the arenas `pool` holds, and leaves it empty.
void arena_pool_release(ArenaPool* pool);
// The process's pages (#1109), set once at its start, before any arena is reserved: on a virtual machine (CPUID's
// hypervisor bit), transparent huge pages off for the whole process (PR_SET_THP_DISABLE, which MADV_HUGEPAGE doesn't
// override, and which the processes it starts inherit), so that the arenas take base pages. `setting`,
// BUSTER_HUGE_PAGES's value, decides instead when it is "0" (off) or "1" (on, as the arenas ask, even where the process
// that started this one turned them off). Elsewhere the process keeps what it was started with, but on a busy host,
// whose tasks runnable at the start are at least a quarter of its CPUs online (#672: arena_host_busy), its own arenas
// take base pages (arena_pages_busy). That leaves the process's other memory, and the processes it starts, as they were.
// It also reads the kernel's release, which says whether a reservation can be mapped base pages
// (arena_stack_base_pages), and for a command that `compiles` a source (or links other compilers' objects), whether
// its arenas take huge pages unadvised (arena_pages_unadvised).
void arena_page_policy(const char* setting, bool compiles);

// Whether the exit helper may ask the kernel for huge pages of the executable's own pages (#2873, lane_exit_probe):
// transparent huge pages are on for the whole process (not PR_SET_THP_DISABLE: a virtual machine, BUSTER_HUGE_PAGES=0,
// or the process that started this one), and the kernel says how a process mapped a range in one call (PAGEMAP_SCAN,
// Linux 6.7, which collapses a file's pages when asked too). arena_page_policy sets it once, before the process starts
// any thread; main.c's units share it.
extern bool arena_executable_huge_pages;

// An arena that holds no memory, for measuring what pushes take: its pushes take room as from an arena reserved at a
// page boundary, up to BUSTER_ARENA_MAX_CAPACITY, and its length after them is that room. Its base is past the
// addresses the kernel maps a process's memory at unasked (BUSTER_ARENA_MAX_CAPACITY), so that reading or writing what a
// push returns faults: only code that pushes and writes nothing in what it pushes may run on it. Its addresses are in no
// object, so compare or subtract them only as integers.
Arena arena_measure(void);
// Unmaps the arena, or puts it in the thread's pool (arena_pool), and leaves it without capacity.
void arena_release(Arena* arena);
// `size` bytes at the first address from base + length that is a multiple of `alignment`, a power of two. Returns 0 and
// leaves the arena as it was if they don't fit or the alignment isn't a power of two. The bytes aren't cleared: they
// are zero only where no push since the arena's reservation took them (past its peak): a fresh mapping's pages are
// zero, and so are a pooled arena's, whose pages the pool discards.
void* arena_push(Arena* arena, uint64_t size, uint64_t alignment);
// `count` elements of `element_bytes` each; 0, as from arena_push, if count * element_bytes overflows.
void* arena_push_array(Arena* arena, uint64_t count, uint64_t element_bytes, uint64_t alignment);
#define BUSTER_ARENA_PUSH_ARRAY(arena, Type, count) ((Type*)arena_push_array((arena), (count), sizeof(Type), _Alignof(Type)))
// Frees what was pushed since the arena's length was `length`. Its pages stay committed for the next pushes.
void arena_pop_to(Arena* arena, uint64_t length);

// Makes `size` writable bytes of an arena's own mapping zero again, as a push expects of bytes no push took: cleared in
// place, and past BUSTER_ARENA_CLEAR_BYTES of them their whole pages given back to the kernel (MADV_DONTNEED), which maps
// them zero where they are next touched. For memory its owner keeps from one use to the next and knows the written
// extent of (#3070: a units lane's preprocessor): clearing what one use wrote costs its bytes, where the pool's discard
// of an arena costs a walk of its mapping and a fault for every page the next use touches (arena_release).
void arena_clear(uint8_t* bytes, uint64_t size);
// Sets the arena's length to `length`, at most its peak, and leaves every byte past it zero (arena_clear of those up to
// the peak, which becomes `length`), so that the arena's next pushes find what a fresh arena's do. Only for the arena's
// owner, and only where no copy of the arena pushed past its peak, which a push through a copy doesn't move.
void arena_rewind(Arena* arena, uint64_t length);
// Whether every byte past the arena's length is still as the kernel mapped it, zero: the arena owns its mapping (not
// borrowed storage, whose owner may have written it), and no push through it has reached past its length since its pages
// were mapped, or discarded by the pool. A push through a copy of the arena doesn't move its peak, so only a caller that
// knows no copy pushed past its length may take the answer for its next pushes' bytes (#628: the C driver's arena).
bool arena_untouched(const Arena* arena);
// Gives the kernel back the pages that pushes touched past the arena's length, from the first huge page boundary past it,
// which the kernel maps again, zero, wherever a later push touches them: for an arena whose next users touch far fewer
// of its pages than its last ones (#628: the C driver's scratch, which the reader and check_program take to 77 MB of
// sqlite3.c's and the backend after them to 24 MB). Borrowed storage, and an arena whose writable extent is unknown, keep
// their pages. The peak stays where it was: past the length, the pages up to the boundary still hold what was written.
void arena_discard(Arena* arena);
// arena_discard in whole huge pages (#777): from the first huge page boundary past the length to the last one at or
// below the peak, for an arena whose next user pushes as far again, a lane of the C driver's units with another unit to
// compile. The huge page a discard frees part of is split by the kernel into base pages, which later pushes fault in
// one at a time: by one lane, synth's units took 130 thousand faults more for them on the 9700X. That huge page is
// kept, at most 2 MB: freeing it whole made each unit take a fresh one, cleared by the kernel, and synth's link by 8
// lanes took 4.3% longer than with arena_discard, where keeping it took 2.2% less.
void arena_discard_huge(Arena* arena);

// Claims a file of `directory` for the process's warm arenas, if it is not null, and has their commits filled with
// BUSTER_ARENA_WARM_FILL among `flags`. Returns whether this call began the process's warm arenas, which a call with
// neither a directory nor the fill doesn't, nor one while an earlier call's stand: the caller it returns true to ends
// them with arena_warm_end.
bool arena_warm_begin(const char* directory, uint32_t flags);
// Ends what arena_warm_begin began, once the warm arenas reserved since are released (while one isn't, it does nothing):
// the claimed file is closed, which frees it for another process, and the next arena_warm_begin begins anew.
void arena_warm_end(void);
// arena_reserve whose memory is `slot`'s part of the process's claimed file, below BUSTER_ARENA_WARM_SLOTS; or an
// ordinary arena where no file is claimed and no fill asked for, the slot holds an arena already, or the capacity is one
// the address space cuts short or the base pages hold whole.
Arena arena_reserve_warm(uint64_t capacity, uint32_t slot);
// Gives up the lock on the claimed file, whose pages the process's warm arenas no longer write: for a process to call
// once its work is done, where its address space outlives it (lane_exit_helper_start), so that the next process finds
// the file free.
void arena_warm_unlock(void);
// Keeps the executable's .bss in base pages (#652), for a compile's commands to call first: it is 220 MB of statics, the
// tests' and benchmarks' arrays among them, of which a compile writes 11 pages whatever its size (an empty file's -c as
// sqlite3.c's: the C driver's state, the parser's tables), in three 2 MB stretches. With transparent huge pages `always`,
// as on the 9700X, the first write in two of them took a huge page each: 4 MB cleared for 44 KB of statics.
void arena_static_base_pages(void);
// Reads the process's RLIMIT_AS once, for every later reservation and pool of the process (ArenaLimits, #652): for a
// compile's commands to call first, before they start any thread. A setrlimit after it, or another process's prlimit,
// changes no reservation's share.
void arena_limits_fix(void);

typedef struct ArenaFailure ArenaFailure;
struct ArenaFailure
{
    uint64_t bytes;
    int error;
    bool commit;
};

extern _Thread_local ArenaFailure arena_failure;

void arena_report_failure(FILE* stream, const char* operation, uint64_t requested);

uint64_t arena_loadavg_runnable(const char* text, uint64_t length);
