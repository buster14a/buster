// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Opens the inputs, resolves names, picks COMDAT groups and prints input paths.
#pragma once

#include <buster/base.h>
#include <buster/string.h>
#include <buster/isa.h>
#include <buster/arena.h>
#include <buster/lane.h>
#include <buster/linker/import.h>
#include <buster/linker/runtime.h>
#include <stdio.h>
#include <sys/stat.h>

// ---------------------------------------------------------------------------------------------------------------------
// API

typedef enum ForeignError
{
    FOREIGN_ERROR_NONE,
    // An option this linker doesn't take, or one without its value (ForeignFailure.argument says which).
    FOREIGN_ERROR_ARGUMENTS,
    // A file couldn't be opened, read or mapped: ForeignFailure.system_error says why.
    FOREIGN_ERROR_FILE,
    // A -l name, or a script's input, that no directory has.
    FOREIGN_ERROR_NOT_FOUND,
    // A file that is none of the inputs: not an ELF object or shared library, not an archive, not a script.
    FOREIGN_ERROR_FORMAT,
    // An input that doesn't read: ForeignFailure.import says what is wrong and where.
    FOREIGN_ERROR_MALFORMED,
    // Something valid this linker doesn't link: an archive without a symbol index, scripts nested too deep, a member
    // that isn't an object, more objects than a record holds, libraries decided again more often than the rounds'
    // room allows (no input then).
    FOREIGN_ERROR_UNSUPPORTED,
    // An input only GCC's or LLVM's LTO plugin could link: a slim GCC object (one defining __gnu_lto_slim beside its
    // .gnu.lto_* sections; a fat object's ordinary sections link without the plugin, its LTO sections dropped), or raw
    // LLVM bitcode. ForeignFailure.detail names the section or the bitcode, copied into the failure.
    FOREIGN_ERROR_PLUGIN,
    // An arena couldn't hold what a phase needs.
    FOREIGN_ERROR_MEMORY,
    // The lanes couldn't be started.
    FOREIGN_ERROR_LANES,
    // With ForeignCommand.library_versions (#1590, #2910): a needed shared library's strong reference that no library
    // exports at its required version, or, without a version, no library or visible executable definition satisfies
    // (ForeignFailure.library and .reference), as GNU ld and lld refuse it.
    FOREIGN_ERROR_LIBRARY_UNDEFINED,
    // With ForeignCommand.library_versions (#1590): a version need of a shared library the program loads that the
    // library its entry names doesn't define (ForeignFailure.library, .reference the need, and .provider), as glibc's
    // loader refuses the program at startup.
    FOREIGN_ERROR_LIBRARY_VERSION,
    // With ForeignCommand.static_refuses_libraries: a shared library opened under -Bstatic (or -static), on the command
    // line, by -l:FILE or by a script, needed or not, as GNU ld and lld refuse it ("attempted static link of dynamic
    // object").
    FOREIGN_ERROR_STATIC,
} ForeignError;

// What an input is.
typedef enum ForeignKind
{
    FOREIGN_KIND_NONE,
    FOREIGN_KIND_OBJECT,
    FOREIGN_KIND_ARCHIVE,
    FOREIGN_KIND_LIBRARY,
    FOREIGN_KIND_SCRIPT,
} ForeignKind;

// An input's flags, from the options before it on the command line or from its script.
#define BUSTER_FOREIGN_INPUT_LIBRARY 0x01

// How a global name is resolved: to a strong, common or weak definition in a loaded object, to a shared library's
// export, to nothing for a name only weak references refer to (0 in the link), or to nothing for one a strong reference
// refers to, which the link must report unless garbage collection drops every reference.
typedef enum ForeignResolution
{
    FOREIGN_RESOLUTION_UNDEFINED,
    FOREIGN_RESOLUTION_STRONG,
    FOREIGN_RESOLUTION_COMMON,
    FOREIGN_RESOLUTION_WEAK,
    FOREIGN_RESOLUTION_SHARED,
    FOREIGN_RESOLUTION_WEAK_UNDEFINED,
    FOREIGN_RESOLUTIONS,
} ForeignResolution;

// One argument of the command line that names a file: a path, or with BUSTER_FOREIGN_INPUT_LIBRARY a -l name, and the
// flags the options before it set. A caller may give a file's bytes instead (the tests place inputs at pages' ends):
// they are used as they are, and never unmapped.
typedef struct ForeignArgument ForeignArgument;
struct ForeignArgument
{
    String8 name;
    uint8_t flags;
    String8 bytes;
};

// One --defsym=SYMBOL=VALUE: the name and its value, a number or another symbol's place and an offset (#5848).
typedef struct ForeignDefsym ForeignDefsym;

