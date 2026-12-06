// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

//
// The runtime snapshot's tests (snapshot.c), for the test-snapshot command:
//
//   build/compiler test-snapshot [--seed N] [--functions N] [--directory PATH] [--keep]
//
// main.c includes this file after snapshot.c and dynamic_test.c, and calls run_snapshot_tests for the command. The
// snapshots and executables go in a directory of their own under --directory (TMPDIR, or /tmp, by default), which the
// tests remove unless --keep says to leave it. The checks, in this order:
//   - Round trip: the system's runtime, imported, written as a snapshot and loaded back, must have the same records as
//     the import's (snapshot_test_same_runtime), and so must the loaded one after a new snapshot was renamed over the
//     file it maps. The loaded runtime must use the file's mapping and no arena. Then the same for a static
//     executable's runtime (runtime_import_static), with its archives' members, their references and COMDAT groups, and
//     for a static PIE's (runtime_import_static_pie).
//   - Links: test-link's programs that call libc, and one of --functions workers (2,000 by default), bound by both of
//     binding's paths against the imported runtime and against the loaded one: the same links and bindings, written as
//     dynamic PIEs by 1 and 8 lanes into the same bytes, which run as their models predict. Then the same against each
//     static kind's runtime, written as static executables and as static PIEs.
//   - Opening: runtime_open in a directory that doesn't exist yet, which it makes (private), then in it again: imported
//     and written, then loaded. With no directory, or as an executable without an identity, the runtime is imported and
//     no file written; and where the directory can't be made, the link still gets the imported runtime.
//   - Kinds: runtime_open_static and runtime_open_static_pie, then runtime_open, in one directory, each kind's snapshot
//     a file of its own (snapshot_name) beside the others'; each loaded as another kind, stale; and each renamed over
//     another kind's, stale there, and written over.
//   - Staleness: snapshots with probes of the test's own files and directories, each then changed one way, must be stale:
//     a file rewritten in place to the same size, one whose mode changed, one replaced by a rename, one removed, a file
//     created where a probe found none, one added to a probed directory, and a file written to with its times put back
//     (st_ctim still changes). So must one written by another executable (another identity). runtime_open must then
//     import the runtime and write a new snapshot, which loads.
//   - Invalid files, of the dynamic PIE's runtime's snapshot and the static PIE's: copies of a snapshot cut short at
//     sampled lengths, one byte longer, with a byte changed at sampled offsets and in each of the header's bytes, must
//     be invalid, and so must ones whose header was changed and the hash made right again (another version or magic, a
//     region misaligned, past the end or of the wrong size, counts out of range); runtime_open must replace them. A
//     directory and a FIFO at the snapshot's path must neither block nor fail the link.
//   - Damaged pieces, of each kind's snapshot: a byte of the pieces' records changed, which only the piece that holds
//     it shows and no link's room (bind_capacity_needed) sees, and a link that reads that piece fails
//     (snapshot_test_damaged).
//   - Concurrency: eight processes opening the runtime at once in an empty directory must each get it, imported or
//     loaded, and leave one snapshot, which loads, and no other file.
//   - The cache directory: snapshot_directory from XDG_CACHE_HOME and HOME.
// The exit status is 1 if the arguments are invalid or a check fails.
//
// Layout, in this order: the tally, the comparison, the round trip, the links, opening, staleness, invalid files,
// damaged pieces, the kinds, concurrency, the cache directory, and run_snapshot_tests.

#include "buster/compiler/test_paths.h"
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

// OS-dependent includes
#include <dirent.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/wait.h>
#if !defined(BUSTER_UNIT) || BUSTER_UNIT == BUSTER_UNIT_EXECUTABLE
#define BUSTER_SNAPSHOT_TEST_CHILDREN 8
// How long a child that opens the runtime may take before an alarm ends it.
#define BUSTER_SNAPSHOT_TEST_SECONDS 30
// Rehashed header corruption, independent of the damaged packet directory checks below.
#define BUSTER_SNAPSHOT_TEST_HEADER_CHANGES 17

// ---------------------------------------------------------------------------------------------------------------------
// The tally

typedef struct SnapshotTestTally SnapshotTestTally;
struct SnapshotTestTally
{
    const char* check;
    uint64_t checked;
    uint64_t failures;
};

static void snapshot_test_expect(SnapshotTestTally* tally, bool condition, const char* what, uint64_t index)
{
    tally->checked += 1;
    if (!condition)
    {
        if (tally->failures < 10)
        {
            printf("  %s: %s (%llu)\n", tally->check, what, (unsigned long long)index);
        }
        tally->failures += 1;
    }
}

static bool snapshot_test_report(const SnapshotTestTally* tally)
{
    printf("%s: %llu checks, %llu failed\n", tally->check, (unsigned long long)tally->checked, (unsigned long long)tally->failures);
    return tally->failures == 0;
}

static const char* const snapshot_test_status_names[] = {
    [SNAPSHOT_STATUS_LOADED] = "loaded",
    [SNAPSHOT_STATUS_MISSING] = "missing",
    [SNAPSHOT_STATUS_STALE] = "stale",
    [SNAPSHOT_STATUS_INVALID] = "invalid",
};

// ---------------------------------------------------------------------------------------------------------------------
// The comparison

static bool snapshot_test_same_string(String8 a, String8 b)
{
    return a.length == b.length && (a.pointer != 0) == (b.pointer != 0) && (a.length == 0 || memcmp(a.pointer, b.pointer, a.length) == 0);
}

static bool snapshot_test_same_column(const void* a, const void* b, uint64_t bytes)
{
    return bytes == 0 || (a != 0 && b != 0 && memcmp(a, b, bytes) == 0);
}

// Every piece's records, compared by meaning against the imported runtime. The loaded view preserves global ids but
// its columns live in that piece's packet; compare the pointed-to bytes, not its encoded offsets.
static bool snapshot_test_same_link(const Runtime* x, const Runtime* y)
{
    bool result = x->member_count == y->member_count && x->link.names.count == y->link.names.count && x->link.atoms.count == y->link.atoms.count && x->link.symbols.count == y->link.symbols.count &&
                  x->link.fixups.count == y->link.fixups.count && x->link.fixups.wide_count == y->link.fixups.wide_count &&
                  x->link.priorities.count == y->link.priorities.count;
    for (uint32_t piece = 0; result && piece < RUNTIME_OBJECTS + x->member_count; piece += 1)
    {
        RuntimePieceView vx;
        RuntimePieceView vy;
        runtime_piece_view(x, piece, &vx);
        runtime_piece_view(y, piece, &vy);
        const Link* a = &vx.link;
        const Link* b = &vy.link;
        const ImportMark begin = piece == 0 ? (ImportMark){ 0 } : x->pieces[piece].begin;
        const ImportMark end = x->pieces[piece].end;
        for (NameId name = begin.names; result && name < end.names; name += 1)
        {
            const uint8_t* p = runtime_view_name_bytes(x, &vx, name);
            const uint8_t* q = runtime_view_name_bytes(y, &vy, name);
            result = a->names.length[name] == b->names.length[name] && a->names.hash[name] == b->names.hash[name] &&
                     (p != 0) == (q != 0) && (p == 0 || memcmp(p, q, (uint64_t)a->names.length[name] + 1) == 0);
        }
        for (AtomId atom = begin.atoms; result && atom < end.atoms; atom += 1)
        {
            const uint8_t* p = runtime_view_atom_bytes(x, &vx, atom);
            const uint8_t* q = runtime_view_atom_bytes(y, &vy, atom);
            result = a->atoms.class[atom] == b->atoms.class[atom] && a->atoms.alignment_log2[atom] == b->atoms.alignment_log2[atom] && a->atoms.unit[atom] == b->atoms.unit[atom] &&
                     a->atoms.size[atom] == b->atoms.size[atom] && a->atoms.fixup_begin[atom] == b->atoms.fixup_begin[atom] &&
                     a->atoms.fixup_count[atom] == b->atoms.fixup_count[atom] && a->atoms.address[atom] == b->atoms.address[atom] && (p != 0) == (q != 0) &&
                     (p == 0 || memcmp(p, q, a->atoms.size[atom]) == 0);
        }
        const LinkSymbols* s = &a->symbols;
        const LinkSymbols* t = &b->symbols;
        for (SymbolId symbol = begin.symbols; result && symbol < end.symbols; symbol += 1)
        {
            result = s->name[symbol] == t->name[symbol] && s->atom[symbol] == t->atom[symbol] && s->value[symbol] == t->value[symbol] && s->size[symbol] == t->size[symbol] &&
                     s->flags[symbol] == t->flags[symbol] && s->source[symbol] == t->source[symbol] && s->got_slot[symbol] == t->got_slot[symbol] &&
                     s->dynamic_index[symbol] == t->dynamic_index[symbol] && s->version[symbol] == t->version[symbol] && s->reference[symbol] == t->reference[symbol];
        }
        for (FixupId fixup = begin.fixups; result && fixup < end.fixups; fixup += 1)
        {
            result = a->fixups.offset[fixup] == b->fixups.offset[fixup] && a->fixups.target[fixup] == b->fixups.target[fixup] && a->fixups.kind[fixup] == b->fixups.kind[fixup] &&
                     link_fixup_addend(a, fixup) == link_fixup_addend(b, fixup);
        }
        for (uint32_t entry = begin.priorities; result && entry < end.priorities; entry += 1)
        {
            result = a->priorities.atom[entry] == b->priorities.atom[entry] && a->priorities.priority[entry] == b->priorities.priority[entry];
        }
    }
    return result;
}

// The most bytes the crt objects' records take after a snapshot's directory: 3.5 KB for the dynamic runtime of the
// laptop's GCC 16 and glibc 2.44, the regions' alignments included.
#define BUSTER_SNAPSHOT_TEST_OBJECT_BYTES (16ull << 10)
#endif
#if !defined(BUSTER_UNIT) || BUSTER_UNIT == BUSTER_UNIT_EXECUTABLE
// Whether a loaded runtime's crt objects' records, which every link joins, are together after its snapshot's directory
// (#490): every slice of a crt object that binding reads (runtime_piece_slices) within the bytes from the directory's
// end to the end of their atoms' bytes in the data, at most BUSTER_SNAPSHOT_TEST_OBJECT_BYTES, and none of a member's
// there, so that a link that joins no member reads no page the members' records hold.
static bool snapshot_test_objects_together(const Runtime* loaded, uint64_t* object_bytes)
{
    const SnapshotHeader* header = (const SnapshotHeader*)loaded->snapshot;
    const uintptr_t low = (uintptr_t)loaded->snapshot + header->directory_bytes;
    const uintptr_t high = (uintptr_t)loaded->snapshot_data + loaded->piece_data[RUNTIME_OBJECTS];
    *object_bytes = high - low;
    bool result = high > low && high - low <= BUSTER_SNAPSHOT_TEST_OBJECT_BYTES;
    for (uint32_t piece = 0; result && piece < RUNTIME_OBJECTS + loaded->member_count; piece += 1)
    {
        RuntimeSlice slices[BUSTER_RUNTIME_PIECE_SLICES];
        const uint32_t count = runtime_piece_slices(loaded, piece, slices);
        for (uint32_t s = 0; result && s < count; s += 1)
        {
            const uintptr_t start = (uintptr_t)slices[s].bytes;
            const uintptr_t end = start + slices[s].size;
            const bool inside = start >= low && end <= high;
            const bool outside = end <= low || start >= high;
            result = slices[s].size == 0 || (piece < RUNTIME_OBJECTS ? inside : outside);
        }
    }
    return result;
}
#endif
#if !defined(BUSTER_UNIT) || BUSTER_UNIT == BUSTER_UNIT_EXECUTABLE
// Every fixup targets one of its piece's symbols, so binding can reuse the same remap scratch for successive pieces.
static bool snapshot_test_fixups_in_pieces(const Runtime* runtime)
{
    bool result = true;
    for (uint32_t piece = 0; result && piece < RUNTIME_OBJECTS + runtime->member_count; piece += 1)
    {
        RuntimePieceView view;
        runtime_piece_view(runtime, piece, &view);
        const Link* link = &view.link;
        const ImportMark begin = runtime->pieces[piece].begin;
        const ImportMark end = runtime->pieces[piece].end;
        for (FixupId fixup = begin.fixups; result && fixup < end.fixups; fixup += 1)
        {
            const SymbolId target = link->fixups.target[fixup];
            result = target >= begin.symbols && target < end.symbols;
        }
    }
    return result;
}

