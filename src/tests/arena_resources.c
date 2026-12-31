// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #802: kernel-visible reservation/commit contracts, then `link-foreign`'s admission under them (#5164, since #5156
// deleted the C driver that this checked before; clang assembles its inputs since #5383 deleted `assemble`). Run on a
// baseline, unsanitized host; resource limits belong to isolated children, never to a sanitizer runtime or to the
// calling CI shell.
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <buster/base.h>
#include <buster/arena_internal.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <linux/filter.h>
#include <linux/seccomp.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

static bool memory_writable(const void* address)
{
    FILE* stream = fopen("/proc/self/maps", "r");
    bool result = false;
    char line[512];
    unsigned long first;
    unsigned long last;
    char permissions[5];
    while (stream != 0 && fgets(line, sizeof(line), stream) != 0)
    {
        if (sscanf(line, "%lx-%lx %4s", &first, &last, permissions) == 3 && (uintptr_t)address >= first && (uintptr_t)address < last)
        {
            result = permissions[1] == 'w';
        }
    }
    if (stream != 0)
    {
        fclose(stream);
    }
    return result;
}

static bool memory_wait(pid_t child, int expected)
{
    int status = 0;
    pid_t waited = -1;
    do
    {
        waited = child > 0 ? waitpid(child, &status, 0) : -1;
    } while (waited < 0 && errno == EINTR);
    return waited == child && child > 0 && WIFEXITED(status) && WEXITSTATUS(status) == expected;
}

static bool memory_limit(rlim_t bytes)
{
    struct rlimit previous;
    bool result = getrlimit(RLIMIT_AS, &previous) == 0;
    if (result)
    {
        previous.rlim_cur = bytes < previous.rlim_max ? bytes : previous.rlim_max;
        result = setrlimit(RLIMIT_AS, &previous) == 0;
    }
    return result;
}

static bool memory_arenas(void)
{
    bool valid = true;
    Arena arena = arena_reserve(UINT64_C(64) << 30);
    valid = arena.base != 0 && !memory_writable(arena.base);
    uint8_t* first = arena_push(&arena, 32, 16);
    valid = valid && first != 0 && memory_writable(first) && !memory_writable(arena.base + arena.capacity - 1);
    if (first != 0)
    {
        memset(first, 0xa5, 32);
        const uint64_t bytes = (UINT64_C(3) << 20) + 17;
        uint8_t* more = arena_push(&arena, bytes, 64);
        valid = valid && more != 0 && first[0] == 0xa5 && first[31] == 0xa5;
        if (more != 0)
        {
            valid = valid && more[0] == 0 && more[bytes - 1] == 0;
            more[bytes - 1] = 0x5a;
        }
    }
    const Arena saved = arena;
    valid = valid && arena_push(&arena, UINT64_MAX, 1) == 0 && memcmp(&arena, &saved, sizeof(arena)) == 0;
    // Deny only mprotect in a child: deterministic real syscall failure, without starving the test runtime itself.
    const pid_t child = fork();
    if (child == 0)
    {
        const struct sock_filter instructions[] = {
            BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, nr)),
            BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, __NR_mprotect, 0, 1),
            BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | ENOMEM),
            BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW),
        };
        const struct sock_fprog filter = { .len = sizeof(instructions) / sizeof(instructions[0]), .filter = (struct sock_filter*)instructions };
        bool failed = prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) == 0 && prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &filter) == 0;
        failed = failed && arena_push(&arena, UINT64_C(16) << 20, 1) == 0 && arena.base == saved.base && arena.length == saved.length &&
                 arena.peak == saved.peak && arena.committed == saved.committed && arena.mapping_offset == saved.mapping_offset &&
                 arena.mapping_bytes == saved.mapping_bytes;
        // Nothing the attempt may have made writable can be verified under the refusal: the arena is unaccounted and
        // mustn't be pooled.
        failed = failed && arena.unaccounted && arena_failure.commit && arena_failure.bytes != 0 && first[0] == 0xa5;
        ArenaPool pool = { 0 };
        arena_pool = &pool;
        arena_release(&arena);
        failed = failed && pool.count == 0;
        _exit(failed ? 0 : 1);
    }
    valid = memory_wait(child, 0) && valid;
    arena_release(&arena);

    uint8_t storage[128] = { 0 };
    Arena borrowed = { .base = storage, .capacity = sizeof(storage) };
    uint8_t* bytes = arena_push(&borrowed, sizeof(storage), 1);
    valid = valid && bytes == storage;
    if (bytes != 0)
    {
        memset(bytes, 0x31, sizeof(storage));
    }
    arena_release(&borrowed);
    valid = valid && storage[0] == 0x31 && storage[127] == 0x31;
    Arena measure = arena_measure();
    valid = valid && arena_push(&measure, UINT64_C(1) << 32, 64) != 0 && measure.length == (UINT64_C(1) << 32);
    arena_release(&measure);

    return valid;
}