// What foreign_arguments makes of a command line.
typedef struct ForeignCommand ForeignCommand;
struct ForeignCommand
{
    ForeignArgument* arguments;
    uint32_t argument_count;
    // -L's directories, in order.
    String8* directories;
    uint32_t directory_count;
    // -u's names: strong references from the command line, before every input.
    String8* undefined;
    uint32_t undefined_count;
    // -m elf_i386: the inputs are ELF32 (widened at import) and the output is too.
    bool elf32;
    // How many records each partition of the exchange aims at: 0 for BUSTER_FOREIGN_PARTITION_RECORDS. The tests take
    // a few, so that small inputs spread over many partitions and lanes.
    uint32_t partition_records;
    // A lane, plus 1, that waits BUSTER_FOREIGN_SLOW_LANE_NANOSECONDS before each of its decisions to go on, so that
    // the others take each first and start the next phase: the tests' check that the lanes still decide alike when a
    // failure comes meanwhile. 0 for none.
    uint32_t slow_lane;
    // Whether shared libraries' references and version needs are checked as the direct path checks its -l libraries'
    // (#1590, #2910). The source driver's mixed links and link-foreign ask (the raw driver by default, #4947);
    // --allow-shlib-undefined turns it off there.
    bool library_versions;
    // Whether a shared library opened under -Bstatic is refused, needed or not (FOREIGN_ERROR_STATIC), as GNU ld and
    // lld refuse it, as the source driver's mixed links ask: their -Bstatic is the user's -static. link-foreign starts
    // a static kind's inputs under -Bstatic for the -l search alone, and refuses only a needed library, at conversion.
    bool static_refuses_libraries;
    // Whether the output is a shared library (-shared): its libraries' references GNU ld leaves to the loader, with
    // library_versions, where the link has a provider for them that it doesn't load (foreign_check_versions), and it has one
    // name for name@VERSION and name@@VERSION (foreign_bind_defaults).
    bool output_shared;
    // With library_versions: --no-allow-shlib-undefined (#5043): needed libraries' references are checked even
    // for a shared output, as GNU ld checks them then.
    bool refuse_shlib_undefined;
    // With library_versions: -rpath's directories, joined by ':', where GNU ld's DT_NEEDED search looks
    // (foreign_search_offline, #4325); empty for none.
    String8 runpath;
    // With library_versions: -rpath-link's directories, joined by ':', searched first for a DT_NEEDED name as
    // GNU ld searches them (#4958); empty for none, an empty element the working directory.
    String8 rpath_link;
    // The LD_RUN_PATH and LD_LIBRARY_PATH of that search where another process asked for the link (buster-ld's daemon,
    // #6312), empty for one that it hasn't; without a pointer, this process's own.
    String8 run_path_variable;
    String8 library_path_variable;
    // --sysroot's directory (#4983): a linker script's absolute member paths resolve under it, as GNU ld
    // prepends the sysroot to them; empty for none (the paths are the host's, as written).
    String8 sysroot;
    // --defsym's definitions (#5034): symbols defined from the command line, in order
    // (the last of a name wins, and wins over an object's own definition, as GNU ld's does).
    ForeignDefsym* defsyms;
    uint32_t defsym_count;

    // --wrap's symbols (#5034): an undefined reference to one resolves to __wrap_<name>, and to
    // __real_<name> resolves to the name itself (foreign_wrap_name).
    String8* wrap;
    uint32_t wrap_count;
};

struct ForeignDefsym
{
    String8 name;
    // The symbol whose place it takes (empty for a number), and the number, or the offset from that symbol.
    String8 target;
    uint64_t value;
    // An INSERT script's label instead, which foreign_place gives its place once the link's atoms are final (#5848).
    bool label;
};

// A file by its identity (st_dev and st_ino), or 0 and 0 for none.
typedef struct ForeignFileIdentity ForeignFileIdentity;
struct ForeignFileIdentity
{
    uint64_t device;
    uint64_t inode;
};

// When a file's bytes were last written and when anything about it last changed (st_mtim and st_ctim), in nanoseconds
// since 1970. A rewrite in place can set the first back, as `touch -r` does, but not the second. `young` is for a file that
// was read: it had changed so soon before, or since, that another change can have left the same times (foreign_file_times).
// Those of a young file never show that it is still what was read.
typedef struct ForeignFileTimes ForeignFileTimes;
struct ForeignFileTimes
{
    int64_t modified;
    int64_t changed;
    bool young;
};

// What a link found where it looked for something else than an input's bytes (#6107): no file, or something that isn't a
// regular file, so that a search went on; a file whose presence alone counts; or a file or a directory that it read.
typedef enum ForeignAnswer
{
    FOREIGN_ANSWER_NOTHING,
    FOREIGN_ANSWER_OTHER,
    FOREIGN_ANSWER_FILE,
    FOREIGN_ANSWER_READ,
} ForeignAnswer;

// One such place: an option's file, a place that a search tried before the one that had the file, a thin archive's
// member, a file of GNU ld's DT_NEEDED search. buster-ld's daemon (linker/daemon.c) gives a kept output again only
// while each answers as it did, and what was read has the same identity, size and times (0 where nothing was).
typedef struct ForeignAsked ForeignAsked;
struct ForeignAsked
{
    const ForeignAsked* previous;
    // NUL-terminated, in the arena of the list's owner.
    const char* path;
    ForeignFileIdentity identity;
    uint64_t size;
    ForeignFileTimes times;
    ForeignAnswer answer;
};

typedef struct ForeignAskedList ForeignAskedList;
struct ForeignAskedList
{
    const ForeignAsked* last;
    uint32_t count;
    // foreign_tick before the first look.
    int64_t begun;
    // Whether one is missing, for want of memory or as foreign_ask_pattern says: the daemon doesn't keep such a link.
    bool lost;
};

// An input in link order, a script's inputs in place of the script: its path (NUL-terminated), its bytes (the file,
// mapped privately: an executable patches sections where they are), what it is, and its flags. `item` is its
// archive's, library's or object's index among them; `position` is its place in the order (see "Positions").
typedef struct ForeignInput ForeignInput;
struct ForeignInput
{
    // The name as the command line or the script gives it (a path, or a -l name), and the path found for it.
    String8 name;
    String8 path;
    String8 bytes;
    // The identity of the file mapped (from the open's fstat, so a later rename over the path changes nothing), or 0
    // and 0 for bytes given in memory.
    ForeignFileIdentity identity;
    ForeignFileTimes times;
    // Whether `bytes` are the caller's, or borrowed from a daemon file cache, which foreign_release leaves alone.
    bool given;
    bool borrowed;
    // An object file between --start-lib and --end-lib: its kind is FOREIGN_KIND_ARCHIVE, its one member the file.
    bool lone;
    ForeignKind kind;
    uint8_t flags;
    uint32_t item;
    // The script that named it plus 1, or 0 for the command line's; and how deep among scripts it is.
    uint32_t parent;
    uint32_t depth;
    // An object's foreign_object_weight once foreign_open_first has read it, or 0.
    uint64_t weight;
    // Published (release store) by foreign_open_input once this input's fields above are settled, and
    // read (acquire) by other lanes before they trust kind/path/item: lanes open their ranges
    // concurrently, and the wave counts and the SEARCH_DIR deferral scan read earlier inputs.
    uint32_t opened;
};

