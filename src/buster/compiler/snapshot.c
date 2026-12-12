// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The runtime snapshot (docs/object-writer-and-linker.md, "The runtime snapshot"): what runtime_import makes of the C
// runtime, kept in a file in the cache directory, so that a link maps one file instead of finding, reading and
// importing the runtime's. runtime_open loads the snapshot if it still describes the system, and otherwise imports the
// runtime and writes a new snapshot; runtime_open_static, runtime_open_static_pie and runtime_open_shared do the same for
// a static executable's runtime, a static PIE's and a shared library's (runtime_import_static, runtime_import_static_pie
// and runtime_import_shared), each in a file of its own. Each kind's file holds that kind, which the loader checks.
//
// The file starts with a header and a directory: the probes, library versions, member names, pieces' marks and
// hashes, global-name lookup tables, archive references and COMDAT groups. Directory regions begin on cache lines;
// the records whose pointers loading rebases begin on a separate page. The directory is checked before any piece.
// After it, each piece occupies one contiguous packet: the 24 columns binding reads, its name bytes and its atom
// bytes. Columns have natural alignment and packets start on eight-byte boundaries. After the crt objects,
// a static image groups its startup members together. Global ids and archive selection retain their logical order.
// runtime_piece_view biases the packet's
// columns by their first ids. A static link now checks one range per joined piece instead of 26 slices scattered
// over library-wide columns, while a dynamic link still reads only the crt objects' compact prefix (#490, #2546).
// Columns binding never reads remain whole after the packets, outside both the directory and packet hashes.
//   - Validation: the file must have this format's magic, version and header, and the size its header gives; the
//     directory's packet hash covers the file-size field through the start of the first packet. This executable
//     must have written it (the identity of /proc/self/exe: st_dev,
//     st_ino, st_size, st_mtim and st_ctim, which a rebuild changes); its kind must be the one asked for; and every
//     non-deferred path the import probed must be as it was (runtime_probes_current). Binding checks libgcc_s's search
//     only when a strong reference or a version need can depend on it, or before reporting an undefined name. It also
//     checks permitted strong undefined names in shared libraries, which a newly installed library could define.
//     String offsets in the directory (header paths, probe paths, version names and member names) must fall
//     inside the strings region: the hash covers those bytes but does not bound them, and loading turns them
//     into pointers before it stats a probe. The directory's packet bounds and contiguous marks must fit the file
//     and every packet must hold its described columns and names, before a packet's bytes are read. A piece is
//     checked by binding when it first reads it: its packet hash must be the directory's (runtime_piece_current).
//     The layouts it holds are this executable's own, a link reads only what it wrote, and checks only what it reads: a static
//     hello world reads 442 of the static runtime's 2,622 pieces, and hashing all 8.6 MB took three quarters of the
//     load on the 9700X (docs/object-writer-and-linker.md, "The runtime snapshot"). A torn, truncated or corrupt file is
//     rebuilt rather than trusted, and none needs an fsync before its rename: a damaged directory makes the file
//     invalid, and a damaged piece fails the link that joins it (BIND_ERROR_SNAPSHOT), whose caller discards the file
//     (snapshot_discard) and opens the runtime again.
//   - Loading: the file is mapped privately, and the runtime's columns point into the mapping. The probes and the
//     libraries' versions hold offsets into the strings plus 1, 0 for none, and are rebased where they are, which
//     copies their page; the members' names and the link's names' and atoms' bytes hold such offsets too, into the
//     strings and the packet region, which the runtime's deltas make pointers where they are read
//     (runtime_view_name_bytes, runtime_view_atom_bytes and runtime_member_name). Loading writes no packet page.
//   - Writing: into a new file beside the snapshot, under a random name, then renamed over it: a process that has the
//     old one mapped keeps it whole, and two compilers that rebuild it at once write the same bytes, the last rename
//     winning.
//
// main.c includes this file after executable.c, whose hash it uses. runtime_open and its other kinds'
// (runtime_open_static, runtime_open_static_pie, runtime_open_shared) take BUSTER_LINKER_ENTRY rather than static:
// main.c's units compile them in one unit alone (link.c). Layout, in this order:
//   - API: SnapshotStatus, SnapshotResult and the entry points' prototypes.
//   - The file: its header, regions and columns.
//   - Writing.
//   - Loading.
//   - runtime_open.

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

// OS-dependent includes
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/mman.h>
#include <sys/random.h>
#include <sys/stat.h>

// ---------------------------------------------------------------------------------------------------------------------
// API

typedef enum SnapshotStatus
{
    // The snapshot described the system, and the runtime was loaded from it.
    SNAPSHOT_STATUS_LOADED,
    // There was none, it couldn't be opened or mapped, or there is no cache directory: the runtime was imported.
    SNAPSHOT_STATUS_MISSING,
    // It no longer described the system: another executable wrote it, or a path the import probed changed.
    SNAPSHOT_STATUS_STALE,
    // It wasn't a snapshot of this format: its magic, version, header or size, its regions or its hash were wrong.
    SNAPSHOT_STATUS_INVALID,
} SnapshotStatus;

// A load's phases, which snapshot_load can time (for benchmark-snapshot).
typedef enum SnapshotPhase
{
    // open, fstat, mmap and close.
    SNAPSHOT_PHASE_MAP,
    // The header's checks and the directory hash.
    SNAPSHOT_PHASE_HASH,
    // The columns pointed into the mapping and the records with pointers rebased.
    SNAPSHOT_PHASE_VIEW,
    // A stat of every path the import probed.
    SNAPSHOT_PHASE_PROBES,
    SNAPSHOT_PHASES,
} SnapshotPhase;

typedef struct SnapshotResult SnapshotResult;
struct SnapshotResult
{
    SnapshotStatus status;
    // For a runtime that was imported: the import's outcome, whether its snapshot was written, and if not, the call
    // that failed and errno.
    RuntimeError error;
    bool written;
    const char* call;
    int system_error;
};

// The cache directory, as the XDG base directory specification has it: $XDG_CACHE_HOME/buster, or without it
// $HOME/.cache/buster. False, with an empty path, if neither is set to an absolute path or the path does not fit.
static __attribute__((unused)) bool snapshot_directory(char* path, uint64_t capacity);
// The runtime: loaded from the snapshot in `directory` if it describes the system, otherwise imported and its snapshot
// written there, the directory made if it is missing. With no directory (0), imported. A snapshot that can't be written
// doesn't fail the import. runtime_release frees the runtime either way. runtime_open_static, runtime_open_static_pie
// and runtime_open_shared do the same for a static executable's runtime, a static PIE's and a shared library's.
BUSTER_LINKER_ENTRY __attribute__((unused)) SnapshotResult runtime_open(Runtime* runtime, const char* directory);
// For an environment-selected cache: never create its parent directories.
BUSTER_LINKER_ENTRY __attribute__((unused)) SnapshotResult runtime_open_cache(Runtime* runtime, const char* directory, RuntimeKind kind);
BUSTER_LINKER_ENTRY __attribute__((unused)) SnapshotResult runtime_open_static(Runtime* runtime, const char* directory);
BUSTER_LINKER_ENTRY __attribute__((unused)) SnapshotResult runtime_open_static_pie(Runtime* runtime, const char* directory);
BUSTER_LINKER_ENTRY __attribute__((unused)) SnapshotResult runtime_open_shared(Runtime* runtime, const char* directory);
// Removes a kind's snapshot from `directory`, as the caller of a link whose binding found a piece of a loaded runtime
// damaged does (BIND_ERROR_SNAPSHOT), before it releases the runtime and opens it again, which then imports it and
// writes a new snapshot: whether no snapshot of the kind is there now.
static __attribute__((unused)) bool snapshot_discard(const char* directory, RuntimeKind kind);

// ---------------------------------------------------------------------------------------------------------------------
// The file

#define BUSTER_SNAPSHOT_MAGIC 0x504e535254535542ull
#define BUSTER_SNAPSHOT_VERSION 11
// Each kind's file: a dynamic PIE's runtime's, a static executable's, a static PIE's, a shared library's and a
// position-dependent dynamic executable's (-no-pie).
#define BUSTER_SNAPSHOT_NAME "runtime.snapshot"
#define BUSTER_SNAPSHOT_STATIC_NAME "runtime-static.snapshot"
#define BUSTER_SNAPSHOT_STATIC_PIE_NAME "runtime-static-pie.snapshot"
#define BUSTER_SNAPSHOT_SHARED_NAME "runtime-shared.snapshot"
#define BUSTER_SNAPSHOT_NO_PIE_NAME "runtime-no-pie.snapshot"
#define BUSTER_SNAPSHOT_ALIGNMENT 64
// Packets start on an eight-byte boundary. Inside each, placing wider columns first gives them natural alignment.
#define BUSTER_SNAPSHOT_PIECE_ALIGNMENT 8
// The records with pointers start a page of their own, so that rebasing them copies a page (or as few as they need),
// and not the header's.
#define BUSTER_SNAPSHOT_PAGE_BYTES 4096
// The new file's name, in the snapshot's directory: the prefix, the process id, a dash and 16 random hexadecimal
// digits. And how many random names to try before giving up.
#define BUSTER_SNAPSHOT_TEMPORARY_PREFIX ".buster-snapshot-"
#define BUSTER_SNAPSHOT_NAME_ATTEMPTS 16
// The writer's arena: the strings and the file's image.
#define BUSTER_SNAPSHOT_WRITE_BYTES (256ull << 20)

// Linux MADV_POPULATE_WRITE (5.14), including with libc headers that predate it.
#define BUSTER_SNAPSHOT_MADV_POPULATE_WRITE 23

// The runtime's strings that the header points to, by their place in it.
typedef enum SnapshotPath
{
    SNAPSHOT_PATH_GCC_DIRECTORY,
    SNAPSHOT_PATH_GCC_VERSIONS,
    // RUNTIME_OBJECTS of them, in RuntimeObject order.
    SNAPSHOT_PATH_OBJECTS,
    SNAPSHOT_PATH_LIBC_SCRIPT = SNAPSHOT_PATH_OBJECTS + RUNTIME_OBJECTS,
    SNAPSHOT_PATH_LIBC,
    // BUSTER_RUNTIME_ARCHIVES of them, the archives' in their order.
    SNAPSHOT_PATH_ARCHIVES,
    SNAPSHOT_PATH_LOADER = SNAPSHOT_PATH_ARCHIVES + BUSTER_RUNTIME_ARCHIVES,
    SNAPSHOT_PATH_SONAME,
    SNAPSHOT_PATH_LOADER_SONAME,
    SNAPSHOT_PATH_GCC_S,
    SNAPSHOT_PATH_GCC_S_SONAME,
    SNAPSHOT_PATH_ABI_NOTE,
    SNAPSHOT_PATHS,
} SnapshotPath;

// The directory's regions, followed by the packet region and unused whole columns. The directory hash covers
// everything before the packets (SnapshotHeader.directory_bytes); each packet has its own hash in that directory.
typedef enum SnapshotRegion
{
    SNAPSHOT_REGION_PROBES,
    SNAPSHOT_REGION_VERSIONS,
    SNAPSHOT_REGION_LOADER_VERSIONS,
    SNAPSHOT_REGION_GCC_S_VERSIONS,
    SNAPSHOT_REGION_MEMBERS,
    SNAPSHOT_REGION_STRINGS,
    SNAPSHOT_REGION_PIECES,
    SNAPSHOT_REGION_BATCHES,
    SNAPSHOT_REGION_TARGET_CLASSES,
    SNAPSHOT_REGION_PIECE_HASHES,
    SNAPSHOT_REGION_PIECE_DATA,
    SNAPSHOT_REGION_GLOBAL_OFFSET,
    SNAPSHOT_REGION_GLOBAL_LENGTH,
    SNAPSHOT_REGION_GLOBAL_HASH,
    SNAPSHOT_REGION_GLOBAL_DEFINITION,
    SNAPSHOT_REGION_GLOBAL_MEMBER,
    SNAPSHOT_REGION_GLOBAL_EXPORT,
    SNAPSHOT_REGION_GLOBAL_REFERENCED,
    SNAPSHOT_REGION_GLOBAL_LINKER,
    SNAPSHOT_REGION_INDEX_START,
    SNAPSHOT_REGION_INDEX_ORDER,
    SNAPSHOT_REGION_INDEX_HASH,
    SNAPSHOT_REGION_FILTER,
    SNAPSHOT_REGION_EXPORT_VERSION,
    SNAPSHOT_REGION_EXPORT_FLAGS,
    SNAPSHOT_REGION_LOADER_EXPORT_VERSION,
    SNAPSHOT_REGION_LOADER_EXPORT_FLAGS,
    SNAPSHOT_REGION_GCC_S_EXPORT_VERSION,
    SNAPSHOT_REGION_GCC_S_EXPORT_FLAGS,
    SNAPSHOT_REGION_REFERENCE_BEGIN,
    SNAPSHOT_REGION_REFERENCES,
    SNAPSHOT_REGION_REFERENCE_MEMBERS,
    SNAPSHOT_REGION_GROUP_BEGIN,
    SNAPSHOT_REGION_GROUPS,
    SNAPSHOT_REGION_GROUP_ATOMS,
    // Each piece's binding columns, names and atom bytes, in piece order, one contiguous packet per piece.
    SNAPSHOT_REGION_DATA,
    // The columns nothing reads of a loaded runtime, whole: the atoms' addresses and input-section type, entry size
    // and flags (the last three read by a scripted layout), and the symbols' GOT slots, dynamic indices, versions and
    // references, the linker's, which the runtime leaves 0, and the bindings, which only the import uses.
    SNAPSHOT_REGION_ATOM_ADDRESS,
    SNAPSHOT_REGION_ATOM_TYPE,
    SNAPSHOT_REGION_ATOM_ENTSIZE,
    SNAPSHOT_REGION_ATOM_FLAGS,
    SNAPSHOT_REGION_SYMBOL_GOT_SLOT,
    SNAPSHOT_REGION_SYMBOL_DYNAMIC_INDEX,
    SNAPSHOT_REGION_SYMBOL_VERSION,
    SNAPSHOT_REGION_SYMBOL_REFERENCE,
    SNAPSHOT_REGION_BINDINGS,
    SNAPSHOT_REGION_BATCH_DATA,
    SNAPSHOT_REGIONS,
} SnapshotRegion;