// Whether a loaded runtime has the imported one's records: everything binding and a dynamic PIE read (see Runtime's
// snapshot field), compared by value, the strings by their bytes, and every piece as it was written
// (runtime_piece_current). Reports each part that differs.
static void snapshot_test_same_runtime(SnapshotTestTally* tally, const Runtime* imported, const Runtime* loaded, uint64_t index)
{
    snapshot_test_expect(tally, loaded->snapshot != 0 && imported->snapshot == 0, "a loaded runtime maps its snapshot", index);
    snapshot_test_expect(tally, loaded->tables.base == 0 && loaded->files.base == 0, "a loaded runtime has no arenas", index);
    snapshot_test_expect(tally, snapshot_test_same_link(imported, loaded), "the runtime's link", index);
    snapshot_test_expect(tally, loaded->name_room == imported->name_room && loaded->atom_room == imported->atom_room, "the room for its names' and atoms' bytes", index);
    bool current = true;
    for (uint32_t piece = 0; piece < RUNTIME_OBJECTS + loaded->member_count; piece += 1)
    {
        current = current && runtime_piece_current(loaded, piece);
    }
    snapshot_test_expect(tally, current, "every piece as it was written", index);
    snapshot_test_expect(tally, snapshot_test_fixups_in_pieces(imported) && snapshot_test_fixups_in_pieces(loaded), "each piece's fixups target its own symbols", index);
    uint64_t together = 0;
    snapshot_test_expect(tally, snapshot_test_objects_together(loaded, &together), "the crt objects' records together after the directory", together);
    // Each packet's names retain their relative positions and NULs from the imported run.
    bool names_run = true;
    bool symbol_names = true;
    bool marks = true;
    const uint64_t pieces = RUNTIME_OBJECTS + (uint64_t)imported->member_count;
    for (uint32_t piece = 0; names_run && symbol_names && piece < pieces; piece += 1)
    {
        RuntimePieceView view;
        runtime_piece_view(loaded, piece, &view);
        const ImportMark begin = piece == 0 ? (ImportMark){ 0 } : imported->pieces[piece].begin;
        const ImportMark end = imported->pieces[piece].end;
        names_run = snapshot_test_same_column(view.names + begin.name_bytes, imported->names.base + begin.name_bytes, end.name_bytes - begin.name_bytes);
        for (NameId name = begin.names != 0 ? begin.names : 1; names_run && name < end.names; name += 1)
        {
            names_run = runtime_view_name_bytes(loaded, &view, name) - (view.names + begin.name_bytes) ==
                        imported->link.names.bytes[name] - (imported->names.base + begin.name_bytes);
        }
        const RuntimePiece* original = &imported->pieces[piece];
        const RuntimePiece* stored = &loaded->pieces[piece];
        marks = marks && memcmp(&original->begin, &stored->begin, sizeof(ImportMark)) == 0 &&
                memcmp(&original->end, &stored->end, sizeof(ImportMark)) == 0 && original->atom_room == stored->atom_room;
        symbol_names = snapshot_test_same_column(view.symbol_names + begin.symbols, imported->symbol_names + begin.symbols,
                                                 (uint64_t)(end.symbols - begin.symbols) * sizeof(uint32_t));
    }
    snapshot_test_expect(tally, names_run, "each piece's names run, each name where the import put it", index);
    const uint64_t symbols = imported->link.symbols.count;
    snapshot_test_expect(tally, loaded->member_count == imported->member_count && loaded->member_unit == imported->member_unit &&
                                    marks,
                         "the pieces", index);
    bool archives = loaded->kind == imported->kind && loaded->archive_count == imported->archive_count;
    for (uint32_t a = 0; archives && a < imported->archive_count; a += 1)
    {
        archives = snapshot_test_same_string(loaded->archives[a].path, imported->archives[a].path) && loaded->archives[a].first_member == imported->archives[a].first_member &&
                   loaded->archives[a].archive.member_count == imported->archives[a].archive.member_count &&
                   loaded->archives[a].archive.members == loaded->members + imported->archives[a].first_member;
    }
    snapshot_test_expect(tally, archives, "the kind and the archives", index);
    // The pieces' references and COMDAT groups, which a static runtime's closure reads.
    const uint64_t references = imported->reference_begin[pieces];
    const uint64_t groups = imported->group_begin[pieces];
    const uint64_t group_atoms = groups != 0 ? (uint64_t)imported->groups[groups - 1].first + imported->groups[groups - 1].count : 0;
    snapshot_test_expect(tally, snapshot_test_same_column(loaded->reference_begin, imported->reference_begin, (pieces + 1) * sizeof(uint32_t)) &&
                                    snapshot_test_same_column(loaded->references, imported->references, references * sizeof(uint32_t)) &&
                                    snapshot_test_same_column(loaded->reference_members, imported->reference_members, references * sizeof(uint32_t)),
                         "the references and the members they load", index);
    snapshot_test_expect(tally, loaded->group_signatures == imported->group_signatures &&
                                    snapshot_test_same_column(loaded->group_begin, imported->group_begin, (pieces + 1) * sizeof(uint32_t)) &&
                                    snapshot_test_same_column(loaded->groups, imported->groups, groups * sizeof(RuntimeGroup)) &&
                                    snapshot_test_same_column(loaded->group_atoms, imported->group_atoms, group_atoms * sizeof(AtomId)),
                         "the groups", index);
    snapshot_test_expect(tally, snapshot_test_same_column(loaded->bindings, imported->bindings, symbols * sizeof(RuntimeBinding)) && symbol_names,
                         "the bindings and the symbols' global names", index);
    bool members = true;
    for (uint32_t m = 0; m < imported->member_count; m += 1)
    {
        members = members && snapshot_test_same_string(runtime_member_name(loaded, m), runtime_member_name(imported, m)) &&
                  loaded->members[m].offset == imported->members[m].offset;
    }
    snapshot_test_expect(tally, members, "the members' names", index);
    const RuntimeNames* a = &imported->global_names;
    const RuntimeNames* b = &loaded->global_names;
    const uint64_t count = a->count;
    bool globals = a->count == b->count && a->strings_length == b->strings_length && memcmp(a->strings, b->strings, a->strings_length) == 0 &&
                   snapshot_test_same_column(a->offset, b->offset, count * sizeof(uint32_t)) && snapshot_test_same_column(a->length, b->length, count * sizeof(uint32_t)) &&
                   snapshot_test_same_column(a->hash, b->hash, count * sizeof(uint64_t)) && snapshot_test_same_column(a->definition, b->definition, count * sizeof(SymbolId)) &&
                   snapshot_test_same_column(a->member, b->member, count * sizeof(uint32_t)) && snapshot_test_same_column(a->export, b->export, count * sizeof(uint32_t)) &&
                   snapshot_test_same_column(a->referenced, b->referenced, count) &&
                   snapshot_test_same_column(a->linker, b->linker, count);
    snapshot_test_expect(tally, globals, "the global names", index);
    const uint64_t starts = ((uint64_t)1 << a->index.bucket_bits) + 1;
    snapshot_test_expect(tally, a->index.bucket_bits == b->index.bucket_bits && snapshot_test_same_column(a->index.start, b->index.start, starts * sizeof(uint32_t)) &&
                                    snapshot_test_same_column(a->index.order, b->index.order, count * sizeof(uint32_t)) &&
                                    snapshot_test_same_column(a->index.hash, b->index.hash, count * sizeof(uint64_t)),
                         "their index", index);
    snapshot_test_expect(tally, a->filter_bits == b->filter_bits && snapshot_test_same_column(a->filter, b->filter, ((uint64_t)1 << a->filter_bits) * sizeof(uint64_t)),
                         "their filter", index);
    bool found = true;
    for (uint32_t e = 0; found && e < count; e += 1)
    {
        found = runtime_find_global_name(b, runtime_global_name(a, e), a->length[e], a->hash[e]) == e + 1;
    }
    snapshot_test_expect(tally, found, "each global name found in the loaded runtime", index);
    // libc.so.6's, then the loader's and libgcc_s.so.1's.
    const ImportLibrary* const xs[] = { &imported->libc, &imported->loader, &imported->gcc_s };
    const ImportLibrary* const ys[] = { &loaded->libc, &loaded->loader, &loaded->gcc_s };
    static const char* const library_versions[] = { "libc.so.6's soname and versions", "the loader's soname and versions", "libgcc_s.so.1's soname and versions" };
    static const char* const library_exports[] = { "libc.so.6's exports' versions and types", "the loader's exports' versions and types",
                                                   "libgcc_s.so.1's exports' versions and types" };
    for (uint32_t library = 0; library < BUSTER_ARRAY_LENGTH(xs); library += 1)
    {
        const ImportLibrary* x = xs[library];
        const ImportLibrary* y = ys[library];
        bool versions = x->version_count == y->version_count && snapshot_test_same_string(x->soname, y->soname);
        for (uint32_t v = 0; versions && v < x->version_count; v += 1)
        {
            versions = snapshot_test_same_string(x->versions[v].name, y->versions[v].name) && x->versions[v].hash == y->versions[v].hash &&
                       x->versions[v].index == y->versions[v].index && x->versions[v].base == y->versions[v].base;
        }
        snapshot_test_expect(tally, versions, library_versions[library], index);
        snapshot_test_expect(tally,
                             x->exports.count == y->exports.count && snapshot_test_same_column(x->exports.version, y->exports.version, x->exports.count * sizeof(uint16_t)) &&
                                 snapshot_test_same_column(x->exports.flags, y->exports.flags, x->exports.count),
                             library_exports[library], index);
    }
    bool paths = snapshot_test_same_string(imported->gcc_directory, loaded->gcc_directory) && snapshot_test_same_string(imported->gcc_versions, loaded->gcc_versions) &&
                 snapshot_test_same_string(imported->libc_script, loaded->libc_script) && snapshot_test_same_string(imported->libc_path, loaded->libc_path) &&
                 snapshot_test_same_string(imported->loader_path, loaded->loader_path) && snapshot_test_same_string(imported->gcc_s_path, loaded->gcc_s_path) &&
                 snapshot_test_same_string(imported->abi_note, loaded->abi_note);
    for (uint32_t i = 0; i < RUNTIME_OBJECTS; i += 1)
    {
        paths = paths && snapshot_test_same_string(imported->object_paths[i], loaded->object_paths[i]);
    }
    snapshot_test_expect(tally, paths, "the paths and the ABI note", index);
    bool probes = imported->probe_count == loaded->probe_count;
    for (uint32_t p = 0; probes && p < imported->probe_count; p += 1)
    {
        const RuntimeProbe* i = &imported->probes[p];
        const RuntimeProbe* l = &loaded->probes[p];
        probes = snapshot_test_same_string(i->path, l->path) && l->path.pointer[l->path.length] == 0 && i->directory == l->directory &&
                 i->deferred == l->deferred && snapshot_same_identity(i, l);
    }
    snapshot_test_expect(tally, probes, "the probes", index);
}

// ---------------------------------------------------------------------------------------------------------------------
// The round trip

// The file at `path` in `directory`'s path.
static void snapshot_test_path(char* path, const char* directory, const char* name)
{
    snprintf(path, BUSTER_EXECUTABLE_TEST_PATH_BYTES, "%s/%s", directory, name);
}

static String8 snapshot_test_string(char* path)
{
    String8 result = {
        .pointer = path,
        .length = strlen(path),
    };
    return result;
}

// Writes the runtime's snapshot into `directory` as `compiler`.
static bool snapshot_test_write(const Runtime* runtime, const char* directory, const RuntimeProbe* compiler)
{
    SnapshotResult result = { 0 };
    return snapshot_write(runtime, directory, compiler, &result);
}

// Loads the snapshot of a kind's runtime in `directory` as `compiler`, into `runtime`.
static SnapshotStatus snapshot_test_load(Runtime* runtime, const char* directory, RuntimeKind kind, const RuntimeProbe* compiler)
{
    char path[BUSTER_EXECUTABLE_TEST_PATH_BYTES];
    snapshot_test_path(path, directory, snapshot_name(kind));
    return snapshot_load(runtime, path, kind, compiler, 0);
}

// Loading rebases pointers in the private mapping. Compare the raw file, including the directory and piece hashes,
// against the same import written over dirty memory.
static void snapshot_test_image(SnapshotTestTally* tally, const char* path, const Runtime* imported, const RuntimeProbe* compiler)
{
    Scratch scratch = scratch_begin(0);
    const String8 file = executable_test_read(scratch.arena, path);
    uint8_t* buffer = file.length > sizeof(SnapshotHeader) ? arena_push(scratch.arena, file.length, BUSTER_SNAPSHOT_ALIGNMENT) : 0;
    snapshot_test_expect(tally, buffer != 0, "room for the raw snapshot", 0);
    if (buffer != 0)
    {
        Arena arena = {
            .base = buffer,
            .capacity = file.length - 1,
        };
        uint64_t bytes = UINT64_MAX;
        snapshot_test_expect(tally, snapshot_image(imported, compiler, &arena, &bytes) == 0 && bytes == 0, "one byte short refuses the image", 0);
        arena.capacity = file.length;
        for (uint32_t pass = 0; pass < 2; pass += 1)
        {
            arena.length = 0;
            memset(buffer, pass == 0 ? 0xa5 : 0x5a, file.length);
            const uint8_t* image = snapshot_image(imported, compiler, &arena, &bytes);
            snapshot_test_expect(tally, image == buffer && bytes == file.length && memcmp(buffer, file.pointer, bytes) == 0, "every raw byte over poison", pass);
        }
        Runtime missing = *imported;
        missing.global_names.strings = 0;
        arena.length = 0;
        snapshot_test_expect(tally, snapshot_image(&missing, compiler, &arena, &bytes) == 0 && bytes == 0, "incomplete strings refuse the image", 0);
    }
    scratch_end(scratch);
}

// The runtime written as a snapshot in a directory of its own, `name`, and loaded back, as the check `check`.
static bool snapshot_test_round_trip(const ExecutableTestDirectory* directory, const Runtime* imported, const RuntimeProbe* compiler, const char* check, const char* name)
{
    SnapshotTestTally tally = {
        .check = check,
    };
    char place[BUSTER_EXECUTABLE_TEST_PATH_BYTES];
    char path[BUSTER_EXECUTABLE_TEST_PATH_BYTES];
    snapshot_test_path(place, directory->path, name);
    snapshot_test_path(path, place, snapshot_name(imported->kind));
    const bool written = snapshot_test_write(imported, place, compiler);
    snapshot_test_expect(&tally, written, "the snapshot written", 0);
    if (written)
    {
        snapshot_test_image(&tally, path, imported, compiler);
    }
    Runtime loaded;
    const SnapshotStatus status = written ? snapshot_test_load(&loaded, place, imported->kind, compiler) : SNAPSHOT_STATUS_MISSING;
    snapshot_test_expect(&tally, status == SNAPSHOT_STATUS_LOADED, "the snapshot loaded", status);
    if (status == SNAPSHOT_STATUS_LOADED)
    {
        snapshot_test_same_runtime(&tally, imported, &loaded, 0);
        printf("  %u probes, %u global names, %u exports, %u members, %u symbols: a %llu-byte snapshot\n", loaded.probe_count, loaded.global_names.count,
               loaded.libc.exports.count, loaded.member_count, loaded.link.symbols.count - 1, (unsigned long long)loaded.snapshot_bytes);
        // Another snapshot renamed over the file: the loaded runtime keeps the one it maps.
        snapshot_test_expect(&tally, snapshot_test_write(imported, place, compiler), "a second snapshot written over the first", 0);
        snapshot_test_same_runtime(&tally, imported, &loaded, 1);
        Runtime again;
        const SnapshotStatus second = snapshot_test_load(&again, place, imported->kind, compiler);
        snapshot_test_expect(&tally, second == SNAPSHOT_STATUS_LOADED, "the second loaded", second);
        if (second == SNAPSHOT_STATUS_LOADED)
        {
            snapshot_test_same_runtime(&tally, imported, &again, 2);
            snapshot_test_expect(&tally, again.snapshot_bytes == loaded.snapshot_bytes && memcmp(again.snapshot, loaded.snapshot, sizeof(SnapshotHeader)) == 0,
                                 "the same bytes written twice", 0);
            runtime_release(&again);
        }
        runtime_release(&loaded);
    }
    if (!directory->keep)
    {
        unlink(path);
        rmdir(place);
    }
    return snapshot_test_report(&tally);
}

// ---------------------------------------------------------------------------------------------------------------------
// The links

// Writes a bound link with a group of `lanes` lanes, as a dynamic PIE or, against a static runtime, as a static
// executable or a static PIE by its kind (static_test_write_with), from its atoms' bytes as binding left them (`saved`:
// the TLS relaxation and a static PIE's relaxed loads through the GOT rewrite them).
static bool snapshot_test_write_link(Link* link, const Bind* bind, const Runtime* runtime, const uint8_t* saved, char* path, uint32_t lanes, ExecutableResult* result)
{
    DynamicTestWrite write = { 0 };
    const bool reset = executable_test_reset(link, path);
    bool written = false;
    if (reset && runtime_kind_is_static(runtime->kind))
    {
        executable_test_restore(link, saved);
        written = static_test_write_with(&write, link, bind, runtime, snapshot_test_string(path), lanes, result);
    }
    else if (reset)
    {
        written = dynamic_test_write_with(&write, link, bind, runtime, snapshot_test_string(path), lanes, result);
    }
    return written;
}

// A program bound against a loaded runtime by bind_begin_borrowed, as bind_test_program binds it by bind_begin: the
// driver's binding, whose runtime atoms keep their bytes in the snapshot's mapping (#2546).
static bool snapshot_test_borrowed_program(BindTestProgram* test, const Runtime* runtime, LinkProgramOptions options)
{
    uint64_t name_bytes = 0;
    uint64_t atom_bytes = 0;
    const LinkCapacity extra = bind_capacity(runtime, &name_bytes, &atom_bytes);
    test->arena = arena_reserve(BUSTER_BIND_TEST_BIND_BYTES);
    test->bind = (Bind){ 0 };
    bool result = link_program_generate_begin(&test->program, options, extra, name_bytes, atom_bytes) && test->arena.base != 0;
    result = result && bind_begin_borrowed(&test->bind, &test->program.link, runtime, &test->program.bytes, options.units, &test->arena);
    result = result && link_program_generate_atoms(&test->program);
    result = result && bind_end(&test->bind, &test->program.link);
    result = result && link_program_generate_end(&test->program);
    test->bound = result;
    return result;
}

// Writes a borrowed binding's link with 8 lanes, as snapshot_test_write_link writes the others (a dynamic PIE, a shared
// library, a static executable or a static PIE by the runtime's kind), with the runtime's mapping as
// ExecutableOptions.borrowed, so that the chunks holding its bytes are staged.
static bool snapshot_test_write_borrowed(Link* link, const Bind* bind, const Runtime* runtime, char* path, ExecutableResult* result)
{
    Scratch scratch = scratch_begin(0);
    ExecutableDynamic dynamic = { 0 };
    ExecutableRuntime inputs = { 0 };
    const bool library = runtime->kind == RUNTIME_KIND_SHARED;
    const bool is_static = runtime_kind_is_static(runtime->kind);
    const bool pie = runtime->kind == RUNTIME_KIND_STATIC_PIE;
    const String8 soname = {
        .pointer = BUSTER_DYNAMIC_TEST_SONAME,
        .length = sizeof(BUSTER_DYNAMIC_TEST_SONAME) - 1,
    };
    bool prepared = true;
    if (is_static && pie)
    {
        dynamic_static_pie_inputs(&dynamic, &inputs, runtime, bind);
    }
    else if (is_static)
    {
        dynamic_static_inputs(&inputs, runtime, bind);
    }
    else
    {
        prepared = (library ? dynamic_shared_inputs(&dynamic, runtime, bind, soname, scratch.arena) : dynamic_inputs(&dynamic, runtime, bind, scratch.arena)) &&
                   dynamic_test_gcc_s_inputs(&dynamic, link, bind, runtime);
    }
    DynamicTestWrite write = {
        .link = link,
        .options = {
            .path = snapshot_test_string(path),
            .entry = library ? 0 : dynamic_global(runtime, bind, "_start"),
            .dynamic = !is_static || pie ? &dynamic : 0,
            .runtime = is_static ? &inputs : 0,
            .borrowed = runtime->snapshot,
            .borrowed_bytes = runtime->snapshot_bytes,
        },
    };
    const bool ran = prepared && lane_run(8, dynamic_test_lane_main, &write, 0);
    *result = write.result;
    scratch_end(scratch);
    return ran && write.succeeded;
}

