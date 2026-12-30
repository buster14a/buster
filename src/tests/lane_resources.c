// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Diagnostic failure injection must affect compiler resources alone, preserve
// one-lane work, and leave normal reservations available after restoration.
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <buster/arena_internal.h>
#include <buster/lane_internal.h>
#include <errno.h>
#include <stdio.h>

static void test_entry(void* argument)
{
    uint32_t* calls = argument;
    *calls += 1;
}

int main(void)
{
    uint32_t calls = 0;
    bool result = lane_run(1, test_entry, &calls, 0) && calls == 1;
#if BUSTER_SANITIZER_RESOURCES
    lane_test_resources.no_threads = true;
    LaneTeam team = { 0 };
    result = !lane_run(2, test_entry, &calls, 0) && !lane_team_start(&team, 2, 0) && calls == 1 && result;
    result = lane_run(1, test_entry, &calls, 0) && calls == 2 && result;
    lane_test_resources.no_threads = false;
    arena_test_resources.limited = true;
    // The admission check runs on the request's mapping, which holds a guard page on each side of a small arena's
    // base pages (#652): a one-page reservation maps three pages, and the bigger one's four stays past the limit.
    arena_test_resources.limit = arena_mapping_bytes(BUSTER_ARENA_PAGE_BYTES);
    Arena small = arena_reserve(BUSTER_ARENA_PAGE_BYTES);
    Arena large = arena_reserve(BUSTER_ARENA_PAGE_BYTES + 1);
    result = small.base != 0 && large.base == 0 && arena_failure.error == ENOMEM && arena_failure.bytes == BUSTER_ARENA_PAGE_BYTES + 1 && result;
    arena_release(&large);
    arena_release(&small);
    arena_test_resources.limited = false;
#endif
    Arena restored = arena_reserve(BUSTER_ARENA_PAGE_BYTES * 2);
    result = restored.base != 0 && result;
    arena_release(&restored);
    scratch_release();
    puts(result ? "sanitizer resource boundaries: pass" : "sanitizer resource boundaries: FAIL");
    return result ? 0 : 1;
}