// The directory ends where the packets begin. The full unused columns follow the packets and are never hashed or
// read by binding. Record names remain available to tests through snapshot_record_offset; they are not file regions.
#define BUSTER_SNAPSHOT_PIECE_REGIONS SNAPSHOT_REGION_DATA

typedef enum SnapshotRecord
{
    SNAPSHOT_REGION_NAME_BYTES = SNAPSHOT_REGIONS + RUNTIME_PIECE_NAME_BYTES,
    SNAPSHOT_REGION_NAME_LENGTH = SNAPSHOT_REGIONS + RUNTIME_PIECE_NAME_LENGTH,
    SNAPSHOT_REGION_NAME_HASH = SNAPSHOT_REGIONS + RUNTIME_PIECE_NAME_HASH,
    SNAPSHOT_REGION_ATOM_CLASS = SNAPSHOT_REGIONS + RUNTIME_PIECE_ATOM_CLASS,
    SNAPSHOT_REGION_ATOM_ALIGNMENT = SNAPSHOT_REGIONS + RUNTIME_PIECE_ATOM_ALIGNMENT,
    SNAPSHOT_REGION_ATOM_UNIT = SNAPSHOT_REGIONS + RUNTIME_PIECE_ATOM_UNIT,
    SNAPSHOT_REGION_ATOM_SIZE = SNAPSHOT_REGIONS + RUNTIME_PIECE_ATOM_SIZE,
    SNAPSHOT_REGION_ATOM_BYTES = SNAPSHOT_REGIONS + RUNTIME_PIECE_ATOM_BYTES,
    SNAPSHOT_REGION_ATOM_FIXUP_BEGIN = SNAPSHOT_REGIONS + RUNTIME_PIECE_ATOM_FIXUP_BEGIN,
    SNAPSHOT_REGION_ATOM_FIXUP_COUNT = SNAPSHOT_REGIONS + RUNTIME_PIECE_ATOM_FIXUP_COUNT,
    SNAPSHOT_REGION_SYMBOL_NAME = SNAPSHOT_REGIONS + RUNTIME_PIECE_SYMBOL_NAME,
    SNAPSHOT_REGION_SYMBOL_ATOM = SNAPSHOT_REGIONS + RUNTIME_PIECE_SYMBOL_ATOM,
    SNAPSHOT_REGION_SYMBOL_VALUE = SNAPSHOT_REGIONS + RUNTIME_PIECE_SYMBOL_VALUE,
    SNAPSHOT_REGION_SYMBOL_SIZE = SNAPSHOT_REGIONS + RUNTIME_PIECE_SYMBOL_SIZE,
    SNAPSHOT_REGION_SYMBOL_FLAGS = SNAPSHOT_REGIONS + RUNTIME_PIECE_SYMBOL_FLAGS,
    SNAPSHOT_REGION_SYMBOL_SOURCE = SNAPSHOT_REGIONS + RUNTIME_PIECE_SYMBOL_SOURCE,
    SNAPSHOT_REGION_FIXUP_OFFSET = SNAPSHOT_REGIONS + RUNTIME_PIECE_FIXUP_OFFSET,
    SNAPSHOT_REGION_FIXUP_TARGET = SNAPSHOT_REGIONS + RUNTIME_PIECE_FIXUP_TARGET,
    SNAPSHOT_REGION_FIXUP_ADDEND = SNAPSHOT_REGIONS + RUNTIME_PIECE_FIXUP_ADDEND,
    SNAPSHOT_REGION_FIXUP_KIND = SNAPSHOT_REGIONS + RUNTIME_PIECE_FIXUP_KIND,
    SNAPSHOT_REGION_WIDE_ADDENDS = SNAPSHOT_REGIONS + RUNTIME_PIECE_WIDE_ADDENDS,
    SNAPSHOT_REGION_PRIORITY_ATOM = SNAPSHOT_REGIONS + RUNTIME_PIECE_PRIORITY_ATOM,
    SNAPSHOT_REGION_PRIORITY_VALUE = SNAPSHOT_REGIONS + RUNTIME_PIECE_PRIORITY_VALUE,
    SNAPSHOT_REGION_SYMBOL_NAMES = SNAPSHOT_REGIONS + RUNTIME_PIECE_SYMBOL_NAMES,
} SnapshotRecord;

static uint64_t snapshot_region_alignment(uint32_t region)
{
    return region < BUSTER_SNAPSHOT_PIECE_REGIONS ? BUSTER_SNAPSHOT_ALIGNMENT : BUSTER_SNAPSHOT_PIECE_ALIGNMENT;
}

// A string, by its offset in the strings plus 1 (0 for none) and its length. Each is followed by a NUL there.
typedef struct SnapshotString SnapshotString;
struct SnapshotString
{
    uint64_t offset;
    uint64_t length;
};

typedef struct SnapshotPlace SnapshotPlace;
struct SnapshotPlace
{
    uint64_t offset;
    uint64_t bytes;
};

// How many records of each kind the runtime has, and of them the crt objects', where the names run's two parts are in
// the data and the global names' strings in the strings, and the room a link that binds against it needs
// (Runtime.name_room and atom_room).
typedef struct SnapshotCounts SnapshotCounts;
struct SnapshotCounts
{
    // The runtime's kind, and its archives' number and each one's first member.
    uint32_t kind;
    uint32_t archives;
    uint32_t first_members[BUSTER_RUNTIME_ARCHIVES];
    uint32_t probes;
    // libc.so.6's versions, the loader's and libgcc_s.so.1's.
    uint32_t versions;
    uint32_t loader_versions;
    uint32_t gcc_s_versions;
    uint32_t members;
    // Each of the link's tables, record 0 among them.
    uint32_t names;
    uint32_t atoms;
    uint32_t symbols;
    uint32_t fixups;
    uint32_t wide_addends;
    uint32_t priorities;
    uint32_t pieces;
    // The pieces' references, groups and the groups' atoms, and the groups' distinct signatures.
    uint32_t references;
    uint32_t groups;
    uint32_t group_atoms;
    uint32_t group_signatures;
    uint32_t globals;
    uint32_t bucket_bits;
    uint32_t filter_bits;
    // libc.so.6's exports, the loader's and libgcc_s.so.1's.
    uint32_t exports;
    uint32_t loader_exports;
    uint32_t gcc_s_exports;
    uint32_t member_unit;
    // The crt objects' records in each of the link's tables, from record 0: each table's records before the first
    // member's, checked against the directory's marks at the end of the crt packets.
    uint32_t object_names;
    uint32_t object_atoms;
    uint32_t object_symbols;
    uint32_t object_fixups;
    uint32_t object_wide_addends;
    uint32_t object_priorities;
    // The total names' bytes, and those in the crt objects' packets; the pieces' marks preserve their original offsets.
    uint64_t names_run_bytes;
    uint64_t object_name_bytes;
    uint64_t global_strings;
    uint64_t global_strings_bytes;
    uint64_t name_room;
    uint64_t atom_room;
};

typedef struct SnapshotHeader SnapshotHeader;
struct SnapshotHeader
{
    uint64_t magic;
    uint32_t version;
    uint32_t header_bytes;
    uint8_t hash[16];
    uint64_t file_bytes;
    // The directory's bytes, from the file's start: what its hash covers.
    uint64_t directory_bytes;
    uint64_t cold_offset;
    RuntimeCapacity startup_capacity;
    // The executable that wrote it: an identity alone, without a path.
    RuntimeProbe compiler;
    SnapshotCounts counts;
    SnapshotString paths[SNAPSHOT_PATHS];
    SnapshotPlace regions[SNAPSHOT_REGIONS];
};

_Static_assert(sizeof(SnapshotHeader) <= BUSTER_SNAPSHOT_PAGE_BYTES, "the header fits in the first page");

// Where the runtime keeps a region's column (or array of records), the size of its elements, and which of them the
// region holds: `count` from element `first` (the members' records of a column binding reads, the column's elements from
// the first member's).
typedef struct SnapshotColumn SnapshotColumn;
struct SnapshotColumn
{
    void** column;
    uint64_t element;
    uint64_t first;
    uint64_t count;
};

// The directory and unused whole columns point into the mapping. Binding's active columns live inside packets and
// receive their temporary view only after runtime_piece_current checks that packet.
static void snapshot_columns(Runtime* runtime, const SnapshotCounts* counts, SnapshotColumn* columns)
{
    Link* link = &runtime->link;
    RuntimeNames* names = &runtime->global_names;
    // A header's counts may be anything until it is checked (snapshot_valid_header): a members' count that would be
    // negative is past any file's size.
    const uint64_t starts = counts->bucket_bits < 32 ? ((uint64_t)1 << counts->bucket_bits) + 1 : 0;
    const uint64_t filter = counts->filter_bits < 32 ? (uint64_t)1 << counts->filter_bits : 0;
    columns[SNAPSHOT_REGION_PROBES] = (SnapshotColumn){ (void**)&runtime->probes, sizeof(RuntimeProbe), 0, counts->probes };
    columns[SNAPSHOT_REGION_VERSIONS] = (SnapshotColumn){ (void**)&runtime->libc.versions, sizeof(ImportVersion), 0, counts->versions };
    columns[SNAPSHOT_REGION_LOADER_VERSIONS] = (SnapshotColumn){ (void**)&runtime->loader.versions, sizeof(ImportVersion), 0, counts->loader_versions };
    columns[SNAPSHOT_REGION_GCC_S_VERSIONS] = (SnapshotColumn){ (void**)&runtime->gcc_s.versions, sizeof(ImportVersion), 0, counts->gcc_s_versions };
    columns[SNAPSHOT_REGION_MEMBERS] = (SnapshotColumn){ (void**)&runtime->members, sizeof(ImportMember), 0, counts->members };
    columns[SNAPSHOT_REGION_STRINGS] = (SnapshotColumn){ 0, 1, 0, 0 };
    columns[SNAPSHOT_REGION_PIECES] = (SnapshotColumn){ (void**)&runtime->pieces, sizeof(RuntimePiece), 0, counts->pieces };
    const uint64_t batches = counts->kind == RUNTIME_KIND_STATIC || counts->kind == RUNTIME_KIND_STATIC_PIE ? ((uint64_t)counts->members + 63) / 64 : 0;
    columns[SNAPSHOT_REGION_TARGET_CLASSES] = (SnapshotColumn){ (void**)&runtime->target_classes, 1, 0, runtime_kind_is_static((RuntimeKind)counts->kind) ? (uint64_t)counts->globals + 1 : 0 };
    columns[SNAPSHOT_REGION_BATCHES] = (SnapshotColumn){ (void**)&runtime->batches, sizeof(RuntimeBatch), 0, runtime_batch_count((uint32_t)batches) };
    columns[SNAPSHOT_REGION_BATCH_DATA] = (SnapshotColumn){ (void**)&runtime->batch_data, 1, 0, 0 };
    columns[SNAPSHOT_REGION_PIECE_HASHES] = (SnapshotColumn){ (void**)&runtime->piece_hashes, 16, 0, counts->pieces };
    columns[SNAPSHOT_REGION_PIECE_DATA] = (SnapshotColumn){ (void**)&runtime->piece_data, sizeof(*runtime->piece_data), 0, (uint64_t)counts->pieces + 1 };
    columns[SNAPSHOT_REGION_GLOBAL_OFFSET] = (SnapshotColumn){ (void**)&names->offset, sizeof(*names->offset), 0, counts->globals };
    columns[SNAPSHOT_REGION_GLOBAL_LENGTH] = (SnapshotColumn){ (void**)&names->length, sizeof(*names->length), 0, counts->globals };
    columns[SNAPSHOT_REGION_GLOBAL_HASH] = (SnapshotColumn){ (void**)&names->hash, sizeof(*names->hash), 0, counts->globals };
    columns[SNAPSHOT_REGION_GLOBAL_DEFINITION] = (SnapshotColumn){ (void**)&names->definition, sizeof(*names->definition), 0, counts->globals };
    columns[SNAPSHOT_REGION_GLOBAL_MEMBER] = (SnapshotColumn){ (void**)&names->member, sizeof(*names->member), 0, counts->globals };
    columns[SNAPSHOT_REGION_GLOBAL_EXPORT] = (SnapshotColumn){ (void**)&names->export, sizeof(*names->export), 0, counts->globals };
    columns[SNAPSHOT_REGION_GLOBAL_REFERENCED] = (SnapshotColumn){ (void**)&names->referenced, sizeof(*names->referenced), 0, counts->globals };
    columns[SNAPSHOT_REGION_GLOBAL_LINKER] = (SnapshotColumn){ (void**)&names->linker, sizeof(*names->linker), 0, counts->globals };
    columns[SNAPSHOT_REGION_INDEX_START] = (SnapshotColumn){ (void**)&names->index.start, sizeof(*names->index.start), 0, starts };
    columns[SNAPSHOT_REGION_INDEX_ORDER] = (SnapshotColumn){ (void**)&names->index.order, sizeof(*names->index.order), 0, counts->globals };
    columns[SNAPSHOT_REGION_INDEX_HASH] = (SnapshotColumn){ (void**)&names->index.hash, sizeof(*names->index.hash), 0, counts->globals };
    columns[SNAPSHOT_REGION_FILTER] = (SnapshotColumn){ (void**)&names->filter, sizeof(*names->filter), 0, filter };
    columns[SNAPSHOT_REGION_EXPORT_VERSION] = (SnapshotColumn){ (void**)&runtime->libc.exports.version, sizeof(*runtime->libc.exports.version), 0, counts->exports };
    columns[SNAPSHOT_REGION_EXPORT_FLAGS] = (SnapshotColumn){ (void**)&runtime->libc.exports.flags, sizeof(*runtime->libc.exports.flags), 0, counts->exports };
    columns[SNAPSHOT_REGION_LOADER_EXPORT_VERSION] =
        (SnapshotColumn){ (void**)&runtime->loader.exports.version, sizeof(*runtime->loader.exports.version), 0, counts->loader_exports };
    columns[SNAPSHOT_REGION_LOADER_EXPORT_FLAGS] = (SnapshotColumn){ (void**)&runtime->loader.exports.flags, sizeof(*runtime->loader.exports.flags), 0, counts->loader_exports };
    columns[SNAPSHOT_REGION_GCC_S_EXPORT_VERSION] =
        (SnapshotColumn){ (void**)&runtime->gcc_s.exports.version, sizeof(*runtime->gcc_s.exports.version), 0, counts->gcc_s_exports };
    columns[SNAPSHOT_REGION_GCC_S_EXPORT_FLAGS] = (SnapshotColumn){ (void**)&runtime->gcc_s.exports.flags, sizeof(*runtime->gcc_s.exports.flags), 0, counts->gcc_s_exports };
    columns[SNAPSHOT_REGION_REFERENCE_BEGIN] = (SnapshotColumn){ (void**)&runtime->reference_begin, sizeof(*runtime->reference_begin), 0, (uint64_t)counts->pieces + 1 };
    columns[SNAPSHOT_REGION_REFERENCES] = (SnapshotColumn){ (void**)&runtime->references, sizeof(*runtime->references), 0, counts->references };
    columns[SNAPSHOT_REGION_REFERENCE_MEMBERS] = (SnapshotColumn){ (void**)&runtime->reference_members, sizeof(*runtime->reference_members), 0, counts->references };
    columns[SNAPSHOT_REGION_GROUP_BEGIN] = (SnapshotColumn){ (void**)&runtime->group_begin, sizeof(*runtime->group_begin), 0, (uint64_t)counts->pieces + 1 };
    columns[SNAPSHOT_REGION_GROUPS] = (SnapshotColumn){ (void**)&runtime->groups, sizeof(RuntimeGroup), 0, counts->groups };
    columns[SNAPSHOT_REGION_GROUP_ATOMS] = (SnapshotColumn){ (void**)&runtime->group_atoms, sizeof(*runtime->group_atoms), 0, counts->group_atoms };
    columns[SNAPSHOT_REGION_DATA] = (SnapshotColumn){ 0, 1, 0, 0 };
    columns[SNAPSHOT_REGION_ATOM_ADDRESS] = (SnapshotColumn){ (void**)&link->atoms.address, sizeof(*link->atoms.address), 0, counts->atoms };
    columns[SNAPSHOT_REGION_ATOM_TYPE] = (SnapshotColumn){ (void**)&link->atoms.type, sizeof(*link->atoms.type), 0, counts->atoms };
    columns[SNAPSHOT_REGION_ATOM_ENTSIZE] = (SnapshotColumn){ (void**)&link->atoms.entsize, sizeof(*link->atoms.entsize), 0, counts->atoms };
    columns[SNAPSHOT_REGION_ATOM_FLAGS] = (SnapshotColumn){ (void**)&link->atoms.flags, sizeof(*link->atoms.flags), 0, counts->atoms };
    columns[SNAPSHOT_REGION_SYMBOL_GOT_SLOT] = (SnapshotColumn){ (void**)&link->symbols.got_slot, sizeof(*link->symbols.got_slot), 0, counts->symbols };
    columns[SNAPSHOT_REGION_SYMBOL_DYNAMIC_INDEX] = (SnapshotColumn){ (void**)&link->symbols.dynamic_index, sizeof(*link->symbols.dynamic_index), 0, counts->symbols };
    columns[SNAPSHOT_REGION_SYMBOL_VERSION] = (SnapshotColumn){ (void**)&link->symbols.version, sizeof(*link->symbols.version), 0, counts->symbols };
    columns[SNAPSHOT_REGION_SYMBOL_REFERENCE] = (SnapshotColumn){ (void**)&link->symbols.reference, sizeof(*link->symbols.reference), 0, counts->symbols };
    columns[SNAPSHOT_REGION_BINDINGS] = (SnapshotColumn){ (void**)&runtime->bindings, sizeof(RuntimeBinding), 0, counts->symbols };
}