// An archive. Under --whole-archive every member loads: import_archive reads them all into `members`, numbered in
// archive order, and nothing probes the archive, since every name its members define is a loaded object's. Otherwise
// import_archive_lazy reads its symbol index alone, the members it names numbered by rank (in archive order), and
// members[m] is read when member m loads. Then each index entry's name's link_hash, an index of them by hash (lookup),
// each entry's name, length and member in the index's order (so that a probe reads its bucket's entries one after
// another), and the members the link loads, a bit each, with each one's object plus 1.
typedef struct ForeignArchive ForeignArchive;
struct ForeignArchive
{
    uint32_t input;
    bool whole;
    bool thin;
    // Its input's `lone`: members[0] is the whole file, whose header no read finds.
    bool lone;
    // `whole` or `lone`: the members' bytes are known before any is loaded, so no read looks for a header.
    bool direct;
    ImportArchiveIndex index;
    ImportMember* members;
    uint32_t member_count;
    uint64_t* hashes;
    ImportNameIndex lookup;
    const uint8_t** lookup_names;
    uint32_t* lookup_lengths;
    uint32_t* lookup_members;
    uint64_t* loaded;
    uint32_t* member_objects;
};

// A shared library: its exports, versions and references (import_library), indexed by hash; whether it came under
// --as-needed, and whether it is needed (from the start without --as-needed; foreign_needed_library has when an
// as-needed one is); and once it is needed, if it refers to any name, the object, plus 1, that holds its references: a
// library's undefined symbols join the resolution as an object's, at the library's position. Only its unversioned
// references load archive members by their bare names, as GNU ld and lld load them. All references keep their bare
// names for executable exports. A library that refers to nothing (the loader) takes no object, and so no round of its
// own.
typedef struct ForeignLibrary ForeignLibrary;
struct ForeignLibrary
{
    uint32_t input;
    bool as_needed;
    bool needed;
    // A root of library retention: without --as-needed, or kept for a regular object's reference. Provider-only
    // retention is rebuilt from these roots after the executable's final definitions are known.
    bool root;
    // Libraries that give one DT_NEEDED name (foreign_library_name) are one library to the loader, and so to the link
    // (#4194, foreign_name_libraries): whether an earlier one of its name is needed, which the loader gets for the
    // name instead, as GNU ld skips a library whose name a needed one has. A shadowed library is never needed, and
    // its exports bind nothing.
    bool shadowed;
    // Whether a later one of its name is needed: then, while it isn't needed itself, it provides no reference of a
    // library after it (foreign_library_export_at), which the needed one's file gets at run time. A reference before
    // it, an object's or a library's, can still need it, as GNU ld decides left to right, and it then shadows the
    // later one.
    bool eclipsed;
    // With ForeignCommand.library_versions, for a library whose name another one has too: whether GNU ld's needed list
    // names it when it comes (foreign_list_names), as GNU ld then needs it for no library's reference; and the list's
    // epoch (Foreign.list_epoch) when it last came to name it, which may make a choice of it stale.
    bool listed;
    uint32_t listed_at;
    // With ForeignCommand.library_versions, where two libraries share a name: whether it is needed for the reference of
    // a library before it that is a root or so itself, as GNU ld has the reference when it comes (foreign_retain_providers,
    // foreign_retain_unversioned). A root or such a library lists names for GNU ld's needed list (foreign_list_names);
    // one needed only for a later library's reference, lld's rule (foreign_library_export_at), doesn't, as GNU ld had
    // dropped it. Placed by the followed references only while one that no definition before it satisfies places it
    // (foreign_list_names); placed by the unversioned providers' pass (`pinned`), for good. Where no two libraries
    // share a name, that pass places a provider a root or placed library before it needs for an unversioned reference
    // (#4631), which the keep pass then keeps though a definition after it satisfies the reference.
    bool placed;
    bool pinned;
    // On the first library of a name: whether a library's DT_NEEDED entries name it and one of the name is under
    // --as-needed, so GNU ld's needed list may name it when it comes, its name shared or not (#4652,
    // foreign_library_listable).
    bool depended;
    // The first library on the line by its name (itself for the first), and the next one, plus 1, or 0.
    uint32_t first_named;
    uint32_t next_named;
    // With ForeignCommand.library_versions: whether its strong references' providers have been found, and its
    // versioned references followed (foreign_retain_providers), and the list's epoch they were found at, or last found
    // still to hold (foreign_refollow_lapsed).
    bool followed;
    uint32_t followed_at;
    uint32_t object;
    ImportLibrary library;
    // With ForeignCommand.library_versions: what its file says beside its import, its DT_NEEDED names, its references'
    // versions, its exports at other versions than their names' defaults and its version needs (foreign_read_library),
    // with an index of those exports by their names' hashes; and once followed, each reference's first provider,
    // UINT32_MAX for none or a weak reference. Unversioned references use default exports.
    RuntimeLibraryVersions versions;
    ImportNameIndex hidden;
    uint32_t* providers;
};

