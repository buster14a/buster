// SPDX-License-Identifier: MIT
// Copyright (c) Epic Games Tools. Local modifications Copyright (c) 2026 David Gonzalez Martin.
// This file, including local changes, uses MIT. Retain LICENSES/RAD-Debugger.txt; see THIRD_PARTY_NOTICES.md.
//
// What the files of `arena` share, and what its tests look at.
#pragma once

#include "arena.h"
#include <sys/types.h>

#if __has_feature(address_sanitizer) || __has_feature(undefined_behavior_sanitizer) || __has_feature(thread_sanitizer) || __has_feature(memory_sanitizer)
bool arena_test_reservation_allowed(uint64_t bytes);
// An injected limit, the process's rather than a thread's: lanes reserve their arenas on their own threads. A test sets it before the lanes start and
// puts it back after they end.
typedef struct ArenaTestResources ArenaTestResources;
struct ArenaTestResources
{
    bool limited;
    uint64_t limit;
};
extern ArenaTestResources arena_test_resources;
#endif

// Code that runs while FS is a generated program's TLS block takes no detector's instrumentation, which reaches its
// thread's state through FS (the tests' native runs).
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer) || __has_feature(memory_sanitizer)
#define BUSTER_NO_SANITIZER_INSTRUMENTATION __attribute__((disable_sanitizer_instrumentation))
#else
#define BUSTER_NO_SANITIZER_INSTRUMENTATION
#endif

// The user address space of x86-64's 4-level paging.
#define BUSTER_ARENA_MAX_CAPACITY (1ull << 47)

#define BUSTER_ARENA_TABLES 64

// The base pages every arena the thread reserves starts with, at least (0 for BUSTER_ARENA_SMALL_BYTES alone; a
// multiple of BUSTER_ARENA_PAGE_BYTES). A thread whose arenas each hold a small and sparse part of its work, as a lane
// of the C driver's translation units does for a small unit (#152: a few kilobytes of each of about 70 arenas per
// unit, past their first 64 KB), sets it, so that such an arena's first touch past BUSTER_ARENA_SMALL_BYTES takes a
// base page rather than a huge page the kernel clears whole. Only the thread sets and reads it. main.c's units share
// it, as they share the thread context (below): an arena that one unit's code reserves is another's to use.
extern _Thread_local uint64_t arena_small_floor;

// Linux imports at most MAX_RW_COUNT bytes from an iovec on this 4 KiB-page host.
#define BUSTER_ARENA_DISCARD_BYTES ((uint64_t)INT_MAX & ~(BUSTER_ARENA_PAGE_BYTES - 1))
// Opt-in in-place zeroing cap for multi-unit lanes (ArenaPool.zero_small): avoids MADV_DONTNEED + minor page faults
// on small/medium arenas reused across consecutive units while bounding warm resident pages per lane.
#define BUSTER_ARENA_ZERO_SMALL_MAX (UINT64_C(2) << 20)
#define BUSTER_ARENA_ZERO_SMALL_BUDGET (UINT64_C(24) << 20)

// The thread's pool, or null for none: set by the code that owns the pool (a units lane), which unmaps what it holds with
// arena_pool_release once it is done. Only the thread sets and reads it, and main.c's units share it, as
// arena_small_floor.
extern _Thread_local ArenaPool* arena_pool;

// Whether arena_page_policy found the host busy (#672): then every arena the process reserves is advised base pages
// (MADV_NOHUGEPAGE over its mapping) and never huge ones, which --time-stages reports as `busy`. Set once, before the
// process starts any thread; main.c's units share it. BUSTER_TEST_HOST_BUSY ("1" or "0") decides it instead, for tests.
extern bool arena_pages_busy;
// Whether the arenas take the kernel's medium pages (#2536): on a busy host that gives them (arena_medium_offered), the
// pages of 64 KB where an idle host's arenas take huge pages, and base pages where those take base pages. The arenas are
// then advised as on an idle host, and the first page of each 2 MB of their huge pages is advised a base page as its
// commit reaches it (arena_medium_split), so that no mapping covers a whole 2 MB and the kernel's largest page there
// is the next size it has: a fault takes 16 pages where a busy host's base pages took one, each cleared as it is first
// written still, and none of 2 MB that the other cores' traffic evicts before the arena writes it. An arena of tables
// stays base pages, as on a busy host: its tables are committed whole. --time-stages reports `medium`.
// arena_page_policy sets it once, before the process starts any thread; main.c's units share it.
extern bool arena_pages_medium;
// The most 2 MB of its arenas a process keeps out of huge pages so (16 GB), and how many it has: each leaves two
// mappings where there was one, and a process may have vm.max_map_count of them (65,530 unless the host raised it),
// past which the kernel refuses a commit. Past this budget an arena's further bytes take 2 MB pages, as an idle
// host's. Counted as they are made and never given back, so a process that reuses its arenas reaches it early.
#define BUSTER_ARENA_MEDIUM_SPLITS 8192u
extern uint32_t arena_medium_splits;