// The place of a binding column's record in a validated snapshot, for corruption tests. Directory ids stay global;
// only their physical placement changes. The first piece also owns record zero.
static __attribute__((unused)) uint64_t snapshot_record_offset(const SnapshotHeader* header, uint32_t region, uint64_t record)
{
    const uint8_t* file = (const uint8_t*)header;
    const RuntimePiece* pieces = (const RuntimePiece*)(file + header->regions[SNAPSHOT_REGION_PIECES].offset);
    const uint32_t column = region - SNAPSHOT_REGIONS;
    uint32_t piece = 0;
    while (piece + 1 < header->counts.pieces && runtime_piece_records(pieces[piece].end, column) <= record)
    {
        piece += 1;
    }
    const ImportMark begin = runtime_piece_first(&pieces[piece], piece == 0);
    const RuntimePieceLayout layout = runtime_piece_layout(&pieces[piece], piece == 0);
    return header->regions[SNAPSHOT_REGION_DATA].offset + pieces[piece].packet_offset + layout.offsets[column] +
           (record - runtime_piece_records(begin, column)) * runtime_piece_widths[column];
}

// The runtime's strings that the header points to, by SnapshotPath.
static void snapshot_paths(Runtime* runtime, String8** paths)
{
    paths[SNAPSHOT_PATH_GCC_DIRECTORY] = &runtime->gcc_directory;
    paths[SNAPSHOT_PATH_GCC_VERSIONS] = &runtime->gcc_versions;
    for (uint32_t i = 0; i < RUNTIME_OBJECTS; i += 1)
    {
        paths[SNAPSHOT_PATH_OBJECTS + i] = &runtime->object_paths[i];
    }
    paths[SNAPSHOT_PATH_LIBC_SCRIPT] = &runtime->libc_script;
    paths[SNAPSHOT_PATH_LIBC] = &runtime->libc_path;
    for (uint32_t a = 0; a < BUSTER_RUNTIME_ARCHIVES; a += 1)
    {
        paths[SNAPSHOT_PATH_ARCHIVES + a] = &runtime->archives[a].path;
    }
    paths[SNAPSHOT_PATH_LOADER] = &runtime->loader_path;
    paths[SNAPSHOT_PATH_SONAME] = &runtime->libc.soname;
    paths[SNAPSHOT_PATH_LOADER_SONAME] = &runtime->loader.soname;
    paths[SNAPSHOT_PATH_GCC_S] = &runtime->gcc_s_path;
    paths[SNAPSHOT_PATH_GCC_S_SONAME] = &runtime->gcc_s.soname;
    paths[SNAPSHOT_PATH_ABI_NOTE] = &runtime->abi_note;
}

// The file name of a kind's snapshot, in the cache directory.
static const char* snapshot_name(RuntimeKind kind)
{
    static const char* const names[RUNTIME_KINDS] = {
        [RUNTIME_KIND_DYNAMIC] = BUSTER_SNAPSHOT_NAME,
        [RUNTIME_KIND_STATIC] = BUSTER_SNAPSHOT_STATIC_NAME,
        [RUNTIME_KIND_STATIC_PIE] = BUSTER_SNAPSHOT_STATIC_PIE_NAME,
        [RUNTIME_KIND_SHARED] = BUSTER_SNAPSHOT_SHARED_NAME,
        [RUNTIME_KIND_NO_PIE] = BUSTER_SNAPSHOT_NO_PIE_NAME,
    };
    return names[kind];
}

static bool snapshot_same_identity(const RuntimeProbe* a, const RuntimeProbe* b)
{
    return a->found == b->found && a->device == b->device && a->inode == b->inode && a->size == b->size && a->modified_seconds == b->modified_seconds &&
           a->modified_nanoseconds == b->modified_nanoseconds && a->changed_seconds == b->changed_seconds && a->changed_nanoseconds == b->changed_nanoseconds;
}

// On-disk probes are byte records until their bool representations are checked.
static bool snapshot_valid_probe(const RuntimeProbe* probe)
{
    const uint8_t* bytes = (const uint8_t*)probe;
    return bytes[offsetof(RuntimeProbe, directory)] <= 1 && bytes[offsetof(RuntimeProbe, found)] <= 1 && bytes[offsetof(RuntimeProbe, deferred)] <= 1;
}

// This executable's identity: what stat gives of /proc/self/exe, the file it was run from. False if it can't be had.
static bool snapshot_compiler(RuntimeProbe* compiler)
{
    struct stat status;
    const bool found = stat("/proc/self/exe", &status) == 0 && S_ISREG(status.st_mode);
    *compiler = (RuntimeProbe){ 0 };
    if (found)
    {
        runtime_identify(compiler, &status);
    }
    return found;
}

// The magic, version and header size have fixed values checked separately. Hash the entire
// remaining directory after the hash field with the same bounded AES loop as the piece packets.
static void snapshot_hash(const uint8_t* file, uint64_t bytes, uint8_t* hash)
{
    const uint64_t first = offsetof(SnapshotHeader, file_bytes);
    runtime_packet_hash(file + first, bytes - first, hash);
}

// A string of the strings, from its offset plus 1. The offset and length have already been checked against the
// strings region (snapshot_strings_inside): a matching directory hash does not by itself keep them inside the mapping.
static String8 snapshot_string(uint8_t* strings, SnapshotString string)
{
    String8 result = {
        .pointer = string.offset != 0 ? (char*)strings + string.offset - 1 : 0,
        .length = string.length,
    };
    return result;
}

// Whether `offset` (plus 1, 0 for none) and `length` name bytes inside a strings region of `bytes`, including the
// trailing NUL snapshot_add_string writes. An empty offset forms no pointer, whatever its length is.
static bool snapshot_string_inside(uint64_t bytes, uint64_t offset, uint64_t length)
{
    const bool none = offset == 0;
    const bool placed = offset != 0 && offset <= bytes && length <= bytes - offset;
    return none || placed;
}

// The string stored in a record at `field` (a String8 whose pointer holds the offset), for each of `count` records.
static bool snapshot_region_strings(const uint8_t* file, SnapshotPlace place, uint64_t element, uint64_t field, uint64_t count, uint64_t strings_bytes)
{
    const bool sized = element >= field + sizeof(uint64_t) * 2 && (count == 0 || element <= UINT64_MAX / count);
    bool result = sized;
    for (uint64_t i = 0; result && i < count; i += 1)
    {
        const uint8_t* record = file + place.offset + i * element;
        uint64_t offset = 0;
        uint64_t length = 0;
        memcpy(&offset, record + field, sizeof(offset));
        memcpy(&length, record + field + sizeof(offset), sizeof(length));
        result = snapshot_string_inside(strings_bytes, offset, length);
    }
    return result;
}

// Header paths, probe paths, version names and member names are offsets into the strings. They are rebased into
// pointers before anything stats or reads them, so a file whose hash matches can still point outside the mapping.
static bool snapshot_strings_inside(const SnapshotHeader* header, const uint8_t* file)
{
    const uint64_t bytes = header->regions[SNAPSHOT_REGION_STRINGS].bytes;
    bool result = true;
    for (uint32_t i = 0; result && i < SNAPSHOT_PATHS; i += 1)
    {
        result = snapshot_string_inside(bytes, header->paths[i].offset, header->paths[i].length);
    }
    result = result && snapshot_region_strings(file, header->regions[SNAPSHOT_REGION_PROBES], sizeof(RuntimeProbe), offsetof(RuntimeProbe, path), header->counts.probes, bytes);
    result = result && snapshot_region_strings(file, header->regions[SNAPSHOT_REGION_VERSIONS], sizeof(ImportVersion), offsetof(ImportVersion, name), header->counts.versions, bytes);
    result = result && snapshot_region_strings(file, header->regions[SNAPSHOT_REGION_LOADER_VERSIONS], sizeof(ImportVersion), offsetof(ImportVersion, name), header->counts.loader_versions, bytes);
    result = result && snapshot_region_strings(file, header->regions[SNAPSHOT_REGION_GCC_S_VERSIONS], sizeof(ImportVersion), offsetof(ImportVersion, name), header->counts.gcc_s_versions, bytes);
    result = result && snapshot_region_strings(file, header->regions[SNAPSHOT_REGION_MEMBERS], sizeof(ImportMember), offsetof(ImportMember, name), header->counts.members, bytes);
    return result;
}