// A loaded object: a command-line object, or an archive's member the link loads. Its position (see "Positions"), its
// input, and its member's number plus 1 (0 for a command-line object); its bytes; what the parse found: the section
// table, the symbol table with its strings and extended section indices, the COMDAT groups and the relocation sections;
// where its global symbols and groups are among all objects' (global ids); and after the groups are picked, a byte per
// section, 1 for a section of a discarded group (only for an object with one).
typedef struct ForeignObject ForeignObject;
struct ForeignObject
{
    uint64_t position;
    uint32_t input;
    uint32_t member;
    // For the object that holds a shared library's references (ForeignLibrary.object), the library plus 1: it has no
    // ELF of its own, and its global symbols are the library's references, each undefined, weak or not; 0 otherwise.
    uint32_t library;
    String8 bytes;
    // A mapping of its own that holds `bytes` (a thin archive's member's file, or for a member of another archive that
    // archive's), which foreign_release unmaps; empty for bytes the input's mapping holds.
    String8 mapping;
    // The header and section table, and the symbol table (import_elf and import_symbols), and the index of the first
    // global symbol (the symbol table's sh_info).
    ImportElf elf;
    ImportSymbols symbols;
    uint32_t first_global;
    // Its groups (import_object_groups or import_vector_groups_cached), in section order, with their sections.
    ImportGroup* group_list;
    uint32_t* group_sections;
    uint32_t* group_headers;
    uint8_t* shf_group_bits;
    uint64_t group_member_words;
    uint32_t global_begin;
    uint32_t global_count;
    uint32_t group_begin;
    uint32_t group_count;
    // Its SHT_RELA sections, in section order, each for a section of its own, and their sizes' sum, which is what the
    // conversion's tables need room for (foreign_link_capacity), counted while the headers are read.
    uint32_t relocation_count;
    uint32_t* relocations;
    uint32_t* reloc_targets;
    uint64_t* reloc_sizes;
    uint64_t relocation_bytes;
    // The index of its first .gnu.lto_* or .llvm.lto section, or 0 for none. The header passes find it; the vector one
    // compares the first 16 bytes of each section's name in its section pass. Only a slim object (foreign_object_slim)
    // is refused for it: a fat object's LTO sections are SHF_EXCLUDE and drop.
    uint32_t lto_section;
    // The index of its first section named .note.ABI-tag, or 0 for none, which the vector header pass finds among the
    // names it reads: a static executable's or a dynamic one's ABI note is the first object's that has one
    // (foreign_link_abi_note), which then reads no object's names again (buster#4359). The exact pass leaves
    // BUSTER_FOREIGN_ABI_NOTE_UNKNOWN, and the object's names are read for it as before.
    uint32_t abi_note_section;
    // Which of the features few objects have this one may have (BUSTER_FOREIGN_RARE_*), from the vector passes that read
    // every section's header and name and every global symbol: a pass of the conversion or the driver that serves one
    // reads an object again only when its bit is set. A bit may be set without need, never clear when needed. The
    // symbols' two bits are set atomically, as several lanes may read one object's symbols.
    uint8_t rare;
    // The sections, first to last, that make an atom only when a global symbol is defined in one: PROGBITS, not
    // allocated, not debug information, named with a dot (.comment and .note.GNU-stack in nearly every object). The
    // symbols pass compares each definition's section with them. UINT32_MAX and 0 for none.
    uint32_t unallocated_first;
    uint32_t unallocated_last;
    // The first excluded section, and whether any excluded section is allocated (and may need its unwind removed).
    // The existing symbol-reading pass marks excluded definitions, preserving their archive-selection position.
    uint32_t excluded_section;
    uint32_t excluded_count;
    bool excluded_allocated;
    // The first allocated SHF_LINK_ORDER section with a section in sh_link that isn't excluded, or 0 for none: only an
    // object with one is read again for the sections' links (foreign_groups' discards and foreign_link_orders).
    uint32_t link_order_section;
    // What each section's name matches of the importer's patterns (ImportNameMatches), from the vector header pass,
    // which reads the names for the LTO sections' anyway: the conversion's section pass then reads none. 0 from the
    // exact pass.
    ImportNameMatches* name_matches;
    uint8_t* discarded;
    uint8_t* alloc_bits;
    uint8_t* classed_bits;
    uint8_t* excluded_bits;
    uint32_t alloc_section_count;
    uint32_t discarded_alloc_count;
    uint32_t priority_section_count;
    uint32_t eh_frame_section;
    uint32_t eh_frame_rela_section;
    bool sections_validated;
    bool no_debug;
    uint32_t debug_section_begin;
    uint32_t debug_section_end;
    uint32_t* debug_relocations;
    uint32_t debug_relocation_count;
    bool debug_relocations_known;
};

// ForeignObject.rare: an SHT_NOTE section (a .note.gnu.property is one); a name that starts .gnu.war (.gnu.warning's); a
// section that is kept unallocated by its name or by a symbol in it (foreign_link_nonalloc_needed); and a definition with
// an '@' in its name (.symver's name@VERSION); a .ctors or .dtors section, or one of theirs with a suffix, whose entries
// the conversion reverses (foreign_link_reversed_section); and an input whose path has crt1 in it
// (foreign_link_crt_object).
#define BUSTER_FOREIGN_RARE_NOTE (1u << 0)
#define BUSTER_FOREIGN_RARE_WARNING (1u << 1)
#define BUSTER_FOREIGN_RARE_UNALLOCATED (1u << 2)
#define BUSTER_FOREIGN_RARE_VERSIONED (1u << 3)
#define BUSTER_FOREIGN_RARE_REVERSED (1u << 4)
#define BUSTER_FOREIGN_RARE_CRT (1u << 5)

// A symbol's reserved section indices as the columns and records keep them, out of every section's range (see
// ForeignSymbols).
#define BUSTER_FOREIGN_SECTION_RESERVED 0xffff0000u
#define BUSTER_FOREIGN_SECTION_ABS (BUSTER_FOREIGN_SECTION_RESERVED | SHN_ABS)

// A round's global symbols, as columns indexed by a symbol's place in the round (its global id less the round's
// first): the round's objects' symbols one after another in object order. Each one's name (a copy, NUL-terminated, in
// the lane's arena that parsed it: the resolution compares names, and copies made while the parse reads them anyway
// are a few megabytes, where the objects' string tables are spread over every input's pages) with its length and
// link_hash, its value, size and section index (st_shndx, or through SHN_XINDEX, its section's index; SHN_UNDEF as it
// is, and SHN_ABS and SHN_COMMON as BUSTER_FOREIGN_SECTION_ABS and BUSTER_FOREIGN_SECTION_COMMON, out of every
// section's range: an object of more than 65,280 sections has sections numbered as those), st_info and st_other; and
// in the end its name's id.
typedef struct ForeignSymbols ForeignSymbols;
struct ForeignSymbols
{
    const uint8_t** name;
    uint32_t* length;
    uint64_t* hash;
    uint32_t* section;
    uint8_t* info;
    uint8_t* other;
    uint32_t* name_id;
};