// The thread's pool (#152, #1128): what it hands out again is zero-filled, its committed prefix still writable if it
// `keeps` commits (unless commit charge is bounded), and a reservation takes the smallest pooled mapping with room and
// the same page layout, with its own capacity.
static bool memory_pool(bool keeps)
{
    ArenaPool pool = { 0 };
    arena_pool = &pool;
    Arena arena = arena_reserve(4 << 20);
    uint8_t* bytes = arena_push(&arena, 4096, 1);
    bool valid = bytes != 0;
    if (bytes != 0)
    {
        memset(bytes, 0xff, 4096);
    }
    const uint8_t* address = arena.base;
    arena_release(&arena);
    valid = valid && pool.count == 1 && pool.limits && pool.keeps_commits == keeps && memory_writable(address) == keeps;
    // Within 64 KB, an arena has no huge pages: the 4 MB mapping, laid out for them, isn't one to take.
    Arena tiny = arena_reserve(32 << 10);
    valid = valid && tiny.base != 0 && tiny.base != address && pool.count == 1;
    arena = arena_reserve(1 << 20);
    valid = valid && arena.base == address && arena.capacity == (1 << 20) && arena.length == 0 && arena.peak == 0 && pool.count == 0 &&
            memory_writable(address) == keeps;
    bytes = arena_push(&arena, 4096, 1);
    valid = valid && bytes != 0 && arena_push(&arena, 1 << 20, 1) == 0;
    for (uint32_t i = 0; valid && i < 4096; i += 1)
    {
        valid = bytes[i] == 0;
    }
    arena_release(&tiny);
    arena_release(&arena);
    arena = arena_reserve(4 << 20);
    valid = valid && arena.base == address && arena.capacity == (4 << 20) && pool.count == 1;
    bytes = arena_push(&arena, 3 << 20, 1);
    valid = valid && bytes != 0 && bytes[0] == 0 && bytes[(3 << 20) - 1] == 0;
    arena_release(&arena);
    arena_pool = 0;
    arena_pool_release(&pool);
    return valid && pool.count == 0 && !pool.limits;
}