// Points the directory and unused whole columns into a snapshot (mapped file or writer's image), writing no file
// bytes. Packet pointers are formed only as a piece is joined. Names and atom bytes keep file offsets, interpreted
// through the runtime's deltas; probes and versions retain string offsets until snapshot_rebase.
// `columns` are the header's columns of `runtime` (snapshot_columns), which loading already bounded.
static void snapshot_view_columns(Runtime* runtime, uint8_t* file, uint64_t bytes, const SnapshotColumn* columns)
{
    const SnapshotHeader* header = (const SnapshotHeader*)file;
    const SnapshotCounts counts = header->counts;
    *runtime = (Runtime){ 0 };
    for (uint32_t r = 0; r < SNAPSHOT_REGIONS; r += 1)
    {
        if (r != SNAPSHOT_REGION_STRINGS && r != SNAPSHOT_REGION_DATA)
        {
            *columns[r].column = file + header->regions[r].offset - columns[r].first * columns[r].element;
        }
    }
    uint8_t* strings = file + header->regions[SNAPSHOT_REGION_STRINGS].offset;
    uint8_t* data = file + header->regions[SNAPSHOT_REGION_DATA].offset;
    runtime->snapshot_data = data;
    runtime->startup_bytes = header->cold_offset;
    if (header->cold_offset != 0)
    {
        runtime->startup_capacity = header->startup_capacity;
    }
    runtime->batch_bytes = header->regions[SNAPSHOT_REGION_BATCH_DATA].bytes;
    runtime->byte_delta = (uintptr_t)data - 1;
    runtime->string_delta = (uintptr_t)strings - 1;
    String8* paths[SNAPSHOT_PATHS];
    snapshot_paths(runtime, paths);
    for (uint32_t i = 0; i < SNAPSHOT_PATHS; i += 1)
    {
        *paths[i] = snapshot_string(strings, header->paths[i]);
    }
    Link* link = &runtime->link;
    link->names.count = counts.names;
    link->names.capacity = counts.names;
    link->atoms.count = counts.atoms;
    link->atoms.capacity = counts.atoms;
    link->symbols.count = counts.symbols;
    link->symbols.capacity = counts.symbols;
    link->fixups.count = counts.fixups;
    link->fixups.capacity = counts.fixups;
    link->fixups.wide_count = counts.wide_addends;
    link->fixups.wide_capacity = counts.wide_addends;
    link->name_arena = &runtime->names;
    // Names are borrowed piece by piece, never materialized as another arena on load.
    runtime->names = (Arena){
        .length = counts.names_run_bytes,
        .capacity = counts.names_run_bytes,
    };
    runtime->probe_count = counts.probes;
    runtime->probe_capacity = counts.probes;
    runtime->libc.version_count = counts.versions;
    runtime->libc.exports.count = counts.exports;
    runtime->loader.version_count = counts.loader_versions;
    runtime->loader.exports.count = counts.loader_exports;
    runtime->gcc_s.version_count = counts.gcc_s_versions;
    runtime->gcc_s.exports.count = counts.gcc_s_exports;
    runtime->member_count = counts.members;
    runtime->member_unit = counts.member_unit;
    runtime->kind = (RuntimeKind)counts.kind;
    runtime->archive_count = counts.archives;
    for (uint32_t a = 0; a < counts.archives; a += 1)
    {
        RuntimeArchive* archive = &runtime->archives[a];
        const uint32_t end = a + 1 < counts.archives ? counts.first_members[a + 1] : counts.members;
        archive->first_member = counts.first_members[a];
        archive->archive.members = runtime->members + counts.first_members[a];
        archive->archive.member_count = end - counts.first_members[a];
    }
    runtime->group_signatures = counts.group_signatures;
    link->priorities.count = counts.priorities;
    link->priorities.capacity = counts.priorities;
    runtime->global_names.strings = strings + counts.global_strings;
    runtime->global_names.strings_length = counts.global_strings_bytes;
    runtime->global_names.count = counts.globals;
    runtime->global_names.index.bucket_bits = counts.bucket_bits;
    runtime->global_names.filter_bits = counts.filter_bits;
    runtime->name_room = counts.name_room;
    runtime->atom_room = counts.atom_room;
    runtime->snapshot = file;
    runtime->snapshot_bytes = bytes;
}

static void snapshot_view(Runtime* runtime, uint8_t* file, uint64_t bytes)
{
    SnapshotColumn columns[SNAPSHOT_REGIONS];
    snapshot_columns(runtime, &((const SnapshotHeader*)file)->counts, columns);
    snapshot_view_columns(runtime, file, bytes, columns);
}

// ---------------------------------------------------------------------------------------------------------------------
// Writing

static void snapshot_fail(SnapshotResult* result, const char* call, int error)
{
    if (result->call == 0)
    {
        result->call = call;
        result->system_error = error;
    }
}

// Counts of a runtime whose pieces' ids and names are contiguous (snapshot_pieces_contiguous). Packet placement
// preserves those marks, so the directory alone can size a link without reading a piece's body.
static SnapshotCounts snapshot_counts(const Runtime* runtime)
{
    const Link* link = &runtime->link;
    const uint32_t pieces = RUNTIME_OBJECTS + runtime->member_count;
    const ImportMark objects = runtime->pieces[RUNTIME_OBJECTS - 1].end;
    SnapshotCounts result = {
        .kind = runtime->kind,
        .archives = runtime->archive_count,
        .probes = runtime->probe_count,
        .versions = runtime->libc.version_count,
        .loader_versions = runtime->loader.version_count,
        .gcc_s_versions = runtime->gcc_s.version_count,
        .members = runtime->member_count,
        .names = link->names.count,
        .atoms = link->atoms.count,
        .symbols = link->symbols.count,
        .fixups = link->fixups.count,
        .wide_addends = link->fixups.wide_count,
        .priorities = link->priorities.count,
        .pieces = pieces,
        .references = runtime->reference_begin[pieces],
        .groups = runtime->group_begin[pieces],
        .group_atoms = runtime->group_begin[pieces] != 0 ? runtime->groups[runtime->group_begin[pieces] - 1].first + runtime->groups[runtime->group_begin[pieces] - 1].count : 0,
        .group_signatures = runtime->group_signatures,
        .globals = runtime->global_names.count,
        .bucket_bits = runtime->global_names.index.bucket_bits,
        .filter_bits = runtime->global_names.filter_bits,
        .exports = runtime->libc.exports.count,
        .loader_exports = runtime->loader.exports.count,
        .gcc_s_exports = runtime->gcc_s.exports.count,
        .member_unit = runtime->member_unit,
        .object_names = objects.names,
        .object_atoms = objects.atoms,
        .object_symbols = objects.symbols,
        .object_fixups = objects.fixups,
        .object_wide_addends = objects.wide_addends,
        .object_priorities = objects.priorities,
        .names_run_bytes = runtime->names.length,
        .object_name_bytes = objects.name_bytes,
        .global_strings_bytes = runtime->global_names.strings_length,
        .name_room = runtime->name_room,
        .atom_room = runtime->atom_room,
    };
    for (uint32_t a = 0; a < runtime->archive_count; a += 1)
    {
        result.first_members[a] = runtime->archives[a].first_member;
    }
    return result;
}

// Whether each table's records from record 1 on, and the names run, are the pieces' one after another, in piece order
// and none left over: a piece's records are then ranges of the columns, and its atoms' bytes a range of the data.
static bool snapshot_pieces_contiguous(const Runtime* runtime)
{
    const Link* link = &runtime->link;
    const uint32_t pieces = RUNTIME_OBJECTS + runtime->member_count;
    const ImportMark first = runtime->pieces[0].begin;
    const ImportMark last = runtime->pieces[pieces - 1].end;
    bool result = first.names == 1 && first.atoms == 1 && first.symbols == 1 && first.fixups == 1 && first.wide_addends == 1 && first.priorities == 1 &&
                  last.names == link->names.count && last.atoms == link->atoms.count && last.symbols == link->symbols.count && last.fixups == link->fixups.count &&
                  last.wide_addends == link->fixups.wide_count && last.priorities == link->priorities.count && last.name_bytes == runtime->names.length;
    for (uint32_t p = 0; result && p + 1 < pieces; p += 1)
    {
        const ImportMark end = runtime->pieces[p].end;
        const ImportMark next = runtime->pieces[p + 1].begin;
        result = end.names == next.names && end.atoms == next.atoms && end.symbols == next.symbols && end.fixups == next.fixups && end.wide_addends == next.wide_addends &&
                 end.priorities == next.priorities && end.name_bytes == next.name_bytes;
    }
    return result;
}

// Whether the writer copies the whole region from the runtime. The loader's and libgcc_s's version records retain
// their source padding; their name pointers are replaced with string offsets below.
static bool snapshot_region_copied(uint32_t region)
{
    return region != SNAPSHOT_REGION_PROBES && region != SNAPSHOT_REGION_VERSIONS && region != SNAPSHOT_REGION_MEMBERS && region != SNAPSHOT_REGION_STRINGS &&
           region != SNAPSHOT_REGION_TARGET_CLASSES && region != SNAPSHOT_REGION_BATCHES && region != SNAPSHOT_REGION_BATCH_DATA && region != SNAPSHOT_REGION_PIECE_HASHES && region != SNAPSHOT_REGION_PIECE_DATA && region != SNAPSHOT_REGION_DATA;
}

// The strings, as the writer builds them in the file's image: room for `capacity` bytes, of which `length` are used.
typedef struct SnapshotStrings SnapshotStrings;
struct SnapshotStrings
{
    uint8_t* bytes;
    uint64_t length;
    uint64_t capacity;
};

// Appends `length` bytes and a NUL: their offset plus 1, or 0 for no bytes (or no room, which `fits` records).
static uint64_t snapshot_add_string(SnapshotStrings* strings, const void* bytes, uint64_t length, bool* fits)
{
    uint64_t result = 0;
    const bool room = strings->capacity - strings->length > length;
    *fits = *fits && (bytes == 0 || room);
    if (bytes != 0 && room)
    {
        memcpy(strings->bytes + strings->length, bytes, length);
        strings->bytes[strings->length + length] = 0;
        result = strings->length + 1;
        strings->length += length + 1;
    }
    return result;
}

// The bytes the strings need: each string and its NUL, as snapshot_add_string adds them (none for no bytes).
static uint64_t snapshot_strings_bytes(const Runtime* runtime)
{
    String8* paths[SNAPSHOT_PATHS];
    snapshot_paths((Runtime*)runtime, paths);
    uint64_t result = runtime->global_names.strings_length + 1;
    for (uint32_t i = 0; i < SNAPSHOT_PATHS; i += 1)
    {
        result += paths[i]->pointer != 0 ? paths[i]->length + 1 : 0;
    }
    for (uint32_t p = 0; p < runtime->probe_count; p += 1)
    {
        result += runtime->probes[p].path.length + 1;
    }
    for (uint32_t v = 0; v < runtime->libc.version_count; v += 1)
    {
        result += runtime->libc.versions[v].name.length + 1;
    }
    for (uint32_t v = 0; v < runtime->loader.version_count; v += 1)
    {
        result += runtime->loader.versions[v].name.length + 1;
    }
    for (uint32_t v = 0; v < runtime->gcc_s.version_count; v += 1)
    {
        result += runtime->gcc_s.versions[v].name.length + 1;
    }
    for (uint32_t m = 0; m < runtime->member_count; m += 1)
    {
        result += runtime->members[m].name.length + 1;
    }
    return result;
}

// The bytes the packet region needs: each piece's columns, names and atom bytes, with column and packet alignment.
static uint64_t snapshot_data_bytes(const Runtime* runtime, uint64_t* offsets)
{
    uint64_t result = 0;
    for (uint32_t p = 0; p < RUNTIME_OBJECTS + runtime->member_count; p += 1)
    {
        const RuntimePiece* piece = &runtime->pieces[p];
        if (offsets != NULL)
        {
            offsets[p] = result;
        }
        result += runtime_piece_prefix_bytes(piece, p == 0);
        for (AtomId atom = piece->begin.atoms; atom < piece->end.atoms; atom += 1)
        {
            result += runtime->link.atoms.bytes[atom] != 0 ? runtime->link.atoms.size[atom] : 0;
        }
        result = (result + 7) & ~7ull;
    }
    if (offsets != NULL)
    {
        offsets[RUNTIME_OBJECTS + runtime->member_count] = result;
    }
    return result;
}

static void snapshot_piece_columns(const Link* link, const uint32_t* symbol_names, const void** columns)
{
    columns[RUNTIME_PIECE_NAME_BYTES] = link->names.bytes;
    columns[RUNTIME_PIECE_NAME_LENGTH] = link->names.length;
    columns[RUNTIME_PIECE_NAME_HASH] = link->names.hash;
    columns[RUNTIME_PIECE_ATOM_CLASS] = link->atoms.class;
    columns[RUNTIME_PIECE_ATOM_ALIGNMENT] = link->atoms.alignment_log2;
    columns[RUNTIME_PIECE_ATOM_UNIT] = link->atoms.unit;
    columns[RUNTIME_PIECE_ATOM_SIZE] = link->atoms.size;
    columns[RUNTIME_PIECE_ATOM_BYTES] = link->atoms.bytes;
    columns[RUNTIME_PIECE_ATOM_FIXUP_BEGIN] = link->atoms.fixup_begin;
    columns[RUNTIME_PIECE_ATOM_FIXUP_COUNT] = link->atoms.fixup_count;
    columns[RUNTIME_PIECE_SYMBOL_NAME] = link->symbols.name;
    columns[RUNTIME_PIECE_SYMBOL_ATOM] = link->symbols.atom;
    columns[RUNTIME_PIECE_SYMBOL_VALUE] = link->symbols.value;
    columns[RUNTIME_PIECE_SYMBOL_SIZE] = link->symbols.size;
    columns[RUNTIME_PIECE_SYMBOL_FLAGS] = link->symbols.flags;
    columns[RUNTIME_PIECE_SYMBOL_SOURCE] = link->symbols.source;
    columns[RUNTIME_PIECE_FIXUP_OFFSET] = link->fixups.offset;
    columns[RUNTIME_PIECE_FIXUP_TARGET] = link->fixups.target;
    columns[RUNTIME_PIECE_FIXUP_ADDEND] = link->fixups.addend;
    columns[RUNTIME_PIECE_FIXUP_KIND] = link->fixups.kind;
    columns[RUNTIME_PIECE_WIDE_ADDENDS] = link->fixups.wide_addends;
    columns[RUNTIME_PIECE_PRIORITY_ATOM] = link->priorities.atom;
    columns[RUNTIME_PIECE_PRIORITY_VALUE] = link->priorities.priority;
    columns[RUNTIME_PIECE_SYMBOL_NAMES] = symbol_names;
}