// A round's COMDAT groups, as columns indexed by a group's place in the round, the objects' groups in object order:
// each one's signature with its length and link_hash, its object (in whose group_list it is its global id less the
// object's group_begin), and whether it is kept: the first group of its signature by position.
typedef struct ForeignGroups ForeignGroups;
struct ForeignGroups
{
    const uint8_t** signature;
    uint32_t* length;
    uint64_t* hash;
    uint32_t* object;
    uint8_t* kept;
};

// A record of the exchange (docs/object-writer-and-linker.md, "Lanes", rule 4): a name's hash and bytes, the symbol (or
// group) it is about, by its place in its round, a tag (the class in bits 0 to 3, the symbol's visibility in bits 4 and
// 5, and its object in bits 8 up), and the symbol's section index. 32 bytes, each crossing between lanes once with
// what its partition's lane reads of it: the design's 16 (a hash, the symbol and its class) left the lane to read the
// name, its length and the section from the round's columns, a cache miss each at a symbol's place, which cost more
// than moving them. Once the partition's resolution has found the name's entry, it replaces the length, which nothing
// reads after it.
typedef struct ForeignRecord ForeignRecord;
struct ForeignRecord
{
    uint64_t hash;
    const uint8_t* name;
    union
    {
        uint32_t length;
        uint32_t entry;
    };
    uint32_t item;
    uint32_t tag;
    uint32_t section;
};
_Static_assert(sizeof(ForeignRecord) == 32, "a record is half a cache line");

// A name in a partition's table, 64 bytes: its hash and bytes (the first record's); what the rounds need to decide what
// to load: its flags (BUSTER_FOREIGN_ENTRY_*), the most constraining visibility of every record of it (a rank: default,
// protected, hidden, internal), the last round that touched it, and the positions of its earliest strong reference
// that may load a member (excluding a library's versioned reference), definition (strong, common or weak) and common
// symbol; the archive member that defines it first (its archive plus 1, and the member), and the shared library that
// exports it first (its library plus 1, and the export).
typedef struct ForeignEntry ForeignEntry;
struct ForeignEntry
{
    uint64_t hash;
    uint64_t inline0;
    uint64_t inline1;
    const uint8_t* name;
    uint32_t length;
    uint8_t flags;
    uint8_t visibility;
    uint16_t round;
    uint64_t reference;
    uint64_t defined;
    uint64_t common;
};
_Static_assert(sizeof(ForeignEntry) == 64, "an entry is a cache line");

typedef struct ForeignEntryOwner ForeignEntryOwner;
struct ForeignEntryOwner
{
    uint32_t owner_archive;
    uint32_t owner_member;
    uint32_t shared_library;
    uint32_t shared_export;
};
_Static_assert(sizeof(ForeignEntryOwner) == 16, "entry owner metadata is 16 bytes");

// A COMDAT signature in a partition's group table: its hash and bytes, and the group of it with the earliest position.
typedef struct ForeignGroupEntry ForeignGroupEntry;
struct ForeignGroupEntry
{
    uint64_t hash;
    const uint8_t* signature;
    uint32_t length;
    uint32_t group;
    uint64_t position;
};

typedef struct ForeignCommonWinner ForeignCommonWinner;
struct ForeignCommonWinner
{
    uint64_t size;
    uint32_t symbol;
    uint32_t object;
    uint8_t alignment;
};

typedef struct ForeignCommonPool ForeignCommonPool;
struct ForeignCommonPool
{
    ForeignCommonWinner* entries;
    uint32_t count;
    uint32_t capacity;
    Arena* arena;
    bool failed;
};

// One name's winners, as the records of it come.
typedef struct ForeignWinner ForeignWinner;
struct ForeignWinner
{
    // The first regular symbol, else the first library reference: class in bit 31, checked global ordinal + 1
    // in bits 0..30. Zero is unset. foreign_parse rejects a total >= 0x7fffffffu before any record reaches this pass.
    uint32_t first;
    uint32_t strong;
    uint32_t second;
    uint32_t strong_count;
    uint32_t strong_object;
    uint32_t weak;
    uint32_t weak_object;
    // Low 8 bits: BUSTER_FOREIGN_NAME_* flags. High 24 bits: 1-based index into ForeignCommonPool, or 0 if none.
    uint32_t common_and_flags;
};
_Static_assert(sizeof(ForeignWinner) == 32, "ForeignWinner fits in half a cache line");

// A partition's tables, which its lane owns: names and group signatures, each open addressing on the hash's low bits
// (slot i holds an entry's index plus 1, or 0 when empty) over entries in the order their first records came; the
// entries this round touched; and in the end the id of its first name.
typedef struct ForeignTable ForeignTable;
struct ForeignTable
{
    uint32_t* slots;
    uint32_t slot_mask;
    ForeignEntry* entries;
    ForeignEntryOwner* owners;
    ForeignWinner* winners;
    ForeignCommonPool commons;
    // Whether foreign_bind_defaults has given records to other entries, so that `winners` is out of date.
    bool rebound;
    uint32_t count;
    uint32_t capacity;
    uint32_t* group_slots;
    uint32_t group_slot_mask;
    ForeignGroupEntry* groups;
    uint32_t group_count;
    uint32_t group_capacity;
    uint32_t* touched;
    uint32_t touched_count;
    uint32_t touched_capacity;
    uint32_t name_base;
};

// The names, the resolution's output, as columns by name id (from 0, partition by partition, each partition's in the
// order their first records came): each one's bytes, length and hash; how it is resolved (ForeignResolution); the
// definition: a global symbol for one in an object, or for a shared library's its export's index in `symbol` and its
// library in `library`; how many strong definitions it has (two or more are a duplicate, and `second` is the second
// one's symbol); a common symbol's size and alignment (log2), the largest of its commons'; the most constraining
// visibility (STV_*) among its symbols; and whether a strong or a weak reference refers to it, and whether a regular
// object's (or the command line's) does, rather than only a shared library's (BUSTER_FOREIGN_NAME_*).
typedef struct ForeignWinnerMeta ForeignWinnerMeta;
struct ForeignWinnerMeta
{
    _Alignas(32) uint64_t value;
    uint64_t size;
    uint32_t object;
    uint32_t section;
    uint8_t info;
    uint8_t other;
};
_Static_assert(sizeof(ForeignWinnerMeta) == 32 && _Alignof(ForeignWinnerMeta) == 32, "ForeignWinnerMeta fits aligned two per cache line");