// The pool's choice among several arenas (#1128): the smallest mapping with room, though released earlier than a
// larger one; of equal mappings, the latest released; and only one with the reservation's base pages.
static bool memory_pool_fit(void)
{
    ArenaPool pool = { 0 };
    arena_pool = &pool;
    Arena one = arena_reserve(1 << 20);
    Arena four = arena_reserve(4 << 20);
    Arena twin = arena_reserve(1 << 20);
    const uint8_t* addresses[3] = { one.base, four.base, twin.base };
    bool valid = one.base != 0 && four.base != 0 && twin.base != 0;
    arena_release(&one);
    arena_release(&four);
    // With both in the pool, 512 KB takes the 1 MB mapping, though the 4 MB one was released after it.
    Arena half = arena_reserve(512 << 10);
    valid = valid && half.base == addresses[0] && half.capacity == (512 << 10) && pool.count == 1;
    // With both in the pool again, 2 MB, which the 1 MB mapping hasn't room for, takes the 4 MB one.
    arena_release(&half);
    Arena two = arena_reserve(2 << 20);
    valid = valid && two.base == addresses[1] && two.capacity == (2 << 20) && pool.count == 1;
    arena_release(&twin);
    Arena later = arena_reserve(1 << 20);
    Arena earlier = arena_reserve(1 << 20);
    valid = valid && later.base == addresses[2] && earlier.base == addresses[0] && pool.count == 0;
    // A units lane's small unit starts its arenas with 16 MB of base pages (arena_small_floor): such a mapping isn't
    // one for a reservation that starts with 64 KB, though it has room and huge pages past its head, but is for another
    // with 16 MB.
    Arena floored = arena_reserve_small(32 << 20, 16 << 20);
    const uint8_t* head = floored.base;
    arena_release(&floored);
    Arena plain = arena_reserve(1 << 20);
    valid = valid && head != 0 && plain.base != 0 && plain.base != head && pool.count == 1;
    Arena again = arena_reserve_small(20 << 20, 16 << 20);
    valid = valid && again.base == head && again.capacity == (20 << 20) && pool.count == 0;
    Arena* held[] = { &two, &later, &earlier, &plain, &again };
    for (uint32_t i = 0; i < sizeof(held) / sizeof(held[0]); i += 1)
    {
        arena_release(held[i]);
    }
    arena_pool = 0;
    arena_pool_release(&pool);
    return valid;
}

// Whether pooled arenas keep their commits, read apart from arena_commit_unbounded, which the pool's test expects
// against: RLIMIT_DATA infinite, and an overcommit policy other than strict (2).
static bool memory_commit_unbounded(void)
{
    struct rlimit data;
    int mode = 2;
    FILE* stream = fopen("/proc/sys/vm/overcommit_memory", "r");
    const bool parsed = stream != 0 && fscanf(stream, "%d", &mode) == 1;
    if (stream != 0)
    {
        fclose(stream);
    }
    return parsed && mode != 2 && getrlimit(RLIMIT_DATA, &data) == 0 && data.rlim_cur == RLIM_INFINITY;
}

// The pool where RLIMIT_DATA bounds commit charge, in a child: a pooled arena's prefix is inaccessible again.
static bool memory_pool_bounded(void)
{
    const pid_t child = fork();
    if (child == 0)
    {
        struct rlimit data;
        bool valid = getrlimit(RLIMIT_DATA, &data) == 0;
        data.rlim_cur = data.rlim_max < (UINT64_C(1) << 40) ? data.rlim_max : (UINT64_C(1) << 40);
        valid = valid && setrlimit(RLIMIT_DATA, &data) == 0 && !arena_commit_unbounded() && memory_pool(false);
        _exit(valid ? 0 : 1);
    }
    return memory_wait(child, 0);
}

// The process's data charge (VmData), which RLIMIT_DATA bounds: private anonymous mappings' writable pages.
static uint64_t memory_data(void)
{
    FILE* stream = fopen("/proc/self/status", "r");
    char line[256];
    uint64_t result = 0;
    while (stream != 0 && fgets(line, sizeof(line), stream) != 0)
    {
        unsigned long long kilobytes = 0;
        if (sscanf(line, "VmData: %llu kB", &kilobytes) == 1)
        {
            result = kilobytes << 10;
            break;
        }
    }
    if (stream != 0)
    {
        fclose(stream);
    }
    return result;
}

static bool memory_data_limit(uint64_t room)
{
    const uint64_t data = memory_data();
    struct rlimit previous;
    bool result = data != 0 && getrlimit(RLIMIT_DATA, &previous) == 0;
    if (result)
    {
        const rlim_t limit = (rlim_t)(data + room);
        previous.rlim_cur = limit < previous.rlim_max ? limit : previous.rlim_max;
        result = setrlimit(RLIMIT_DATA, &previous) == 0;
    }
    return result;
}