// A block join preserves a piece's atom and fixup order and remaps targets from its own symbol table. Validate
// those records with their final unit bias once. Only global target classes can change when a program is bound.
static void snapshot_check_runtime(const Runtime* runtime, uint8_t* classes)
{
    memset(classes, 0, (uint64_t)runtime->global_names.count + 1);
    Scratch scratch = scratch_begin(NULL);
    Link link = runtime->link;
    link.atoms.unit = BUSTER_ARENA_PUSH_ARRAY(scratch.arena, uint32_t, link.atoms.count);
    bool valid = link.atoms.unit != NULL;
    for (AtomId a = 0; valid && a < link.atoms.count; a += 1)
    {
        valid = runtime->link.atoms.unit[a] < BUSTER_LINK_UNIT_SHARED - 1;
        link.atoms.unit[a] = runtime->link.atoms.unit[a] + 1;
    }
    valid = valid && link_check(&link) == LINK_ERROR_NONE;
    for (uint32_t p = 0; valid && p < RUNTIME_OBJECTS + runtime->member_count; p += 1)
    {
        const RuntimePiece* piece = &runtime->pieces[p];
        uint64_t owned = 0;
        for (AtomId a = piece->begin.atoms; valid && a < piece->end.atoms; a += 1)
        {
            const FixupId first = link.atoms.fixup_begin[a];
            const uint32_t count = link.atoms.fixup_count[a];
            valid = count == 0 || (first >= piece->begin.fixups && first <= piece->end.fixups && count <= piece->end.fixups - first);
            owned += count;
        }
        valid = valid && owned == piece->end.fixups - piece->begin.fixups;
        for (SymbolId s = piece->begin.symbols; valid && s < piece->end.symbols; s += 1)
        {
            const bool local = (link.symbols.flags[s] & BUSTER_LINK_SYMBOL_BINDING) == BUSTER_LINK_SYMBOL_LOCAL;
            const AtomId atom = link.symbols.atom[s];
            const NameId name = link.symbols.name[s];
            valid = (runtime->symbol_names[s] == 0) == local && (!local || ((atom == 0 || (atom >= piece->begin.atoms && atom < piece->end.atoms)) &&
                    (name == 0 || (name >= piece->begin.names && name < piece->end.names))));
        }
        for (FixupId f = piece->begin.fixups; valid && f < piece->end.fixups; f += 1)
        {
            const SymbolId target = link.fixups.target[f];
            valid = target >= piece->begin.symbols && target < piece->end.symbols;
            const uint32_t entry = runtime->symbol_names[target];
            const uint8_t flags = link.symbols.flags[target];
            valid = valid && (entry == 0) == ((flags & BUSTER_LINK_SYMBOL_BINDING) == BUSTER_LINK_SYMBOL_LOCAL) && entry <= runtime->global_names.count;
            const uint8_t kind = link.fixups.kind[f] & BUSTER_LINK_FIXUP_KIND;
            if (valid && entry != 0 && kind != BUSTER_LINK_FIXUP_SIZE32 && kind != BUSTER_LINK_FIXUP_SIZE64)
            {
                classes[entry] |= (flags & BUSTER_LINK_SYMBOL_TYPE) == BUSTER_LINK_SYMBOL_TLS ? 2 : 1;
            }
        }
    }
    classes[0] = valid;
    scratch_end(scratch);
}

// Store a relocatable partial link. Its atom/name offsets point back to the original packets,
// so the aggregate adds only columns and never a second copy of libc text or constants.
static bool snapshot_batch_packet(const Runtime* runtime, const Link* link, const uint32_t* entries, RuntimeBatch* batch, Arena* image, uint64_t origin)
{
    const RuntimePieceLayout layout = runtime_piece_layout(&batch->records, false);
    for (SymbolId s = 1; s < link->symbols.count; s += 1)
    {
        batch->strong += entries[s] != 0 && (link->symbols.flags[s] & BUSTER_LINK_SYMBOL_BINDING) == BUSTER_LINK_SYMBOL_GLOBAL && bind_symbol_defined(link, s);
    }
    const uint64_t packet_bytes = layout.atoms + (((uint64_t)batch->strong * 4 + 7) & ~7ull);
    uint8_t* packet = arena_push(image, packet_bytes, 8);
    if (packet != NULL)
    {
        const void* columns[BUSTER_RUNTIME_PIECE_COLUMNS];
        snapshot_piece_columns(link, entries, columns);
        memset(packet, 0, packet_bytes);
        for (uint32_t c = 0; c < BUSTER_RUNTIME_PIECE_COLUMNS; c += 1)
        {
            const uint64_t count = runtime_piece_records(batch->records.end, c) - 1;
            const uint64_t width = runtime_piece_widths[c];
            uint8_t* to = packet + layout.offsets[c];
            if (c == RUNTIME_PIECE_NAME_BYTES || c == RUNTIME_PIECE_ATOM_BYTES)
            {
                const uintptr_t* pointers = columns[c];
                for (uint64_t i = 0; i < count; i += 1)
                {
                    ((uintptr_t*)to)[i] = pointers[i + 1] != 0 ? pointers[i + 1] - runtime->byte_delta : 0;
                }
            }
            else
            {
                memcpy(to, (const uint8_t*)columns[c] + width, width * count);
            }
        }
        batch->offset = (uint64_t)(packet - image->base) - origin;
        batch->bytes = packet_bytes;
        uint32_t* definitions = (uint32_t*)(packet + layout.atoms);
        uint32_t defined = 0;
        for (SymbolId s = 1; s < link->symbols.count; s += 1)
        {
            if (entries[s] != 0 && (link->symbols.flags[s] & BUSTER_LINK_SYMBOL_BINDING) == BUSTER_LINK_SYMBOL_GLOBAL && bind_symbol_defined(link, s))
            {
                definitions[defined++] = entries[s] - 1;
            }
        }
        runtime_packet_hash(packet, batch->bytes, batch->hash);
    }
    return packet != NULL;
}

// A packet view biases its columns by the original runtime ids. Keep every biased pointer inside the mapping.
static bool snapshot_packet_prefix(ImportMark begin, uint64_t prefix)
{
    return prefix >= begin.name_bytes && prefix >= 8ull * begin.names && prefix >= 8ull * begin.atoms &&
           prefix >= 8ull * begin.symbols && prefix >= 4ull * begin.fixups && prefix >= 8ull * begin.wide_addends && prefix >= 4ull * begin.priorities;
}

// Find the startup closure with the ordinary archive rules and no application definitions. Lay those members out
// after the CRT objects, with the remaining members following in a second run. Logical ids stay in archive order.
static uint64_t snapshot_place_startup(const Runtime* runtime, RuntimeCapacity* capacity, RuntimeBatch* batches, RuntimePiece* pieces, const uint64_t* offsets, uint64_t data_offset)
{
    const uint32_t words = (runtime->member_count + 63) / 64;
    memset(batches, 0, (uint64_t)runtime_batch_count(words) * sizeof(*batches));
    Arena work = arena_reserve(UINT64_C(1) << 32);
    uint64_t names = 0;
    uint64_t atoms = 0;
    const LinkCapacity cap = bind_capacity_closure(runtime, NULL, 0, &work, &names, &atoms, batches);
    *capacity = (RuntimeCapacity){ cap, names, atoms };
    Link link;
    Bind bind;
    bool ready = work.base != NULL && link_initialize(&link, &work, &work, cap) && bind_begin(&bind, &link, runtime, &work, 0, &work);
    uint64_t boundary = offsets[RUNTIME_OBJECTS];
    if (ready)
    {
        bind_closure(&bind, &link);
        for (uint32_t w = 0; w < words; w += 1)
        {
            RuntimeBatch* batch = &batches[w];
            batch->startup = bind.members_needed[w];
            batch->original_offset = boundary;
            for (uint64_t left = batch->startup; left != 0; left &= left - 1)
            {
                const uint32_t p = RUNTIME_OBJECTS + 64 * w + (uint32_t)__builtin_ctzll(left);
                boundary += offsets[p + 1] - offsets[p];
            }
            batch->original_bytes = boundary - batch->original_offset;
        }
        for (uint32_t w = 0; w < words; w += BUSTER_RUNTIME_BATCH_WORDS)
        {
            const uint32_t end = words - w < BUSTER_RUNTIME_BATCH_WORDS ? words : w + BUSTER_RUNTIME_BATCH_WORDS;
            RuntimeBatch* group = &batches[words + w / BUSTER_RUNTIME_BATCH_WORDS];
            group->original_offset = batches[w].original_offset;
            group->original_bytes = batches[end - 1].original_offset + batches[end - 1].original_bytes - group->original_offset;
        }
        uint64_t hot = offsets[RUNTIME_OBJECTS];
        uint64_t cold = boundary;
        for (uint32_t m = 0; ready && m < runtime->member_count; m += 1)
        {
            const uint32_t p = RUNTIME_OBJECTS + m;
            uint64_t* next = (batches[m / 64].startup >> (m % 64) & 1) != 0 ? &hot : &cold;
            pieces[p].packet_offset = *next;
            ready = snapshot_packet_prefix(pieces[p].begin, data_offset + *next);
            *next += offsets[p + 1] - offsets[p];
        }
    }
    arena_release(&work);
    if (!ready)
    {
        memset(batches, 0, (uint64_t)runtime_batch_count(words) * sizeof(*batches));
        for (uint32_t m = 0; m < runtime->member_count; m += 1)
        {
            pieces[RUNTIME_OBJECTS + m].packet_offset = offsets[RUNTIME_OBJECTS + m];
        }
    }
    return ready ? boundary : 0;
}

// Each matching window can join independently. A changed window, a COMDAT selection or a group whose symbols
// cannot be merged uses the original members in archive order. Both representations refer to the same atom bytes.
static bool snapshot_batches(Runtime* runtime, RuntimeBatch* batches, Arena* image)
{
    const uint32_t words = (runtime->member_count + 63) / 64;
    const uint64_t origin = image->length;
    Arena work = arena_reserve(UINT64_C(1) << 32);
    uint64_t names = 0;
    uint64_t atoms = 0;
    const LinkCapacity cap = bind_capacity(runtime, &names, &atoms);
    Link empty;
    bool ready = work.base != NULL && link_initialize(&empty, &work, &work, cap);
    Bind bind;
    Link head = ready ? empty : (Link){ 0 };
    ready = ready && bind_begin_borrowed(&bind, &head, runtime, &work, 0, &work);
    if (ready)
    {
        bind.resolving = true;
        bind.program_symbols = 1;
        uint32_t* entries = BUSTER_ARENA_PUSH_ARRAY(&work, uint32_t, empty.symbols.capacity);
        const uint32_t signature_words = (runtime->group_signatures + 63) / 64;
        uint64_t* before = BUSTER_ARENA_PUSH_ARRAY(&work, uint64_t, (uint64_t)(words + 1) * signature_words + 1);
        ready = entries != NULL && before != NULL;
        if (ready)
        {
            memcpy(before, bind.signatures, (uint64_t)signature_words * sizeof(uint64_t));
            // Prefixes of the startup closure's COMDAT selections. A prepared group may be reused
            // only when its incoming signatures agree with the actual earlier members in this program.
            for (uint32_t w = 0; w < words; w += 1)
            {
                uint64_t* next = before + (uint64_t)(w + 1) * signature_words;
                memcpy(next, next - signature_words, (uint64_t)signature_words * sizeof(uint64_t));
                for (uint64_t left = batches[w].startup; left != 0; left &= left - 1)
                {
                    const uint32_t p = RUNTIME_OBJECTS + 64 * w + (uint32_t)__builtin_ctzll(left);
                    for (uint32_t g = runtime->group_begin[p]; g < runtime->group_begin[p + 1]; g += 1)
                    {
                        const uint32_t id = runtime->groups[g].signature;
                        next[id / 64] |= UINT64_C(1) << (id % 64);
                    }
                }
            }
        }
        for (uint32_t index = 0; ready && index < runtime_batch_count(words); index += 1)
        {
            const bool group = index >= words;
            const uint32_t first = group ? (index - words) * BUSTER_RUNTIME_BATCH_WORDS : index;
            const uint32_t limit = group && words - first >= BUSTER_RUNTIME_BATCH_WORDS ? first + BUSTER_RUNTIME_BATCH_WORDS : group ? words : first + 1;
            if ((group && limit - first < 2) || (!group && __builtin_popcountll(batches[index].startup) < 2))
            {
                continue;
            }
            Link link = empty;
            const ImportMark begin = import_mark(&link, &work);
            memset(bind.name_symbols, 0, runtime->global_names.count * sizeof(SymbolId));
            bind.named_count = 0;
            bind.error = BIND_ERROR_NONE;
            memcpy(bind.signatures, before + (uint64_t)first * signature_words, (uint64_t)signature_words * sizeof(uint64_t));
            RuntimeBatch batch = batches[index];
            bool plain = true;
            for (uint32_t w = first; plain && w < limit; w += 1)
            {
                for (uint64_t left = batches[w].startup; plain && left != 0; left &= left - 1)
                {
                    const uint32_t p = RUNTIME_OBJECTS + 64 * w + (uint32_t)__builtin_ctzll(left);
                    const RuntimePiece* piece = &runtime->pieces[p];
                    const uint64_t name_bytes = piece->end.name_bytes - piece->begin.name_bytes;
                    const uint64_t room = batch.copied_names + name_bytes;
                    batch.name_room = room > batch.name_room ? room : batch.name_room;
                    uint64_t raw_names = 0;
                    uint64_t raw_atoms = 0;
                    bind_capacity_piece(runtime, p, &batch.raw, &raw_names, &raw_atoms);
                    for (uint32_t g = runtime->group_begin[p]; plain && g < runtime->group_begin[p + 1]; g += 1)
                    {
                        const uint32_t id = runtime->groups[g].signature;
                        plain = batch.signatures == 0 || batch.signature_word == id / 64;
                        batch.signature_word = id / 64;
                        batch.signatures |= UINT64_C(1) << (id % 64);
                    }
                    const uint64_t mark = work.length;
                    const NameId name_first = link.names.count;
                    plain = plain && bind_join(&bind, &link, p);
                    if (plain && work.length != mark)
                    {
                        // A discarded COMDAT's record-wise join copied its names. Store the original pointers
                        // in the packet and preserve that join's name-room consumption on replay.
                        RuntimePieceView view = { 0 };
                        runtime_piece_view(runtime, p, &view);
                        for (NameId name = piece->begin.names; name < piece->end.names; name += 1)
                        {
                            link.names.bytes[name_first + name - piece->begin.names] = runtime_view_name_bytes(runtime, &view, name);
                        }
                        batch.copied_names += work.length - mark;
                    }
                    arena_pop_to(&work, mark);
                }
            }
            if (plain && batch.signatures != 0)
            {
                batch.prior_signatures = before[(uint64_t)first * signature_words + batch.signature_word] & batch.signatures;
                plain = link_check(&link) == LINK_ERROR_NONE;
            }
            if (plain)
            {
                memset(entries, 0, link.symbols.count * sizeof(*entries));
                for (uint32_t i = 0; i < bind.named_count; i += 1)
                {
                    const uint32_t entry = bind.named[i];
                    entries[bind.name_symbols[entry]] = entry + 1;
                }
                batch.records = (RuntimePiece){ .begin = begin, .end = import_mark(&link, &work) };
                batch.records.begin.name_bytes = 0;
                batch.records.end.name_bytes = 0;
                batch.records.begin.arena = 0;
                batch.records.end.arena = 0;
                ready = snapshot_batch_packet(runtime, &link, entries, &batch, image, origin);
                if (ready)
                {
                    runtime_packet_hash(runtime->snapshot_data + batch.original_offset, batch.original_bytes, batch.original_hash);
                    batches[index] = batch;
                }
            }
        }
    }
    arena_release(&work);
    return ready;
}