// Whether a mapping made with MAP_STACK is VM_NOHUGEPAGE from the start, as Linux's are since 6.7 (#1444): then a
// reservation that its layout doesn't keep in base pages (arena_reserve_policy's base pages of 2 MB or more, a busy
// host's arenas, an arena of tables of 2 MB or more) is mapped so, rather than advised MADV_NOHUGEPAGE by a call of its
// own, which split its mapping and took the address space's lock for writing. A later MADV_HUGEPAGE replaces it where
// an arena's huge pages start, as it replaced the advice. arena_page_policy sets it from the kernel's release, once,
// before the process starts any thread; elsewhere, or on an older kernel, the reservations advise as before. main.c's
// units share it.
extern bool arena_stack_base_pages;
// Whether a compile's arenas take their huge pages unadvised (#1213): where the host gives every mapping huge pages
// (transparent huge pages `always`), the advice MADV_HUGEPAGE adds only that a fault of an advised mapping may reclaim
// and compact the host's memory before it falls back to base pages (`defrag` `madvise`, the kernel's default, or
// `defer+madvise`). An unadvised fault takes a free 2 MB block where one is at hand and otherwise a base page at once.
// With little free memory, the 9700X's eight lanes stalled in compaction 56 to 171 times a command, nearly always in
// vain, and every page it moved was a TLB shootdown to the lanes. So then the arenas give no MADV_HUGEPAGE: their
// region (arena_reservation_map), their commits (arena_commit, arena_extend) and an arena of tables (whose base pages
// are advised around its huge pages instead, carved from the region's upper half; a units lane's stays base pages) take
// huge pages as the host gives them, and an arena whose base pages are
// 2 MB or more isn't mapped MAP_STACK where it has huge pages past them (arena_reservation_flags): a mapping MAP_STACK
// made VM_NOHUGEPAGE takes huge pages only by that advice. Base pages stay advised (MADV_NOHUGEPAGE) or mapped so as
// before. Only a command that compiles a source decides so, and link-foreign (#4273: on a debug link of 777 MB the
// advised arenas' faults compacted the 9700X's memory for 18% of one lane's samples and 24% of eight lanes'); a test or
// a benchmark keeps the advice, whose flags it checks. BUSTER_TEST_HUGE_ADVICE ("1" or "0") decides it instead of the
// host's knob, for tests. arena_page_policy sets it once, before the process starts any thread; main.c's units share it.
extern bool arena_pages_unadvised;

// The most bytes arena_clear clears in place: past them, the whole pages of a longer stretch go back to the kernel.
#define BUSTER_ARENA_CLEAR_BYTES (1ull << 20)