// Binds a program against each runtime and writes it with 1 and 8 lanes, as a dynamic PIE, a static
// executable or a static PIE by the runtimes' kind: the same links, bindings and files.
static void snapshot_test_link(SnapshotTestTally* tally, const ExecutableTestDirectory* directory, const Runtime* imported, const Runtime* loaded, LinkProgramOptions options, const char* name, uint64_t index)
{
    BindTestProgram a;
    BindTestProgram b;
    // Both bound, so that both can be released whatever happens.
    const bool bound_imported = bind_test_program(&a, imported, options);
    const bool bound_loaded = bind_test_program(&b, loaded, options);
    const bool bound = bound_imported && bound_loaded;
    snapshot_test_expect(tally, bound, "the program bound against both", index);
    snapshot_test_expect(tally, bound && bind_test_same_links(&a.program.link, &b.program.link) && bind_test_same_binds(&a.bind, &b.bind), "the same link and binding", index);
    // Against the loaded runtime again, over binding's arena dirtied first (bind_test_dirty).
    BindTestProgram c;
    const bool bound_dirty = bind_test_program_dirtied(&c, loaded, options, bind_test_dirty_bytes(b.arena.length));
    snapshot_test_expect(tally,
                         !bound || (bound_dirty && bind_test_same_links(&b.program.link, &c.program.link) && bind_test_same_binds(&b.bind, &c.bind)),
                         "the loaded runtime's binding over a dirty arena the same", index);
    bind_test_release(&c);
    // Against the loaded runtime with its atoms' bytes borrowed (bind_begin_borrowed, the driver's, #2546): the same
    // link, with its runtime atoms in the snapshot's mapping; written below.
    BindTestProgram d;
    const bool bound_borrowed = snapshot_test_borrowed_program(&d, loaded, options);
    const uintptr_t mapped = (uintptr_t)loaded->snapshot;
    uint64_t borrowed = 0;
    uint64_t copied = 0;
    for (AtomId atom = 1; bound && bound_borrowed && d.program.link.atoms.count == b.program.link.atoms.count && atom < d.program.link.atoms.count; atom += 1)
    {
        borrowed += (uintptr_t)d.program.link.atoms.bytes[atom] - mapped < loaded->snapshot_bytes ? 1 : 0;
        copied += (uintptr_t)b.program.link.atoms.bytes[atom] - mapped < loaded->snapshot_bytes ? 1 : 0;
    }
    snapshot_test_expect(tally, !bound || (bound_borrowed && d.bind.borrow && !b.bind.borrow && bind_test_same_links(&b.program.link, &d.program.link) &&
                                           bind_test_same_binds(&b.bind, &d.bind) && borrowed != 0 && copied == 0),
                         "the borrowed binding the same, its runtime atoms in the mapping", index);
    uint64_t borrowed_names = 0;
    uint64_t copied_names = 0;
    for (NameId name = 1; bound && bound_borrowed && d.program.link.names.count == b.program.link.names.count && name < d.program.link.names.count; name += 1)
    {
        borrowed_names += (uintptr_t)d.program.link.names.bytes[name] - mapped < loaded->snapshot_bytes ? 1 : 0;
        copied_names += (uintptr_t)b.program.link.names.bytes[name] - mapped < loaded->snapshot_bytes ? 1 : 0;
    }
    snapshot_test_expect(tally, !bound || (bound_borrowed && borrowed_names != 0 && copied_names == 0), "block-joined names in the borrowed mapping", index);
    char path_a[BUSTER_EXECUTABLE_TEST_PATH_BYTES];
    char path_b[BUSTER_EXECUTABLE_TEST_PATH_BYTES];
    snapshot_test_path(path_a, directory->path, "imported");
    snapshot_test_path(path_b, directory->path, "loaded");
    Scratch saved = scratch_begin(0);
    const uint8_t* saved_a = bound ? executable_test_save(&a.program.link, saved.arena) : 0;
    const uint8_t* saved_b = bound ? executable_test_save(&b.program.link, saved.arena) : 0;
    snapshot_test_expect(tally, !bound || (saved_a != 0 && saved_b != 0), "room for the atoms' bytes", index);
    const uint32_t lane_counts[] = { 1, 8 };
    for (uint32_t l = 0; bound && saved_a != 0 && saved_b != 0 && l < BUSTER_ARRAY_LENGTH(lane_counts); l += 1)
    {
        Scratch scratch = scratch_begin(saved.arena);
        ExecutableResult written_a;
        ExecutableResult written_b;
        const bool written = snapshot_test_write_link(&a.program.link, &a.bind, imported, saved_a, path_a, lane_counts[l], &written_a) &&
                             snapshot_test_write_link(&b.program.link, &b.bind, loaded, saved_b, path_b, lane_counts[l], &written_b);
        snapshot_test_expect(tally, written, name, lane_counts[l]);
        const String8 file_a = written ? executable_test_read(scratch.arena, path_a) : (String8){ 0 };
        const String8 file_b = written ? executable_test_read(scratch.arena, path_b) : (String8){ 0 };
        snapshot_test_expect(tally, written && file_a.pointer != 0 && file_a.length == file_b.length && memcmp(file_a.pointer, file_b.pointer, file_a.length) == 0,
                             "the same executable", index * 2 + l);
        snapshot_test_expect(tally, written && executable_test_runs(path_b, b.program.output, BUSTER_LINK_PROGRAM_OUTPUT_BYTES), "the loaded runtime's executable runs",
                             index * 2 + l);
        scratch_end(scratch);
    }
    scratch_end(saved);
    // The borrowed binding written once with 8 lanes, the chunks that hold borrowed bytes staged
    // (ExecutableOptions.borrowed): the copies' executable, and the mapping as it was.
    Scratch mapping = scratch_begin(0);
    uint8_t* before = bound && bound_borrowed ? arena_push(mapping.arena, loaded->snapshot_bytes, 64) : 0;
    if (before != 0)
    {
        memcpy(before, loaded->snapshot, loaded->snapshot_bytes);
    }
    ExecutableResult written_d;
    // A file of its own, written afresh.
    unlink(path_a);
    const bool written_borrowed = before != 0 && snapshot_test_write_borrowed(&d.program.link, &d.bind, loaded, path_a, &written_d);
    const String8 file_b = written_borrowed ? executable_test_read(mapping.arena, path_b) : (String8){ 0 };
    const String8 file_d = written_borrowed ? executable_test_read(mapping.arena, path_a) : (String8){ 0 };
    snapshot_test_expect(tally, !bound || (written_borrowed && file_d.pointer != 0 && file_b.pointer != 0 && file_d.length == file_b.length &&
                                           memcmp(file_d.pointer, file_b.pointer, file_d.length) == 0),
                         "the borrowed binding's executable the same", index);
    snapshot_test_expect(tally, !bound || (before != 0 && memcmp(before, loaded->snapshot, loaded->snapshot_bytes) == 0), "the borrowed binding's write left the mapping",
                         index);
    scratch_end(mapping);
    bind_test_release(&d);
    if (!directory->keep)
    {
        unlink(path_a);
        unlink(path_b);
    }
    bind_test_release(&a);
    bind_test_release(&b);
}

// test-bind's loader case (main reads _r_debug and __libc_stack_end, which only the loader exports) bound against a
// dynamic PIE's imported runtime and its loaded one: the same links and bindings, and the loaded
// runtime's executable runs with the case's status.
static void snapshot_test_loader_case(SnapshotTestTally* tally, const ExecutableTestDirectory* directory, const Runtime* imported, const Runtime* loaded)
{
    {
        BindTestCaseProgram a;
        BindTestCaseProgram b;
        bind_test_case_program(&a, imported, BIND_TEST_CASE_LOADER, true);
        bind_test_case_program(&b, loaded, BIND_TEST_CASE_LOADER, true);
        const bool bound = a.bound && b.bound;
        snapshot_test_expect(tally, bound && bind_test_same_links(&a.test.link, &b.test.link) && bind_test_same_binds(&a.test.bind, &b.test.bind),
                             "the loader's case: the same link and binding", 0);
        char program[BUSTER_EXECUTABLE_TEST_PATH_BYTES];
        snapshot_test_path(program, directory->path, "loader");
        Scratch scratch = scratch_begin(0);
        const uint8_t* saved = bound ? executable_test_save(&b.test.link, scratch.arena) : 0;
        ExecutableResult result;
        const bool written = saved != 0 && snapshot_test_write_link(&b.test.link, &b.test.bind, loaded, saved, program, 1, &result);
        uint8_t output[BUSTER_EXECUTABLE_TEST_OUTPUT_BYTES];
        uint64_t length = 0;
        int status = -1;
        const bool ran = written && executable_test_run(program, output, &length, &status);
        snapshot_test_expect(tally, ran && WIFEXITED(status) && WEXITSTATUS(status) == bind_test_cases[BIND_TEST_CASE_LOADER].status,
                             "the loader's case runs with its status", 0);
        scratch_end(scratch);
        if (!directory->keep)
        {
            unlink(program);
        }
        bind_test_link_end(&a.test);
        bind_test_link_end(&b.test);
    }
}

// The links of programs bound against the imported runtime and against its snapshot loaded, as the check `check`, in a
// directory of its own, `name`.
static bool snapshot_test_links(const ExecutableTestDirectory* directory, const Runtime* imported, const RuntimeProbe* compiler, uint64_t seed, uint32_t functions,
                                const char* check, const char* name)
{
    SnapshotTestTally tally = {
        .check = check,
    };
    char place[BUSTER_EXECUTABLE_TEST_PATH_BYTES];
    snapshot_test_path(place, directory->path, name);
    Runtime loaded;
    const bool written = snapshot_test_write(imported, place, compiler);
    const SnapshotStatus status = written ? snapshot_test_load(&loaded, place, imported->kind, compiler) : SNAPSHOT_STATUS_MISSING;
    snapshot_test_expect(&tally, status == SNAPSHOT_STATUS_LOADED, "the snapshot loaded", status);
    LinkProgramOptions options[BUSTER_LINK_TEST_PROGRAMS + 1];
    link_test_program_options(options, seed, functions);
    options[BUSTER_LINK_TEST_PROGRAMS] = options[5];
    options[BUSTER_LINK_TEST_PROGRAMS].seed = seed + BUSTER_LINK_TEST_PROGRAMS;
    options[BUSTER_LINK_TEST_PROGRAMS].functions = functions;
    uint32_t linked = 0;
    for (uint32_t i = 0; status == SNAPSHOT_STATUS_LOADED && i <= BUSTER_LINK_TEST_PROGRAMS; i += 1)
    {
        const char* name = i == BUSTER_LINK_TEST_PROGRAMS ? "calling libc, --functions workers" : link_test_program_names[i];
        if (options[i].libc)
        {
            snapshot_test_link(&tally, directory, imported, &loaded, options[i], name, i);
            linked += 1;
        }
    }
    if (status == SNAPSHOT_STATUS_LOADED && runtime_kind_is_static(imported->kind))
    {
        // A single application unit exercises the driver's checked ranges. Its own relocations
        // must still be checked even when the runtime immediately before and after it is certified.
        LinkProgramOptions one = options[5];
        one.units = 1;
        BindTestProgram single;
        const bool bound = snapshot_test_borrowed_program(&single, &loaded, one);
        Link* link = &single.program.link;
        const bool checked = bound && single.bind.checked_count != 0 && bind_check_link(&single.bind, link) == LINK_ERROR_NONE;
        snapshot_test_expect(&tally, checked, "single-unit runtime ranges checked", 0);
        bool compared = false;
        for (AtomId atom = 1; checked && !compared && atom < link->atoms.count; atom += 1)
        {
            if (link->atoms.unit[atom] == 0 && link->atoms.fixup_count[atom] != 0)
            {
                const uint32_t fixup = link->atoms.fixup_begin[atom];
                const SymbolId saved = link->fixups.target[fixup];
                link->fixups.target[fixup] = link->symbols.count;
                const LinkError complete = link_check(link);
                link->error = LINK_ERROR_NONE;
                const LinkError ranged = bind_check_link(&single.bind, link);
                link->fixups.target[fixup] = saved;
                link->error = LINK_ERROR_NONE;
                compared = complete != LINK_ERROR_NONE && ranged == complete;
                break;
            }
        }
        snapshot_test_expect(&tally, compared, "the application fixup diagnosed through the runtime ranges", 0);
        // A runtime target can change class when the application supplies a definition. Choose a
        // global used only by certified relocations, so the ordinary application checks cannot mask
        // a missed recheck of the runtime's global binding facts.
        Scratch scratch = scratch_begin(NULL);
        uint8_t* outside = checked ? arena_push(scratch.arena, link->symbols.count, 1) : NULL;
        bool mismatch = false;
        if (outside != NULL)
        {
            memset(outside, 0, link->symbols.count);
            uint32_t range = 0;
            for (FixupId f = 1; f < link->fixups.count; f += 1)
            {
                while (range < single.bind.checked_count && single.bind.checked_ranges[range].fixup_end <= f)
                {
                    range += 1;
                }
                if (range == single.bind.checked_count || f < single.bind.checked_ranges[range].fixup_begin)
                {
                    outside[link->fixups.target[f]] = 1;
                }
            }
            for (FixupId f = 1; !mismatch && f < link->fixups.count; f += 1)
            {
                const SymbolId target = link->fixups.target[f];
                const uint8_t flags = link->symbols.flags[target];
                const uint8_t kind = link->fixups.kind[f] & BUSTER_LINK_FIXUP_KIND;
                if (outside[target] != 0 || (flags & BUSTER_LINK_SYMBOL_BINDING) == BUSTER_LINK_SYMBOL_LOCAL ||
                    (flags & BUSTER_LINK_SYMBOL_TYPE) == BUSTER_LINK_SYMBOL_TLS || kind == BUSTER_LINK_FIXUP_SIZE32 || kind == BUSTER_LINK_FIXUP_SIZE64)
                {
                    continue;
                }
                const AtomId atom = link->symbols.atom[target];
                const uint8_t source = link->symbols.source[target];
                link->symbols.atom[target] = 0;
                link->symbols.source[target] = BUSTER_LINK_SOURCE_RUNTIME_ARCHIVE;
                link->symbols.flags[target] = (uint8_t)((flags & ~BUSTER_LINK_SYMBOL_TYPE) | BUSTER_LINK_SYMBOL_TLS);
                const LinkError complete = link_check(link);
                link->error = LINK_ERROR_NONE;
                const LinkError ranged = bind_check_link(&single.bind, link);
                mismatch = complete == LINK_ERROR_BINDING && ranged == complete;
                link->symbols.flags[target] = flags;
                link->symbols.source[target] = source;
                link->symbols.atom[target] = atom;
                link->error = LINK_ERROR_NONE;
                break;
            }
        }
        scratch_end(scratch);
        snapshot_test_expect(&tally, mismatch, "a changed global TLS class invalidates the runtime check", 0);
        bind_test_release(&single);
    }
    if (status == SNAPSHOT_STATUS_LOADED && imported->kind == RUNTIME_KIND_DYNAMIC)
    {
        snapshot_test_loader_case(&tally, directory, imported, &loaded);
    }
    printf("  %u programs bound and written against both runtimes\n", linked);
    if (status == SNAPSHOT_STATUS_LOADED)
    {
        runtime_release(&loaded);
    }
    char path[BUSTER_EXECUTABLE_TEST_PATH_BYTES];
    snapshot_test_path(path, place, snapshot_name(imported->kind));
    if (!directory->keep)
    {
        unlink(path);
        rmdir(place);
    }
    return snapshot_test_report(&tally);
}

// ---------------------------------------------------------------------------------------------------------------------
// Opening

// The number of entries in a directory, but . and ..; and whether one of them is named `name`.
static uint32_t snapshot_test_entries(const char* directory, const char* name, bool* found)
{
    uint32_t result = 0;
    DIR* entries = opendir(directory);
    *found = false;
    for (struct dirent* entry = entries != 0 ? readdir(entries) : 0; entry != 0; entry = readdir(entries))
    {
        const bool dots = strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0;
        result += dots ? 0 : 1;
        *found = *found || strcmp(entry->d_name, name) == 0;
    }
    if (entries != 0)
    {
        closedir(entries);
    }
    return result;
}