// A commit refused across a VMA boundary can leave the leading VMA writable and charged: a real partial failure,
// which the seccomp child's refusal before any change can't cover. A NOHUGEPAGE advise splits the reserved tail so
// that a later commit spans two VMAs; RLIMIT_DATA admits the head's growth but not the tail's, and what the attempt
// made writable must be undone — in the arena's tail and in what the pool hands out again.
static bool memory_partial_commit(void)
{
    const pid_t child = fork();
    if (child == 0)
    {
        ArenaPool pool = { 0 };
        bool valid = true;
        Arena arena = arena_reserve(UINT64_C(8) << 20);
        uint8_t* first = arena_push(&arena, 4096, 1);
        valid = valid && arena.base != 0 && first != 0;
        if (first != 0)
        {
            memset(first, 0xa5, 4096);
        }
        // A VMA boundary inside the next commit's span, at 4 MiB of the reservation; the first push's geometric
        // commit already reaches the end of the base pages, past which the reservation has no advice of its own until a
        // commit gets there.
        uint8_t* const tail = arena.base + (UINT64_C(64) << 10);
        const uint64_t boundary = (UINT64_C(4) << 20) - arena.mapping_offset;
        valid = valid && madvise(arena.base + boundary, UINT64_C(64) << 10, MADV_NOHUGEPAGE) == 0;
        valid = valid && memory_data_limit((UINT64_C(2) << 20) + (UINT64_C(768) << 10));
        // The same limit leaves a two-VMA mprotect half applied; prove that partial-failure mode is real here before
        // the arena's commit runs into it, then restore the probe.
        valid = valid && mprotect(tail, UINT64_C(6) << 20, PROT_READ | PROT_WRITE) != 0 && memory_writable(tail);
        valid = valid && mprotect(tail, UINT64_C(6) << 20, PROT_NONE) == 0;
        const uint64_t committed = arena.committed;
        const uint8_t* base = arena.base;
        valid = valid && arena_push(&arena, UINT64_C(3) << 20, 1) == 0 && arena.committed == committed && first[0] == 0xa5 &&
                !memory_writable(base + (UINT64_C(64) << 10)) && !memory_writable(base + boundary);
        arena_pool = &pool;
        arena_release(&arena);
        valid = valid && pool.count == 1;
        arena = arena_reserve(UINT64_C(8) << 20);
        valid = valid && arena.base == base && arena.length == 0 && !memory_writable(arena.base + (UINT64_C(64) << 10));
        uint8_t* again = arena_push(&arena, 4096, 1);
        valid = valid && again != 0 && memory_writable(again);
        if (again != 0)
        {
            again[0] = 0x5a;
        }
        arena_pool = 0;
        arena_release(&arena);
        arena_pool_release(&pool);
        _exit(valid ? 0 : 1);
    }
    return memory_wait(child, 0);
}

// 32 simultaneous 64 GiB requests under a 2 GiB RLIMIT_AS (#1118): each grows in a slot of its own (arena_reserve_growing),
// past its share of the limit (16 MiB) as far as its pushes reach, its base fixed; together they take 1 GiB, 32 MiB each,
// which the shares refused. A push past what the limit leaves fails as a reservation refused (ENOMEM), leaving the arena
// and every byte written before as they were, and the arena then grows again once another's release gives room back.
static bool memory_many_arenas(void)
{
    const pid_t child = fork();
    if (child == 0)
    {
        bool valid = memory_limit(UINT64_C(2) << 30);
        Arena arenas[32] = { 0 };
        uint8_t* bases[32] = { 0 };
        const uint64_t share = UINT64_C(16) << 20;
        const uint64_t each = UINT64_C(32) << 20;
        for (uint32_t i = 0; valid && i < 32; i += 1)
        {
            arenas[i] = arena_reserve(UINT64_C(64) << 30);
            bases[i] = arenas[i].base;
            uint8_t* byte = arena_push(arenas + i, 1, 1);
            valid = byte != 0 && arenas[i].grows && arenas[i].capacity > share && arenas[i].capacity <= BUSTER_ARENA_GROWTH_CAPACITY;
            if (byte != 0)
            {
                *byte = (uint8_t)i;
            }
        }
        for (uint32_t i = 0; valid && i < 32; i += 1)
        {
            uint8_t* bytes = arena_push(arenas + i, each, 64);
            valid = bytes != 0 && arenas[i].base == bases[i];
            if (bytes != 0)
            {
                bytes[0] = (uint8_t)~i;
                bytes[each - 1] = (uint8_t)i;
            }
        }
        // Past the limit: 2 GiB more than any process can have.
        const Arena before = arenas[0];
        arena_failure = (ArenaFailure){ 0 };
        const uint8_t* refused = valid ? arena_push(arenas, UINT64_C(2) << 30, 64) : (uint8_t*)1;
        valid = valid && refused == 0 && arenas[0].length == before.length && arenas[0].peak == before.peak && arena_failure.error == ENOMEM && !arena_failure.commit;
        for (uint32_t i = 0; i < 32; i += 1)
        {
            valid = valid && arenas[i].base[0] == i && arenas[i].base[64] == (uint8_t)~i && arenas[i].base[64 + each - 1] == i;
        }
        // Room given back by a release is the next growth's.
        arena_release(arenas + 31);
        uint8_t* again = valid ? arena_push(arenas, each, 64) : 0;
        valid = valid && again != 0 && arenas[0].base == bases[0];
        if (again != 0)
        {
            again[each - 1] = 0x5a;
        }
        for (uint32_t i = 0; i < 32; i += 1)
        {
            arena_release(arenas + i);
        }
        _exit(valid ? 0 : 1);
    }
    return memory_wait(child, 0);
}