// Warm arenas (#2850): arenas whose pages outlive the process. The kernel clears every page a process touches for the
// first time, which is the first cost of a large unit's compile (sqlite3.c's writes 250 MB so); a file of a tmpfs
// keeps its pages when the process that wrote them has gone, and the next process maps them as they are. On the 9700X,
// 256 MB touched for the first time took 11.4 ms in fresh huge pages and 0.68 ms in a file of a tmpfs mounted
// `huge=always`, which a previous process had written. A warm arena's memory is a part of such a file, mapped shared:
//   - arena_warm_begin names the directory. The process claims the first file of it, `buster-arena-N` from N = 0, that
//     no other process holds (a lock that doesn't wait: flock), up to BUSTER_ARENA_WARM_FILES of them, so that compiles
//     that run at once take a file each and one that runs alone finds the file the last one left. A file is taken only
//     if it is the user's own, closed to others, and a tmpfs's that gives it huge pages (mounted `huge=always`, which
//     its block size says): a disk's file system would write the pages back, and a file's base pages cost more to map
//     than the process's own huge pages cost to clear (BUSTER_ARENA_WARM_BASE_PAGES takes one all the same, for tests
//     on a host without such a mount). Where none can be claimed, a warm reservation is an ordinary one. The claim is
//     the command's that made it: arena_warm_end gives it up once the command's warm arenas are released, for a
//     process that runs another command after it, and a process that a claimant forked takes none of the claimant's
//     file, whose pages the two would share.
//   - arena_reserve_warm maps its `slot` of the file, BUSTER_ARENA_WARM_SLOT_BYTES of file offsets that are its own,
//     at an address congruent with its offset in the file by a huge page, which the kernel maps a file's huge pages at.
//     The caller gives each of its arenas a slot, the same in every process, so that an arena finds the pages that
//     arena's last use left.
//   - What a warm arena holds past its length is what an earlier process wrote, never promised zero: arena_untouched is
//     false of it, and what pushes into it clears for itself what it reads before it writes. The compiler's output
//     depends on none of those bytes; BUSTER_ARENA_WARM_FILL has BUSTER_ARENA_WARM_PATTERN written over each warm
//     arena's memory as it is committed, with or without a directory, for tests to find a byte that is read so.
//   - A commit allocates its pages in the file first (fallocate, which finds those a previous process left and takes
//     the others from the file system), and grows by a quarter where an ordinary arena's quadruples
//     (BUSTER_ARENA_WARM_GROWTH), since what it allocates stays in the file. A file system without room refuses the
//     allocation, where a first touch of an unallocated page would kill the process (SIGBUS): the arena's memory past
//     what the file holds of it is then the process's own, as an ordinary arena's, for the rest of its use.
//   - Release unmaps the arena, whose pages stay in the file; its discards (arena_discard) do nothing, and arena_clear
//     clears its bytes in place. The file only grows, to the most its slots' arenas have committed, which is more than
//     they wrote (sqlite3.c's command's arena and its output's commit 432 MB and write 130): the mount's size is what
//     bounds the pool, and removing the files frees it.
#define BUSTER_ARENA_WARM_SLOTS 8
#define BUSTER_ARENA_WARM_SLOT_BYTES (1ull << 40)
#define BUSTER_ARENA_WARM_FILES 64
#define BUSTER_ARENA_WARM_GROWTH 4
#define BUSTER_ARENA_WARM_PATTERN 0xa5
// arena_warm_begin's flags.
#define BUSTER_ARENA_WARM_FILL 1u
#define BUSTER_ARENA_WARM_BASE_PAGES 2u
// TMPFS_MAGIC (linux/magic.h).
#define BUSTER_ARENA_WARM_TMPFS 0x01021994
typedef struct ArenaWarmSlot ArenaWarmSlot;
struct ArenaWarmSlot
{
    // The mapping of the slot's arena, null while the slot is free, and where its start is in the file.
    uint8_t* mapping;
    uint64_t bytes;
    uint64_t place;
    // How far from the mapping's start its pages are allocated in the file, and how far its commits were filled
    // (BUSTER_ARENA_WARM_FILL): the slot's, not the arena's, so that a commit through a copy of the arena counts.
    uint64_t allocated;
    uint64_t filled;
    // Whether its memory past `allocated` is the process's own: without a file, or once the file's file system refused
    // an allocation.
    bool own;
};
typedef struct ArenaWarm ArenaWarm;
struct ArenaWarm
{
    // 0 before arena_warm_begin, 1 while it runs, then 2 where warm reservations are served (a file is claimed, or
    // the fill asked for) or 3 where they are ordinary ones.
    uint32_t state;
    // The slots that hold an arena, a bit each.
    uint32_t taken;
    // The claimed file, or -1, and the process that claimed it: one it forked has the descriptor and not the claim.
    int file;
    pid_t pid;
    bool fill;
    ArenaWarmSlot slots[BUSTER_ARENA_WARM_SLOTS];
};
// The process's warm arenas. main.c's units share it, as an arena that one unit's code reserves is another's to commit
// and release.
extern ArenaWarm arena_warm;

uint64_t arena_mapping_bytes(uint64_t capacity);

// A failed large mapping switches this thread to bounded reservations (also used by tools with a restricted virtual
// address layout). A finite RLIMIT_AS is divided among arenas before reserving: greedily halving a failed 64 GiB map
// would let the first arena consume almost the entire process limit. This is a per-arena admission ceiling, not a
// promise that an arbitrary number of arenas/threads fits. Consumers must use the returned capacity.
#define BUSTER_ARENA_COMPACT_BYTES (64ull << 20)
#define BUSTER_ARENA_LIMIT_SHARE 128