typedef struct ForeignNames ForeignNames;
struct ForeignNames
{
    // Canonical publication order: low 32 bits are a name ID, high 32 bits its first symbol's ordinal. Ordinary
    // object records precede library-only records. IDs themselves remain the hash partitions' lookup handles.
    uint64_t* order;
    const uint8_t** bytes;
    uint32_t* length;
    uint64_t* hash;
    uint8_t* resolution;
    uint32_t* symbol;
    uint32_t* library;
    ForeignWinnerMeta* winner;
    uint32_t* definitions;
    uint32_t* second;
    uint64_t* common_size;
    uint8_t* common_alignment;
    uint8_t* visibility;
    uint8_t* flags;
    uint32_t count;
    uint32_t capacity;
    // Whether any name has a version of its own (foreign_name_versioned). Few links have one, and without this each question would
    // read the name's hash, which another lane has written.
    bool versioned;
};

#define BUSTER_FOREIGN_NAME_REGULAR_REFERENCED 0x04
#define BUSTER_FOREIGN_NAME_REGULAR_WEAK_REFERENCED 0x08
// A reference whose symbol is STT_TLS (#5037): the conversion's TLS-mismatch refusal reads it.
#define BUSTER_FOREIGN_NAME_TLS_REFERENCED 0x10
// The name's winning definition has a version, and no strong one is plain (.symver, #5554): its canonical base symbol is
// not exported; the aliases are.
#define BUSTER_FOREIGN_NAME_VERSIONED_ONLY 0x20
// A regular object refers to the name with a type other than STT_TLS (foreign_link_tls_referrer finds which).
#define BUSTER_FOREIGN_NAME_PLAIN_REFERENCED 0x40

// A round: its objects (ids from first_object to end_object), its global symbols (global ids from first_symbol) and
// groups, each in columns of the round's own, pushed once their counts are known, so that the link touches no more
// memory than it uses; and its records, partition p's from partition_begin[p] to partition_begin[p + 1].
typedef struct ForeignRound ForeignRound;
struct ForeignRound
{
    uint32_t first_object;
    uint32_t end_object;
    uint32_t first_symbol;
    uint32_t symbol_count;
    uint32_t first_group;
    uint32_t group_count;
    ForeignSymbols symbols;
    ForeignGroups groups;
    ForeignRecord* records;
    uint64_t* partition_begin;
    uint64_t* lane_partition_begin;
    uint32_t* lane_partition_count;
};

// The phases each lane times (ForeignLane.nanoseconds): opening, the archives' and libraries' indices, the objects'
// headers and their symbols (the parse), the exchange, the rounds' resolution, the groups and the winners.
typedef enum ForeignPhase
{
    FOREIGN_PHASE_OPEN,
    FOREIGN_PHASE_INDICES,
    FOREIGN_PHASE_HEADERS,
    FOREIGN_PHASE_SYMBOLS,
    FOREIGN_PHASE_EXCHANGE,
    FOREIGN_PHASE_RESOLVE,
    FOREIGN_PHASE_LOAD,
    FOREIGN_PHASE_GROUPS,
    FOREIGN_PHASE_WINNERS,
    FOREIGN_PHASES,
} ForeignPhase;

// The bytes of a FOREIGN_ERROR_PLUGIN detail a failure keeps: the section's name, or "LLVM bitcode".
#define BUSTER_FOREIGN_FAILURE_DETAIL_BYTES 64

// A failure: what failed, the input (and member plus 1) or object it is about, its position, the reader's result (what
// is wrong in the file, and where), the kernel's error for a file, and the argument for an option.
typedef struct ForeignFailure ForeignFailure;
struct ForeignFailure
{
    ForeignError error;
    uint64_t position;
    uint32_t input;
    uint32_t member;
    ImportResult import;
    int system_error;
    uint32_t argument;
    // What FOREIGN_ERROR_PLUGIN is about: the section's name or "LLVM bitcode", copied so that it outlives the input's
    // mapping (which foreign_release unmaps), detail_length bytes; or for FOREIGN_ERROR_ARGUMENTS, why a --start-lib or
    // --end-lib is refused; or for FOREIGN_ERROR_UNSUPPORTED, the section's name if it is about one. Empty otherwise.
    char detail[BUSTER_FOREIGN_FAILURE_DETAIL_BYTES];
    uint8_t detail_length;
    // What FOREIGN_ERROR_LIBRARY_UNDEFINED and FOREIGN_ERROR_LIBRARY_VERSION are about: the library, its reference or
    // its version need, and the library that need's entry names.
    uint32_t library;
    uint32_t reference;
    uint32_t provider;
};

// What each lane owns: its arena (the partitions' tables, its lists), its first failure, the members its partitions
// need this round, and how long each phase took it, until it arrived at the phase's last sync. And how many of the
// lanes' decisions to go on it has taken (foreign_proceed), and when it first failed: the decisions it had taken then,
// or UINT32_MAX while it hasn't. Only its lane writes failed_at, once; the others read it (atomically) to decide.
// A definition of a name's default version, name@@VERSION: the symbol, by its global id, and its object. The definition
// stands for the bare name, and this has the text and hash of the versioned one, name@VERSION (foreign_versioned_hash).
typedef struct ForeignDefault ForeignDefault;
struct ForeignDefault
{
    const uint8_t* name;
    uint64_t hash;
    uint32_t length;
    uint32_t symbol;
    uint32_t object;
};