// Valgrind's address manager can report EINVAL, not ENOMEM, for a valid oversized mapping. Reproduce that
// layout refusal without depending on Valgrind's current layout, keeping the compact retry and later pushes real.
static bool memory_layout_refusal(void)
{
    const pid_t child = fork();
    if (child == 0)
    {
        const struct sock_filter instructions[] = {
            BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, nr)),
            BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, __NR_mmap, 0, 5),
            BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, args[2])),
            BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, PROT_NONE, 0, 3),
            BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, args[1]) + 4),
            BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, 0, 1, 0),
            BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | EINVAL),
            BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW),
        };
        const struct sock_fprog filter = { .len = sizeof(instructions) / sizeof(instructions[0]), .filter = (struct sock_filter*)instructions };
        bool valid = prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) == 0 && prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &filter) == 0;
        arena_pool = 0;
        arena_compact = false;
        Arena arena = arena_reserve(UINT64_C(64) << 30);
        uint8_t* bytes = arena_push(&arena, 32, 16);
        valid = valid && arena_compact && arena.capacity == BUSTER_ARENA_COMPACT_BYTES && bytes != 0;
        if (bytes != 0)
        {
            bytes[0] = 0x51;
            bytes[31] = 0xa3;
            valid = valid && bytes[0] == 0x51 && bytes[31] == 0xa3;
        }
        arena_release(&arena);
        _exit(valid ? 0 : 1);
    }
    return memory_wait(child, 0);
}

// Let exec's loader map its ELF segments and make RELRO read-only. Refuse only the commands' inaccessible
// reservations (1, ENOMEM) or read/write commits (2, ENOMEM), avoiding a guessed RLIMIT_AS floor that a smaller
// executable can pass. Operation 3 refuses, as Valgrind may, inaccessible reservations of 8 to 64 GiB with EINVAL:
// of the commands', link-foreign's 16 GiB arena of names, whose refusal the compact shape must take in. Operation 4
// terminates a child that tries the optional vector-discard syscalls: filtered commands must use ordinary madvise from
// their first batch.
static bool memory_refuse(uint32_t operation)
{
    const struct sock_filter layout[] = {
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, nr)),
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, __NR_mmap, 0, 6),
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, args[2])),
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, PROT_NONE, 0, 4),
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, args[1]) + 4),
        BPF_JUMP(BPF_JMP | BPF_JGE | BPF_K, 2, 0, 2),
        BPF_JUMP(BPF_JMP | BPF_JGE | BPF_K, 16, 1, 0),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | EINVAL),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW),
    };
    const struct sock_filter instructions[] = {
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, nr)),
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, operation == 1 ? __NR_mmap : __NR_mprotect, 0, 3),
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, args[2])),
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, operation == 1 ? PROT_NONE : PROT_READ | PROT_WRITE, 0, 1),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | ENOMEM),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW),
    };
    const struct sock_filter discards[] = {
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, nr)),
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, __NR_pidfd_open, 1, 0),
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, __NR_process_madvise, 0, 1),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_KILL_PROCESS),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW),
    };
    struct sock_fprog filter = {
        .len = sizeof(instructions) / sizeof(instructions[0]),
        .filter = (struct sock_filter*)instructions,
    };
    if (operation == 3)
    {
        filter = (struct sock_fprog){
            .len = sizeof(layout) / sizeof(layout[0]),
            .filter = (struct sock_filter*)layout,
        };
    }
    if (operation == 4)
    {
        filter = (struct sock_fprog){
            .len = sizeof(discards) / sizeof(discards[0]),
            .filter = (struct sock_filter*)discards,
        };
    }
    return prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) == 0 && prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &filter) == 0;
}