// arena_commit_refused: a commit of this thread's was refused (#1521: strict overcommit, a finite RLIMIT_DATA, or a
// single commit larger than heuristic overcommit admits). From then on the tables that are committed whole as they are
// reserved, whose sizes arena_capacity_shift decides (the preprocessor's and its file caches'), take the compact shape,
// so that they charge less. The thread's other reservations keep their capacities: an arena commits only what its pushes
// reach, so capping its reservation at BUSTER_ARENA_COMPACT_BYTES, as arena_compact does for a constrained address
// space, would charge nothing less and only refuse a large unit's pushes as capacity errors.
extern _Thread_local bool arena_compact;
extern _Thread_local bool arena_commit_refused;

// The RLIMIT_AS share each reservation admits (arena_address_share), read once for the rest of the process by
// arena_limits_fix (#652). A compile's commands call it first: they don't change their limits, and their reservations
// without a pool (about 30 for an empty file's -fsyntax-only) each made a getrlimit call before. Without it, as in the
// tests that lower RLIMIT_AS in-process or in a forked child, every reservation reads the limit, and each pool reads it
// once (arena_pool_limits). Written before the process starts any thread; main.c's units share it.
typedef struct ArenaLimits ArenaLimits;
struct ArenaLimits
{
    bool fixed;
    uint64_t address_share;
    // Whether the kernel charges no commit against a limit (arena_commit_unbounded), read with the share (#2873): then
    // an arena commits more at a time (arena_commit), and a pool reads neither again.
    bool commit_unbounded;
};
extern ArenaLimits arena_limits;

// Growing reservations (#1118). Under a finite RLIMIT_AS, an arena that asks for more than its share (arena_reservation_limit)
// would hold only that share, a 128th of the limit, which a large part of a modest unit outgrows (a 130-line program of 45
// libc headers needed 5 GB: its parser's columns outgrew 8 MB, its type table 16 MB and its reader's input 32 MB), while
// most of the 30 or so such arenas a compile reserves use a few kilobytes. Such an arena instead takes a slot of the address
// space of its own, BUSTER_ARENA_SLOT_BYTES from BUSTER_ARENA_SLOT_REGION, and maps there only what its pushes commit:
// its first page, inaccessible, at its reservation, and then each commit's pages, writable, in place past its mapping
// (MAP_FIXED_NOREPLACE), so that its base never moves and the limit is shared by what the arenas use, not by how many there
// are. The region is past the kernel's placement of a non-PIE executable and its heap, below a PIE executable's
// (0x555555554000, 85 TB), and far below the mappings the kernel places unasked (below the stack, at 127 TB), which take
// the highest addresses free: none reaches it while a finite limit holds. It is also past ASan's shadow (to 16 TB), but a
// sanitizer's runtime lays the address space out itself, and those builds inject their resource failures instead
// (BUSTER_SANITIZER_RESOURCES), so they reserve as before. A slot something else already holds (EEXIST) is left claimed
// and the next one tried; a kernel that took the address only as a hint (before Linux 4.17), or a runtime that refuses
// it, marks the region unusable for the rest of the process, whose reservations then take their shares, as before.
#define BUSTER_ARENA_GROWTH (!BUSTER_SANITIZER_RESOURCES)
#define BUSTER_ARENA_SLOT_REGION (0x110000000000ull)
#define BUSTER_ARENA_SLOT_BYTES (16ull << 30)
#define BUSTER_ARENA_SLOT_COUNT 4096
// The capacity a growing arena may have: its slot but the room its base may sit past the slot's start (a huge page).
#define BUSTER_ARENA_GROWTH_CAPACITY (BUSTER_ARENA_SLOT_BYTES - BUSTER_ARENA_HUGE_PAGE_BYTES)
// How many slots a reservation tries that something else holds, before it takes its share instead.
#define BUSTER_ARENA_SLOT_TRIES 8

// The slots of growing arenas: each one's bytes mapped from the start of its arena's mapping (base - mapping_offset), 0 for
// a free slot and 1 for one claimed with nothing of an arena's mapped yet (or held by something else's mapping). The slot,
// not the arena, records how far its mapping reaches, since a copy of the arena may have grown it (arena_grow).
// Reservations on every thread claim and free them, so they are read and written atomically; main.c's units share them.
typedef struct ArenaSlots ArenaSlots;
struct ArenaSlots
{
    uint64_t bytes[BUSTER_ARENA_SLOT_COUNT];
    // Where the next claim starts looking.
    uint32_t cursor;
    // Set once a slot's mapping was refused for a reason other than memory, or placed elsewhere.
    bool refused;
};
extern ArenaSlots arena_slots;