// The file's image of the runtime, from `arena`: its bytes and size, or 0 if the arena has no room, a pointer of the
// runtime's isn't in what it should point into, or its pieces' records aren't one after another
// (snapshot_pieces_contiguous). The pieces' hashes come last, over the image as a loaded runtime sees it
// (snapshot_view), then the directory's.
static uint8_t* snapshot_image(const Runtime* runtime, const RuntimeProbe* compiler, Arena* arena, uint64_t* file_bytes)
{
    // Only imports are serialized. A loaded runtime already owns the mapped packet representation.
    Runtime source = *runtime;
    SnapshotColumn columns[SNAPSHOT_REGIONS];
    SnapshotHeader header = {
        .magic = BUSTER_SNAPSHOT_MAGIC,
        .version = BUSTER_SNAPSHOT_VERSION,
        .header_bytes = sizeof(SnapshotHeader),
        .counts = snapshot_counts(runtime),
    };
    snapshot_columns(&source, &header.counts, columns);
    const uint64_t strings_bytes = snapshot_strings_bytes(runtime);
    const uint64_t data_bytes = runtime->snapshot == 0 ? snapshot_data_bytes(runtime, NULL) : 0;
    uint64_t end = sizeof(SnapshotHeader);
    for (uint32_t r = 0; r < SNAPSHOT_REGIONS; r += 1)
    {
        const uint64_t alignment = r == 0 ? BUSTER_SNAPSHOT_PAGE_BYTES : snapshot_region_alignment(r);
        const uint64_t offset = (end + alignment - 1) & ~(alignment - 1);
        const uint64_t bytes = r == SNAPSHOT_REGION_STRINGS ? strings_bytes : r == SNAPSHOT_REGION_DATA ? data_bytes : columns[r].element * columns[r].count;
        header.regions[r] = (SnapshotPlace){ offset, bytes };
        end = offset + bytes;
    }
    header.directory_bytes = header.regions[BUSTER_SNAPSHOT_PIECE_REGIONS].offset;
    uint8_t* image = arena_push(arena, end, BUSTER_SNAPSHOT_ALIGNMENT);
    bool fits = image != 0 && runtime->snapshot == 0 && snapshot_pieces_contiguous(runtime);
    if (fits)
    {
        // Fault in the fresh mapping before the individual records first touch its pages. If the kernel cannot
        // populate them here, the writes below fault them in normally. Existing page contents are preserved.
        if (arena->mapping_bytes != 0 && image == arena->base)
        {
            madvise(image, end, BUSTER_SNAPSHOT_MADV_POPULATE_WRITE);
        }
        // The header and each region have writers of their own. Only the alignment gaps have no writer.
        uint64_t previous_end = sizeof(header);
        for (uint32_t r = 0; r < SNAPSHOT_REGIONS; r += 1)
        {
            const SnapshotPlace place = header.regions[r];
            if (place.offset != previous_end)
            {
                memset(image + previous_end, 0, place.offset - previous_end);
            }
            if (snapshot_region_copied(r) && place.bytes != 0)
            {
                memcpy(image + place.offset, (const uint8_t*)*columns[r].column + columns[r].first * columns[r].element, place.bytes);
            }
            previous_end = place.offset + place.bytes;
        }
        // The strings: the global names' first, so that their offset is the counts', then the paths, then the records'
        // strings, each written in its record as it goes in.
        SnapshotStrings strings = {
            .bytes = image + header.regions[SNAPSHOT_REGION_STRINGS].offset,
            .capacity = strings_bytes,
        };
        header.counts.global_strings = snapshot_add_string(&strings, runtime->global_names.strings, runtime->global_names.strings_length, &fits) - 1;
        String8* paths[SNAPSHOT_PATHS];
        snapshot_paths(&source, paths);
        for (uint32_t i = 0; i < SNAPSHOT_PATHS; i += 1)
        {
            header.paths[i] = (SnapshotString){
                .offset = snapshot_add_string(&strings, paths[i]->pointer, paths[i]->length, &fits),
                .length = paths[i]->length,
            };
        }
        RuntimeProbe* probes = (RuntimeProbe*)(image + header.regions[SNAPSHOT_REGION_PROBES].offset);
        const size_t flags_end = offsetof(RuntimeProbe, deferred) + sizeof(probes->deferred);
        for (uint32_t p = 0; p < header.counts.probes; p += 1)
        {
            const RuntimeProbe* probe = &runtime->probes[p];
            probes[p].path.pointer = (char*)(uintptr_t)snapshot_add_string(&strings, probe->path.pointer, probe->path.length, &fits);
            probes[p].path.length = probe->path.length;
            probes[p].directory = probe->directory;
            probes[p].found = probe->found;
            probes[p].deferred = probe->deferred;
            memset((uint8_t*)&probes[p] + flags_end, 0, offsetof(RuntimeProbe, device) - flags_end);
            probes[p].device = probe->device;
            probes[p].inode = probe->inode;
            probes[p].size = probe->size;
            probes[p].modified_seconds = probe->modified_seconds;
            probes[p].modified_nanoseconds = probe->modified_nanoseconds;
            probes[p].changed_seconds = probe->changed_seconds;
            probes[p].changed_nanoseconds = probe->changed_nanoseconds;
        }
        // libc.so.6's versions, then the loader's and libgcc_s.so.1's, each with its name in the strings.
        const ImportLibrary* const libraries[] = { &runtime->libc, &runtime->loader, &runtime->gcc_s };
        static const SnapshotRegion regions[] = { SNAPSHOT_REGION_VERSIONS, SNAPSHOT_REGION_LOADER_VERSIONS, SNAPSHOT_REGION_GCC_S_VERSIONS };
        for (uint32_t library = 0; library < BUSTER_ARRAY_LENGTH(libraries); library += 1)
        {
            const ImportLibrary* source = libraries[library];
            const SnapshotRegion region = regions[library];
            ImportVersion* versions = (ImportVersion*)(image + header.regions[region].offset);
            for (uint32_t v = 0; v < source->version_count; v += 1)
            {
                const ImportVersion* version = &source->versions[v];
                versions[v].name.pointer = (char*)(uintptr_t)snapshot_add_string(&strings, version->name.pointer, version->name.length, &fits);
                if (region == SNAPSHOT_REGION_VERSIONS)
                {
                    versions[v].name.length = version->name.length;
                    versions[v].hash = version->hash;
                    versions[v].index = version->index;
                    versions[v].base = version->base;
                    const size_t fields_end = offsetof(ImportVersion, base) + sizeof(version->base);
                    memset((uint8_t*)&versions[v] + fields_end, 0, sizeof(*version) - fields_end);
                }
            }
        }
        ImportMember* members = (ImportMember*)(image + header.regions[SNAPSHOT_REGION_MEMBERS].offset);
        for (uint32_t m = 0; m < header.counts.members; m += 1)
        {
            const String8 name = runtime_member_name(runtime, m);
            members[m].name.pointer = (char*)(uintptr_t)snapshot_add_string(&strings, name.pointer, name.length, &fits);
            members[m].name.length = name.length;
            members[m].bytes = (String8){ 0 };
            members[m].offset = runtime->members[m].offset;
            members[m].nested = 0;
        }
        fits = fits && strings.length == strings_bytes;
        // A piece's columns, names and atom bytes are adjacent, in the same piece order as binding joins them. Only
        // pointer columns change values: their packet-region offsets retain the runtime's common byte delta.
        uint8_t* data = image + header.regions[SNAPSHOT_REGION_DATA].offset;
        uint64_t* piece_data = (uint64_t*)(image + header.regions[SNAPSHOT_REGION_PIECE_DATA].offset);
        const Link* link = &runtime->link;
        const void* source_columns[BUSTER_RUNTIME_PIECE_COLUMNS];
        snapshot_piece_columns(link, runtime->symbol_names, source_columns);
        RuntimePiece* pieces = (RuntimePiece*)(image + header.regions[SNAPSHOT_REGION_PIECES].offset);
        snapshot_data_bytes(runtime, piece_data);
        for (uint32_t p = 0; p < header.counts.pieces; p += 1)
        {
            pieces[p].packet_offset = piece_data[p];
        }
        if (runtime_kind_is_static(runtime->kind))
        {
            snapshot_check_runtime(runtime, image + header.regions[SNAPSHOT_REGION_TARGET_CLASSES].offset);
            header.cold_offset = snapshot_place_startup(runtime, &header.startup_capacity, (RuntimeBatch*)(image + header.regions[SNAPSHOT_REGION_BATCHES].offset),
                                                        pieces, piece_data, header.regions[SNAPSHOT_REGION_DATA].offset);
        }
        for (uint32_t p = 0; fits && p < header.counts.pieces; p += 1)
        {
            const RuntimePiece* piece = &runtime->pieces[p];
            const ImportMark begin = runtime_piece_first(piece, p == 0);
            const ImportMark finish = piece->end;
            const RuntimePieceLayout layout = runtime_piece_layout(piece, p == 0);
            const uint64_t packet_offset = pieces[p].packet_offset;
            uint64_t at = packet_offset;
            uint8_t* packet = data + at;
            uint64_t previous = 0;
            for (uint32_t i = 0; i < BUSTER_RUNTIME_PIECE_COLUMNS; i += 1)
            {
                const uint32_t c = runtime_packet_columns[i];
                const uint64_t first = runtime_piece_records(begin, c);
                const uint64_t bytes = ((uint64_t)runtime_piece_records(finish, c) - first) * runtime_piece_widths[c];
                if (c != RUNTIME_PIECE_NAME_BYTES && c != RUNTIME_PIECE_ATOM_BYTES && bytes != 0)
                {
                    memcpy(packet + layout.offsets[c], (const uint8_t*)source_columns[c] + first * runtime_piece_widths[c], bytes);
                }
                previous = layout.offsets[c] + bytes;
            }
            memset(packet + previous, 0, layout.names - previous);
            memcpy(packet + layout.names, runtime->names.base + begin.name_bytes, finish.name_bytes - begin.name_bytes);
            uint64_t* names = (uint64_t*)(packet + layout.offsets[RUNTIME_PIECE_NAME_BYTES]);
            for (NameId name = begin.names; fits && name < finish.names; name += 1)
            {
                const uint8_t* bytes = link->names.bytes[name];
                const uintptr_t place = (uintptr_t)bytes - (uintptr_t)runtime->names.base;
                const bool inside = name == 0 || (bytes != 0 && place >= begin.name_bytes && place <= finish.name_bytes && finish.name_bytes - place >= link->names.length[name]);
                fits = inside;
                names[name - begin.names] = name != 0 ? packet_offset + layout.names + place - begin.name_bytes + 1 : 0;
            }
            uint64_t* atoms = (uint64_t*)(packet + layout.offsets[RUNTIME_PIECE_ATOM_BYTES]);
            at += layout.atoms;
            for (AtomId atom = begin.atoms; fits && atom < finish.atoms; atom += 1)
            {
                const uint8_t* bytes = link->atoms.bytes[atom];
                const uint64_t size = bytes != 0 ? link->atoms.size[atom] : 0;
                atoms[atom - begin.atoms] = bytes != 0 ? at + 1 : 0;
                if (size != 0)
                {
                    memcpy(data + at, bytes, size);
                }
                at += size;
            }
            const uint64_t aligned = (at + 7) & ~7ull;
            memset(data + at, 0, aligned - at);
            fits = fits && aligned - packet_offset == piece_data[p + 1] - piece_data[p];
        }
    }
    if (fits)
    {
        header.file_bytes = end;
        header.compiler = *compiler;
        header.compiler.path = (String8){ 0 };
        memcpy(image, &header, sizeof(header));
        Runtime view;
        snapshot_view(&view, image, end);
        uint8_t* hashes = image + header.regions[SNAPSHOT_REGION_PIECE_HASHES].offset;
        for (uint32_t p = 0; p < header.counts.pieces; p += 1)
        {
            runtime_piece_hash(&view, p, hashes + 16 * (uint64_t)p);
        }
        if (header.cold_offset != 0)
        {
            const uint64_t before = arena->length;
            fits = snapshot_batches(&view, (RuntimeBatch*)(image + header.regions[SNAPSHOT_REGION_BATCHES].offset), arena);
            header.regions[SNAPSHOT_REGION_BATCH_DATA].bytes = arena->length - before;
            end += arena->length - before;
            header.file_bytes = end;
            memcpy(image, &header, sizeof(header));
        }
        snapshot_hash(image, header.directory_bytes, header.hash);
        memcpy(image + offsetof(SnapshotHeader, hash), header.hash, sizeof(header.hash));
    }
    *file_bytes = fits ? end : 0;
    return fits ? image : 0;
}