// Sets RLIMIT_DATA, which bounds the commit charge of the process's private writable mappings, to `bytes`.
static bool memory_data_bound(rlim_t bytes)
{
    struct rlimit previous;
    bool result = getrlimit(RLIMIT_DATA, &previous) == 0;
    if (result)
    {
        previous.rlim_cur = bytes < previous.rlim_max ? bytes : previous.rlim_max;
        result = setrlimit(RLIMIT_DATA, &previous) == 0;
    }
    return result;
}

// Runs a command under `limit` (RLIMIT_AS), `data` (RLIMIT_DATA) and refusal `refused` (memory_refuse; 0 for none),
// which must succeed unless it refuses every reservation or commit (1 and 2), in which case it must fail with a fatal
// byte-count diagnostic.
static int memory_run(char* const* arguments, const char* log, rlim_t limit, rlim_t data, uint32_t refused)
{
    const pid_t child = fork();
    if (child == 0)
    {
        const int output = open(log, O_WRONLY | O_CREAT | O_TRUNC, 0600);
        bool ready = output >= 0 && dup2(output, STDOUT_FILENO) >= 0 && dup2(output, STDERR_FILENO) >= 0;
        if (output >= 0)
        {
            close(output);
        }
        ready = ready && (limit == RLIM_INFINITY || memory_limit(limit)) && (data == RLIM_INFINITY || memory_data_bound(data)) &&
                (refused == 0 || memory_refuse(refused));
        if (ready)
        {
            execvp(arguments[0], arguments);
        }
        _exit(127);
    }
    int status = 0;
    pid_t waited = -1;
    do
    {
        waited = child > 0 ? waitpid(child, &status, 0) : -1;
    } while (waited < 0 && errno == EINTR);
    return waited == child && child > 0 && WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

// Prints a failed command's first lines of output.
static void memory_report(char* const* arguments, const char* log)
{
    fprintf(stderr, "failed memory command: %s %s; log: %s\n", arguments[0], arguments[1] != 0 ? arguments[1] : "", log);
    FILE* stream = fopen(log, "r");
    char line[512];
    for (uint32_t i = 0; stream != 0 && i < 16 && fgets(line, sizeof(line), stream) != 0; i += 1)
    {
        fputs(line, stderr);
    }
    if (stream != 0)
    {
        fclose(stream);
    }
}

static bool memory_command(char* const* arguments, const char* log, rlim_t limit, rlim_t data, uint32_t refused)
{
    const bool fails = refused == 1 || refused == 2;
    bool valid = memory_run(arguments, log, limit, data, refused) == (fails ? 1 : 0);
    if (fails)
    {
        char text[4096] = { 0 };
        FILE* stream = fopen(log, "r");
        if (stream != 0)
        {
            fread(text, 1, sizeof(text) - 1, stream);
            fclose(stream);
        }
        valid = valid && strstr(text, "fatal error:") != 0 && strstr(text, "bytes requested") != 0 && strstr(text, "Usage:") == 0 && strstr(text, "usage:") == 0;
    }
    if (!valid)
    {
        memory_report(arguments, log);
    }
    return valid;
}

// Whether the log file holds `text`, in its first 64 KB.
static bool memory_log_has(const char* log, const char* text)
{
    char buffer[65536] = { 0 };
    FILE* stream = fopen(log, "r");
    if (stream != 0)
    {
        fread(buffer, 1, sizeof(buffer) - 1, stream);
        fclose(stream);
    }
    return strstr(buffer, text) != 0;
}

// Whether a command succeeded, or failed (status 1) saying that a reservation or commit was refused, with the bytes it
// asked for (arena_report_failure), rather than crashing or with a capacity error alone.
static bool memory_admitted(char* const* arguments, const char* log, rlim_t limit, rlim_t data, uint32_t refused)
{
    const int status = memory_run(arguments, log, limit, data, refused);
    const bool said = memory_log_has(log, "fatal error: can't ") && memory_log_has(log, "bytes requested");
    const bool valid = status == 0 || (status == 1 && said);
    if (!valid)
    {
        memory_report(arguments, log);
    }
    return valid;
}

// Writes `count` functions of three instructions each, and a `_start` that calls the first and exits 0, as Intel
// syntax assembly at `path`.
static bool memory_write_assembly(const char* path, uint32_t count)
{
    FILE* file = fopen(path, "w");
    bool valid = file != 0;
    valid = valid && fputs(".intel_syntax noprefix\n.text\n.globl _start\n_start:\n", file) >= 0;
    valid = valid && (count == 0 || fputs("    call f0\n", file) >= 0);
    valid = valid && fputs("    mov eax, 60\n    xor edi, edi\n    syscall\n", file) >= 0;
    for (uint32_t i = 0; valid && i < count; i += 1)
    {
        valid = fprintf(file, "f%u:\n    lea eax, [rdi + %u]\n    add rax, rsi\n    ret\n", i, i) > 0;
    }
    if (file != 0)
    {
        valid = fclose(file) == 0 && valid;
    }
    return valid;
}

// #1521's large unit, for the linker: 300,000 functions (900,004 instructions, an 18 MB source), which clang assembles
// without limits, linked where commit charge is bounded: under a 4 GiB RLIMIT_DATA, and with --strict under strict
// overcommit's headroom, where the link must succeed and the program run. Without --strict, the link also runs where the
// address space refuses the names' arena (memory_refuse's layout refusal) and under a 2 GiB RLIMIT_DATA: it succeeds,
// or fails saying which reservation or commit was refused (memory_admitted).
static bool memory_large_unit(char* compiler, const char* directory, bool strict)
{
    char source[PATH_MAX];
    char object[PATH_MAX];
    char executable[PATH_MAX];
    char log[PATH_MAX];
    snprintf(source, sizeof(source), "%s/large.s", directory);
    snprintf(object, sizeof(object), "%s/large.o", directory);
    snprintf(executable, sizeof(executable), "%s/large", directory);
    char* assemble[] = { "clang", "-c", "-o", object, source, 0 };
    char* link[] = { compiler, "link-foreign", "-static", "-e", "_start", "-o", executable, object, 0 };
    char* run[] = { executable, 0 };
    const rlim_t data = strict ? RLIM_INFINITY : UINT64_C(4) << 30;
    bool valid = memory_write_assembly(source, 300000);
    snprintf(log, sizeof(log), "%s/large-assemble.log", directory);
    valid = valid && memory_command(assemble, log, RLIM_INFINITY, RLIM_INFINITY, 0);
    snprintf(log, sizeof(log), "%s/large-link-%s.log", directory, strict ? "strict" : "data");
    valid = valid && memory_command(link, log, RLIM_INFINITY, data, 0);
    snprintf(log, sizeof(log), "%s/large-run.log", directory);
    valid = valid && memory_command(run, log, RLIM_INFINITY, RLIM_INFINITY, 0);
    if (valid && !strict)
    {
        snprintf(log, sizeof(log), "%s/large-link-layout.log", directory);
        valid = memory_admitted(link, log, RLIM_INFINITY, RLIM_INFINITY, 3) && valid;
        snprintf(log, sizeof(log), "%s/large-link-short.log", directory);
        valid = memory_admitted(link, log, RLIM_INFINITY, UINT64_C(2) << 30, 0) && valid;
    }
    return valid;
}

// `link-foreign` of a small source's object, which clang assembles: plainly (under a 2 GiB RLIMIT_AS but with
// --strict), then, but with --strict, under each refusal (memory_refuse): refused
// reservations (1) and commits (2) must fail with the arena's report and no usage text, the layout refusal (3) and
// the discard filter (4) must succeed. The program the last link wrote runs. Then the large unit.
static bool memory_commands(char* compiler, const char* directory, bool strict)
{
    char source[PATH_MAX];
    char object[PATH_MAX];
    char executable[PATH_MAX];
    char log[PATH_MAX];
    snprintf(source, sizeof(source), "%s/input.s", directory);
    snprintf(object, sizeof(object), "%s/input.o", directory);
    snprintf(executable, sizeof(executable), "%s/input", directory);
    char* assemble[] = { "clang", "-c", "-o", object, source, 0 };
    char* link[] = { compiler, "link-foreign", "-static", "-e", "_start", "-o", executable, object, 0 };
    char* const* commands[] = { link };
    const char* const names[] = { "link" };
    bool valid = memory_write_assembly(source, 1);
    snprintf(log, sizeof(log), "%s/assemble.log", directory);
    valid = valid && memory_command(assemble, log, RLIM_INFINITY, RLIM_INFINITY, 0);
    const bool ready = valid;
    for (uint32_t i = 0; ready && i < sizeof(commands) / sizeof(commands[0]); i += 1)
    {
        snprintf(log, sizeof(log), "%s/%s.log", directory, names[i]);
        valid = memory_command(commands[i], log, strict ? RLIM_INFINITY : UINT64_C(2) << 30, RLIM_INFINITY, 0) && valid;
        for (uint32_t refused = 1; !strict && refused <= 4; refused += 1)
        {
            snprintf(log, sizeof(log), "%s/%s-refused-%u.log", directory, names[i], refused);
            valid = memory_command(commands[i], log, RLIM_INFINITY, RLIM_INFINITY, refused) && valid;
        }
    }
    if (valid)
    {
        char* run[] = { executable, 0 };
        snprintf(log, sizeof(log), "%s/executable.log", directory);
        valid = memory_command(run, log, RLIM_INFINITY, RLIM_INFINITY, 0);
    }
    valid = ready && memory_large_unit(compiler, directory, strict) && valid;
    // Logs and products stay on failure, so that CI's artifact shows the refused allocation.
    return valid;
}

// `memory-resources [COMPILER DIRECTORY] [--strict]`: the kernel contracts, then, given a compiler and a directory for
// its inputs, products and logs, the commands' admission.
int main(int argc, char** argv)
{
    const bool strict = argc > 1 && strcmp(argv[argc - 1], "--strict") == 0;
    const int operands = argc - 1 - (strict ? 1 : 0);
    // --strict runs under vm.overcommit_memory 2, where pooled arenas mustn't keep their commits.
    const bool keeps = memory_commit_unbounded();
    const bool arenas = memory_arenas();
    const bool pool = !(strict && keeps) && memory_pool(keeps) && memory_pool_fit() && memory_pool_bounded();
    const bool partial = memory_partial_commit();
    const bool limited = memory_many_arenas();
    const bool layout = memory_layout_refusal();
    const bool commands = operands == 0 || (operands == 2 && memory_commands(argv[1], argv[2], strict));
    printf("memory resources: arenas=%s pool=%s partial=%s limited=%s layout=%s commands=%s\n", arenas ? "pass" : "FAIL", pool ? "pass" : "FAIL", partial ? "pass" : "FAIL", limited ? "pass" : "FAIL", layout ? "pass" : "FAIL", operands == 0 ? "not-run" : commands ? "pass" : "FAIL");
    return arenas && pool && partial && limited && layout && commands ? 0 : 1;
}
