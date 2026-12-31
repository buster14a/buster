// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Default in-process libFuzzer entry: dispatch by input magic into the linker's readers and the wavefront engine's
// foreign object parse. Each input gets its own bounded arena, released before the callback returns. A malformed input
// is normal (an ImportResult or a reader error), while a crash or a sanitizer report is a failure. BUSTER_FUZZ_ENTRY
// can replace this entire callback at build time.

#include <buster/string.h>
#include <buster/arena.h>
#include <buster/linker/import.h>
#include <buster/linker/inflate.h>
#include <buster/linker/resolve.h>
#include <buster/linker/resolve_internal.h>
#include <buster/linker/zstd.h>
#include <tests/fuzz.h>
#include <elf.h>
#include <string.h>

#define BUSTER_FUZZ_MAX_BYTES (64u << 10)
#define BUSTER_FUZZ_ARENA_BYTES (16u << 20)
#define BUSTER_FUZZ_DECOMPRESSED_BYTES (1u << 20)

// The foreign linker's object parse: sections, global symbols and COMDAT groups, with every array bounded by the
// input's own arena. A malformed object is normal; the linker's helpers record a failure and stop.
static void buster_fuzz_foreign_object(String8 bytes, Arena* arena)
{
    ForeignObject object = { 0 };
    object.bytes = bytes;
    ImportResult failure = { 0 };
    const bool headers = foreign_headers_vector(&object, arena, &failure);
    if (headers)
    {
        ForeignCommand command = { 0 };
        Foreign foreign = { 0 };
        foreign.objects = &object;
        foreign.lanes = 1u;
        foreign.command = &command;
        ForeignLane lane = { 0 };
        lane.failed_at = UINT32_MAX;
        ForeignSymbols symbols = { 0 };
        const uint32_t count = object.global_count;
        symbols.name = BUSTER_ARENA_PUSH_ARRAY(arena, const uint8_t*, (uint64_t)count + 1u);
        symbols.length = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, (uint64_t)count + 1u);
        symbols.hash = BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, (uint64_t)count + 1u);
        symbols.section = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, (uint64_t)count + 1u);
        symbols.info = BUSTER_ARENA_PUSH_ARRAY(arena, uint8_t, (uint64_t)count + 1u);
        symbols.other = BUSTER_ARENA_PUSH_ARRAY(arena, uint8_t, (uint64_t)count + 1u);
        const bool symbols_ready = symbols.name != NULL && symbols.length != NULL && symbols.hash != NULL &&
                                   symbols.section != NULL && symbols.info != NULL && symbols.other != NULL;
        // The lane's own memory from here on: the names' copies, and the default versions that it lists.
        lane.arena = *arena;
        const bool parsed = symbols_ready && foreign_symbols_vector(&foreign, &object, object.first_global, object.global_count,
                                                                    0u, &symbols, &lane, &failure);
        if (lane.arena.length > arena->length)
        {
            arena->length = lane.arena.length;
        }
        if (parsed && object.group_count != 0)
        {
            ForeignGroups groups = { 0 };
            const uint32_t group_count = object.group_count;
            groups.signature = BUSTER_ARENA_PUSH_ARRAY(arena, const uint8_t*, (uint64_t)group_count + 1u);
            groups.length = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, (uint64_t)group_count + 1u);
            groups.hash = BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, (uint64_t)group_count + 1u);
            groups.object = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, (uint64_t)group_count + 1u);
            groups.kept = BUSTER_ARENA_PUSH_ARRAY(arena, uint8_t, (uint64_t)group_count + 1u);
            const bool groups_ready = groups.signature != NULL && groups.length != NULL && groups.hash != NULL &&
                                      groups.object != NULL && groups.kept != NULL;
            if (groups_ready)
            {
                ForeignRound round = { 0 };
                round.symbols = symbols;
                round.groups = groups;
                object.group_begin = 0u;
                lane.arena = *arena;
                foreign_object_groups(&foreign, &round, 0u, &lane);
                if (lane.arena.length > arena->length)
                {
                    arena->length = lane.arena.length;
                }
            }
        }
    }
}

static void buster_fuzz_elf(String8 bytes, Arena* arena)
{
    ImportElf elf = { 0 };
    (void)import_elf(&elf, bytes, ET_REL, arena);
    arena_pop_to(arena, 0u);
    (void)import_elf(&elf, bytes, ET_DYN, arena);
    arena_pop_to(arena, 0u);
    ImportLibrary library = { 0 };
    (void)import_library(&library, bytes, arena);
    arena_pop_to(arena, 0u);
    buster_fuzz_foreign_object(bytes, arena);
}

static void buster_fuzz_archive(String8 bytes, Arena* arena)
{
    ImportArchive archive = { 0 };
    (void)import_archive(&archive, bytes, arena);
    arena_pop_to(arena, 0u);
    ImportArchiveIndex index = { 0 };
    (void)import_archive_lazy(&index, bytes, arena);
}

static void buster_fuzz_zlib(const uint8_t* data, size_t size, Arena* arena)
{
    uint8_t* output = BUSTER_ARENA_PUSH_ARRAY(arena, uint8_t, BUSTER_FUZZ_DECOMPRESSED_BYTES);
    if (output != NULL)
    {
        (void)inflate_zlib(data, size, output, BUSTER_FUZZ_DECOMPRESSED_BYTES);
    }
}

static void buster_fuzz_zstd(const uint8_t* data, size_t size, Arena* arena)
{
    uint8_t* output = BUSTER_ARENA_PUSH_ARRAY(arena, uint8_t, BUSTER_FUZZ_DECOMPRESSED_BYTES);
    if (output != NULL)
    {
        (void)zstd_decompress(data, size, output, BUSTER_FUZZ_DECOMPRESSED_BYTES);
    }
}

static void buster_fuzz_script(String8 bytes, Arena* arena)
{
    ImportScript script = { 0 };
    (void)import_script(&script, bytes, arena);
}

int buster_fuzz_test_input(const uint8_t* data, size_t size)
{
    int result = -1;
    if (size <= BUSTER_FUZZ_MAX_BYTES && (data != NULL || size == 0u))
    {
        Arena arena = arena_reserve(BUSTER_FUZZ_ARENA_BYTES);
        if (arena.base != NULL)
        {
            const String8 bytes = { .pointer = (char*)data, .length = size };
            if (size >= SELFMAG && memcmp(data, ELFMAG, SELFMAG) == 0)
            {
                buster_fuzz_elf(bytes, &arena);
            }
            else if ((size >= 8u && (memcmp(data, "!<arch>\n", 8u) == 0 || memcmp(data, "!<thin>\n", 8u) == 0)))
            {
                buster_fuzz_archive(bytes, &arena);
            }
            else if (size >= 4u && data[0] == 0x28u && data[1] == 0xb5u && data[2] == 0x2fu && data[3] == 0xfdu)
            {
                buster_fuzz_zstd(data, size, &arena);
            }
            else if (size >= 4u && (data[0] & 0xf0u) == 0x50u && data[1] == 0x2au && data[2] == 0x4du && data[3] == 0x18u)
            {
                buster_fuzz_zstd(data, size, &arena);
            }
            else if (size >= 2u && (data[0] & 0x0fu) == 8u && (data[0] >> 4) <= 7u && ((uint32_t)data[0] * 256u + data[1]) % 31u == 0u)
            {
                buster_fuzz_zlib(data, size, &arena);
            }
            else
            {
                buster_fuzz_script(bytes, &arena);
            }
            arena_release(&arena);
            result = 0;
        }
    }
    return result;
}