// Makes the directory and the ones it is in that are missing, as private ones (mode 0700), as the XDG specification
// asks of a cache directory.
static bool snapshot_make_directory(const char* directory, SnapshotResult* result)
{
    char path[BUSTER_RUNTIME_PATH_BYTES];
    const uint64_t length = strlen(directory);
    bool made = length != 0 && length < sizeof(path);
    if (made)
    {
        memcpy(path, directory, length + 1);
    }
    for (uint64_t i = 1; made && i <= length; i += 1)
    {
        if (path[i] == '/' || path[i] == 0)
        {
            const char end = path[i];
            path[i] = 0;
            const int error = mkdir(path, 0700) == 0 ? 0 : errno;
            made = error == 0 || error == EEXIST;
            if (!made)
            {
                snapshot_fail(result, "mkdir", error);
            }
            path[i] = end;
        }
    }
    if (length == 0 || length >= sizeof(path))
    {
        snapshot_fail(result, "the directory", ENAMETOOLONG);
    }
    return made;
}

// Creates only the cache's own directories. For HOME, .cache can be made only under an existing HOME; for XDG,
// the selected cache root itself must already exist. No missing ancestor is created, even if a root disappears.
static bool snapshot_make_cache(const char* directory, SnapshotResult* result, bool home)
{
    bool made = true;
    if (home)
    {
        char parent[BUSTER_RUNTIME_PATH_BYTES];
        const uint64_t length = strlen(directory);
        const uint64_t suffix = sizeof("/buster") - 1;
        made = length > suffix && length < sizeof(parent) && strcmp(directory + length - suffix, "/buster") == 0;
        if (made)
        {
            memcpy(parent, directory, length - suffix);
            parent[length - suffix] = 0;
            const int error = mkdir(parent, 0700) == 0 ? 0 : errno;
            made = error == 0 || error == EEXIST;
            if (!made)
            {
                snapshot_fail(result, "mkdir", error);
            }
        }
        else
        {
            snapshot_fail(result, "the directory", EINVAL);
        }
    }
    if (made)
    {
        const int error = mkdir(directory, 0700) == 0 ? 0 : errno;
        made = error == 0 || error == EEXIST;
        if (!made)
        {
            snapshot_fail(result, "mkdir", error);
        }
    }
    return made;
}

// Writes the bytes into a new file in `directory` under a random name, then renames it to `path`.
static bool snapshot_write_file(const char* directory, const char* path, const uint8_t* image, uint64_t bytes, SnapshotResult* result)
{
    char written[BUSTER_RUNTIME_PATH_BYTES];
    int descriptor = -1;
    int create_error = EEXIST;
    for (uint32_t attempt = 0; descriptor < 0 && create_error == EEXIST && attempt < BUSTER_SNAPSHOT_NAME_ATTEMPTS; attempt += 1)
    {
        uint64_t random = 0;
        if (getrandom(&random, sizeof(random), GRND_NONBLOCK) != (ssize_t)sizeof(random))
        {
            random = __rdtsc();
        }
        const int length = snprintf(written, sizeof(written), "%s/" BUSTER_SNAPSHOT_TEMPORARY_PREFIX "%d-%016llx", directory, (int)getpid(), (unsigned long long)random);
        descriptor = length > 0 && (uint64_t)length < sizeof(written) ? open(written, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0644) : -1;
        create_error = descriptor >= 0 ? 0 : length > 0 && (uint64_t)length < sizeof(written) ? errno : ENAMETOOLONG;
    }
    bool done = descriptor >= 0;
    if (!done)
    {
        snapshot_fail(result, "open", create_error);
    }
    uint64_t sent = 0;
    while (done && sent < bytes)
    {
        const ssize_t count = write(descriptor, image + sent, bytes - sent);
        const int error = count > 0 || (count < 0 && errno == EINTR) ? 0 : count == 0 ? EIO : errno;
        sent += count > 0 ? (uint64_t)count : 0;
        done = error == 0;
        if (!done)
        {
            snapshot_fail(result, "write", error);
        }
    }
    if (descriptor >= 0 && close(descriptor) != 0 && done)
    {
        snapshot_fail(result, "close", errno);
        done = false;
    }
    if (done && rename(written, path) != 0)
    {
        snapshot_fail(result, "rename", errno);
        done = false;
    }
    if (descriptor >= 0 && !done)
    {
        unlink(written);
    }
    return done;
}

// Writes the runtime's snapshot into `directory` as `compiler` wrote it, under its kind's name (snapshot_name).
static bool snapshot_write_mode(const Runtime* runtime, const char* directory, const RuntimeProbe* compiler, SnapshotResult* result, bool bounded, bool home)
{
    char path[BUSTER_RUNTIME_PATH_BYTES];
    const int length = snprintf(path, sizeof(path), "%s/%s", directory, snapshot_name(runtime->kind));
    const bool named = length > 0 && (uint64_t)length < sizeof(path);
    if (!named)
    {
        snapshot_fail(result, "the directory", ENAMETOOLONG);
    }
    Arena arena = named ? arena_reserve(BUSTER_SNAPSHOT_WRITE_BYTES) : (Arena){ 0 };
    uint64_t bytes = 0;
    const uint8_t* image = arena.base != 0 ? snapshot_image(runtime, compiler, &arena, &bytes) : 0;
    if (named && image == 0)
    {
        snapshot_fail(result, "the image", ENOMEM);
    }
    const bool written = image != 0 && (bounded ? snapshot_make_cache(directory, result, home) : snapshot_make_directory(directory, result)) &&
                         snapshot_write_file(directory, path, image, bytes, result);
    arena_release(&arena);
    return written;
}

static __attribute__((unused)) bool snapshot_write(const Runtime* runtime, const char* directory, const RuntimeProbe* compiler, SnapshotResult* result)
{
    return snapshot_write_mode(runtime, directory, compiler, result, false, false);
}

// ---------------------------------------------------------------------------------------------------------------------
// Loading

// The records with pointers the loader writes, a few dozen: the probes' paths and the libraries' versions' names,
// offsets into the strings plus 1 until now.
static void snapshot_rebase(Runtime* runtime)
{
    const SnapshotHeader* header = (const SnapshotHeader*)runtime->snapshot;
    uint8_t* strings = runtime->snapshot + header->regions[SNAPSHOT_REGION_STRINGS].offset;
    for (uint32_t p = 0; p < runtime->probe_count; p += 1)
    {
        runtime->probes[p].path = snapshot_string(strings, (SnapshotString){ (uint64_t)(uintptr_t)runtime->probes[p].path.pointer, runtime->probes[p].path.length });
    }
    for (uint32_t v = 0; v < runtime->libc.version_count; v += 1)
    {
        ImportVersion* version = &runtime->libc.versions[v];
        version->name = snapshot_string(strings, (SnapshotString){ (uint64_t)(uintptr_t)version->name.pointer, version->name.length });
    }
    for (uint32_t v = 0; v < runtime->loader.version_count; v += 1)
    {
        ImportVersion* version = &runtime->loader.versions[v];
        version->name = snapshot_string(strings, (SnapshotString){ (uint64_t)(uintptr_t)version->name.pointer, version->name.length });
    }
    for (uint32_t v = 0; v < runtime->gcc_s.version_count; v += 1)
    {
        ImportVersion* version = &runtime->gcc_s.versions[v];
        version->name = snapshot_string(strings, (SnapshotString){ (uint64_t)(uintptr_t)version->name.pointer, version->name.length });
    }
}

// The header bounds the directory, each complete column and the packet region before loading reads the directory's
// variable-sized arrays. `columns` records the resulting view's pointer fields without changing the runtime.
static bool snapshot_valid_header(const SnapshotHeader* header, uint64_t bytes, Runtime* runtime, SnapshotColumn* columns)
{
    const SnapshotCounts* counts = &header->counts;
    bool result = snapshot_valid_probe(&header->compiler) && header->magic == BUSTER_SNAPSHOT_MAGIC && header->version == BUSTER_SNAPSHOT_VERSION && header->header_bytes == sizeof(SnapshotHeader) &&
                  header->file_bytes == bytes && counts->bucket_bits < 32 && counts->filter_bits < 32 && counts->kind < RUNTIME_KINDS &&
                  counts->archives <= BUSTER_RUNTIME_ARCHIVES && counts->pieces < UINT32_MAX && (uint64_t)counts->pieces == (uint64_t)RUNTIME_OBJECTS + counts->members &&
                  header->directory_bytes == header->regions[BUSTER_SNAPSHOT_PIECE_REGIONS].offset && header->directory_bytes <= bytes &&
                  header->directory_bytes >= sizeof(SnapshotHeader) && counts->names != 0 && counts->atoms != 0 && counts->symbols != 0 && counts->fixups != 0 &&
                  counts->wide_addends != 0 && counts->priorities != 0 && counts->object_names <= counts->names && counts->object_atoms <= counts->atoms &&
                  counts->object_symbols <= counts->symbols && counts->object_fixups <= counts->fixups && counts->object_wide_addends <= counts->wide_addends &&
                  counts->object_priorities <= counts->priorities;
    const RuntimeCapacity* cap = &header->startup_capacity;
    result = result && cap->records.names < counts->names && cap->records.atoms < counts->atoms && cap->records.symbols < counts->symbols &&
             cap->records.fixups < counts->fixups && cap->records.wide_addends < counts->wide_addends && cap->records.priorities < counts->priorities &&
             cap->name_bytes <= counts->name_room && cap->atom_bytes <= counts->atom_room;
    for (uint32_t a = 0; result && a < counts->archives; a += 1)
    {
        result = counts->first_members[a] <= counts->members && (a == 0 || counts->first_members[a - 1] <= counts->first_members[a]);
    }
    if (result)
    {
        snapshot_columns(runtime, counts, columns);
    }
    uint64_t previous_end = sizeof(SnapshotHeader);
    for (uint32_t r = 0; result && r < SNAPSHOT_REGIONS; r += 1)
    {
        const SnapshotPlace place = header->regions[r];
        const bool sized = r == SNAPSHOT_REGION_STRINGS || r == SNAPSHOT_REGION_DATA || r == SNAPSHOT_REGION_BATCH_DATA || place.bytes == columns[r].element * columns[r].count;
        const bool side = r < BUSTER_SNAPSHOT_PIECE_REGIONS ? place.offset <= header->directory_bytes && place.bytes <= header->directory_bytes - place.offset : place.offset >= header->directory_bytes;
        result = place.offset % snapshot_region_alignment(r) == 0 && place.offset >= previous_end && place.offset <= bytes && place.bytes <= bytes - place.offset && sized && side;
        previous_end = result ? place.offset + place.bytes : previous_end;
    }
    const SnapshotPlace data = header->regions[SNAPSHOT_REGION_DATA];
    const SnapshotPlace strings = header->regions[SNAPSHOT_REGION_STRINGS];
    result = result && counts->object_name_bytes <= counts->names_run_bytes && counts->names_run_bytes <= data.bytes &&
             counts->global_strings_bytes <= strings.bytes && counts->global_strings <= strings.bytes - counts->global_strings_bytes &&
             snapshot_strings_inside(header, (const uint8_t*)header);
    return result;
}

// The directory hash checks the packet boundaries and marks, but they must also form bounded, contiguous id
// ranges before any packet body is touched. Six record counts are checked together; the layout's minimum size is a
// closed form, so loading does not build every piece's 24 column pointers. Since each previous packet contains every
// previous column's records, biasing a view by its first id stays within the mapping rather than before its start.
_Static_assert(offsetof(ImportMark, names) == 0 && offsetof(ImportMark, atoms) == 4 && offsetof(ImportMark, symbols) == 8 &&
               offsetof(ImportMark, fixups) == 12 && offsetof(ImportMark, wide_addends) == 16 && offsetof(ImportMark, priorities) == 20 && offsetof(ImportMark, name_bytes) == 24,
               "the six record counts and the name-byte limit fill the first 32 bytes");