// Reservations taken together (#2873). A compile reserves about 33 arenas, each by an mmap of its own: on the 9700X a
// third of a small unit's 98 system calls for its arenas. Where the address space is unlimited (arena_limits, fixed by
// the command), a reservation instead takes its mapping from one stretch of the address space mapped once,
// inaccessible: 2 * BUSTER_ARENA_REGION_BYTES, whose upper half gives the mappings that take huge pages past their base
// pages (advised MADV_HUGEPAGE whole, once, for every arena's: arena_reservation_map; not where a compile takes huge
// pages unadvised, arena_pages_unadvised) and whose lower half those mapped
// base pages throughout (MAP_STACK: arena_reservation_flags) and the tables' (arena_reserve_tables). The halves are
// carved from the middle, upwards and downwards, so that what a process reserves is one span around it, as its own
// mappings, which the kernel places one below the other, were: four regions of their own flags, each carved from its
// start, put a small unit's arenas under seven of the kernel's third-level tables where they had been under three, and
// every exit and unmap, which scan those, took about 24,000 cycles more. Both halves are MAP_NORESERVE, which changes
// nothing where commit is charged (strict overcommit ignores it, and RLIMIT_DATA counts writable pages whatever their
// flags), and elsewhere only spares a commit the kernel's refusal of one larger than its memory, as #1521 spared the
// tables'. What a reservation gets is what its own mmap would have given it: inaccessible bytes, which its commits
// make writable and its release unmaps (a hole, which the kernel may give to any later mapping) or its pool keeps. A
// stretch the kernel refuses, or a half that is full, leaves each reservation to map its own, as do a finite RLIMIT_AS
// (whose reservations take shares or grow in slots, #1118), a thread switched to compact reservations, a sanitizer's
// build, which lays the address space out itself, and a pool that makes its arenas inaccessible again as it takes them
// (bounded commit charge: an inaccessible part that was once written would join its neighbours, and a core dump walk
// all of them).
#define BUSTER_ARENA_REGIONS (!BUSTER_SANITIZER_RESOURCES)
#define BUSTER_ARENA_REGION_BYTES (8ull << 40)
// The stretch: its middle, 0 before the first reservation and BUSTER_ARENA_REGION_REFUSED once the kernel refused it,
// and the bytes carved from each half, upwards (0) and downwards (1). Reservations on every thread carve, so all are
// read and written atomically; main.c's units share them.
typedef struct ArenaRegions ArenaRegions;
struct ArenaRegions
{
    uintptr_t middle;
    uint64_t carved[2];
    // The releases that left their arena mapped (arena_release_keeps).
    uint32_t kept;
};
#define BUSTER_ARENA_REGION_REFUSED ((uintptr_t)1)
// A release without a pool unmaps its arena: a call that splits the stretch's mapping twice and frees the arena's pages
// apart from the exit's, about 15,000 kernel cycles more than leaving them to the exit on the 9700X. A small unit
// makes six. So the first BUSTER_ARENA_KEPT_COUNT releases of a process whose arena was taken from the stretch and
// pushed no more than BUSTER_ARENA_KEPT_BYTES leave it mapped: the address space is not taken again either way, and
// the pages, 32 MiB of them at the very most, are the exit's to free, with everything else. A larger arena's release
// gives its pages back at once, as before, and so does every release after those: a process that reserves and
// releases without end keeps no more. Where commit is charged (strict overcommit, a finite RLIMIT_DATA) every release
// unmaps, as before, and returns its charge.
#define BUSTER_ARENA_KEPT_BYTES (1ull << 20)
#define BUSTER_ARENA_KEPT_COUNT 32
extern ArenaRegions arena_regions;

uint64_t arena_address_share(void);

bool arena_commit_unbounded(void);

void arena_pool_limits(ArenaPool* pool);

uint64_t arena_reservation_limit(void);

void arena_limit_text(char* text, uint64_t size);

void arena_pool_finish_discards(ArenaPool* pool, uint64_t advised);

int arena_pool_open_pidfd(void);

void arena_pool_flush(ArenaPool* pool);

uint32_t arena_pool_choose(ArenaPool* pool, uint64_t capacity, uint64_t small, uint64_t layout);