static bool snapshot_test_opening(const ExecutableTestDirectory* directory, const Runtime* imported, const RuntimeProbe* compiler)
{
    SnapshotTestTally tally = {
        .check = "opening",
    };
    // A directory two levels below one that exists: runtime_open makes both.
    char parent[BUSTER_EXECUTABLE_TEST_PATH_BYTES];
    char place[BUSTER_EXECUTABLE_TEST_PATH_BYTES];
    snapshot_test_path(parent, directory->path, "opening");
    snapshot_test_path(place, parent, "cache");
    for (uint32_t round = 0; round < 2; round += 1)
    {
        Runtime runtime;
        const SnapshotResult result = runtime_open_as(&runtime, place, RUNTIME_KIND_DYNAMIC, compiler);
        const SnapshotStatus expected = round == 0 ? SNAPSHOT_STATUS_MISSING : SNAPSHOT_STATUS_LOADED;
        snapshot_test_expect(&tally, result.status == expected && result.error == RUNTIME_ERROR_NONE, round == 0 ? "imported, with no snapshot" : "loaded, the second time",
                             result.status);
        snapshot_test_expect(&tally, round == 1 || result.written, "the snapshot written", round);
        if (result.error == RUNTIME_ERROR_NONE)
        {
            if (round == 1)
            {
                snapshot_test_same_runtime(&tally, imported, &runtime, round);
            }
            runtime_release(&runtime);
        }
    }
    struct stat status;
    snapshot_test_expect(&tally, stat(place, &status) == 0 && S_ISDIR(status.st_mode) && (status.st_mode & 0077) == 0, "the directory made, private", 0);
    snapshot_test_expect(&tally, stat(parent, &status) == 0 && S_ISDIR(status.st_mode) && (status.st_mode & 0077) == 0, "the one above it made, private", 0);
    bool named = false;
    snapshot_test_expect(&tally, snapshot_test_entries(place, BUSTER_SNAPSHOT_NAME, &named) == 1 && named, "only the snapshot in it", 0);
    // Without a directory or an identity: imported, and nothing written.
    char none[BUSTER_EXECUTABLE_TEST_PATH_BYTES];
    snapshot_test_path(none, directory->path, "opening-none");
    for (uint32_t way = 0; way < 2; way += 1)
    {
        Runtime runtime;
        const SnapshotResult result = runtime_open_as(&runtime, way == 0 ? 0 : none, RUNTIME_KIND_DYNAMIC, way == 0 ? compiler : 0);
        snapshot_test_expect(&tally, result.status == SNAPSHOT_STATUS_MISSING && result.error == RUNTIME_ERROR_NONE && !result.written, "imported, nothing written", way);
        if (result.error == RUNTIME_ERROR_NONE)
        {
            runtime_release(&runtime);
        }
    }
    snapshot_test_expect(&tally, stat(none, &status) != 0, "no directory made without an identity", 0);
    // A directory under a regular file can't be made: the runtime is still imported, and the failure named.
    char file[BUSTER_EXECUTABLE_TEST_PATH_BYTES];
    char under[BUSTER_EXECUTABLE_TEST_PATH_BYTES];
    snapshot_test_path(file, directory->path, "opening-file");
    snapshot_test_path(under, file, "cache");
    const int created = open(file, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (created >= 0)
    {
        close(created);
    }
    Runtime runtime;
    const SnapshotResult result = runtime_open_as(&runtime, under, RUNTIME_KIND_DYNAMIC, compiler);
    snapshot_test_expect(&tally, result.error == RUNTIME_ERROR_NONE && !result.written && result.call != 0 && strcmp(result.call, "mkdir") == 0 && result.system_error == ENOTDIR,
                         "imported, the directory not made", 0);
    if (result.error == RUNTIME_ERROR_NONE)
    {
        runtime_release(&runtime);
    }
    if (!directory->keep)
    {
        char path[BUSTER_EXECUTABLE_TEST_PATH_BYTES];
        snapshot_test_path(path, place, BUSTER_SNAPSHOT_NAME);
        unlink(path);
        rmdir(place);
        rmdir(parent);
        unlink(file);
    }
    return snapshot_test_report(&tally);
}

// ---------------------------------------------------------------------------------------------------------------------
// Staleness
//
// The import's probes are of the system's files, which the test can't change; so each case copies the imported runtime
// with probes of the test's own files added, writes its snapshot, changes one of the files and loads it again.

typedef enum SnapshotTestChange
{
    SNAPSHOT_TEST_REWRITTEN,
    SNAPSHOT_TEST_MODE,
    SNAPSHOT_TEST_RENAMED,
    SNAPSHOT_TEST_REMOVED,
    SNAPSHOT_TEST_CREATED,
    SNAPSHOT_TEST_ADDED,
    SNAPSHOT_TEST_TIMES,
    SNAPSHOT_TEST_COMPILER,
    SNAPSHOT_TEST_CHANGES,
} SnapshotTestChange;

static const char* const snapshot_test_change_names[SNAPSHOT_TEST_CHANGES] = {
    [SNAPSHOT_TEST_REWRITTEN] = "a file rewritten in place to the same size",
    [SNAPSHOT_TEST_MODE] = "a file's mode changed",
    [SNAPSHOT_TEST_RENAMED] = "a file replaced by a rename",
    [SNAPSHOT_TEST_REMOVED] = "a file removed",
    [SNAPSHOT_TEST_CREATED] = "a file created where a probe found none",
    [SNAPSHOT_TEST_ADDED] = "a file added to a probed directory",
    [SNAPSHOT_TEST_TIMES] = "a file written to with its times put back",
    [SNAPSHOT_TEST_COMPILER] = "another executable's snapshot",
};

static bool snapshot_test_put(const char* path, const char* text)
{
    const int file = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    const uint64_t length = strlen(text);
    const bool result = file >= 0 && write(file, text, length) == (ssize_t)length;
    if (file >= 0)
    {
        close(file);
    }
    return result;
}

// The test's files for a case: `file` (found), `absent` (not there) and `directory` (found, empty), under `place`.
static bool snapshot_test_files(const char* place, char* file, char* absent, char* directory)
{
    snapshot_test_path(file, place, "file");
    snapshot_test_path(absent, place, "absent");
    snapshot_test_path(directory, place, "directory");
    return mkdir(place, 0700) == 0 && snapshot_test_put(file, "the probed file") && mkdir(directory, 0700) == 0;
}

static bool snapshot_test_change(SnapshotTestChange change, const char* place, const char* file, const char* absent, const char* directory)
{
    bool result = true;
    char other[BUSTER_EXECUTABLE_TEST_PATH_BYTES];
    snapshot_test_path(other, place, "other");
    struct stat before;
    switch (change)
    {
    case SNAPSHOT_TEST_REWRITTEN:
        result = snapshot_test_put(file, "the changed file");
        break;
    case SNAPSHOT_TEST_MODE:
        result = chmod(file, 0600) == 0;
        break;
    case SNAPSHOT_TEST_RENAMED:
        result = snapshot_test_put(other, "the probed file") && rename(other, file) == 0;
        break;
    case SNAPSHOT_TEST_REMOVED:
        result = unlink(file) == 0;
        break;
    case SNAPSHOT_TEST_CREATED:
        result = snapshot_test_put(absent, "a new file");
        break;
    case SNAPSHOT_TEST_ADDED:
        snapshot_test_path(other, directory, "added");
        result = snapshot_test_put(other, "a new file");
        break;
    case SNAPSHOT_TEST_TIMES:
    {
        result = stat(file, &before) == 0 && snapshot_test_put(file, "the probed file");
        const struct timespec times[2] = { before.st_atim, before.st_mtim };
        result = result && utimensat(AT_FDCWD, file, times, 0) == 0;
        break;
    }
    case SNAPSHOT_TEST_COMPILER:
    case SNAPSHOT_TEST_CHANGES:
        break;
    }
    return result;
}

// Removes a case's files, whichever are there.
static void snapshot_test_clean(const char* place, const char* file, const char* absent, const char* directory)
{
    char path[BUSTER_EXECUTABLE_TEST_PATH_BYTES];
    snapshot_test_path(path, directory, "added");
    unlink(path);
    rmdir(directory);
    unlink(file);
    unlink(absent);
    snapshot_test_path(path, place, "other");
    unlink(path);
    snapshot_test_path(path, place, BUSTER_SNAPSHOT_NAME);
    unlink(path);
    rmdir(place);
}

static bool snapshot_test_staleness(const ExecutableTestDirectory* directory, const Runtime* imported, const RuntimeProbe* compiler)
{
    SnapshotTestTally tally = {
        .check = "staleness",
    };
    for (uint32_t change = 0; change < SNAPSHOT_TEST_CHANGES; change += 1)
    {
        char place[BUSTER_EXECUTABLE_TEST_PATH_BYTES];
        char file[BUSTER_EXECUTABLE_TEST_PATH_BYTES];
        char absent[BUSTER_EXECUTABLE_TEST_PATH_BYTES];
        char probed[BUSTER_EXECUTABLE_TEST_PATH_BYTES];
        char name[64];
        snprintf(name, sizeof(name), "stale-%u", change);
        snapshot_test_path(place, directory->path, name);
        const bool made = snapshot_test_files(place, file, absent, probed);
        snapshot_test_expect(&tally, made, "the case's files", change);
        // The imported runtime with three probes of the case's files after its own, in a copy of its probes.
        Runtime runtime = *imported;
        RuntimeProbe probes[BUSTER_RUNTIME_MAX_PROBES];
        memcpy(probes, imported->probes, imported->probe_count * sizeof(RuntimeProbe));
        runtime.probes = probes;
        runtime.probe_capacity = BUSTER_RUNTIME_MAX_PROBES;
        const String8 paths[3] = { { file, strlen(file) }, { absent, strlen(absent) }, { probed, strlen(probed) } };
        const bool directories[3] = { false, false, true };
        for (uint32_t p = 0; p < 3 && runtime.probe_count < runtime.probe_capacity; p += 1)
        {
            struct stat status;
            RuntimeProbe* probe = &runtime.probes[runtime.probe_count];
            *probe = (RuntimeProbe){
                .path = paths[p],
                .directory = directories[p],
            };
            if (stat(paths[p].pointer, &status) == 0 && (directories[p] ? S_ISDIR(status.st_mode) : S_ISREG(status.st_mode)))
            {
                runtime_identify(probe, &status);
            }
            runtime.probe_count += 1;
        }
        // Another executable's snapshot: its identity's inode one more than this one's.
        RuntimeProbe writer = *compiler;
        writer.inode += change == SNAPSHOT_TEST_COMPILER ? 1 : 0;
        const bool written = made && snapshot_test_write(&runtime, place, &writer);
        Runtime loaded;
        const SnapshotStatus first = written ? snapshot_test_load(&loaded, place, RUNTIME_KIND_DYNAMIC, &writer) : SNAPSHOT_STATUS_MISSING;
        snapshot_test_expect(&tally, first == SNAPSHOT_STATUS_LOADED, "loaded before the change", change);
        if (first == SNAPSHOT_STATUS_LOADED)
        {
            snapshot_test_expect(&tally, loaded.probe_count == runtime.probe_count && runtime_probes_current(&loaded), "the case's probes in it", change);
            runtime_release(&loaded);
        }
        snapshot_test_expect(&tally, snapshot_test_change(change, place, file, absent, probed), snapshot_test_change_names[change], change);
        const SnapshotStatus second = written ? snapshot_test_load(&loaded, place, RUNTIME_KIND_DYNAMIC, compiler) : SNAPSHOT_STATUS_MISSING;
        snapshot_test_expect(&tally, second == SNAPSHOT_STATUS_STALE, snapshot_test_change_names[change], second);
        if (second == SNAPSHOT_STATUS_LOADED)
        {
            runtime_release(&loaded);
        }
        // runtime_open imports the runtime and writes a snapshot of its own probes, which loads.
        Runtime opened;
        const SnapshotResult result = runtime_open_as(&opened, place, RUNTIME_KIND_DYNAMIC, compiler);
        snapshot_test_expect(&tally, result.status == SNAPSHOT_STATUS_STALE && result.error == RUNTIME_ERROR_NONE && result.written, "imported again, and written", result.status);
        if (result.error == RUNTIME_ERROR_NONE)
        {
            runtime_release(&opened);
        }
        const SnapshotStatus third = snapshot_test_load(&loaded, place, RUNTIME_KIND_DYNAMIC, compiler);
        snapshot_test_expect(&tally, third == SNAPSHOT_STATUS_LOADED, "the new snapshot loaded", third);
        if (third == SNAPSHOT_STATUS_LOADED)
        {
            runtime_release(&loaded);
        }
        if (!directory->keep)
        {
            snapshot_test_clean(place, file, absent, probed);
        }
    }
    return snapshot_test_report(&tally);
}

// ---------------------------------------------------------------------------------------------------------------------
// Invalid files

// A stale optional-library probe must leave a no-use or weak-only link alone. Strong imports, archive members and
// unresolved names (including a shared library's permitted undefined names) must request the caller's normal retry.
// A needed named library can force GCC retention without a direct GCC import or a version need. Its unversioned
// strong reference and lack of DT_NEEDED must reach bind_end's runtime_needed check, not an earlier deferred check.
static void snapshot_test_deferred_dependency(SnapshotTestTally* tally, const Runtime* runtime, bool stale, const char* directory)
{
    if (runtime->gcc_s.exports.count != 0)
    {
        Scratch scratch = scratch_begin(0);
        const BindTestLibraryFile file = { "buster_deferred", "libbuster_deferred.so", "deferred_entry", "_Unwind_Backtrace", 0, 0 };
        const bool written = bind_test_write_library(directory, &file, scratch.arena);
        const String8 name = { .pointer = (char*)file.name, .length = strlen(file.name) };
        const String8 place = { .pointer = (char*)directory, .length = strlen(directory) };
        RuntimeLibraries libraries = { 0 };
        const RuntimeError error = written ? runtime_libraries_import(&libraries, runtime, &name, 1, &place, 1) : RUNTIME_ERROR_IMPORT;
        snapshot_test_expect(tally, error == RUNTIME_ERROR_NONE && libraries.count == 1 && libraries.needs[0].count == 0,
                             "an unversioned named dependency imported", 0);
        if (error == RUNTIME_ERROR_NONE)
        {
            BindTestLink test;
            const bool initialized = bind_test_link_begin(&test, runtime, bind_test_room(runtime));
            const SymbolId main = initialized ? bind_test_symbol(&test, "main", BUSTER_LINK_SYMBOL_GLOBAL | BUSTER_LINK_SYMBOL_FUNCTION, BUSTER_LINK_SOURCE_PROGRAM) : 0;
            const SymbolId entry = main != 0 ? bind_test_symbol(&test, file.export, BUSTER_LINK_SYMBOL_GLOBAL, BUSTER_LINK_SOURCE_NONE) : 0;
            const bool begun = entry != 0 && bind_begin(&test.bind, &test.link, runtime, &test.bytes, 1, &test.arena) && bind_test_define(&test, main);
            snapshot_test_expect(tally, begun && !test.bind.deferred_checked, "the named reference hasn't checked GCC at bind_begin", 0);
            test.bind.libraries = &libraries;
            const bool ended = begun && bind_end(&test.bind, &test.link);
            snapshot_test_expect(tally, begun && ended == !stale && test.bind.error == (stale ? BIND_ERROR_SNAPSHOT : BIND_ERROR_NONE) &&
                                         test.bind.libraries_needed == 1 && (test.bind.runtime_needed & BUSTER_BIND_NEEDS_GCC_S) != 0 &&
                                         test.bind.deferred_checked && test.bind.gcc_s_needed,
                                 "a named dependency checks stale GCC before forced retention; the retry retains it", 0);
            bind_test_link_end(&test);
        }
        runtime_libraries_release(&libraries);
        char file_path[BUSTER_EXECUTABLE_TEST_PATH_BYTES];
        snprintf(file_path, sizeof(file_path), "%s/lib%s.so", directory, file.name);
        unlink(file_path);
        scratch_end(scratch);
    }
}

static void snapshot_test_deferred_bind(SnapshotTestTally* tally, const Runtime* runtime, bool stale, const char* directory)
{
    snapshot_test_deferred_dependency(tally, runtime, stale, directory);
    if (runtime->gcc_s.version_count != 0)
    {
        const ImportVersion* version = &runtime->gcc_s.versions[0];
        String8 name = version->name;
        String8 file = runtime->gcc_s.soname;
        uint32_t hash = version->hash;
        bool weak = false;
        RuntimeLibraries libraries = { .count = 1 };
        libraries.libraries[0].soname = snapshot_test_string("libdeferred-test.so");
        libraries.needs[0] = (RuntimeVersionNeeds){
            .name = &name,
            .hash = &hash,
            .weak = &weak,
            .file = &file,
            .count = 1,
        };
        Bind bind = {
            .runtime = runtime,
            .libraries = &libraries,
        };
        bind_library_versions(&bind, 1);
        snapshot_test_expect(tally, bind.error == (stale ? BIND_ERROR_SNAPSHOT : BIND_ERROR_NONE), "a needed library's version checks deferred probes", 0);
    }
    static const char* const names[] = { 0, "_Unwind_Backtrace", "_Unwind_Backtrace", "__splitstack_getcontext", "buster_new_unwinder", "buster_new_unwinder" };
    for (uint32_t c = 0; c < BUSTER_ARRAY_LENGTH(names); c += 1)
    {
        BindTestLink test;
        const bool initialized = bind_test_link_begin(&test, runtime, bind_test_room(runtime));
        const SymbolId main = initialized ? bind_test_symbol(&test, "main", BUSTER_LINK_SYMBOL_GLOBAL | BUSTER_LINK_SYMBOL_FUNCTION, BUSTER_LINK_SOURCE_PROGRAM) : 0;
        const bool weak = c == 1;
        const uint8_t flags = (weak ? BUSTER_LINK_SYMBOL_WEAK : BUSTER_LINK_SYMBOL_GLOBAL) | BUSTER_LINK_SYMBOL_NOTYPE;
        SymbolId reference = initialized && names[c] != 0 && c != 5 ? bind_test_symbol(&test, names[c], flags, BUSTER_LINK_SOURCE_NONE) : 0;
        bool built = main != 0 && bind_test_define(&test, main) && (names[c] == 0 || c == 5 || reference != 0);
        const bool begun = built && bind_begin(&test.bind, &test.link, runtime, &test.bytes, 1, &test.arena);
        if (begun && c == 5)
        {
            reference = bind_test_symbol(&test, names[c], flags, BUSTER_LINK_SOURCE_NONE);
            built = reference != 0;
        }
        const bool ended = begun && built && bind_end(&test.bind, &test.link);
        const bool no_use = c <= 1;
        const bool expected = no_use || (!stale && (c <= 3 ? runtime->gcc_s.exports.count != 0 : runtime->kind == RUNTIME_KIND_SHARED));
        snapshot_test_expect(tally, built && ended == expected, "the deferred link's result", c);
        if (stale && !no_use)
        {
            snapshot_test_expect(tally, test.bind.error == BIND_ERROR_SNAPSHOT && test.bind.deferred_checked, "a dependent link asks to re-import", c);
        }
        if (no_use)
        {
            snapshot_test_expect(tally, !test.bind.deferred_checked, "a no-use link never checks deferred probes", c);
            snapshot_test_expect(tally, c == 0 || (reference != 0 && test.link.symbols.source[reference] == BUSTER_LINK_SOURCE_NONE && test.link.symbols.version[reference] == 0),
                                 "a weak-only unwinder stays unbound", c);
        }
        bind_test_link_end(&test);
    }
}

static bool snapshot_test_deferred(const ExecutableTestDirectory* directory, const Runtime* imported, const RuntimeProbe* compiler)
{
    SnapshotTestTally tally = { .check = "deferred probes" };
    // Both a changed existing file and a newly installed library. The latter snapshot has no libgcc_s exports, so an
    // undefined-name failure must also check the deferred search and request a retry.
    for (uint32_t missing = 0; missing < 2; missing += 1)
    {
        char place[BUSTER_EXECUTABLE_TEST_PATH_BYTES];
        char file[BUSTER_EXECUTABLE_TEST_PATH_BYTES];
        char path[BUSTER_EXECUTABLE_TEST_PATH_BYTES];
        char name[64];
        snprintf(name, sizeof(name), "deferred-%u-%u", (unsigned)imported->kind, missing);
        snapshot_test_path(place, directory->path, name);
        snapshot_test_path(file, place, "optional-library");
        snapshot_test_path(path, place, snapshot_name(imported->kind));
        Scratch scratch = scratch_begin(0);
        Runtime runtime = *imported;
        bool built = mkdir(place, 0700) == 0 && (missing || snapshot_test_put(file, "before"));
        built = built && (!missing || bind_test_without_gcc_s(&runtime, imported, scratch.arena));
        RuntimeProbe probes[BUSTER_RUNTIME_MAX_PROBES];
        memcpy(probes, imported->probes, imported->probe_count * sizeof(RuntimeProbe));
        runtime.probes = probes;
        runtime.probe_capacity = BUSTER_RUNTIME_MAX_PROBES;
        const uint32_t probe = runtime.probe_count;
        built = built && runtime.probe_count < runtime.probe_capacity;
        if (built)
        {
            runtime_probe(&runtime, file, false);
            runtime.probes[probe].deferred = true;
        }
        const bool written = built && snapshot_test_write(&runtime, place, compiler);
        snapshot_test_expect(&tally, written && snapshot_test_put(file, "after a library update"), "the optional path changed after writing", missing);
        Runtime loaded;
        const SnapshotStatus status = written ? snapshot_test_load(&loaded, place, imported->kind, compiler) : SNAPSHOT_STATUS_MISSING;
        snapshot_test_expect(&tally, status == SNAPSHOT_STATUS_LOADED, "a stale optional path doesn't stale the load", missing);
        if (status == SNAPSHOT_STATUS_LOADED)
        {
            snapshot_test_expect(&tally, loaded.probes[probe].deferred && runtime_probes_current(&loaded) && !runtime_deferred_probes_current(&loaded),
                                 "only deferred validation sees the change", missing);
            snapshot_test_deferred_bind(&tally, &loaded, true, place);
            runtime_release(&loaded);
        }
        snapshot_test_expect(&tally, snapshot_discard(place, imported->kind), "the caller discards the stale snapshot", missing);
        Runtime opened;
        const SnapshotResult result = runtime_open_as(&opened, place, imported->kind, compiler);
        snapshot_test_expect(&tally, result.status == SNAPSHOT_STATUS_MISSING && result.error == RUNTIME_ERROR_NONE && result.written, "the retry imports and writes", missing);
        if (result.error == RUNTIME_ERROR_NONE)
        {
            snapshot_test_deferred_bind(&tally, &opened, false, place);
            runtime_release(&opened);
        }
        scratch_end(scratch);
        if (!directory->keep)
        {
            unlink(file);
            unlink(path);
            rmdir(place);
        }
    }
    return snapshot_test_report(&tally);
}
#endif
// Writes `count` bytes at `offset` of the file, all of them.
static bool snapshot_test_pwrite(int file, const uint8_t* bytes, uint64_t count, uint64_t offset)
{
    uint64_t done = 0;
    bool result = true;
    while (result && done < count)
    {
        const ssize_t written = pwrite(file, bytes + done, count - done, (off_t)(offset + done));
        result = written > 0;
        done += result ? (uint64_t)written : 0;
    }
    return result;
}
#if !defined(BUSTER_UNIT) || BUSTER_UNIT == BUSTER_UNIT_EXECUTABLE
// Changes the file, which holds the snapshot `good`, in place into a damaged copy of it: its first `length` bytes and
// `extra` zeros after them, with the byte at `flip` (if it is below length) changed; or with `repair`, that copy back
// into `good`. Each writes only what differs, so that a case of a static runtime's 9 MB snapshot costs its damage, not
// the file.
static bool snapshot_test_edit(int file, String8 good, uint64_t length, uint64_t extra, uint64_t flip, bool repair)
{
    static const uint8_t zeros[64] = { 0 };
    const uint8_t* bytes = (const uint8_t*)good.pointer;
    const uint8_t changed = flip < length ? (uint8_t)(bytes[flip] ^ 0x5a) : 0;
    bool result = flip >= length || snapshot_test_pwrite(file, repair ? bytes + flip : &changed, 1, flip);
    if (length < good.length)
    {
        result = result && (repair ? snapshot_test_pwrite(file, bytes + length, good.length - length, length) : ftruncate(file, (off_t)length) == 0);
    }
    if (extra != 0)
    {
        result = result && (repair ? ftruncate(file, (off_t)good.length) == 0 : snapshot_test_pwrite(file, zeros, extra, good.length));
    }
    return result;
}

// runtime_open of a kind's runtime in a child, which an alarm ends if it blocks: whether it ended in time, having
// imported the runtime and, with `refused`, failed to rename the snapshot over what is at its path, or otherwise
// written it.
static bool snapshot_test_open_child(const char* place, RuntimeKind kind, const RuntimeProbe* compiler, bool refused)
{
    fflush(stdout);
    const pid_t child = fork();
    if (child == 0)
    {
        alarm(BUSTER_SNAPSHOT_TEST_SECONDS);
        Runtime runtime;
        const SnapshotResult result = runtime_open_as(&runtime, place, kind, compiler);
        const bool imported = result.status == SNAPSHOT_STATUS_MISSING && result.error == RUNTIME_ERROR_NONE;
        const bool written = refused ? !result.written && result.call != 0 && strcmp(result.call, "rename") == 0 : result.written;
        _exit(imported && written ? 0 : 1);
    }
    int status = 0;
    return child > 0 && waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

// The imported runtime's snapshot, of its kind, damaged in each way below, as the check `check` in a directory of its
// own, `name`. The damaged copies are made in place over the snapshot (snapshot_test_edit) and repaired after each
// load.
static bool snapshot_test_invalid(const ExecutableTestDirectory* directory, const Runtime* imported, const RuntimeProbe* compiler, const char* check, const char* name)
{
    SnapshotTestTally tally = {
        .check = check,
    };
    const RuntimeKind kind = imported->kind;
    char place[BUSTER_EXECUTABLE_TEST_PATH_BYTES];
    char path[BUSTER_EXECUTABLE_TEST_PATH_BYTES];
    snapshot_test_path(place, directory->path, name);
    snapshot_test_path(path, place, snapshot_name(kind));
    Scratch scratch = scratch_begin(0);
    const bool written = snapshot_test_write(imported, place, compiler);
    const String8 good = written ? executable_test_read(scratch.arena, path) : (String8){ 0 };
    snapshot_test_expect(&tally, good.pointer != 0 && good.length > sizeof(SnapshotHeader), "the snapshot written", 0);
    const uint8_t* bytes = (const uint8_t*)good.pointer;
    const uint64_t directory_bytes = good.pointer != 0 ? ((const SnapshotHeader*)bytes)->directory_bytes : 0;
    const int file = good.pointer != 0 ? open(path, O_RDWR | O_CLOEXEC) : -1;
    bool repaired = file >= 0;
    uint64_t cases = 0;
    // Cut short (a length for each 1/61 of the file, and around the header), one byte longer, and a byte of the directory
    // changed (at each 1/61 of it, and in each of the header's first bytes): the pieces' records are checked as binding
    // reads them (snapshot_test_damaged).
    for (uint64_t i = 0; file >= 0 && directory_bytes > 61 && i < 61 + 3 + 1 + 61 + sizeof(SnapshotHeader); i += 1)
    {
        uint64_t length = good.length;
        uint64_t extra = 0;
        uint64_t flip = UINT64_MAX;
        if (i < 61)
        {
            length = good.length * i / 61;
        }
        else if (i < 64)
        {
            length = sizeof(SnapshotHeader) - 1 + (i - 61);
        }
        else if (i == 64)
        {
            extra = 1;
        }
        else if (i < 65 + 61)
        {
            flip = directory_bytes * (i - 65) / 61 + (i - 65) % 61;
        }
        else
        {
            flip = i - 65 - 61;
        }
        const uint64_t cut = length < good.length ? length : good.length;
        const uint64_t changed = flip < good.length ? flip : UINT64_MAX;
        const bool damaged = snapshot_test_edit(file, good, cut, extra, changed, false);
        Runtime loaded;
        const SnapshotStatus status = damaged ? snapshot_load(&loaded, path, kind, compiler, 0) : SNAPSHOT_STATUS_LOADED;
        snapshot_test_expect(&tally, status == SNAPSHOT_STATUS_INVALID, "a damaged snapshot invalid", i);
        if (status == SNAPSHOT_STATUS_LOADED)
        {
            runtime_release(&loaded);
        }
        repaired = repaired && snapshot_test_edit(file, good, cut, extra, changed, true);
        cases += 1;
    }
    snapshot_test_expect(&tally, repaired, "each damaged copy made in place, and repaired", cases);
    // Headers that the hash passes (rehashed after the change) but that aren't this format's, or whose regions don't fit
    // the file: each checked by snapshot_valid_header alone. Only the header changes, so only it is written over the
    // snapshot, and the last stays there.
    uint8_t* edited = file >= 0 ? arena_push(scratch.arena, good.length, 64) : 0;
    for (uint32_t change = 0; edited != 0 && change < BUSTER_SNAPSHOT_TEST_HEADER_CHANGES; change += 1)
    {
        memcpy(edited, bytes, good.length);
        SnapshotHeader* header = (SnapshotHeader*)edited;
        switch (change)
        {
        case 0:
            header->version += 1;
            break;
        case 1:
            header->magic ^= 1;
            break;
        case 2:
            header->header_bytes -= 8;
            break;
        case 3:
            header->regions[SNAPSHOT_REGION_GLOBAL_HASH].offset += 8;
            break;
        case 4:
            // Its size its column's, but past the end from inside the file.
            header->regions[SNAPSHOT_REGION_FILTER].offset = (good.length - BUSTER_SNAPSHOT_ALIGNMENT) & ~(uint64_t)(BUSTER_SNAPSHOT_ALIGNMENT - 1);
            break;
        case 5:
            header->regions[SNAPSHOT_REGION_PIECE_DATA].bytes -= 8;
            break;
        case 6:
            header->counts.bucket_bits = 40;
            break;
        case 7:
            // A packet for every crt object and archive member, exactly.
            header->counts.pieces += 1;
            break;
        case 8:
            // Starting past the end.
            header->regions[SNAPSHOT_REGION_FILTER].offset = (good.length + 2 * BUSTER_SNAPSHOT_ALIGNMENT) & ~(uint64_t)(BUSTER_SNAPSHOT_ALIGNMENT - 1);
            break;
        case 9:
            // A table's crt objects' records past its records.
            header->counts.object_symbols = header->counts.symbols + 1;
            break;
        case 10:
            // The packet marks cannot name bytes outside the imported names run.
            header->counts.names_run_bytes = 0;
            break;
        case 11:
            // Ending before the directory's last region does, which its hash would then leave out.
            header->directory_bytes -= BUSTER_SNAPSHOT_ALIGNMENT;
            header->regions[BUSTER_SNAPSHOT_PIECE_REGIONS].offset -= BUSTER_SNAPSHOT_ALIGNMENT;
            break;
        case 15:
            // A header path whose offset is past the strings. The hash is recomputed, so only the bound catches it.
            header->paths[0].offset = header->regions[SNAPSHOT_REGION_STRINGS].bytes + 1;
            header->paths[0].length = 1;
            break;
        case 16:
            // A header path that starts in the strings and runs past them, including its trailing NUL.
            header->paths[0].offset = 1;
            header->paths[0].length = header->regions[SNAPSHOT_REGION_STRINGS].bytes;
            break;
        default:
        {
            // Even a matching hash cannot make a noncanonical bool safe to read.
            const uint32_t offsets[] = { offsetof(RuntimeProbe, directory), offsetof(RuntimeProbe, found), offsetof(RuntimeProbe, deferred) };
            ((uint8_t*)&header->compiler)[offsets[change - 12]] = 91;
            break;
        }
        }
        snapshot_hash(edited, header->directory_bytes, header->hash);
        const bool copied = snapshot_test_pwrite(file, edited, sizeof(SnapshotHeader), 0);
        Runtime loaded;
        const SnapshotStatus status = copied ? snapshot_load(&loaded, path, kind, compiler, 0) : SNAPSHOT_STATUS_LOADED;
        snapshot_test_expect(&tally, status == SNAPSHOT_STATUS_INVALID, "a header the hash passes, invalid", change);
        if (status == SNAPSHOT_STATUS_LOADED)
        {
            runtime_release(&loaded);
        }
        cases += 1;
    }
    // The directory hash authenticates packet bounds, but even a recomputed hash cannot authorize an invalid span or
    // an inconsistent global-id range. No packet body may be read to reject these cases.
    const bool clustered = bytes != NULL && ((const SnapshotHeader*)bytes)->cold_offset != 0;
    for (uint32_t change = 0; edited != 0 && change < (clustered ? 15u : 11u); change += 1)
    {
        memcpy(edited, bytes, good.length);
        SnapshotHeader* header = (SnapshotHeader*)edited;
        uint64_t* offsets = (uint64_t*)(edited + header->regions[SNAPSHOT_REGION_PIECE_DATA].offset);
        RuntimePiece* pieces = (RuntimePiece*)(edited + header->regions[SNAPSHOT_REGION_PIECES].offset);
        RuntimeBatch* batches = (RuntimeBatch*)(edited + header->regions[SNAPSHOT_REGION_BATCHES].offset);
        switch (change)
        {
        case 0:
            offsets[0] = 8;
            break;
        case 1:
            offsets[header->counts.pieces] = header->regions[SNAPSHOT_REGION_DATA].bytes + 8;
            break;
        case 2:
            offsets[2] = offsets[1] - 8;
            break;
        case 3:
            offsets[1] += 1;
            break;
        case 4:
            // The first packet must at least contain every table's zero record.
            offsets[1] = 0;
            break;
        case 5:
            pieces[1].begin.symbols += 1;
            break;
        case 6:
            pieces[0].end.fixups = header->counts.fixups + 1;
            break;
        case 7:
            pieces[0].end.name_bytes = header->counts.names_run_bytes + 1;
            break;
        case 8:
            pieces[0].end.atoms = 0;
            break;
        case 9:
            pieces[header->counts.pieces - 1].end.symbols -= 1;
            break;
        case 10:
            pieces[0].packet_offset = UINT64_MAX;
            break;
        case 11:
            header->cold_offset += 8;
            break;
        case 12:
            batches[0].original_offset += 8;
            break;
        case 13:
            batches[0].original_bytes += 8;
            break;
        case 14:
            batches[0].bytes = UINT64_MAX;
            break;
        }
        snapshot_hash(edited, header->directory_bytes, header->hash);
        const bool copied = snapshot_test_pwrite(file, edited, header->directory_bytes, 0);
        Runtime loaded;
        const SnapshotStatus status = copied ? snapshot_load(&loaded, path, kind, compiler, 0) : SNAPSHOT_STATUS_LOADED;
        snapshot_test_expect(&tally, status == SNAPSHOT_STATUS_INVALID, "a rehashed invalid packet directory rejected", change);
        if (status == SNAPSHOT_STATUS_LOADED)
        {
            runtime_release(&loaded);
        }
        cases += 1;
    }
    // A probe path is not in the header. Its offset is still an index into the strings, rebased before stat.
    if (edited != 0 && file >= 0 && ((const SnapshotHeader*)bytes)->counts.probes != 0)
    {
        memcpy(edited, bytes, good.length);
        SnapshotHeader* header = (SnapshotHeader*)edited;
        const SnapshotPlace probes = header->regions[SNAPSHOT_REGION_PROBES];
        const uint64_t bad = header->regions[SNAPSHOT_REGION_STRINGS].bytes + 1;
        memcpy(edited + probes.offset + offsetof(RuntimeProbe, path), &bad, sizeof(bad));
        snapshot_hash(edited, header->directory_bytes, header->hash);
        const bool copied = snapshot_test_pwrite(file, edited, header->directory_bytes, 0);
        Runtime loaded;
        const SnapshotStatus status = copied ? snapshot_load(&loaded, path, kind, compiler, 0) : SNAPSHOT_STATUS_LOADED;
        snapshot_test_expect(&tally, status == SNAPSHOT_STATUS_INVALID, "a probe path outside the strings, invalid", 0);
        if (status == SNAPSHOT_STATUS_LOADED)
        {
            runtime_release(&loaded);
        }
        cases += 1;
    }
    if (file >= 0)
    {
        close(file);
    }
    // runtime_open replaces the last one, which then loads.
    Runtime opened;
    const SnapshotResult result = runtime_open_as(&opened, place, kind, compiler);
    snapshot_test_expect(&tally, result.status == SNAPSHOT_STATUS_INVALID && result.error == RUNTIME_ERROR_NONE && result.written, "an invalid snapshot replaced", result.status);
    if (result.error == RUNTIME_ERROR_NONE)
    {
        runtime_release(&opened);
    }
    Runtime loaded;
    const SnapshotStatus replaced = snapshot_load(&loaded, path, kind, compiler, 0);
    snapshot_test_expect(&tally, replaced == SNAPSHOT_STATUS_LOADED, "its replacement loaded", replaced);
    if (replaced == SNAPSHOT_STATUS_LOADED)
    {
        snapshot_test_same_runtime(&tally, imported, &loaded, 0);
        runtime_release(&loaded);
    }
    // A directory, then a FIFO, at the snapshot's path: imported without blocking (in a child, which an alarm ends if it
    // does), the directory left in place with nothing beside it, and the FIFO replaced by a snapshot.
    unlink(path);
    for (uint32_t way = 0; way < 2; way += 1)
    {
        const bool placed = way == 0 ? mkdir(path, 0700) == 0 : mkfifo(path, 0600) == 0;
        snapshot_test_expect(&tally, placed, way == 0 ? "a directory at the path" : "a FIFO at the path", way);
        snapshot_test_expect(&tally, snapshot_test_open_child(place, kind, compiler, way == 0), way == 0 ? "imported, not renamed over a directory" : "imported, a FIFO replaced",
                             way);
        bool named = false;
        struct stat status;
        snapshot_test_expect(&tally, snapshot_test_entries(place, snapshot_name(kind), &named) == 1 && named && stat(path, &status) == 0 &&
                                         (way == 0 ? S_ISDIR(status.st_mode) : S_ISREG(status.st_mode)),
                             "nothing beside it", way);
        if (way == 0)
        {
            rmdir(path);
        }
    }
    printf("  %llu damaged snapshots\n", (unsigned long long)cases);
    scratch_end(scratch);
    if (!directory->keep)
    {
        unlink(path);
        rmdir(place);
    }
    return snapshot_test_report(&tally);
}
#endif
// ---------------------------------------------------------------------------------------------------------------------
// Damaged pieces
//
// A snapshot whose directory is whole but one of whose pieces' records isn't loads: binding checks each piece when it
// first reads it (runtime_piece_current), so that a link reads only what this executable wrote.

// Packet ownership from the directory alone, independent of the production view and hash. Padding inside a packet
// belongs to that packet too; the directory and unused whole columns belong to no piece's hash.
static uint32_t snapshot_test_piece_at(const SnapshotHeader* header, Runtime* view, uint64_t offset)
{
    const SnapshotPlace data = header->regions[SNAPSHOT_REGION_DATA];
    const bool inside = offset >= data.offset && offset - data.offset < data.bytes;
    const uint64_t within = inside ? offset - data.offset : 0;
    uint32_t result = UINT32_MAX;
    for (uint32_t piece = 0; inside && piece < header->counts.pieces; piece += 1)
    {
        result = within >= view->pieces[piece].packet_offset && within - view->pieces[piece].packet_offset < view->piece_data[piece + 1] - view->piece_data[piece] ? piece : result;
    }
    return result;
}
#if !defined(BUSTER_UNIT) || BUSTER_UNIT == BUSTER_UNIT_EXECUTABLE
// A byte of a piece's records: the first of its symbols' values, or else of its names' lengths, of its atoms' bytes or
// of its atoms' sizes, in whichever region holds it (snapshot_record_offset).
static uint64_t snapshot_test_piece_byte(const SnapshotHeader* header, const Runtime* view, uint32_t piece)
{
    const ImportMark begin = view->pieces[piece].begin;
    const ImportMark end = view->pieces[piece].end;
    uint64_t result = snapshot_record_offset(header, SNAPSHOT_REGION_ATOM_SIZE, begin.atoms);
    result = view->piece_data[piece] != view->piece_data[piece + 1] ? header->regions[SNAPSHOT_REGION_DATA].offset + view->pieces[piece].packet_offset : result;
    result = begin.names != end.names ? snapshot_record_offset(header, SNAPSHOT_REGION_NAME_LENGTH, begin.names) : result;
    result = begin.symbols != end.symbols ? snapshot_record_offset(header, SNAPSHOT_REGION_SYMBOL_VALUE, begin.symbols) : result;
    return result;
}

// The room bind_capacity_needed gives a link of `runtime` that refers to every global name a member defines, whose
// closure takes every member: from the snapshot's directory alone, whatever the pieces' records hold. False if there
// is no room for the names' list.
static bool snapshot_test_room(const Runtime* runtime, LinkCapacity* room, uint64_t* name_bytes, uint64_t* atom_bytes, Arena* arena)
{
    const RuntimeNames* names = &runtime->global_names;
    const uint64_t length = arena->length;
    String8* list = BUSTER_ARENA_PUSH_ARRAY(arena, String8, (uint64_t)names->count + 1);
    uint32_t count = 0;
    for (uint32_t e = 0; list != 0 && e < names->count; e += 1)
    {
        if (names->member[e] != 0 && !names->linker[e])
        {
            list[count] = (String8){
                .pointer = (char*)runtime_global_name(names, e),
                .length = names->length[e],
            };
            count += 1;
        }
    }
    *room = list != 0 ? bind_capacity_needed(runtime, list, count, arena, name_bytes, atom_bytes) : (LinkCapacity){ 0 };
    arena_pop_to(arena, length);
    return list != 0;
}

// The snapshot at `path`, whose file (`file`) holds `good`, with the byte at `flip` changed in place (none for
// UINT64_MAX), loaded as `compiler`: its status. The caller changes the byte back (snapshot_test_edit's `repair`) once it
// has released the runtime, whose private mapping would see the repair in the pages it hasn't copied.
static SnapshotStatus snapshot_test_damage(Runtime* loaded, int file, const char* path, String8 good, uint64_t flip, RuntimeKind kind, const RuntimeProbe* compiler)
{
    const bool damaged = file >= 0 && snapshot_test_edit(file, good, good.length, 0, flip, false);
    return damaged ? snapshot_load(loaded, path, kind, compiler, 0) : SNAPSHOT_STATUS_MISSING;
}
#endif
#if !defined(BUSTER_UNIT) || BUSTER_UNIT == BUSTER_UNIT_EXECUTABLE
// A runtime's snapshot with a byte of its pieces' records changed, one at a time: at each 1/61 of them, and the first
// and last of each piece region. Each loads, every piece is current but the one whose records hold the byte
// (snapshot_test_piece_at), if any, and a link's room is the whole snapshot's (snapshot_test_room), since sizing reads
// only the directory, before binding checks a piece (#483's review). Then binding a program by each path: a program that joins a damaged piece
// (Scrt1.o's, crt1.o's or rcrt1.o's, which bind_begin joins; crtendS.o's or crtend.o's, which it checks first; or a
// member the program joins) must fail with BIND_ERROR_SNAPSHOT, and one that doesn't (a member it doesn't join) must
// bind as against the snapshot whole. After a failure, snapshot_discard and runtime_open give a runtime imported again,
// whose new snapshot loads.
static bool snapshot_test_damaged(const ExecutableTestDirectory* directory, const Runtime* imported, const RuntimeProbe* compiler, uint64_t seed, const char* check,
                                  const char* name)
{
    SnapshotTestTally tally = {
        .check = check,
    };
    const RuntimeKind kind = imported->kind;
    char place[BUSTER_EXECUTABLE_TEST_PATH_BYTES];
    char path[BUSTER_EXECUTABLE_TEST_PATH_BYTES];
    snapshot_test_path(place, directory->path, name);
    snapshot_test_path(path, place, snapshot_name(kind));
    Scratch scratch = scratch_begin(0);
    const bool written = snapshot_test_write(imported, place, compiler);
    const String8 good = written ? executable_test_read(scratch.arena, path) : (String8){ 0 };
    snapshot_test_expect(&tally, good.pointer != 0 && good.length > sizeof(SnapshotHeader), "the snapshot written", 0);
    // A copy of the good snapshot viewed as loaded, for the test's own reading of its layout.
    uint8_t* copy = good.pointer != 0 ? arena_push(scratch.arena, good.length, 64) : 0;
    Runtime view = { 0 };
    if (copy != 0)
    {
        memcpy(copy, good.pointer, good.length);
        snapshot_view(&view, copy, good.length);
    }
    const SnapshotHeader* header = (const SnapshotHeader*)copy;
    const uint32_t pieces = copy != 0 ? header->counts.pieces : 0;
    const uint32_t regions = SNAPSHOT_REGIONS - BUSTER_SNAPSHOT_PIECE_REGIONS;
    // Both edges of every nonempty packet, independently of the sampled file offsets below. The adjacent packets
    // must keep their hashes, including an empty one sharing the same boundary. Never decode the damaged record.
    for (uint32_t piece = 0; piece < pieces; piece += 1)
    {
        const uint64_t first = view.pieces[piece].packet_offset;
        const uint64_t end = first + (view.piece_data[piece + 1] - view.piece_data[piece]);
        for (uint32_t edge = 0; first != end && edge < 2; edge += 1)
        {
            const uint64_t offset = header->regions[SNAPSHOT_REGION_DATA].offset + (edge == 0 ? first : end - 1);
            copy[offset] ^= 0x5a;
            snapshot_test_expect(&tally, !runtime_piece_current(&view, piece), "a changed packet edge is rejected", 2ull * piece + edge);
            const bool before = piece == 0 || runtime_piece_current(&view, piece - 1);
            const bool after = piece + 1 == pieces || runtime_piece_current(&view, piece + 1);
            snapshot_test_expect(&tally, before && after, "the adjacent packet is unchanged", 2ull * piece + edge);
            copy[offset] ^= 0x5a;
        }
    }
    // Each damaged copy is made in place over the snapshot and repaired after its runtime is released
    // (snapshot_test_damage).
    const int file = good.pointer != 0 ? open(path, O_RDWR | O_CLOEXEC) : -1;
    bool repaired = file >= 0;
    uint64_t cases = 0;
    uint64_t harmless = 0;
    LinkCapacity whole_room = { 0 };
    uint64_t whole_names = 0;
    uint64_t whole_atoms = 0;
    snapshot_test_expect(&tally, snapshot_test_room(imported, &whole_room, &whole_names, &whole_atoms, scratch.arena), "the whole runtime's room", 0);
    for (uint64_t i = 0; copy != 0 && i < 61 + 2 * (uint64_t)regions; i += 1)
    {
        const uint64_t first = header->directory_bytes;
        const SnapshotPlace region = header->regions[BUSTER_SNAPSHOT_PIECE_REGIONS + (i - 61) / 2 % regions];
        const uint64_t edge = region.bytes == 0 ? first : (i - 61) % 2 == 0 ? region.offset : region.offset + region.bytes - 1;
        const uint64_t flip = i < 61 ? first + (good.length - first) * i / 61 : edge;
        const uint32_t expected = snapshot_test_piece_at(header, &view, flip);
        Runtime loaded;
        const SnapshotStatus status = snapshot_test_damage(&loaded, file, path, good, flip, kind, compiler);
        snapshot_test_expect(&tally, status == SNAPSHOT_STATUS_LOADED, "a snapshot with a piece damaged loads", i);
        uint32_t wrong = UINT32_MAX;
        for (uint32_t p = 0; status == SNAPSHOT_STATUS_LOADED && p < pieces; p += 1)
        {
            wrong = runtime_piece_current(&loaded, p) == (p == expected) && wrong == UINT32_MAX ? p : wrong;
        }
        snapshot_test_expect(&tally, wrong == UINT32_MAX, "only the damaged piece not current", i * 1000000 + wrong);
        LinkCapacity room = { 0 };
        uint64_t room_names = 0;
        uint64_t room_atoms = 0;
        const bool roomed = status == SNAPSHOT_STATUS_LOADED && snapshot_test_room(&loaded, &room, &room_names, &room_atoms, scratch.arena);
        snapshot_test_expect(&tally, roomed && memcmp(&room, &whole_room, sizeof(room)) == 0 && room_names == whole_names && room_atoms == whole_atoms,
                             "a link's room whatever the pieces' records hold", i);
        if (status == SNAPSHOT_STATUS_LOADED)
        {
            runtime_release(&loaded);
        }
        repaired = repaired && snapshot_test_edit(file, good, good.length, 0, flip, true);
        cases += 1;
        harmless += expected == UINT32_MAX ? 1 : 0;
    }
    // Binding: a program bound against the whole snapshot, which says which members join. Binding copies what it reads
    // into the program's link, so that the whole runtime isn't read again while the file under its mapping is damaged.
    LinkProgramOptions all[BUSTER_LINK_TEST_PROGRAMS];
    link_test_program_options(all, seed, 1);
    const LinkProgramOptions options = all[5];
    Runtime whole;
    const SnapshotStatus whole_status = snapshot_test_damage(&whole, file, path, good, UINT64_MAX, kind, compiler);
    BindTestProgram reference = { 0 };
    const bool referenced = whole_status == SNAPSHOT_STATUS_LOADED && bind_test_program(&reference, &whole, options);
    snapshot_test_expect(&tally, referenced, "the program bound against the whole snapshot", 0);
    uint32_t joined = UINT32_MAX;
    uint32_t unjoined = UINT32_MAX;
    for (uint32_t m = 0; referenced && m < imported->member_count; m += 1)
    {
        const bool in = (reference.bind.members_joined[m / 64] >> (m % 64) & 1) != 0;
        joined = in && joined == UINT32_MAX ? m : joined;
        unjoined = !in && unjoined == UINT32_MAX ? m : unjoined;
    }
    // The damaged pieces: the first crt object's, the last but one's (crtendS.o's or crtend.o's), a member that joins and
    // one that doesn't (where there is one).
    const uint32_t damaged[4] = {
        RUNTIME_OBJECT_START,
        RUNTIME_OBJECT_END,
        joined != UINT32_MAX ? RUNTIME_OBJECTS + joined : UINT32_MAX,
        unjoined != UINT32_MAX ? RUNTIME_OBJECTS + unjoined : UINT32_MAX,
    };
    for (uint32_t d = 0; referenced && copy != 0 && d < BUSTER_ARRAY_LENGTH(damaged); d += 1)
    {
        const uint32_t piece = damaged[d];
        const uint64_t flip = piece != UINT32_MAX ? snapshot_test_piece_byte(header, &view, piece) : 0;
        snapshot_test_expect(&tally, piece == UINT32_MAX || snapshot_test_piece_at(header, &view, flip) == piece, "the byte changed is the piece's", d);
        if (piece != UINT32_MAX)
        {
            Runtime loaded;
            const SnapshotStatus status = snapshot_test_damage(&loaded, file, path, good, flip, kind, compiler);
            BindTestProgram bound = { 0 };
            const bool succeeded = status == SNAPSHOT_STATUS_LOADED && bind_test_program(&bound, &loaded, options);
            const bool reads = d < 3;
            const bool right = reads ? !succeeded && bound.bind.error == BIND_ERROR_SNAPSHOT
                                     : succeeded && bind_test_same_links(&bound.program.link, &reference.program.link) && bind_test_same_binds(&bound.bind, &reference.bind);
            snapshot_test_expect(&tally, status == SNAPSHOT_STATUS_LOADED && right, reads ? "a damaged piece the link reads fails the binding" : "a damaged piece it doesn't, binds",
                                 d);
            if (status == SNAPSHOT_STATUS_LOADED)
            {
                bind_test_release(&bound);
                runtime_release(&loaded);
            }
            repaired = repaired && snapshot_test_edit(file, good, good.length, 0, flip, true);
        }
        printf("  %s damaged: %s\n", d == 0 ? "the first crt object" : d == 1 ? "crtend's" : d == 2 ? "a member the program joins" : "a member it doesn't", piece == UINT32_MAX ? "none to damage" : "checked");
    }
    // A matched batch verifies both representations before reading either one's columns. Damage to a
    // different member still has no bearing on the borrowed link.
    for (uint32_t w = 0; referenced && runtime_kind_is_static(kind) && w < (view.member_count + 63) / 64; w += 1)
    {
        const RuntimeBatch* batch = &view.batches[w];
        if (batch->bytes != 0 && batch->startup == reference.bind.members_joined[w])
        {
            const uint32_t words = (view.member_count + 63) / 64;
            const uint32_t first = w / BUSTER_RUNTIME_BATCH_WORDS * BUSTER_RUNTIME_BATCH_WORDS;
            const RuntimeBatch* group = &view.batches[words + w / BUSTER_RUNTIME_BATCH_WORDS];
            bool matches = group->bytes != 0;
            for (uint32_t i = first; matches && i < words && i - first < BUSTER_RUNTIME_BATCH_WORDS; i += 1)
            {
                matches = view.batches[i].startup == reference.bind.members_joined[i];
            }
            batch = matches ? group : batch;
            const uint64_t offsets[] = {
                header->regions[SNAPSHOT_REGION_BATCH_DATA].offset + batch->offset + batch->bytes - 1,
                header->regions[SNAPSHOT_REGION_DATA].offset + batch->original_offset,
            };
            for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(offsets); i += 1)
            {
                Runtime loaded;
                const SnapshotStatus status = snapshot_test_damage(&loaded, file, path, good, offsets[i], kind, compiler);
                BindTestProgram borrowed = { 0 };
                const bool bound = status == SNAPSHOT_STATUS_LOADED && snapshot_test_borrowed_program(&borrowed, &loaded, options);
                snapshot_test_expect(&tally, status == SNAPSHOT_STATUS_LOADED && !bound && borrowed.bind.error == BIND_ERROR_SNAPSHOT,
                                     "a borrowed link rejects a damaged startup batch", i);
                if (status == SNAPSHOT_STATUS_LOADED)
                {
                    bind_test_release(&borrowed);
                    runtime_release(&loaded);
                }
                repaired = repaired && snapshot_test_edit(file, good, good.length, 0, offsets[i], true);
            }
            break;
        }
    }
    snapshot_test_expect(&tally, repaired, "each damaged copy made in place, and repaired", cases);
    // After a binding found a damaged piece: the snapshot discarded, and the runtime opened again, imported, written.
    const uint64_t first_piece = copy != 0 ? snapshot_test_piece_byte(header, &view, 0) : UINT64_MAX;
    snapshot_test_expect(&tally, file >= 0 && snapshot_test_edit(file, good, good.length, 0, first_piece, false) && snapshot_discard(place, kind) && access(path, F_OK) != 0,
                         "the damaged snapshot discarded", 0);
    if (file >= 0)
    {
        close(file);
    }
    Runtime opened;
    const SnapshotResult result = runtime_open_as(&opened, place, kind, compiler);
    snapshot_test_expect(&tally, result.status == SNAPSHOT_STATUS_MISSING && result.error == RUNTIME_ERROR_NONE && result.written, "imported again, and written", result.status);
    if (result.error == RUNTIME_ERROR_NONE)
    {
        runtime_release(&opened);
    }
    Runtime again;
    const SnapshotStatus status = snapshot_test_load(&again, place, kind, compiler);
    snapshot_test_expect(&tally, status == SNAPSHOT_STATUS_LOADED, "its new snapshot loaded", status);
    if (status == SNAPSHOT_STATUS_LOADED)
    {
        snapshot_test_same_runtime(&tally, imported, &again, 0);
        runtime_release(&again);
    }
    if (referenced)
    {
        bind_test_release(&reference);
    }
    if (whole_status == SNAPSHOT_STATUS_LOADED)
    {
        runtime_release(&whole);
    }
    printf("  %llu snapshots with a byte of the pieces' records changed, %llu of them in no piece's\n", (unsigned long long)cases, (unsigned long long)harmless);
    scratch_end(scratch);
    if (!directory->keep)
    {
        unlink(path);
        rmdir(place);
    }
    return snapshot_test_report(&tally);
}

// ---------------------------------------------------------------------------------------------------------------------
// The kinds
//
// Each kind's runtime has a snapshot of its own beside the others' (snapshot_name), and the loader checks the kind.

// runtime_open_static, runtime_open_static_pie, runtime_open_shared and the position-dependent executable's opener in a
// directory of their own: each imported and written, then loaded, with its kind's records; runtime_open beside them,
// every kind's snapshot side by side; each kind's snapshot loaded as each other kind, stale; and each kind's snapshot
// renamed to the next kind's name in turn (a dynamic PIE's to a static executable's, that to a static PIE's, that to a
// shared library's, that to a position-dependent executable's, that to a dynamic PIE's), stale there, imported again
// and written over.
// `runtimes` holds each kind's imported runtime, by RuntimeKind.
static bool snapshot_test_kinds(const ExecutableTestDirectory* directory, const Runtime* const* runtimes, const RuntimeProbe* compiler)
{
    SnapshotTestTally tally = {
        .check = "kinds",
    };
    char place[BUSTER_EXECUTABLE_TEST_PATH_BYTES];
    char paths[RUNTIME_KINDS][BUSTER_EXECUTABLE_TEST_PATH_BYTES];
    snapshot_test_path(place, directory->path, "kinds");
    for (uint32_t kind = 0; kind < RUNTIME_KINDS; kind += 1)
    {
        snapshot_test_path(paths[kind], place, snapshot_name((RuntimeKind)kind));
    }
    // The kinds whose entry points open them here (the position-dependent executable's through the opener that takes a
    // kind, with this executable's identity); the dynamic PIE's after them.
    const RuntimeKind others[] = {
        RUNTIME_KIND_STATIC,
        RUNTIME_KIND_STATIC_PIE,
        RUNTIME_KIND_SHARED,
        RUNTIME_KIND_NO_PIE,
    };
    for (uint32_t s = 0; s < BUSTER_ARRAY_LENGTH(others); s += 1)
    {
        const RuntimeKind kind = others[s];
        for (uint32_t round = 0; round < 2; round += 1)
        {
            // The entry points, which take this executable's identity (`compiler`) themselves.
            Runtime runtime;
            const SnapshotResult result = kind == RUNTIME_KIND_STATIC       ? runtime_open_static(&runtime, place)
                                          : kind == RUNTIME_KIND_STATIC_PIE ? runtime_open_static_pie(&runtime, place)
                                          : kind == RUNTIME_KIND_SHARED     ? runtime_open_shared(&runtime, place)
                                                                            : runtime_open_as(&runtime, place, kind, compiler);
            const SnapshotStatus expected = round == 0 ? SNAPSHOT_STATUS_MISSING : SNAPSHOT_STATUS_LOADED;
            snapshot_test_expect(&tally, result.status == expected && result.error == RUNTIME_ERROR_NONE && (round == 1 || result.written),
                                 round == 0 ? "a kind's runtime imported, and written" : "loaded, the second time", s * 2 + round);
            if (result.error == RUNTIME_ERROR_NONE)
            {
                snapshot_test_expect(&tally, runtime.kind == kind, "the kind's runtime", s * 2 + round);
                if (round == 1)
                {
                    snapshot_test_same_runtime(&tally, runtimes[kind], &runtime, s * 2 + round);
                }
                runtime_release(&runtime);
            }
        }
    }
    Runtime runtime;
    SnapshotResult result = runtime_open_as(&runtime, place, RUNTIME_KIND_DYNAMIC, compiler);
    snapshot_test_expect(&tally, result.status == SNAPSHOT_STATUS_MISSING && result.error == RUNTIME_ERROR_NONE && result.written, "the dynamic runtime's beside them", result.status);
    if (result.error == RUNTIME_ERROR_NONE)
    {
        runtime_release(&runtime);
    }
    bool named = false;
    bool every = snapshot_test_entries(place, snapshot_name(RUNTIME_KIND_STATIC_PIE), &named) == RUNTIME_KINDS && named;
    for (uint32_t kind = 0; kind < RUNTIME_KINDS; kind += 1)
    {
        every = every && access(paths[kind], F_OK) == 0;
    }
    snapshot_test_expect(&tally, every, "a snapshot of each kind, and no other file", 0);
    // Each kind's snapshot loaded as each other kind: stale.
    for (uint32_t written = 0; written < RUNTIME_KINDS; written += 1)
    {
        for (uint32_t asked = 0; asked < RUNTIME_KINDS; asked += 1)
        {
            if (asked != written)
            {
                Runtime loaded;
                const SnapshotStatus status = snapshot_load(&loaded, paths[written], (RuntimeKind)asked, compiler, 0);
                snapshot_test_expect(&tally, status == SNAPSHOT_STATUS_STALE, "another kind's snapshot stale", written * RUNTIME_KINDS + asked);
                if (status == SNAPSHOT_STATUS_LOADED)
                {
                    runtime_release(&loaded);
                }
            }
        }
    }
    // Each kind's snapshot at the next kind's name: stale, imported again, and written over.
    const RuntimeKind order[RUNTIME_KINDS] = {
        RUNTIME_KIND_DYNAMIC,
        RUNTIME_KIND_STATIC,
        RUNTIME_KIND_STATIC_PIE,
        RUNTIME_KIND_SHARED,
        RUNTIME_KIND_NO_PIE,
    };
    for (uint32_t way = 0; way < RUNTIME_KINDS; way += 1)
    {
        const RuntimeKind from = order[way];
        const RuntimeKind kind = order[(way + 1) % RUNTIME_KINDS];
        const bool moved = rename(paths[from], paths[kind]) == 0;
        result = runtime_open_as(&runtime, place, kind, compiler);
        snapshot_test_expect(&tally, moved && result.status == SNAPSHOT_STATUS_STALE && result.error == RUNTIME_ERROR_NONE && result.written,
                             "another kind's snapshot stale, and written over", way);
        if (result.error == RUNTIME_ERROR_NONE)
        {
            runtime_release(&runtime);
        }
        Runtime loaded;
        const SnapshotStatus status = snapshot_test_load(&loaded, place, kind, compiler);
        snapshot_test_expect(&tally, status == SNAPSHOT_STATUS_LOADED, "then loaded", way);
        if (status == SNAPSHOT_STATUS_LOADED)
        {
            snapshot_test_same_runtime(&tally, runtimes[kind], &loaded, way);
            runtime_release(&loaded);
        }
    }
    if (!directory->keep)
    {
        for (uint32_t kind = 0; kind < RUNTIME_KINDS; kind += 1)
        {
            unlink(paths[kind]);
        }
        rmdir(place);
    }
    return snapshot_test_report(&tally);
}

// ---------------------------------------------------------------------------------------------------------------------
// Concurrency

static bool snapshot_test_concurrency(const ExecutableTestDirectory* directory, const Runtime* imported, const RuntimeProbe* compiler)
{
    SnapshotTestTally tally = {
        .check = "concurrency",
    };
    char place[BUSTER_EXECUTABLE_TEST_PATH_BYTES];
    snapshot_test_path(place, directory->path, "concurrency");
    // The children wait on a pipe until every one is forked, then open the runtime at once.
    int gate[2];
    const bool piped = pipe(gate) == 0;
    pid_t children[BUSTER_SNAPSHOT_TEST_CHILDREN];
    uint32_t forked = 0;
    fflush(stdout);
    for (uint32_t c = 0; piped && c < BUSTER_SNAPSHOT_TEST_CHILDREN; c += 1)
    {
        children[c] = fork();
        if (children[c] == 0)
        {
            char token = 0;
            close(gate[1]);
            const bool opened = read(gate[0], &token, 1) == 0;
            Runtime runtime;
            const SnapshotResult result = runtime_open_as(&runtime, place, RUNTIME_KIND_DYNAMIC, compiler);
            const bool fine = opened && result.error == RUNTIME_ERROR_NONE && (result.status == SNAPSHOT_STATUS_LOADED || result.written);
            _exit(fine ? 0 : 1);
        }
        forked += children[c] > 0 ? 1 : 0;
    }
    if (piped)
    {
        close(gate[0]);
        close(gate[1]);
    }
    uint32_t succeeded = 0;
    for (uint32_t c = 0; c < forked; c += 1)
    {
        int status = 0;
        succeeded += waitpid(children[c], &status, 0) == children[c] && WIFEXITED(status) && WEXITSTATUS(status) == 0 ? 1 : 0;
    }
    snapshot_test_expect(&tally, forked == BUSTER_SNAPSHOT_TEST_CHILDREN && succeeded == forked, "each process got the runtime", succeeded);
    bool named = false;
    snapshot_test_expect(&tally, snapshot_test_entries(place, BUSTER_SNAPSHOT_NAME, &named) == 1 && named, "one snapshot left, and no other file", 0);
    Runtime loaded;
    const SnapshotStatus status = snapshot_test_load(&loaded, place, RUNTIME_KIND_DYNAMIC, compiler);
    snapshot_test_expect(&tally, status == SNAPSHOT_STATUS_LOADED, "it loads", status);
    if (status == SNAPSHOT_STATUS_LOADED)
    {
        snapshot_test_same_runtime(&tally, imported, &loaded, 0);
        runtime_release(&loaded);
    }
    if (!directory->keep)
    {
        char path[BUSTER_EXECUTABLE_TEST_PATH_BYTES];
        snapshot_test_path(path, place, BUSTER_SNAPSHOT_NAME);
        unlink(path);
        rmdir(place);
    }
    return snapshot_test_report(&tally);
}

// ---------------------------------------------------------------------------------------------------------------------
// The cache directory

// Sets an environment variable, or with a null value removes it.
static void snapshot_test_environment(const char* name, const char* value)
{
    if (value != 0)
    {
        setenv(name, value, 1);
    }
    else
    {
        unsetenv(name);
    }
}

static bool snapshot_test_directories(const ExecutableTestDirectory* directory, const RuntimeProbe* compiler)
{
    SnapshotTestTally tally = {
        .check = "cache directory",
    };
    char* saved_cache = getenv("XDG_CACHE_HOME") != 0 ? strdup(getenv("XDG_CACHE_HOME")) : 0;
    char* saved_home = getenv("HOME") != 0 ? strdup(getenv("HOME")) : 0;
    char missing[BUSTER_EXECUTABLE_TEST_PATH_BYTES];
    char parent[BUSTER_EXECUTABLE_TEST_PATH_BYTES];
    char expected[BUSTER_EXECUTABLE_TEST_PATH_BYTES];
    char path[BUSTER_RUNTIME_PATH_BYTES];
    struct stat status;
    snapshot_test_path(missing, directory->path, "missing-home");
    snapshot_test_environment("XDG_CACHE_HOME", 0);
    snapshot_test_environment("HOME", missing);
    const bool found = snapshot_directory(path, sizeof(path));
    snapshot_test_expect(&tally, found && lstat(missing, &status) != 0 && errno == ENOENT,
                         "missing HOME is not created", 0);
    Runtime runtime;
    SnapshotResult result = runtime_open_as_mode(&runtime, found ? path : 0, RUNTIME_KIND_DYNAMIC, compiler, true, true);
    snapshot_test_expect(&tally, result.error == RUNTIME_ERROR_NONE && !result.written && lstat(missing, &status) != 0 && errno == ENOENT,
                         "missing HOME falls back to import", 0);
    if (result.error == RUNTIME_ERROR_NONE)
    {
        runtime_release(&runtime);
    }
    snapshot_test_environment("XDG_CACHE_HOME", missing);
    snapshot_test_environment("HOME", directory->path);
    const bool missing_xdg_found = snapshot_directory(path, sizeof(path));
    result = runtime_open_as_mode(&runtime, missing_xdg_found ? path : 0, RUNTIME_KIND_DYNAMIC, compiler, true, false);
    snapshot_test_expect(&tally, missing_xdg_found && result.error == RUNTIME_ERROR_NONE && !result.written &&
                                    lstat(missing, &status) != 0 && errno == ENOENT,
                         "missing XDG cache root falls back without creating it or using HOME", 0);
    if (result.error == RUNTIME_ERROR_NONE)
    {
        runtime_release(&runtime);
    }
    char non_directory[BUSTER_EXECUTABLE_TEST_PATH_BYTES];
    snapshot_test_path(non_directory, directory->path, "not-a-directory");
    const bool file_made = snapshot_test_put(non_directory, "file");
    for (uint32_t i = 0; i < 3; i += 1)
    {
        snapshot_test_environment("XDG_CACHE_HOME", i == 0 ? non_directory : 0);
        snapshot_test_environment("HOME", i == 1 ? non_directory : directory->path);
        snapshot_test_path(parent, directory->path, ".cache");
        const bool cache_file_made = i != 2 || snapshot_test_put(parent, "file");
        const bool selected = snapshot_directory(path, sizeof(path));
        result = runtime_open_as_mode(&runtime, selected ? path : 0, RUNTIME_KIND_DYNAMIC, compiler, true, i != 0);
        snapshot_test_expect(&tally, file_made && cache_file_made && selected && result.error == RUNTIME_ERROR_NONE && !result.written,
                             "a file in place of a cache directory falls back to import", i);
        if (result.error == RUNTIME_ERROR_NONE)
        {
            runtime_release(&runtime);
        }
        if (i == 2)
        {
            unlink(parent);
        }
    }
    unlink(non_directory);
    snapshot_test_environment("XDG_CACHE_HOME", directory->path);
    snapshot_test_path(expected, directory->path, "buster");
    const bool xdg_found = snapshot_directory(path, sizeof(path));
    snapshot_test_expect(&tally, xdg_found && strcmp(path, expected) == 0, "existing XDG cache root", 0);
    const bool leaf_file_made = snapshot_test_put(path, "file");
    result = runtime_open_as_mode(&runtime, xdg_found ? path : 0, RUNTIME_KIND_DYNAMIC, compiler, true, false);
    snapshot_test_expect(&tally, leaf_file_made && result.error == RUNTIME_ERROR_NONE && !result.written,
                         "file as cache directory falls back to import", 0);
    if (result.error == RUNTIME_ERROR_NONE)
    {
        runtime_release(&runtime);
    }
    unlink(path);
    result = runtime_open_as_mode(&runtime, xdg_found ? path : 0, RUNTIME_KIND_DYNAMIC, compiler, true, false);
    snapshot_test_expect(&tally, result.error == RUNTIME_ERROR_NONE && result.written && stat(path, &status) == 0 &&
                                    S_ISDIR(status.st_mode) && (status.st_mode & 0077) == 0,
                         "XDG cache is writable and private", 0);
    if (result.error == RUNTIME_ERROR_NONE)
    {
        runtime_release(&runtime);
    }
    char file[BUSTER_EXECUTABLE_TEST_PATH_BYTES];
    snapshot_test_path(file, path, BUSTER_SNAPSHOT_NAME);
    unlink(file);
    rmdir(path);
    snapshot_test_environment("XDG_CACHE_HOME", "relative");
    snapshot_test_path(parent, directory->path, ".cache");
    snapshot_test_path(expected, parent, "buster");
    snapshot_test_expect(&tally, snapshot_directory(path, sizeof(path)) && strcmp(path, expected) == 0 && lstat(parent, &status) != 0 && errno == ENOENT,
                         "selecting HOME does not create .cache", 0);
    result = runtime_open_as_mode(&runtime, path, RUNTIME_KIND_DYNAMIC, compiler, true, true);
    snapshot_test_expect(&tally, stat(parent, &status) == 0 && S_ISDIR(status.st_mode) && (status.st_mode & 0077) == 0,
                         "HOME .cache is private", 0);
    snapshot_test_expect(&tally, result.error == RUNTIME_ERROR_NONE && result.written && stat(path, &status) == 0 && S_ISDIR(status.st_mode),
                         "HOME cache is writable", 0);
    if (result.error == RUNTIME_ERROR_NONE)
    {
        runtime_release(&runtime);
    }
    snapshot_test_path(file, path, BUSTER_SNAPSHOT_NAME);
    unlink(file);
    rmdir(path);
    rmdir(parent);
    // If a parent disappears after selection, writing must not recreate it.
    snapshot_test_path(path, missing, "buster");
    SnapshotResult failed = { 0 };
    snapshot_test_expect(&tally, !snapshot_make_cache(path, &failed, false) && lstat(missing, &status) != 0 && errno == ENOENT,
                         "a removed parent is not recreated", 0);
    SnapshotResult explicit_result = { 0 };
    snapshot_test_expect(&tally, snapshot_make_directory(path, &explicit_result) && stat(path, &status) == 0 && S_ISDIR(status.st_mode),
                         "an explicit cache creates missing parents", 0);
    rmdir(path);
    rmdir(missing);
    snapshot_test_environment("XDG_CACHE_HOME", directory->path);
    char small[8];
    snapshot_test_expect(&tally, !snapshot_directory(small, sizeof(small)) && small[0] == 0, "a path that doesn't fit", 0);
    snapshot_test_environment("XDG_CACHE_HOME", 0);
    snapshot_test_environment("HOME", "relative");
    snapshot_test_expect(&tally, !snapshot_directory(path, sizeof(path)) && path[0] == 0, "relative HOME is ignored", 0);
    snapshot_test_environment("XDG_CACHE_HOME", saved_cache);
    snapshot_test_environment("HOME", saved_home);
    free(saved_cache);
    free(saved_home);
    return snapshot_test_report(&tally);
}

// ---------------------------------------------------------------------------------------------------------------------
// Packet hashing

// A complete packet is a byte stream. Its hash cannot depend on the stream's address, read beyond its end, or ignore
// either edge. Exercise every short length, the 64-byte tails and 512-byte strides, ending at an unreadable page.
static bool snapshot_test_packet_hashes(void)
{
    SnapshotTestTally tally = {
        .check = "packet hash bounds",
    };
    const uint64_t page = BUSTER_SNAPSHOT_PAGE_BYTES;
    uint8_t* mapping = mmap(0, 2 * page, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    const bool guarded = mapping != MAP_FAILED && mprotect(mapping + page, page, PROT_NONE) == 0;
    snapshot_test_expect(&tally, guarded, "an unreadable page after the packet", 0);
    uint8_t reference[BUSTER_SNAPSHOT_PAGE_BYTES];
    for (uint32_t i = 0; i < BUSTER_SNAPSHOT_PAGE_BYTES; i += 1)
    {
        reference[i] = (uint8_t)(17 + 29 * i + i / 31);
    }
    for (uint64_t sample = 0; guarded && sample < 1028; sample += 1)
    {
        const uint64_t length = sample < 1026 ? sample : page - (1027 - sample);
        uint8_t* bytes = mapping + page - length;
        memcpy(bytes, reference, length);
        uint64_t offsets[2] = { 0, length };
        uint8_t expected[16];
        uint8_t actual[16];
        RuntimePiece piece = { 0 };
        Runtime runtime = {
            .pieces = &piece,
            .snapshot = mapping,
            .snapshot_data = reference,
            .piece_data = offsets,
            .piece_hashes = expected,
        };
        runtime_piece_hash(&runtime, 0, expected);
        runtime.snapshot_data = bytes;
        runtime_piece_hash(&runtime, 0, actual);
        snapshot_test_expect(&tally, memcmp(expected, actual, sizeof(actual)) == 0, "the same bytes at a guarded tail", length);
        if (length != 0)
        {
            bytes[0] ^= 0x5a;
            snapshot_test_expect(&tally, !runtime_piece_current(&runtime, 0), "the first byte is checked", length);
            bytes[0] ^= 0x5a;
            bytes[length - 1] ^= 0x5a;
            snapshot_test_expect(&tally, !runtime_piece_current(&runtime, 0), "the last byte is checked", length);
            bytes[length - 1] ^= 0x5a;
        }
    }
    if (mapping != MAP_FAILED)
    {
        munmap(mapping, 2 * page);
    }
    return snapshot_test_report(&tally);
}

// ---------------------------------------------------------------------------------------------------------------------
// run_snapshot_tests

static int run_snapshot_tests(int argc, char** argv)
{
    uint64_t seed = 1;
    uint64_t functions = BUSTER_EXECUTABLE_TEST_DEFAULT_FUNCTIONS;
    const char* parent = oracle_temporary_directory();
    bool keep = false;
    bool valid = true;
    for (int i = 0; i < argc; i += 1)
    {
        if (strcmp(argv[i], "--seed") == 0 && i + 1 < argc)
        {
            valid = valid && executable_test_parse_u64(argv[i + 1], &seed);
            i += 1;
        }
        else if (strcmp(argv[i], "--functions") == 0 && i + 1 < argc)
        {
            valid = valid && executable_test_parse_u64(argv[i + 1], &functions) && functions >= 1 && functions <= BUSTER_LINK_PROGRAM_MAX_COUNT;
            i += 1;
        }
        else if (strcmp(argv[i], "--directory") == 0 && i + 1 < argc)
        {
            parent = argv[i + 1];
            i += 1;
        }
        else if (strcmp(argv[i], "--keep") == 0)
        {
            keep = true;
        }
        else
        {
            valid = false;
        }
    }
    ExecutableTestDirectory directory = {
        .keep = keep,
    };
    const int length = snprintf(directory.path, sizeof(directory.path), "%s/buster-snapshot-XXXXXX", parent);
    int result = 1;
    Runtime runtime;
    RuntimeProbe compiler;
    const RuntimeError imported = valid ? runtime_import(&runtime) : RUNTIME_ERROR_NONE;
    if (!valid)
    {
        fprintf(stderr, "usage: test-snapshot [--seed N] [--functions N] [--directory PATH] [--keep]\n");
    }
    else if (imported != RUNTIME_ERROR_NONE)
    {
        fprintf(stderr, "the runtime didn't import: error %d, %s\n", (int)imported, runtime.failed_file);
    }
    else if (!snapshot_compiler(&compiler))
    {
        fprintf(stderr, "test-snapshot: this executable has no identity (/proc/self/exe)\n");
    }
    else if (length <= 0 || (uint64_t)length + 64 >= sizeof(directory.path) || mkdtemp(directory.path) == 0)
    {
        fprintf(stderr, "test-snapshot: can't make a directory in %s\n", parent);
    }
    else if (!x86_encoder_initialized && !x86_encoder_initialize())
    {
        fprintf(stderr, "the encoder's templates can't be built\n");
    }
    else
    {
        bool passed = snapshot_test_packet_hashes();
        passed = snapshot_test_round_trip(&directory, &runtime, &compiler, "round trip", "round-trip") && passed;
        // A static executable's runtime, whose snapshot has the archives' members, references and groups, a static
        // PIE's, with the same archives behind its own crt objects, and a shared library's, a dynamic PIE's without its
        // start object.
        Runtime static_runtime;
        Runtime static_pie_runtime;
        Runtime shared_runtime;
        // And a position-dependent dynamic executable's (-no-pie, #1503): a dynamic PIE's libraries behind crt1.o,
        // crtbegin.o and crtend.o.
        Runtime no_pie_runtime;
        const RuntimeError static_imported = runtime_import_static(&static_runtime);
        const RuntimeError static_pie_imported = runtime_import_static_pie(&static_pie_runtime);
        const RuntimeError shared_imported = runtime_import_shared(&shared_runtime);
        const RuntimeError no_pie_imported = runtime_import_kind(&no_pie_runtime, RUNTIME_KIND_NO_PIE);
        const bool statics = static_imported == RUNTIME_ERROR_NONE;
        const bool static_pies = static_pie_imported == RUNTIME_ERROR_NONE;
        const bool shareds = shared_imported == RUNTIME_ERROR_NONE;
        const bool no_pies = no_pie_imported == RUNTIME_ERROR_NONE;
        printf("%s", !statics ? "static round trip: the static runtime didn't import\n" : "");
        printf("%s", !static_pies ? "static PIE round trip: the static PIE's runtime didn't import\n" : "");
        printf("%s", !shareds ? "shared round trip: the shared library's runtime didn't import\n" : "");
        printf("%s", !no_pies ? "no-PIE round trip: the position-dependent executable's runtime didn't import\n" : "");
        passed = statics && snapshot_test_round_trip(&directory, &static_runtime, &compiler, "static round trip", "static-round-trip") && passed;
        passed = static_pies && snapshot_test_round_trip(&directory, &static_pie_runtime, &compiler, "static PIE round trip", "static-pie-round-trip") && passed;
        passed = shareds && snapshot_test_round_trip(&directory, &shared_runtime, &compiler, "shared round trip", "shared-round-trip") && passed;
        passed = no_pies && snapshot_test_round_trip(&directory, &no_pie_runtime, &compiler, "no-PIE round trip", "no-pie-round-trip") && passed;
        passed = snapshot_test_links(&directory, &runtime, &compiler, seed, (uint32_t)functions, "links", "links") && passed;
        passed = statics && snapshot_test_links(&directory, &static_runtime, &compiler, seed, (uint32_t)functions, "static links", "static-links") && passed;
        passed = static_pies && snapshot_test_links(&directory, &static_pie_runtime, &compiler, seed, (uint32_t)functions, "static PIE links", "static-pie-links") && passed;
        passed = snapshot_test_opening(&directory, &runtime, &compiler) && passed;
        const Runtime* const runtimes[RUNTIME_KINDS] = {
            [RUNTIME_KIND_DYNAMIC] = &runtime,
            [RUNTIME_KIND_STATIC] = &static_runtime,
            [RUNTIME_KIND_STATIC_PIE] = &static_pie_runtime,
            [RUNTIME_KIND_SHARED] = &shared_runtime,
            [RUNTIME_KIND_NO_PIE] = &no_pie_runtime,
        };
        passed = statics && static_pies && shareds && no_pies && snapshot_test_kinds(&directory, runtimes, &compiler) && passed;
        passed = snapshot_test_staleness(&directory, &runtime, &compiler) && passed;
        passed = snapshot_test_deferred(&directory, &runtime, &compiler) && passed;
        passed = shareds && snapshot_test_deferred(&directory, &shared_runtime, &compiler) && passed;
        passed = snapshot_test_invalid(&directory, &runtime, &compiler, "invalid files", "invalid") && passed;
        passed = static_pies && snapshot_test_invalid(&directory, &static_pie_runtime, &compiler, "static PIE invalid files", "static-pie-invalid") && passed;
        passed = snapshot_test_damaged(&directory, &runtime, &compiler, seed, "damaged pieces", "damaged") && passed;
        passed = statics && snapshot_test_damaged(&directory, &static_runtime, &compiler, seed, "static damaged pieces", "static-damaged") && passed;
        passed = static_pies && snapshot_test_damaged(&directory, &static_pie_runtime, &compiler, seed, "static PIE damaged pieces", "static-pie-damaged") && passed;
        passed = snapshot_test_concurrency(&directory, &runtime, &compiler) && passed;
        passed = snapshot_test_directories(&directory, &compiler) && passed;
        if (statics)
        {
            runtime_release(&static_runtime);
        }
        if (static_pies)
        {
            runtime_release(&static_pie_runtime);
        }
        if (shareds)
        {
            runtime_release(&shared_runtime);
        }
        if (no_pies)
        {
            runtime_release(&no_pie_runtime);
        }
        result = passed ? 0 : 1;
        if (keep)
        {
            printf("kept %s\n", directory.path);
        }
        else
        {
            rmdir(directory.path);
        }
    }
    if (valid)
    {
        runtime_release(&runtime);
    }
    return result;
}
#endif