typedef struct ForeignLane ForeignLane;
struct ForeignLane
{
    _Alignas(64) Arena arena;
    ForeignFailure failure;
    uint64_t* needs;
    uint32_t need_count;
    uint32_t need_capacity;
    // The default versions (name@@VERSION) that the lane's objects define, which references to name@VERSION bind to.
    ForeignDefault* defaults;
    uint32_t default_count;
    uint32_t default_capacity;
    // Whether a decision left a member for the settling (foreign_member_eclipsed, foreign_settle).
    bool deferred;
    uint64_t nanoseconds[FOREIGN_PHASES];
    uint32_t decisions;
    uint32_t failed_at;
    uint32_t order_regular;
    uint32_t order_library;
    uint32_t order_any[2];
    uint32_t order_every[2];
    bool order_valid;
    // For buster-ld's daemon alone (Foreign.cache): where the lane looked beside the inputs (foreign_ask), in its arena.
    bool asks;
    ForeignAskedList asked;
};

// The state every lane shares. foreign_run fills it from a command, on a group of `lanes` lanes.
typedef struct Foreign Foreign;
struct Foreign
{
    // The options, and the command, which the lanes read while they run (0 after foreign_run).
    uint32_t lanes;
    const ForeignCommand* command;
    // Where the shared columns are pushed from, by lane 0 between syncs.
    Arena arena;
    // The inputs in link order, and their archives and libraries.
    ForeignInput* inputs;
    uint32_t input_count;
    ForeignArchive* archives;
    uint32_t archive_count;
    ForeignLibrary* libraries;
    uint32_t library_count;
    // The libraries indexed by their names' hashes (link_hash of foreign_library_name): a bucket's places are in link
    // order (foreign_name_libraries, foreign_library_named).
    ImportNameIndex library_names;
    // Whether GNU ld's needed list can pass over a library (foreign_name_libraries): two libraries have one name, or
    // a library's DT_NEEDED entries name a library under --as-needed on the line (#4652). Only then the rules of #4194
    // that cost more than a test run: the list (foreign_list_names) and a name's regular reference
    // (foreign_regular_reference).
    bool listing;
    // The libraries under --as-needed that aren't needed yet, which the decisions look for.
    uint32_t as_needed_waiting;
    // Whether a library has been shadowed since the first round (foreign_shadow_named), which a decision or a
    // provider may have counted on; and so whether this round decides every entry again and finds every provider
    // again (foreign_redecide, foreign_retain_providers), as the last round's load or the unversioned retention set it.
    bool shadowing;
    bool redecide;
    // Where two libraries share a name: GNU ld's needed list's epoch, which grows each time the list comes to name a
    // library (foreign_list_names), and whether it has since the providers' choices were last checked.
    uint32_t list_epoch;
    bool relisted;
    // With ForeignCommand.library_versions, for an executable: the libraries off the line that GNU ld's DT_NEEDED search
    // loads (foreign_search_offline, #4325), each read as a library on the line is, with its path and mapping, which
    // foreign_release unmaps. A failure's library past library_count is one of these.
    ForeignLibrary* searched;
    String8* searched_paths;
    String8* searched_mappings;
    uint32_t searched_count;
    // The positions of the first archive's first member and of the first library (BUSTER_FOREIGN_NO_POSITION without
    // one): a name defined before them, as most of a program's are, has no member or library to decide about.
    uint64_t archives_begin;
    uint64_t libraries_begin;
    // The loaded objects, by id: object 0 holds the command line's references (-u), then each round's in position
    // order; each one's position, which the resolution reads per record; and once the groups are picked, whether it has
    // a section of a discarded group (ForeignObject.discarded), which the winners read per record.
    ForeignObject* objects;
    uint32_t object_count;
    uint64_t* positions;
    uint8_t* discarding;
    // The rounds: round_count of them once the last is done, in room for round_capacity (foreign_load).
    ForeignRound* rounds;
    uint32_t round_count;
    uint32_t round_capacity;
    // The exchange: 2^partition_bits partitions by the hash's top bits, each lane's counts per partition, and each
    // partition's tables.
    uint32_t partition_bits;
    uint32_t partition_count;
    uint32_t* counts;
    ForeignTable* tables;
    // Whether an object defines a name's default version (ForeignLane.defaults), and whether one refers to name@VERSION.
    bool defaults;
    bool version_references;
    // An implicit script's directives (#5036), gathered as each script is read in foreign_expand_scripts:
    // SEARCH_DIR directories (searched after the command's), EXTERN names (the command's references),
    // numeric assignments (absolute definitions foreign_link_decide_name reads), ENTRY's name when no
    // script sets another, and VERSION's patterns (the driver merges them into the link options' own).
    String8* script_directories;
    uint32_t script_directory_count;
    String8* script_undefined;
    uint32_t script_undefined_count;
    ImportScriptAssignment* script_assignments;
    uint32_t script_assignment_count;
    String8* script_version_globals;
    uint32_t script_version_global_count;
    String8* script_version_locals;
    uint32_t script_version_local_count;
    String8 script_entry;
    // The output.
    ForeignNames names;
    uint64_t* order_keys;
    uint32_t* order_histograms;
    uint32_t order_regular;
    uint32_t order_any[2];
    uint32_t order_every[2];
    bool order_valid;
    bool has_groups;
    // Each lane's own.
    ForeignLane* lane_states;
    // Whether the lanes ran: lane_run starts none when it can't start them all.
    bool started;
    // The first failure by position, once the lanes are done.
    ForeignFailure failure;
    // link-foreign's flow of rounds (#905, linker/driver.c), whose session's lanes the resolution and the conversion run
    // on as rounds rather than lane_run's group: null elsewhere (the tests' and the benchmarks' calls).
    LaneFlow* flow;
    // Optional daemon file cache (DaemonFileCache*) when built as buster-ld.
    void* cache;
};

// link-foreign's rounds' kinds (#905): the resolution's (foreign_lane_main), the conversion's (foreign_link_lane) and the
// writer's (foreign_driver_write_lane), which linker/driver.c's flow follows.
typedef enum ForeignFlowRound
{
    FOREIGN_FLOW_END,
    FOREIGN_FLOW_RESOLVE,
    FOREIGN_FLOW_CONVERT,
    FOREIGN_FLOW_ICF,
    FOREIGN_FLOW_LITERALS,
    FOREIGN_FLOW_WRITE,
} ForeignFlowRound;