// PROCMAP_QUERY (Linux 6.11), which the C library's headers may not name: the ioctl of /proc/PID/maps that answers the
// mapping (VMA) that covers an address, or the next one, of those with the flags asked, from the kernel's tree of
// mappings rather than their page tables, and its argument (struct procmap_query).
#define BUSTER_PROCMAP_QUERY UINT64_C(0xc0686611)
#define BUSTER_PROCMAP_QUERY_WRITABLE UINT64_C(0x02)
#define BUSTER_PROCMAP_QUERY_COVERING_OR_NEXT UINT64_C(0x10)
typedef struct ProcmapQuery ProcmapQuery;
struct ProcmapQuery
{
    uint64_t size;
    uint64_t query_flags;
    uint64_t query_address;
    uint64_t start;
    uint64_t end;
    uint64_t flags;
    uint64_t page_size;
    uint64_t offset;
    uint64_t inode;
    uint32_t device_major;
    uint32_t device_minor;
    uint32_t name_size;
    uint32_t build_id_size;
    uint64_t name_address;
    uint64_t build_id_address;
};
_Static_assert(sizeof(ProcmapQuery) == 104, "PROCMAP_QUERY's argument is the kernel's");

uint64_t arena_pool_writable(ArenaPool* pool, uint8_t* mapping, uint64_t bytes, uint64_t committed);

Arena arena_pool_take(ArenaPool* pool, uint32_t slot, uint64_t capacity, uint64_t requested);

int arena_reservation_flags(uint64_t capacity, uint64_t small, uint64_t mapping_bytes);

uint8_t* arena_reservation_map(uint64_t bytes, int flags, ArenaPool* pool, bool* huge);

uint32_t arena_slot_claim(void);

uint32_t arena_slot_of(const uint8_t* mapping);

Arena arena_reserve_growing(uint64_t capacity, uint64_t requested, uint64_t small);

void arena_medium_split(uint8_t* mapping, uint64_t from, uint64_t to);

bool arena_extend(Arena* arena, uint8_t* mapping, uint64_t from, uint64_t to);

bool arena_grow(Arena* arena, uint64_t end);

Arena arena_reserve_policy(uint64_t capacity, uint64_t small, bool bounded);

uint64_t arena_tables_layout(const ArenaTable* tables, uint32_t count, uint64_t* starts, uint64_t* smalls, uint64_t* ends, uint64_t* phase, bool* huge,
                                    uint64_t* layout);

uint64_t arena_tables_mapping_bytes(uint64_t bytes, bool huge);

uint32_t arena_capacity_shift(uint64_t largest);

// A busy host is one whose tasks runnable now, this process's among them (/proc/loadavg's fourth field's first number),
// are at least 1/BUSTER_ARENA_BUSY_SHARE of its CPUs online, and two or more.
#define BUSTER_ARENA_BUSY_SHARE 4

bool arena_host_busy(void);

// The medium page a busy host's arenas take, in kB: the size whose knob arena_medium_offered reads. On the 9700X, eight
// compiles of sqlite3.c at once spend 229 M kernel cycles each with base pages, 192 M with pages of 64 KB and 196 M with
// 128 KB, but 246 M and 240 M with 16 and 32 KB, which fault less and cost more (#2536's record,
// all-core-tiles-2536-2026-11-23).
#define BUSTER_ARENA_MEDIUM_PAGE_KB 64

bool arena_knob_selects(const char* text, uint64_t length, const char* word);

bool arena_medium_offered(void);

bool arena_unadvised_offered(void);

void arena_pages_choose(bool busy, bool offered);

bool arena_kernel_maps_stack_base_pages(const char* release);

bool arena_release_keeps(const Arena* arena, const uint8_t* mapping);

uint64_t arena_reprotect(uint8_t* mapping, uint64_t committed, uint64_t target);

void arena_unaccounted(Arena* arena, uint64_t at);

bool arena_warm_holds(const uint8_t* bytes);

bool arena_warm_commit(Arena* arena, uint64_t end);

// The most of an arena's base pages that its first commit makes writable at once where commit charge is unbounded, and
// the factor its later commits grow by there (arena_commit).
#define BUSTER_ARENA_COMMIT_BYTES (16ull << 20)
#define BUSTER_ARENA_COMMIT_GROWTH 4

bool arena_commit(Arena* arena, uint64_t end);

void arena_discard_to(Arena* arena, uint64_t from, bool whole);