static bool snapshot_valid_packets(const SnapshotHeader* header)
{
    const uint8_t* file = (const uint8_t*)header;
    const SnapshotCounts* counts = &header->counts;
    const RuntimePiece* pieces = (const RuntimePiece*)(file + header->regions[SNAPSHOT_REGION_PIECES].offset);
    const uint64_t* offsets = (const uint64_t*)(file + header->regions[SNAPSHOT_REGION_PIECE_DATA].offset);
    const uint64_t data_bytes = header->regions[SNAPSHOT_REGION_DATA].bytes;
    const __m256i limits = _mm256_setr_epi32((int)counts->names, (int)counts->atoms, (int)counts->symbols, (int)counts->fixups, (int)counts->wide_addends, (int)counts->priorities, 0, 0);
    const __m256i objects = _mm256_setr_epi32((int)counts->object_names, (int)counts->object_atoms, (int)counts->object_symbols, (int)counts->object_fixups,
                                            (int)counts->object_wide_addends, (int)counts->object_priorities, 0, 0);
    // The logical intervals start at record one (the first packet also stores the sentinels).
    // If they are contiguous, monotone and end at the declared counts, every intermediate
    // endpoint is in bounds. No table is indexed by a mark during this pass.
    __m256i previous = _mm256_setr_epi32(1, 1, 1, 1, 1, 1, 0, 0);
    uint64_t previous_columns = 0;
    uint64_t previous_names = 0;
    const RuntimeBatch* batches = (const RuntimeBatch*)(file + header->regions[SNAPSHOT_REGION_BATCHES].offset);
    uint64_t hot = offsets[RUNTIME_OBJECTS];
    uint64_t cold = header->cold_offset;
    const uint64_t data_offset = header->regions[SNAPSHOT_REGION_DATA].offset;
    const ImportMark largest = { .names = counts->names, .atoms = counts->atoms, .symbols = counts->symbols, .fixups = counts->fixups,
                                 .wide_addends = counts->wide_addends, .priorities = counts->priorities, .name_bytes = counts->names_run_bytes };
    const bool prefix_fits = snapshot_packet_prefix(largest, data_offset + hot);
    bool result = offsets[0] == 0 && offsets[counts->pieces] == data_bytes && cold <= data_bytes && hot <= data_bytes &&
                  (cold == 0 || runtime_kind_is_static((RuntimeKind)counts->kind));
    for (uint32_t p = 0; result && p < counts->pieces; p += 1)
    {
        const RuntimePiece* piece = &pieces[p];
        const __m256i begin = _mm256_loadu_si256((const __m256i*)&piece->begin);
        const __m256i end = _mm256_loadu_si256((const __m256i*)&piece->end);
        const uint64_t columns = runtime_mark_column_bytes(&piece->end);
        const uint64_t bytes = ((columns - previous_columns + 7) & ~7ull) + piece->end.name_bytes - previous_names;
        const uint64_t length = offsets[p + 1] - offsets[p];
        result = _mm256_cmpeq_epi64_mask(begin, previous) == 15 && _mm256_mask_cmple_epu32_mask(0x3f, begin, end) == 0x3f &&
                 piece->end.name_bytes >= previous_names && offsets[p] % BUSTER_SNAPSHOT_PIECE_ALIGNMENT == 0 &&
                 offsets[p + 1] >= offsets[p] && bytes <= length;
        if (header->cold_offset != 0 && p >= RUNTIME_OBJECTS)
        {
            const uint32_t m = p - RUNTIME_OBJECTS;
            const RuntimeBatch* batch = &batches[m / 64];
            const bool startup = (batch->startup >> (m % 64) & 1) != 0;
            const uint64_t physical = startup ? hot : cold;
            result = result && (m % 64 != 0 || hot == batch->original_offset) && piece->packet_offset == physical &&
                     physical <= data_bytes && length <= data_bytes - physical && (prefix_fits || snapshot_packet_prefix(piece->begin, data_offset + physical));
            hot += startup ? length : 0;
            cold += startup ? 0 : length;
            if (m % 64 == 63 || m + 1 == counts->members)
            {
                result = result && hot >= batch->original_offset && batch->original_bytes == hot - batch->original_offset;
            }
        }
        else
        {
            result = result && piece->packet_offset == offsets[p];
        }
        if (p + 1 == RUNTIME_OBJECTS)
        {
            result = result && _mm256_mask_cmpeq_epi32_mask(0x3f, end, objects) == 0x3f && piece->end.name_bytes == counts->object_name_bytes;
        }
        previous = end;
        previous_columns = columns;
        previous_names = piece->end.name_bytes;
    }
    result = result && _mm256_mask_cmpeq_epi32_mask(0x3f, previous, limits) == 0x3f && previous_names == counts->names_run_bytes;
    result = result && (header->cold_offset == 0 || (hot == header->cold_offset && cold == data_bytes));
    const uint64_t batch_bytes = header->regions[SNAPSHOT_REGION_BATCH_DATA].bytes;
    uint64_t consumed = 0;
    const uint32_t words = (uint32_t)(((uint64_t)counts->members + 63) / 64);
    for (uint32_t w = 0; result && w < header->regions[SNAPSHOT_REGION_BATCHES].bytes / sizeof(*batches); w += 1)
    {
        const RuntimeBatch* batch = &batches[w];
        if (w < words)
        {
            const uint32_t left = counts->members - 64 * w;
            result = (left >= 64 || (batch->startup & ~_bzhi_u64(UINT64_MAX, left)) == 0) && (header->cold_offset != 0 || batch->startup == 0);
        }
        else
        {
            const uint32_t first = (w - words) * BUSTER_RUNTIME_BATCH_WORDS;
            const uint32_t end = words - first < BUSTER_RUNTIME_BATCH_WORDS ? words : first + BUSTER_RUNTIME_BATCH_WORDS;
            result = batch->startup == 0 && batch->original_offset == batches[first].original_offset &&
                     batch->original_bytes == batches[end - 1].original_offset + batches[end - 1].original_bytes - batch->original_offset;
        }
        if (batch->bytes != 0)
        {
            const __m256i begin = _mm256_maskz_loadu_epi32(0x3f, &batch->records.begin);
            const __m256i end = _mm256_maskz_loadu_epi32(0x3f, &batch->records.end);
            result = result && header->cold_offset != 0 && batch->original_bytes != 0 && (w >= words || __builtin_popcountll(batch->startup) >= 2) && _mm256_mask_cmpeq_epi32_mask(0x3f, begin, _mm256_set1_epi32(1)) == 0x3f &&
                     _mm256_mask_cmple_epu32_mask(0x3f, begin, end) == 0x3f && _mm256_mask_cmple_epu32_mask(0x3f, end, limits) == 0x3f &&
                     batch->records.begin.name_bytes == 0 && batch->records.end.name_bytes == 0 && batch->offset == consumed &&
                     batch->bytes <= batch_bytes - consumed && batch->strong < batch->records.end.symbols &&
                     batch->raw.names < counts->names && batch->raw.atoms < counts->atoms && batch->raw.symbols < counts->symbols &&
                     batch->raw.fixups < counts->fixups && batch->raw.wide_addends < counts->wide_addends && batch->raw.priorities < counts->priorities &&
                     batch->copied_names <= batch->name_room && batch->name_room <= counts->names_run_bytes && (batch->prior_signatures & ~batch->signatures) == 0 &&
                     (batch->signatures == 0 || (uint64_t)batch->signature_word * 64 + 63 - (uint32_t)__builtin_clzll(batch->signatures) < counts->group_signatures) &&
                     batch->bytes == runtime_piece_prefix_bytes(&batch->records, false) + (((uint64_t)batch->strong * 4 + 7) & ~7ull);
            consumed += result ? batch->bytes : 0;
        }
    }
    result = result && consumed == batch_bytes;
    return result;
}

// The time from `*start` to now, added to `times[phase]` if there are times, and now as the next phase's start.
static void snapshot_time(uint64_t* times, SnapshotPhase phase, uint64_t* start)
{
    if (times != 0)
    {
        const uint64_t now = executable_now();
        times[phase] += now - *start;
        *start = now;
    }
}

// Loads the runtime from the snapshot at `path` if `compiler` wrote it, it is of `kind` and it still describes the
// system: its header and its directory's hash checked, its columns pointed into the mapping and its probes compared.
// Its pieces are checked later, each when binding first reads it (runtime_piece_current). The runtime is left empty
// otherwise. With `times`, each phase's nanoseconds are added to it, by SnapshotPhase.
static SnapshotStatus snapshot_load(Runtime* runtime, const char* path, RuntimeKind kind, const RuntimeProbe* compiler, uint64_t* times)
{
    uint64_t start = times != 0 ? executable_now() : 0;
    *runtime = (Runtime){ 0 };
    // O_NONBLOCK, so that a FIFO in its place doesn't wait for a writer.
    const int descriptor = open(path, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
    struct stat status;
    const bool regular = descriptor >= 0 && fstat(descriptor, &status) == 0 && S_ISREG(status.st_mode);
    const uint64_t bytes = regular ? (uint64_t)status.st_size : 0;
    const bool sized = regular && bytes >= sizeof(SnapshotHeader);
    uint8_t* file = sized ? mmap(0, bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE, descriptor, 0) : MAP_FAILED;
    if (descriptor >= 0)
    {
        close(descriptor);
    }
    SnapshotStatus result = regular && !sized ? SNAPSHOT_STATUS_INVALID : SNAPSHOT_STATUS_MISSING;
    snapshot_time(times, SNAPSHOT_PHASE_MAP, &start);
    if (file != MAP_FAILED)
    {
        const SnapshotHeader* header = (const SnapshotHeader*)file;
        uint8_t hash[sizeof(header->hash)];
        SnapshotColumn columns[SNAPSHOT_REGIONS];
        bool valid = snapshot_valid_header(header, bytes, runtime, columns);
        if (valid)
        {
            if (runtime_kind_is_static(kind))
            {
                madvise(file, header->directory_bytes, BUSTER_BIND_MADV_POPULATE_READ);
            }
            snapshot_hash(file, header->directory_bytes, hash);
            valid = memcmp(hash, header->hash, sizeof(hash)) == 0 && snapshot_valid_packets(header);
        }
        for (uint32_t p = 0; valid && p < header->counts.probes; p += 1)
        {
            const RuntimeProbe* probes = (const RuntimeProbe*)(file + header->regions[SNAPSHOT_REGION_PROBES].offset);
            valid = snapshot_valid_probe(&probes[p]);
        }
        // A damaged directory may contain an invalid bool representation.
        // Do not inspect its typed identity before validating its bytes/hash.
        const bool current = valid && snapshot_same_identity(&header->compiler, compiler) && header->counts.kind == (uint32_t)kind;
        result = !valid ? SNAPSHOT_STATUS_INVALID : current ? SNAPSHOT_STATUS_LOADED : SNAPSHOT_STATUS_STALE;
        snapshot_time(times, SNAPSHOT_PHASE_HASH, &start);
        if (result == SNAPSHOT_STATUS_LOADED)
        {
            snapshot_view_columns(runtime, file, bytes, columns);
            snapshot_rebase(runtime);
            snapshot_time(times, SNAPSHOT_PHASE_VIEW, &start);
            result = runtime_probes_current(runtime) ? result : SNAPSHOT_STATUS_STALE;
            snapshot_time(times, SNAPSHOT_PHASE_PROBES, &start);
        }
        if (result != SNAPSHOT_STATUS_LOADED)
        {
            munmap(file, bytes);
            *runtime = (Runtime){ 0 };
        }
    }
    return result;
}

// ---------------------------------------------------------------------------------------------------------------------
// runtime_open

static bool snapshot_directory(char* path, uint64_t capacity)
{
    const char* cache = getenv("XDG_CACHE_HOME");
    const char* home = getenv("HOME");
    const bool xdg = cache != 0 && cache[0] == '/';
    const int length = xdg ? snprintf(path, capacity, "%s/buster", cache) : home != 0 && home[0] == '/' ? snprintf(path, capacity, "%s/.cache/buster", home) : -1;
    const bool result = length > 0 && (uint64_t)length < capacity;
    if (!result && capacity != 0)
    {
        path[0] = 0;
    }
    return result;
}

// runtime_open of a kind's runtime, as `compiler` (0 for an executable without an identity, which never loads or writes
// a snapshot).
static SnapshotResult runtime_open_as_mode(Runtime* runtime, const char* directory, RuntimeKind kind, const RuntimeProbe* compiler, bool bounded, bool home)
{
    SnapshotResult result = { .status = SNAPSHOT_STATUS_MISSING };
    char path[BUSTER_RUNTIME_PATH_BYTES];
    const int length = directory != 0 ? snprintf(path, sizeof(path), "%s/%s", directory, snapshot_name(kind)) : -1;
    const bool cached = compiler != 0 && length > 0 && (uint64_t)length < sizeof(path);
    if (cached)
    {
        result.status = snapshot_load(runtime, path, kind, compiler, 0);
    }
    if (result.status != SNAPSHOT_STATUS_LOADED)
    {
        result.error = runtime_import_kind(runtime, kind);
        result.written = result.error == RUNTIME_ERROR_NONE && cached && snapshot_write_mode(runtime, directory, compiler, &result, bounded, home);
    }
    return result;
}

static SnapshotResult runtime_open_as(Runtime* runtime, const char* directory, RuntimeKind kind, const RuntimeProbe* compiler)
{
    return runtime_open_as_mode(runtime, directory, kind, compiler, false, false);
}

BUSTER_LINKER_ENTRY SnapshotResult runtime_open_cache(Runtime* runtime, const char* directory, RuntimeKind kind)
{
    RuntimeProbe compiler;
    const bool identified = snapshot_compiler(&compiler);
    const char* cache = getenv("XDG_CACHE_HOME");
    const bool home = cache == 0 || cache[0] != '/';
    return runtime_open_as_mode(runtime, directory, kind, identified ? &compiler : 0, true, home);
}

BUSTER_LINKER_ENTRY SnapshotResult runtime_open(Runtime* runtime, const char* directory)
{
    RuntimeProbe compiler;
    const bool identified = snapshot_compiler(&compiler);
    return runtime_open_as(runtime, directory, RUNTIME_KIND_DYNAMIC, identified ? &compiler : 0);
}

BUSTER_LINKER_ENTRY SnapshotResult runtime_open_static(Runtime* runtime, const char* directory)
{
    RuntimeProbe compiler;
    const bool identified = snapshot_compiler(&compiler);
    return runtime_open_as(runtime, directory, RUNTIME_KIND_STATIC, identified ? &compiler : 0);
}

BUSTER_LINKER_ENTRY SnapshotResult runtime_open_static_pie(Runtime* runtime, const char* directory)
{
    RuntimeProbe compiler;
    const bool identified = snapshot_compiler(&compiler);
    return runtime_open_as(runtime, directory, RUNTIME_KIND_STATIC_PIE, identified ? &compiler : 0);
}

BUSTER_LINKER_ENTRY SnapshotResult runtime_open_shared(Runtime* runtime, const char* directory)
{
    RuntimeProbe compiler;
    const bool identified = snapshot_compiler(&compiler);
    return runtime_open_as(runtime, directory, RUNTIME_KIND_SHARED, identified ? &compiler : 0);
}

static bool snapshot_discard(const char* directory, RuntimeKind kind)
{
    char path[BUSTER_RUNTIME_PATH_BYTES];
    const int length = snprintf(path, sizeof(path), "%s/%s", directory, snapshot_name(kind));
    return length > 0 && (uint64_t)length < sizeof(path) && (unlink(path) == 0 || errno == ENOENT);
}