// Reads a command line's inputs and the options this linker takes: paths; -l NAME and -lNAME (-l:FILE for a file by
// name); -L DIR and -LDIR; -u NAME, --undefined NAME and --undefined=NAME; --whole-archive and --no-whole-archive;
// --as-needed and --no-as-needed; -Bstatic, -Bdynamic, -static, -dn and -dy; --start-lib and --end-lib; and
// --start-group, --end-group, -( and -), which the frontier walk makes moot (see "Archive members"). Arrays from
// `arena`. Returns the failure, with the index of the argument it is about, and for --start-lib and --end-lib what is
// wrong with their pairing.
ForeignFailure foreign_arguments(ForeignCommand* command, int argc, char** argv, Arena* arena);

// Sets `foreign` up to resolve `command` on up to `capacity` lanes: reserves its arena, and pushes its inputs
// and its lanes' states. Returns false, with foreign->failure saying why, if `capacity` is 0 or past
// BUSTER_LANE_MAX_COUNT or the arena can't hold them; release `foreign` either way.
bool foreign_begin(Foreign* foreign, const ForeignCommand* command, uint32_t capacity);
// Opens the command line's inputs on the calling thread, as lane 0 (foreign_open_input), in link order, until the
// objects among them as stored, and the archives (foreign_archive_weight), come to `enough` bytes, or every one is open;
// returns those bytes, the objects' compressed sections counted at their decompressed size (foreign_object_weight) as
// far as it takes to come to `enough`, or 0 once one fails (lane 0's failure, as in the open phase, which the link then
// fails in on any number of lanes). The lanes open the others, and the scripts' inputs, in their open phase. A caller
// decides from the bytes how many lanes the link pays for (link-foreign's default, #594): one lane's link then opens
// each input once, as on one lane it would.
uint64_t foreign_open_first(Foreign* foreign, uint64_t enough);
// Resolves what foreign_begin set up on a group of `lanes` lanes, at most its capacity (pinned to `cpus`, if given).
// Returns the first failure by position (also foreign->failure); release `foreign` either way.
ForeignFailure foreign_run_lanes(Foreign* foreign, uint32_t lanes, const uint32_t* cpus);
// Unmaps the inputs and releases the arena.
void foreign_release(Foreign* foreign);
// The id of the loaded object a global symbol belongs to.
uint32_t foreign_symbol_object(const Foreign* foreign, uint32_t symbol);
// The round a global symbol belongs to; its columns are that round's, at the symbol's id less the round's first.
const ForeignRound* foreign_symbol_round(const Foreign* foreign, uint32_t symbol);
// The name id of `name` (link_hash `hash`), plus 1, or 0 if no loaded object has a global symbol of it.
uint32_t foreign_find_name(const Foreign* foreign, const uint8_t* name, uint32_t length, uint64_t hash);

// ---------------------------------------------------------------------------------------------------------------------
// Versioned names (#6408)
//
// An object's name@VERSION (.symver) is a name of its own, which only a reference with that version finds: a hidden
// version doesn't stand for the bare name, in another object or in an archive. name@@VERSION, the default version, is the
// bare name's definition, and name@VERSION's too: the lanes list those (ForeignLane.defaults), and references to
// name@VERSION are bound to them (foreign_bind_defaults). In the tables a versioned name has its whole text, with one '@',
// and a hash that no lookup by text alone makes: the partition of its base's, whose owner then has both, and a mark, so
// that the few names with it are the only ones that are looked at for an '@'. The names' columns
// (ForeignNames) have the base name and its length, with the version behind it (foreign_name_versioned).

#define BUSTER_FOREIGN_VERSION_MARK (0xffull << 44)

uint64_t foreign_versioned_hash(const uint8_t* name, uint32_t base, uint32_t length);

bool foreign_name_versioned(const ForeignNames* names, uint32_t name);

String8 foreign_name_text(const ForeignNames* names, uint32_t name);

bool foreign_starts_with(const char* text, const char* prefix);

String8 foreign_string(const char* text);

ForeignFileIdentity foreign_file_identity(const struct stat* status);

int64_t foreign_tick(void);

ForeignFileTimes foreign_file_times(const struct stat* status, int64_t tick);

ForeignAnswer foreign_answer(const struct stat* status);

void foreign_ask(ForeignAskedList* list, Arena* arena, const char* path, ForeignAnswer answer, const struct stat* status);

String8 foreign_library_name(const Foreign* foreign, const ForeignLibrary* library);

// .note.ABI-tag with its NUL as the vector header pass compares it: its bytes 0 to 7, and its bytes 8 to 13 under a
// mask of them.
#define BUSTER_FOREIGN_ABI_NOTE_UNKNOWN UINT32_MAX

void foreign_prefetch_sections(const char* table, uint32_t from, uint32_t to);

// ---------------------------------------------------------------------------------------------------------------------
// The exchange (rule 4)
//
// A round's records are its global symbols' and its groups', one each, in item order: the symbols, then the groups,
// each by its place in the round. Every lane takes a range of them (lane_range, so that a partition's records come from
// the lanes in input order), counts them per partition, and after a sync places its segment of each partition, after
// the earlier partitions' and the earlier lanes' segments of the same partition, and fills it. The partition is the
// hash's top bits; a group's hash is its signature's mixed with BUSTER_FOREIGN_GROUP_SALT, so that a signature and a
// symbol of one name are different keys. The vector path makes eight symbols' records at a time (their partitions,
// classes and tags in vectors, each record's two words put together by permutes), then stores each where its
// partition's segment is; the exact path makes one at a time.

#define BUSTER_FOREIGN_GROUP_SALT 0x5bd1e9955bd1e995ull

const ForeignRound* foreign_group_round(const Foreign* foreign, uint32_t group);

uint32_t foreign_link_order_lanes(const ImportElf* elf, uint32_t first, __m512i* links);

void foreign_lane_main(void* argument);

uint32_t foreign_find_named(const Foreign* foreign, const uint8_t* name, uint32_t length, uint64_t hash);

void foreign_driver_map_object(FILE* out, const Foreign* foreign, uint32_t id);
