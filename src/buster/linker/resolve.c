// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Linking other compilers' objects, steps 1 to 5 (docs/object-writer-and-linker.md, "Linking other compilers'
// objects"): a command line of ELF relocatable objects, archives (thin ones too), shared libraries and linker scripts
// of libc.so's subset (import.c's readers) opened, parsed and resolved; the archive members the link needs loaded,
// for the objects' references and for the needed libraries' (each library's undefined symbols join the resolution as
// an object's, at the library's place); and COMDAT groups picked. What comes after (garbage collection, the relocation
// scan, merged strings, .eh_frame and the write) reads what this leaves: each loaded object's headers and global
// symbols, each global name's winner, and each group's fate.
//
// Every phase is one function that every lane of a group runs (lane.c; docs/object-writer-and-linker.md, "Lanes"),
// meeting at syncs, each lane writing only what it owns:
//   1. Open (foreign_open): the inputs found (-l's search, a script's inputs found as lld finds them) and mapped
//      privately, split across the lanes by count; lane 0 reads the scripts and puts their inputs in their place.
//   2. Indices and the parse (foreign_read_indices, foreign_parse): each archive's symbol index alone
//      (import_archive_lazy; under --whole-archive every member, import_archive) with its names hashed and indexed, each
//      library's exports (import_library); then round by round, the round's objects' headers, by object, and their
//      global symbols into columns of the round's own, by symbol (count, place, fill: rule 3).
//   3. Resolve (foreign_exchange, foreign_resolve): the round's records, a symbol's or a group's each, through the
//      exchange over 2^partition_bits partitions by the hash's top bits (rule 4, without compare-and-swap), into each
//      partition's tables, which its lane keeps from round to round.
//   4. Load archive members (foreign_resolve's decisions, foreign_load): each name a round touched decides whether its
//      first archive member loads, and whether it makes a library under --as-needed needed; lane 0 marks what the
//      lanes need, and the next round parses the members and the libraries' references: a frontier walk in rounds,
//      until a round loads nothing.
//   5. COMDAT groups and the winners (foreign_groups, foreign_winners): each signature's group earliest by position
//      kept, the others' sections discarded, with the SHF_LINK_ORDER sections that link to them; then each name's
//      winner, its id, and each symbol's name id.
//
// Positions: an input's place in link order (scripts' inputs where the script is), and an archive member's at its
// archive's place, in member order (foreign_position). Every comparison of definitions goes by position, so ties go to
// the earlier input, whichever lane or round met them first.
//
// Failures: after each phase every lane decides whether to go on (foreign_proceed), and every lane must decide alike,
// or one would wait for good at a sync of a phase another skipped. So a failure carries how many decisions its lane had
// taken, and a decision counts only the failures from before it, which the sync before it shows every lane; a failure
// in the next phase, of a lane that has gone on, waits for the next decision.
//
// The results are GNU ld's, except where GNU ld's depend on the archives' order (a name two archives define, an archive
// that an input after it needs); there they are lld's and mold's. foreign_decide says how a member loads; the
// precedence of definitions is the ELF specification's and GNU ld's: strong, then common (the largest; ELF section 5.2
// ranks a common symbol above a weak definition, which mold doesn't), then weak, then a shared library's export, then
// none. Where the three linkers differ, and so this one from one of them:
//   - GNU ld's common rule (a common symbol loads the member that defines its name as global data): GNU ld's, which lld
//     lacks;
//   - an archive before the input that needs it, and a shared library's export of a name an archive defines too: lld's;
//   - ties between members of one archive (two weak definitions, commons of one size, COMDAT groups of one signature)
//     go by member order, as mold's do; GNU ld and lld order a member loaded for a member after it after that one.
//   - loading only adds: a member a round loads stays, where lld, which loads in input order, might find a definition
//     first that a later round of this walk finds.
//   - a library under --as-needed that nothing needs: GNU ld's, which drops it, so that its own references load
//     nothing; lld loads the members they name.
//   - a thin archive's member of another archive (GNU ar's "/N:M"): GNU ld reads it, as this path does, and lld 23
//     refuses the archive.
//
// Each phase runs its vector path (tests/linker/resolve.c checks the results on every input, with groups of 1, 2, 3 and
// 8 lanes): the readers' paths; the headers eight section headers at a time; the symbols eight at a time with
// their names hashed eight at a time; and the records eight at a time. Opening is system calls; the resolution
// probes a partition's table per record, which a vector path that grouped
// the records by name first lost to; and the probes of the archives' and libraries' indices, the groups and the winners
// are a few records per name: these are scalar on both paths ("Steps 1 to 5, as built" in the design has the
// measurements).
//
// main.c includes this file after import.c and runtime.c, whose readers and linker names it uses. Layout, in this
// order:
//   - API: ForeignError, ForeignKind, ForeignResolution, ForeignClass, ForeignArgument, ForeignCommand,
//     ForeignInput, ForeignArchive, ForeignLibrary, ForeignObject, ForeignSymbols, ForeignGroups, ForeignRecord,
//     ForeignEntry, ForeignGroupEntry, ForeignTable, ForeignNames, ForeignRound, ForeignPhase, ForeignFailure,
//     ForeignLane, Foreign and the entry points' prototypes.
//   - Positions and failures: foreign_position, foreign_failure, foreign_fail, foreign_failed and foreign_proceed.
//   - The command line: foreign_arguments.
//   - Opening: foreign_kind, foreign_join, foreign_directory, foreign_beside, foreign_find, foreign_map,
//     foreign_open_input, foreign_expand_scripts and foreign_open.
//   - Archives' and libraries' indices: foreign_list_inputs, foreign_read_archive, foreign_read_library and
//     foreign_read_indices.
//   - Libraries' names (#4194, #4211): foreign_library_name, foreign_library_named, foreign_library_loaded,
//     foreign_name_libraries and foreign_shadow_named.
//   - The first round: foreign_first_round.
//   - The parse: foreign_thin_member, foreign_member_bytes, foreign_check_tables,
//     foreign_prefetch_sections, foreign_prefetch_objects, foreign_headers_vector, foreign_object_headers,
//     foreign_class, foreign_symbols_refusal, foreign_symbols_vector, foreign_library_symbols,
//     foreign_fill_symbols, foreign_object_groups, foreign_partitions, foreign_round_columns and foreign_parse.
//   - The exchange: foreign_partition, foreign_records_vector, foreign_count_items, foreign_exchange_items and
//     foreign_exchange.
//   - Resolution and archive members: the tables (foreign_entry, foreign_group_entry), foreign_touch, foreign_fold,
//     foreign_resolve_records, foreign_probe_archives, foreign_probe_libraries, foreign_member_defines_data,
//     foreign_shared_position, foreign_library_dropped, foreign_bound_library, foreign_regular_reference,
//     foreign_library_passed, foreign_member_eclipsed, foreign_needed_library, foreign_common_member, foreign_decide,
//     foreign_resolve, foreign_deferred, foreign_settle and foreign_load.
//   - Shared libraries' references and versions (#1590, #2910): foreign_library_exports_at, foreign_archive_defines,
//     foreign_library_export_at, foreign_list_names, foreign_library_lists, foreign_library_retains,
//     foreign_library_unplaced, foreign_library_mentioned, foreign_follow_library, foreign_wanted_again,
//     foreign_refollow_stale, foreign_decide_providers, foreign_retain_providers, foreign_retain_unversioned,
//     foreign_keep_libraries, foreign_decide_unversioned, foreign_loaded_exports, foreign_library_searched, GNU ld's
//     DT_NEEDED search (foreign_search_conf, foreign_search_try, foreign_search_list, foreign_search_offline,
//     foreign_searched_exports) and foreign_check_versions.
//   - COMDAT groups and the winners: foreign_link_order_lanes, foreign_discard_link_orders, foreign_groups, foreign_win and
//     foreign_winners.
//   - Running: foreign_lane_main, foreign_run, foreign_release and the accessors.

#include <buster/base.h>
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <string.h>
#include <elf.h>

// OS-dependent includes
#include <errno.h>
#include <fcntl.h>
#include <glob.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>
#include <sys/mman.h>
#include <sys/stat.h>

// CPU architecture dependent includes
#include <buster/isa.h>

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
#define BUSTER_FOREIGN_INPUT_WHOLE_ARCHIVE 0x02
#define BUSTER_FOREIGN_INPUT_AS_NEEDED 0x04
#define BUSTER_FOREIGN_INPUT_STATIC 0x08
// -b binary's: the input file is embedded as a synthetic object (foreign_open_input), symbols
// _binary_<mangled name>_start/_end/_size, as GNU ld's binary target makes it (#5034).
#define BUSTER_FOREIGN_INPUT_BINARY 0x10
// --start-lib's, until --end-lib (#5848): an object file is loaded as an archive's member is, only for a name it
// defines that something needs, as if it were an archive of its own with an index (ForeignInput.lone).
#define BUSTER_FOREIGN_INPUT_LIB 0x20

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

// What a global symbol of an object is to the resolution, in a record's tag: a strong definition (in a section, or
// absolute), a common symbol, a weak definition (GNU_UNIQUE's too, which g++ writes in COMDAT groups and which lld ranks
// with weak ones), a strong or a weak reference; and a COMDAT group's signature, whose records share the exchange.
typedef enum ForeignClass
{
    FOREIGN_CLASS_STRONG,
    FOREIGN_CLASS_COMMON,
    FOREIGN_CLASS_WEAK,
    FOREIGN_CLASS_REFERENCE,
    FOREIGN_CLASS_WEAK_REFERENCE,
    FOREIGN_CLASS_GROUP,
    FOREIGN_CLASS_EXCLUDED,
    FOREIGN_CLASS_EXCLUDED_WEAK,
    FOREIGN_CLASSES,
} ForeignClass;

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
    // The entry's place among them plus one, or 0: the one that fails the link where nothing defines it. The others may
    // stay undefined, as in GNU ld and lld.
    uint32_t undefined_entry;
    // How many of the last of them are weak: --defsym's own names, which no archive's member is loaded for.
    uint32_t undefined_weak_count;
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

    // --exclude-libs' names (#5034): the archives whose members' definitions aren't exported.
    const String8* exclude_libs;
    uint32_t exclude_lib_count;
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
#define BUSTER_FOREIGN_SECTION_COMMON (BUSTER_FOREIGN_SECTION_RESERVED | SHN_COMMON)
#define BUSTER_FOREIGN_SECTION_EXCLUDED UINT32_MAX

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

#define BUSTER_FOREIGN_NAME_REFERENCED 0x01
#define BUSTER_FOREIGN_NAME_WEAK_REFERENCED 0x02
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
// is wrong in the file, and where), errno for a file, and the argument for an option.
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
    // Which inputs are archives that --exclude-libs names, a byte for each; null without the option.
    uint8_t* excluded;
    // ForeignCommand.undefined_entry, among object 0's references.
    uint32_t undefined_entry;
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

#if defined(BUSTER_LD_DAEMON) && BUSTER_LD_DAEMON
static String8 daemon_cache_map(void* cache, const char* path, int* error, ForeignFileIdentity* identity, ForeignFileTimes* times);
#endif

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
static BUSTER_MAYBE_UNUSED ForeignFailure foreign_arguments(ForeignCommand* command, int argc, char** argv, Arena* arena);
// Resolves `command` on a group of `lanes` lanes (pinned to `cpus`, if given), by `path`: fills `foreign`, whose arena
// it reserves. Returns the first failure by position (also foreign->failure); release `foreign` either way. It is
// foreign_begin and foreign_run_lanes, between which a caller may open the first inputs (foreign_open_first).
static BUSTER_MAYBE_UNUSED ForeignFailure foreign_run(Foreign* foreign, const ForeignCommand* command, uint32_t lanes, const uint32_t* cpus);
// Sets `foreign` up to resolve `command` on up to `capacity` lanes: reserves its arena, and pushes its inputs
// and its lanes' states. Returns false, with foreign->failure saying why, if `capacity` is 0 or past
// BUSTER_LANE_MAX_COUNT or the arena can't hold them; release `foreign` either way.
static BUSTER_MAYBE_UNUSED bool foreign_begin(Foreign* foreign, const ForeignCommand* command, uint32_t capacity);
// Opens the command line's inputs on the calling thread, as lane 0 (foreign_open_input), in link order, until the
// objects among them as stored, and the archives (foreign_archive_weight), come to `enough` bytes, or every one is open;
// returns those bytes, the objects' compressed sections counted at their decompressed size (foreign_object_weight) as
// far as it takes to come to `enough`, or 0 once one fails (lane 0's failure, as in the open phase, which the link then
// fails in on any number of lanes). The lanes open the others, and the scripts' inputs, in their open phase. A caller
// decides from the bytes how many lanes the link pays for (link-foreign's default, #594): one lane's link then opens
// each input once, as on one lane it would.
static BUSTER_MAYBE_UNUSED uint64_t foreign_open_first(Foreign* foreign, uint64_t enough);
// Resolves what foreign_begin set up on a group of `lanes` lanes, at most its capacity (pinned to `cpus`, if given).
// Returns the first failure by position (also foreign->failure); release `foreign` either way.
static BUSTER_MAYBE_UNUSED ForeignFailure foreign_run_lanes(Foreign* foreign, uint32_t lanes, const uint32_t* cpus);
// Unmaps the inputs and releases the arena.
static BUSTER_MAYBE_UNUSED void foreign_release(Foreign* foreign);
// The id of the loaded object a global symbol belongs to.
static BUSTER_MAYBE_UNUSED uint32_t foreign_symbol_object(const Foreign* foreign, uint32_t symbol);
// The round a global symbol belongs to; its columns are that round's, at the symbol's id less the round's first.
static BUSTER_MAYBE_UNUSED const ForeignRound* foreign_symbol_round(const Foreign* foreign, uint32_t symbol);
// The name id of `name` (link_hash `hash`), plus 1, or 0 if no loaded object has a global symbol of it.
static BUSTER_MAYBE_UNUSED uint32_t foreign_find_name(const Foreign* foreign, const uint8_t* name, uint32_t length, uint64_t hash);
// Whether a definition before library `provider` on the line satisfies library `referrer`'s reference `reference`: an
// object's, or a library's that GNU ld has when it comes.
static bool foreign_defined_before(const Foreign* foreign, const ForeignLibrary* referrer, uint32_t reference, uint32_t provider);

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
#define BUSTER_FOREIGN_VERSION_PARTITION (~0ull << 52)
#define BUSTER_FOREIGN_VERSION_REST ((1ull << 44) - 1)

// `name` is name@VERSION, of which `base` bytes are the name.
static uint64_t foreign_versioned_hash(const uint8_t* name, uint32_t base, uint32_t length)
{
    return (link_hash(name, base) & BUSTER_FOREIGN_VERSION_PARTITION) | BUSTER_FOREIGN_VERSION_MARK | (link_hash(name, length) & BUSTER_FOREIGN_VERSION_REST);
}

// name@@VERSION's text with one '@', of which `base` bytes are the name, in `arena`: 0 if that is full.
static uint8_t* foreign_version_text(const uint8_t* name, uint32_t base, uint32_t length, Arena* arena)
{
    uint8_t* result = arena_push(arena, length, 1);
    if (result != 0)
    {
        memcpy(result, name, base + 1);
        memcpy(result + base + 1, name + base + 2, length - base - 2);
        result[length - 1] = 0;
    }
    return result;
}

// The length of a table's name without its version: all of it for one that has none.
static inline __attribute__((always_inline)) uint32_t foreign_base_length(const uint8_t* name, uint32_t length, uint64_t hash)
{
    const bool marked = (hash & BUSTER_FOREIGN_VERSION_MARK) == BUSTER_FOREIGN_VERSION_MARK;
    const uint8_t* at = BUSTER_UNLIKELY(marked) && length != 0 ? memchr(name, '@', length) : 0;
    return at != 0 && at != name ? (uint32_t)(at - name) : length;
}

// Whether a name of the names' columns has a version of its own, and its text with that.
static bool foreign_name_versioned(const ForeignNames* names, uint32_t name)
{
    bool result = false;
    if (BUSTER_UNLIKELY(names->versioned))
    {
        const uint8_t* suffix = names->bytes[name] + names->length[name];
        result = (names->hash[name] & BUSTER_FOREIGN_VERSION_MARK) == BUSTER_FOREIGN_VERSION_MARK && names->length[name] != 0 && suffix[0] == '@' && suffix[1] != '@';
    }
    return result;
}

static BUSTER_MAYBE_UNUSED String8 foreign_name_text(const ForeignNames* names, uint32_t name)
{
    const char* text = (const char*)names->bytes[name];
    return (String8){ .pointer = (char*)text, .length = names->length[name] + (foreign_name_versioned(names, name) ? strlen(text + names->length[name]) : 0) };
}

// ---------------------------------------------------------------------------------------------------------------------
// Positions and failures
//
// A position orders everything the resolution compares: inputs in link order, and an archive's members at the
// archive's place, in member order. Ties between definitions go to the earlier position (see "Resolution").

// The command line's own references (-u) come before every input.
#define BUSTER_FOREIGN_COMMAND_POSITION 0
#define BUSTER_FOREIGN_NO_POSITION UINT64_MAX
// Scripts may name scripts this deep.
#define BUSTER_FOREIGN_MAX_DEPTH 8
// A record's tag holds an object's id in its bits 8 up, its class in bits 0 to 3, its visibility in bits 4 and 5, and in
// bit 6 whether its object is a shared library's object of references: those load archive members as an object's do,
// but only a regular object's (or the command line's) references make a library under --as-needed needed or import a
// name into the output, as lld takes them. Bit 7 is, on a definition, that its name has a version (name@VER or name@@VER:
// BUSTER_FOREIGN_OTHER_VERSIONED), and on a reference, that its type is STT_TLS: a partition's records come in no
// object's order, so a read of the round's columns for either misses the caches.
#define BUSTER_FOREIGN_TAG_OBJECT_SHIFT 8
#define BUSTER_FOREIGN_TAG_CLASS 0x0f
#define BUSTER_FOREIGN_TAG_VISIBILITY_SHIFT 4
#define BUSTER_FOREIGN_TAG_LIBRARY 0x40
#define BUSTER_FOREIGN_TAG_MARK 0x80
// ForeignSymbols.other's bit for a definition whose name has a version. The symbols pass clears st_other's own bit there.
#define BUSTER_FOREIGN_OTHER_VERSIONED 0x80
_Static_assert(BUSTER_FOREIGN_TAG_MARK == BUSTER_FOREIGN_OTHER_VERSIONED, "foreign_records_vector moves the bit as it is");
#define BUSTER_FOREIGN_MAX_OBJECTS (1u << (32 - BUSTER_FOREIGN_TAG_OBJECT_SHIFT))
// The shared arena, from which lane 0 pushes the columns every lane fills; and each lane's own. buster-ld reserves
// less for the shared one (app/ld.c), as its daemon keeps a resolution's arenas for each link it caches.
#ifndef BUSTER_FOREIGN_ARENA_BYTES
#define BUSTER_FOREIGN_ARENA_BYTES (1ull << 40)
#endif
#define BUSTER_FOREIGN_LANE_ARENA_BYTES (1ull << 36)
#define BUSTER_FOREIGN_PATH_BYTES 4096

// An input's position: its place in link order, from 1 (0 is the command line's), in the high 32 bits, and in the low
// ones a member's index plus 1, or 0 for anything but an archive's member.
static uint64_t foreign_position(uint32_t input, uint32_t member)
{
    return (uint64_t)(input + 1) << 32 | member;
}

static ForeignFailure foreign_failure(ForeignError error, uint64_t position, uint32_t input, uint32_t member)
{
    ForeignFailure result = {
        .error = error,
        .position = position,
        .input = input,
        .member = member,
    };
    return result;
}

// Whether `failure` comes before `kept`: by position, then by its offset in the file, so that the failure reported is
// the first in link order whichever lane met it.
static bool foreign_earlier(const ForeignFailure* failure, const ForeignFailure* kept)
{
    return kept->error == FOREIGN_ERROR_NONE || failure->position < kept->position || (failure->position == kept->position && failure->import.offset < kept->import.offset);
}

// Records a failure of this lane's, keeping its first by position, and the decisions taken when the lane first failed.
static void foreign_fail(ForeignLane* lane, ForeignFailure failure)
{
    if (failure.error != FOREIGN_ERROR_NONE && foreign_earlier(&failure, &lane->failure))
    {
        lane->failure = failure;
    }
    if (failure.error != FOREIGN_ERROR_NONE && lane->failed_at == UINT32_MAX)
    {
        __atomic_store_n(&lane->failed_at, lane->decisions, __ATOMIC_RELAXED);
    }
}

// Whether any lane has failed yet, for work within a phase: a lane may see another's failure from this phase or not,
// so it must not decide on it whether to take part in a sync.
static bool foreign_failed(const Foreign* foreign)
{
    bool result = false;
    for (uint32_t i = 0; i < foreign->lanes; i += 1)
    {
        result = result || __atomic_load_n(&foreign->lane_states[i].failed_at, __ATOMIC_RELAXED) != UINT32_MAX;
    }
    return result;
}

// How long the tests' slow lane waits before each decision (ForeignCommand.slow_lane).
#define BUSTER_FOREIGN_SLOW_LANE_NANOSECONDS 2000000

// Whether every lane goes on to the next phase, which every lane calls at the same points, after a sync, so that every
// lane takes part in the same syncs: a lane that skipped a phase another took would leave that one waiting at the
// phase's syncs for ever. The decision counts only the failures that came before its sync, which every lane sees:
// each failure carries the decisions its lane had taken (ForeignLane.failed_at), and this one counts those taken
// before it. A lane that has decided and gone on, and fails in the next phase, carries this decision's number, which a
// lane still deciding doesn't count, as the first didn't when it went on.
static bool foreign_proceed(Foreign* foreign, ForeignLane* lane)
{
    if (foreign->command->slow_lane == lane_index() + 1)
    {
        const struct timespec pause = {
            .tv_sec = 0,
            .tv_nsec = BUSTER_FOREIGN_SLOW_LANE_NANOSECONDS,
        };
        nanosleep(&pause, 0);
    }
    lane->decisions += 1;
    bool result = true;
    for (uint32_t i = 0; i < foreign->lanes; i += 1)
    {
        result = result && __atomic_load_n(&foreign->lane_states[i].failed_at, __ATOMIC_RELAXED) >= lane->decisions;
    }
    return result;
}

static uint64_t foreign_now(void)
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (uint64_t)now.tv_sec * 1000000000ull + (uint64_t)now.tv_nsec;
}

// Adds this lane's time since `start` to the phase, and returns the time now: a phase ends at its last sync, which the
// caller makes after this.
static uint64_t foreign_time(ForeignLane* lane, ForeignPhase phase, uint64_t start)
{
    const uint64_t now = foreign_now();
    lane->nanoseconds[phase] += now - start;
    return now;
}

// ---------------------------------------------------------------------------------------------------------------------
// The command line

static bool foreign_starts_with(const char* text, const char* prefix)
{
    return strncmp(text, prefix, strlen(prefix)) == 0;
}

static String8 foreign_string(const char* text)
{
    String8 result = {
        .pointer = (char*)text,
        .length = strlen(text),
    };
    return result;
}

// A failure of argument `argument`, a --start-lib or --end-lib, for `detail`.
static ForeignFailure foreign_lib_failure(uint64_t argument, const char* detail)
{
    ForeignFailure result = foreign_failure(FOREIGN_ERROR_ARGUMENTS, 0, 0, 0);
    result.argument = (uint32_t)argument;
    const uint64_t length = strlen(detail);
    result.detail_length = (uint8_t)(length < sizeof(result.detail) ? length : sizeof(result.detail) - 1);
    memcpy(result.detail, detail, result.detail_length);
    return result;
}

static ForeignFailure foreign_arguments(ForeignCommand* command, int argc, char** argv, Arena* arena)
{
    ForeignFailure result = { 0 };
    const uint64_t count = argc > 0 ? (uint64_t)argc : 0;
    *command = (ForeignCommand){
        .arguments = BUSTER_ARENA_PUSH_ARRAY(arena, ForeignArgument, count + 1),
        .directories = BUSTER_ARENA_PUSH_ARRAY(arena, String8, count + 1),
        .undefined = BUSTER_ARENA_PUSH_ARRAY(arena, String8, count + 1),
    };
    if (command->arguments == 0 || command->directories == 0 || command->undefined == 0)
    {
        result = foreign_failure(FOREIGN_ERROR_MEMORY, 0, 0, 0);
    }
    uint8_t flags = 0;
    // --start-lib's flag, which --push-state doesn't save, and its argument.
    uint8_t lib = 0;
    uint64_t lib_start = 0;
    uint8_t* states = BUSTER_ARENA_PUSH_ARRAY(arena, uint8_t, count + 1);
    uint64_t state_count = 0;
    if (states == 0)
    {
        result = foreign_failure(FOREIGN_ERROR_MEMORY, 0, 0, 0);
    }
    for (uint64_t i = 0; result.error == FOREIGN_ERROR_NONE && i < count; i += 1)
    {
        const char* argument = argv[i];
        // An option whose value is the next argument, or in this one after the option's letters.
        const bool separate = strcmp(argument, "-l") == 0 || strcmp(argument, "-L") == 0 || strcmp(argument, "-u") == 0 || strcmp(argument, "--undefined") == 0;
        const char* value = separate && i + 1 < count ? argv[i + 1] : 0;
        const bool library = strcmp(argument, "-l") == 0 || (!separate && foreign_starts_with(argument, "-l"));
        const bool directory = strcmp(argument, "-L") == 0 || (!separate && foreign_starts_with(argument, "-L"));
        const bool undefined = strcmp(argument, "-u") == 0 || strcmp(argument, "--undefined") == 0 || (!separate && foreign_starts_with(argument, "--undefined=")) ||
                               (!separate && foreign_starts_with(argument, "-u"));
        if (!separate)
        {
            value = library || directory ? argument + 2 : foreign_starts_with(argument, "--undefined=") ? argument + strlen("--undefined=") : undefined ? argument + 2 : 0;
        }
        i += separate ? 1 : 0;
        if ((library || directory || undefined) && (value == 0 || value[0] == 0))
        {
            result = foreign_failure(FOREIGN_ERROR_ARGUMENTS, 0, 0, 0);
            result.argument = (uint32_t)(separate ? i - 1 : i);
        }
        else if (library)
        {
            command->arguments[command->argument_count] = (ForeignArgument){
                .name = foreign_string(value),
                .flags = (uint8_t)(flags | lib | BUSTER_FOREIGN_INPUT_LIBRARY),
            };
            command->argument_count += 1;
        }
        else if (directory)
        {
            command->directories[command->directory_count] = foreign_string(value);
            command->directory_count += 1;
        }
        else if (undefined)
        {
            command->undefined[command->undefined_count] = foreign_string(value);
            command->undefined_count += 1;
        }
        else if (strcmp(argument, "--push-state") == 0)
        {
            states[state_count++] = flags;
        }
        else if (strcmp(argument, "--pop-state") == 0)
        {
            if (state_count == 0)
            {
                result = foreign_failure(FOREIGN_ERROR_ARGUMENTS, 0, 0, 0);
                result.argument = (uint32_t)i;
            }
            else
            {
                flags = states[--state_count];
            }
        }
        else if (strcmp(argument, "--whole-archive") == 0)
        {
            flags |= BUSTER_FOREIGN_INPUT_WHOLE_ARCHIVE;
        }
        else if (strcmp(argument, "--no-whole-archive") == 0)
        {
            flags &= (uint8_t)~BUSTER_FOREIGN_INPUT_WHOLE_ARCHIVE;
        }
        else if (strcmp(argument, "--as-needed") == 0)
        {
            flags |= BUSTER_FOREIGN_INPUT_AS_NEEDED;
        }
        else if (strcmp(argument, "--no-as-needed") == 0)
        {
            flags &= (uint8_t)~BUSTER_FOREIGN_INPUT_AS_NEEDED;
        }
        else if (strcmp(argument, "-Bstatic") == 0 || strcmp(argument, "-static") == 0 || strcmp(argument, "-dn") == 0 || strcmp(argument, "-non_shared") == 0)
        {
            flags |= BUSTER_FOREIGN_INPUT_STATIC;
        }
        else if (strcmp(argument, "-Bdynamic") == 0 || strcmp(argument, "-dy") == 0 || strcmp(argument, "-call_shared") == 0)
        {
            flags &= (uint8_t)~BUSTER_FOREIGN_INPUT_STATIC;
        }
        else if (strcmp(argument, "-b") == 0 || strcmp(argument, "--format") == 0 || foreign_starts_with(argument, "--format="))
        {
            // -b binary / --format: the inputs that follow are embedded until the next -b (#5034). The
            // default formats name this linker's own objects and turn the embedding off.
            const char* format = foreign_starts_with(argument, "--format=") ? argument + strlen("--format=") : i + 1 < count ? argv[++i] : 0;
            if (format == 0 || format[0] == 0)
            {
                result = foreign_failure(FOREIGN_ERROR_ARGUMENTS, 0, 0, 0);
                result.argument = (uint32_t)(foreign_starts_with(argument, "--format=") ? i : i - 1);
            }
            else if (strcmp(format, "binary") == 0)
            {
                flags |= BUSTER_FOREIGN_INPUT_BINARY;
            }
            else if (strcmp(format, "elf64-x86-64") == 0 || strcmp(format, "elf64-little-x86-64") == 0)
            {
                flags &= (uint8_t)~BUSTER_FOREIGN_INPUT_BINARY;
            }
            else
            {
                result = foreign_failure(FOREIGN_ERROR_ARGUMENTS, 0, 0, 0);
                result.argument = (uint32_t)(foreign_starts_with(argument, "--format=") ? i : i - 1);
            }
        }
        else if (strcmp(argument, "--start-group") == 0 || strcmp(argument, "--end-group") == 0 || strcmp(argument, "-(") == 0 || strcmp(argument, "-)") == 0)
        {
            // Every archive's definitions are in reach of every reference (see "Archive members").
        }
        else if (strcmp(argument, "--start-lib") == 0 || strcmp(argument, "--end-lib") == 0)
        {
            const bool begin = strcmp(argument, "--start-lib") == 0;
            if (begin == (lib != 0))
            {
                result = foreign_lib_failure(i, begin ? "it is inside another --start-lib" : "no --start-lib is before it");
            }
            lib = begin ? BUSTER_FOREIGN_INPUT_LIB : 0;
            lib_start = i;
        }
        else if (argument[0] == '-' && argument[1] != 0)
        {
            result = foreign_failure(FOREIGN_ERROR_ARGUMENTS, 0, 0, 0);
            result.argument = (uint32_t)i;
        }
        else
        {
            command->arguments[command->argument_count] = (ForeignArgument){
                .name = foreign_string(argument),
                .flags = (uint8_t)(flags | lib),
            };
            command->argument_count += 1;
        }
    }
    if (result.error == FOREIGN_ERROR_NONE && lib != 0)
    {
        // gold refuses it; lld takes it, and the driver's crtend.o and crtn.o, which define nothing that is needed, are
        // then left out of the program.
        result = foreign_lib_failure(lib_start, "no --end-lib is after it");
    }
    return result;
}

// ---------------------------------------------------------------------------------------------------------------------
// Opening (step 1)
//
// The lanes split the inputs by count (opening a file is system calls, whatever its size: mmap reads nothing) and each
// maps its own. A -l name is searched for first: in each -L directory in order, lib<name>.so then lib<name>.a, or only
// the latter under -Bstatic, or the file itself for -l:<file>. Then lane 0 reads each script (import_script: libc.so's
// subset) and puts its inputs where it was, after it, each found as lld finds one: an absolute path as it is, a -l name
// by the search, and a relative path in the script's directory, then the current one, then the -L directories; and the
// lanes open those, until no input is a script. Scripts stay in the list, which keeps the positions in link order.

static ForeignKind foreign_kind(String8 bytes)
{
    const uint64_t magic = sizeof(BUSTER_IMPORT_ARCHIVE_MAGIC) - 1;
    ForeignKind result = FOREIGN_KIND_SCRIPT;
    if (bytes.length >= sizeof(Elf64_Ehdr) && memcmp(bytes.pointer, ELFMAG, SELFMAG) == 0)
    {
        uint16_t type = 0;
        memcpy(&type, bytes.pointer + offsetof(Elf64_Ehdr, e_type), sizeof(type));
        result = type == ET_REL ? FOREIGN_KIND_OBJECT : type == ET_DYN ? FOREIGN_KIND_LIBRARY : FOREIGN_KIND_NONE;
    }
    else if (bytes.length >= magic && (memcmp(bytes.pointer, BUSTER_IMPORT_ARCHIVE_MAGIC, magic) == 0 || memcmp(bytes.pointer, BUSTER_IMPORT_THIN_ARCHIVE_MAGIC, magic) == 0))
    {
        result = FOREIGN_KIND_ARCHIVE;
    }
    else if (bytes.length >= SELFMAG && memcmp(bytes.pointer, ELFMAG, SELFMAG) == 0)
    {
        result = FOREIGN_KIND_NONE;
    }
    return result;
}

// LLVM's bitcode, raw or in its wrapper: bytes only its LTO plugin can turn into code.
static bool foreign_bitcode(String8 bytes)
{
    static const char raw[] = "\x42\x43\xc0\xde";
    static const char wrapper[] = "\xde\xc0\x17\x0b";
    return (bytes.length >= sizeof(raw) - 1 && memcmp(bytes.pointer, raw, sizeof(raw) - 1) == 0) ||
           (bytes.length >= sizeof(wrapper) - 1 && memcmp(bytes.pointer, wrapper, sizeof(wrapper) - 1) == 0);
}

// Keeps what the failure is about, as much of it as there is room for.
static void foreign_failure_detail(ForeignFailure* failure, String8 detail)
{
    const uint64_t length = detail.length < BUSTER_FOREIGN_FAILURE_DETAIL_BYTES - 1 ? detail.length : BUSTER_FOREIGN_FAILURE_DETAIL_BYTES - 1;
    if (length != 0 && detail.pointer != 0)
    {
        memcpy(failure->detail, detail.pointer, length);
    }
    failure->detail_length = (uint8_t)length;
}

// Records an input that needs an LTO plugin, `detail` naming what does (a section's name or "LLVM bitcode").
static void foreign_fail_plugin(ForeignLane* lane, uint64_t position, uint32_t input, uint32_t member, String8 detail)
{
    ForeignFailure failure = foreign_failure(FOREIGN_ERROR_PLUGIN, position, input, member);
    foreign_failure_detail(&failure, detail);
    foreign_fail(lane, failure);
}

static ForeignFileIdentity foreign_file_identity(const struct stat* status)
{
    return (ForeignFileIdentity){
        .device = (uint64_t)status->st_dev,
        .inode = (uint64_t)status->st_ino,
    };
}

// The clock that the kernel stamps a change with, as of its last tick, up to 10 ms ago.
static int64_t foreign_tick(void)
{
    struct timespec tick = { 0 };
    clock_gettime(CLOCK_REALTIME_COARSE, &tick);
    return (int64_t)tick.tv_sec * 1000000000 + (int64_t)tick.tv_nsec;
}

// `tick` is foreign_tick from before the status and the read, or INT64_MAX where nothing is read. A change in that tick or
// later is young; so is one within two seconds of it where the file system keeps whole seconds, or FAT's two, as a time
// without a fraction shows.
static ForeignFileTimes foreign_file_times(const struct stat* status, int64_t tick)
{
    const int64_t changed = (int64_t)status->st_ctim.tv_sec * 1000000000 + (int64_t)status->st_ctim.tv_nsec;
    const int64_t step = status->st_ctim.tv_nsec == 0 ? 2000000000 : 1;
    return (ForeignFileTimes){
        .modified = (int64_t)status->st_mtim.tv_sec * 1000000000 + (int64_t)status->st_mtim.tv_nsec,
        .changed = changed,
        .young = changed + step > tick,
    };
}

// What a search sees at a path, from its status, or from null where stat finds nothing.
static ForeignAnswer foreign_answer(const struct stat* status)
{
    return status == 0 ? FOREIGN_ANSWER_NOTHING : S_ISREG(status->st_mode) ? FOREIGN_ANSWER_FILE : FOREIGN_ANSWER_OTHER;
}

// Adds what the link found at `path` to `list`, in its owner's arena. For a file or directory that it read, `status` is
// from before the read.
static void foreign_ask(ForeignAskedList* list, Arena* arena, const char* path, ForeignAnswer answer, const struct stat* status)
{
    const uint64_t length = strlen(path);
    ForeignAsked* asked = BUSTER_ARENA_PUSH_ARRAY(arena, ForeignAsked, 1);
    char* copy = asked != 0 ? arena_push(arena, length + 1, 1) : 0;
    if (copy == 0)
    {
        list->lost = true;
    }
    else
    {
        const bool read = answer == FOREIGN_ANSWER_READ;
        memcpy(copy, path, length + 1);
        *asked = (ForeignAsked){
            .previous = list->last,
            .path = copy,
            .identity = read ? foreign_file_identity(status) : (ForeignFileIdentity){ 0 },
            .size = read ? (uint64_t)status->st_size : 0,
            .times = read ? foreign_file_times(status, list->begun) : (ForeignFileTimes){ 0 },
            .answer = answer,
        };
        list->last = asked;
        list->count += 1;
    }
}

// Whether `path` is a regular file, for a search that goes on where it isn't.
static bool foreign_exists(ForeignLane* lane, const char* path)
{
    struct stat status;
    const ForeignAnswer answer = foreign_answer(stat(path, &status) == 0 ? &status : 0);
    if (answer != FOREIGN_ANSWER_FILE && lane->asks)
    {
        foreign_ask(&lane->asked, &lane->arena, path, answer, 0);
    }
    return answer == FOREIGN_ANSWER_FILE;
}

// `directory`/`name` (or `name` alone without a directory) into `path`, NUL-terminated: false if it doesn't fit. A
// directory that ends in '/' takes a second one, as GNU ld joins a -L directory and a name: -L lib/ finds -lbar at
// lib//libbar.so, and a script's input bar.so found by the search at lib//bar.so, which a DT_NEEDED entry spells for
// a library without a soname.
static bool foreign_join(char* path, String8 directory, const char* prefix, String8 name, const char* suffix)
{
    const uint64_t prefix_length = strlen(prefix);
    const uint64_t suffix_length = strlen(suffix);
    const uint64_t length = directory.length + (directory.length != 0 ? 1 : 0) + prefix_length + name.length + suffix_length;
    const bool result = length < BUSTER_FOREIGN_PATH_BYTES;
    if (result)
    {
        uint64_t at = 0;
        // Without a directory there are no bytes to copy, and memcpy mustn't be given its null pointer even for none.
        if (directory.length != 0)
        {
            memcpy(path, directory.pointer, directory.length);
            path[directory.length] = '/';
            at = directory.length + 1;
        }
        memcpy(path + at, prefix, prefix_length);
        at += prefix_length;
        memcpy(path + at, name.pointer, name.length);
        at += name.length;
        memcpy(path + at, suffix, suffix_length);
        path[length] = 0;
    }
    return result;
}

// The directory part of a path without the '/'s that end it, as GNU ld's ldirname gives a script's directory: -L pkg/
// finds a script at pkg//libscript.so and its input bar.so at pkg/bar.so, which a DT_NEEDED entry spells for a library
// without a soname. Empty for a path without a '/' and for a file in the root, which foreign_script_join tells apart.
// The benchmark and the tests also make a -L directory of the runtime's libc script with it.
static String8 foreign_directory(String8 path)
{
    String8 result = {
        .pointer = path.pointer,
        .length = 0,
    };
    for (uint64_t i = 0; i < path.length; i += 1)
    {
        result.length = path.pointer[i] == '/' ? i : result.length;
    }
    while (result.length != 0 && path.pointer[result.length - 1] == '/')
    {
        result.length -= 1;
    }
    return result;
}

// `name` in the directory of the script at `script` into `path`, NUL-terminated: the directory without the '/'s that
// end it (foreign_directory), then '/' and the name, or /name for a script in the root, as lld finds a script's inputs
// (GNU ld's ldirname gives "." for it and spells them ./name, which finds them only from the root). False for a script
// without a directory, whose inputs are in the working one, or if it doesn't fit; and so for one that begins with
// exactly two '/'s, a start POSIX leaves to the implementation, which neither GNU ld nor lld takes for the root.
static bool foreign_script_join(char* path, String8 script, String8 name)
{
    const String8 directory = foreign_directory(script);
    const bool doubled = script.length > 1 && script.pointer[1] == '/' && (script.length == 2 || script.pointer[2] != '/');
    const bool rooted = directory.length == 0 && script.length != 0 && script.pointer[0] == '/' && !doubled;
    return (directory.length != 0 || rooted) && foreign_join(path, directory, rooted ? "/" : "", name, "");
}

// `name` beside the thin archive at `file` into `path`, NUL-terminated: the archive's path through its last '/', then
// the member's name, as bfd finds a thin archive's members (_bfd_append_relative_path), or the name alone for an archive
// without a '/'. An archive in the root keeps its '/' (#4201): the name alone would find its members in the working
// directory. (A script's inputs use foreign_directory instead.) False if it doesn't fit.
static bool foreign_beside(char* path, String8 file, String8 name)
{
    uint64_t directory = 0;
    for (uint64_t i = 0; i < file.length; i += 1)
    {
        directory = file.pointer[i] == '/' ? i + 1 : directory;
    }
    const uint64_t length = directory + name.length;
    const bool result = length < BUSTER_FOREIGN_PATH_BYTES;
    if (result)
    {
        // Without a directory or a name there are no bytes to copy, and memcpy mustn't be given a null pointer.
        if (directory != 0)
        {
            memcpy(path, file.pointer, directory);
        }
        if (name.length != 0)
        {
            memcpy(path + directory, name.pointer, name.length);
        }
        path[length] = 0;
    }
    return result;
}

// The absolute form of `path` into `buffer`: a relative path against the working directory, its "." and
// ".." components folded lexically (no symlink resolution, as a path comparison needs only the spelling's
// place). False when a path does not fit or the working directory cannot be read.
static bool foreign_normalized_absolute(String8 path, char* buffer)
{
    char combined[BUSTER_FOREIGN_PATH_BYTES];
    uint64_t combined_length = 0;
    bool result = path.length != 0;
    if (result && path.pointer[0] != '/')
    {
        result = getcwd(combined, sizeof(combined)) != 0;
        combined_length = result ? strlen(combined) : 0;
        result = result && combined_length + 1 + path.length < sizeof(combined);
        if (result)
        {
            combined[combined_length++] = '/';
            memcpy(combined + combined_length, path.pointer, path.length);
            combined_length += path.length;
        }
    }
    if (result && path.pointer[0] == '/')
    {
        result = path.length < sizeof(combined);
        if (result)
        {
            memcpy(combined, path.pointer, path.length);
            combined_length = path.length;
        }
    }
    if (result)
    {
        uint64_t out = 0;
        uint64_t at = 0;
        buffer[out++] = '/';
        while (at < combined_length && result)
        {
            while (at < combined_length && combined[at] == '/')
            {
                at += 1;
            }
            if (at >= combined_length)
            {
                break;
            }
            const uint64_t begin = at;
            while (at < combined_length && combined[at] != '/')
            {
                at += 1;
            }
            const uint64_t component = at - begin;
            if (component == 1 && combined[begin] == '.')
            {
                continue;
            }
            if (component == 2 && combined[begin] == '.' && combined[begin + 1] == '.')
            {
                while (out > 1 && buffer[out - 1] != '/')
                {
                    out -= 1;
                }
                if (out > 1)
                {
                    out -= 1;
                }
                continue;
            }
            result = component != 0 && out + (out > 1 ? 1 : 0) + component < BUSTER_FOREIGN_PATH_BYTES;
            if (result)
            {
                if (out > 1)
                {
                    buffer[out++] = '/';
                }
                memcpy(buffer + out, combined + begin, component);
                out += component;
            }
        }
        buffer[out] = 0;
        result = result && out != 0;
    }
    return result;
}

// Whether `script_path` lies inside the command's sysroot (#4983): both compared in absolute, normalized
// form, so a relative script path or sysroot (an explicit relative script input, a script found through a
// relative -L, a "." or ".." spelling) matches as GNU ld's location rule does, while a host script outside
// the sysroot stays outside. False without a sysroot, or when either path does not fit.
static bool foreign_inside_sysroot(const ForeignCommand* command, String8 script_path)
{
    char script_absolute[BUSTER_FOREIGN_PATH_BYTES];
    char sysroot_absolute[BUSTER_FOREIGN_PATH_BYTES];
    bool result = command->sysroot.length != 0 && foreign_normalized_absolute(script_path, script_absolute) &&
                  foreign_normalized_absolute(command->sysroot, sysroot_absolute);
    if (result)
    {
        const uint64_t script_length = strlen(script_absolute);
        const uint64_t sysroot_length = strlen(sysroot_absolute);
        result = script_length > sysroot_length && memcmp(script_absolute, sysroot_absolute, sysroot_length) == 0 &&
                 (sysroot_length == 1 || script_absolute[sysroot_length] == '/');
    }
    return result;
}

// A -L directory under the sysroot (#5046): a leading '=' or "$SYSROOT" is the sysroot's, as GNU ld expands
// them, into `buffer` (the directory itself when neither prefix nor a sysroot is given).
static String8 foreign_expand_sysroot(const ForeignCommand* command, String8 directory, char* buffer)
{
    String8 result = directory;
    const String8 rest = directory.length != 0 && directory.pointer[0] == '='                          ? (String8){ .pointer = directory.pointer + 1, .length = directory.length - 1 } :
                         directory.length >= 8 && memcmp(directory.pointer, "$SYSROOT", 8) == 0 ? (String8){ .pointer = directory.pointer + 8, .length = directory.length - 8 } :
                                                                                                directory;
    if (command->sysroot.length != 0 && rest.pointer != directory.pointer)
    {
        uint64_t length = command->sysroot.length;
        const bool separator = length != 0 && command->sysroot.pointer[length - 1] != '/' && rest.length != 0 && rest.pointer[0] != '/';
        if (length + separator + rest.length < BUSTER_FOREIGN_PATH_BYTES)
        {
            memcpy(buffer, command->sysroot.pointer, length);
            if (separator)
            {
                buffer[length++] = '/';
            }
            memcpy(buffer + length, rest.pointer, rest.length);
            buffer[length + rest.length] = 0;
            result = (String8){ .pointer = buffer, .length = length + rest.length };
        }
    }
    return result;
}

// Finds input `index`'s file into `path`: false if no place has it.
static bool foreign_find(const Foreign* foreign, const ForeignInput* input, ForeignLane* lane, char* path)
{
    const ForeignCommand* command = foreign->command;
    const String8 none = { 0 };
    char expanded[BUSTER_FOREIGN_PATH_BYTES];
    bool result = false;
    if ((input->flags & BUSTER_FOREIGN_INPUT_LIBRARY) != 0)
    {
        const bool exact = input->name.length > 1 && input->name.pointer[0] == ':';
        const String8 file = {
            .pointer = input->name.pointer + (exact ? 1 : 0),
            .length = input->name.length - (exact ? 1 : 0),
        };
        const bool dynamic = (input->flags & BUSTER_FOREIGN_INPUT_STATIC) == 0;
        for (uint32_t d = 0; !result && d < command->directory_count + foreign->script_directory_count; d += 1)
        {
            const String8 directory = d < command->directory_count ? foreign_expand_sysroot(command, command->directories[d], expanded) :
                                                                      foreign->script_directories[d - command->directory_count];
            if (exact)
            {
                result = foreign_join(path, directory, "", file, "") && foreign_exists(lane, path);
            }
            else
            {
                result = dynamic && foreign_join(path, directory, "lib", file, ".so") && foreign_exists(lane, path);
                result = result || (foreign_join(path, directory, "lib", file, ".a") && foreign_exists(lane, path));
            }
        }
    }
    else if (input->parent == 0)
    {
        result = foreign_join(path, none, "", input->name, "");
    }
    else if (input->name.length != 0 && input->name.pointer[0] == '/')
    {
        // A script's absolute member (#4983, #5046): under the sysroot exactly when the script itself was
        // found inside it, as GNU ld resolves it; the member's own leading '/' would double, so it is
        // dropped under the sysroot directory. A host script's members stay as written.
        const String8 script_path = foreign->inputs[input->parent - 1].path;
        const bool inside = foreign_inside_sysroot(command, script_path);
        result = inside ? foreign_join(path, command->sysroot, "",
                                       (String8){ .pointer = input->name.pointer + 1, .length = input->name.length - 1 }, "") :
                          foreign_join(path, none, "", input->name, "");
    }
    else
    {
        // In the script's directory (foreign_script_join), then in the working directory, then in the -L directories,
        // as lld finds it.
        result = foreign_script_join(path, foreign->inputs[input->parent - 1].path, input->name) && foreign_exists(lane, path);
        result = result || (foreign_join(path, none, "", input->name, "") && foreign_exists(lane, path));
        for (uint32_t d = 0; !result && d < command->directory_count + foreign->script_directory_count; d += 1)
        {
            const String8 directory = d < command->directory_count ? foreign_expand_sysroot(command, command->directories[d], expanded) :
                                                                      foreign->script_directories[d - command->directory_count];
            result = foreign_join(path, directory, "", input->name, "") && foreign_exists(lane, path);
        }
    }
    return result;
}

// Maps a file privately and writably (a later phase patches sections in place): its bytes and its status, or empty with
// *error set (the status all 0 where the file doesn't open). The open doesn't block: a FIFO without a writer would block
// it before fstat could tell that it isn't a regular file (a check of the path before the open would leave a race with a
// rename over it).
static String8 foreign_map(const char* path, int* error, struct stat* status)
{
    String8 result = { 0 };
    const int file = open(path, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
    *error = 0;
    *status = (struct stat){ 0 };
    if (file < 0 || fstat(file, status) != 0)
    {
        *error = errno;
    }
    else if (!S_ISREG(status->st_mode))
    {
        *error = S_ISDIR(status->st_mode) ? EISDIR : EINVAL;
    }
    else if (status->st_size != 0)
    {
        void* mapping = mmap(0, (uint64_t)status->st_size, PROT_READ | PROT_WRITE, MAP_PRIVATE, file, 0);
        if (mapping == MAP_FAILED)
        {
            *error = errno;
        }
        else
        {
            result.pointer = mapping;
            result.length = (uint64_t)status->st_size;
        }
    }
    if (file >= 0)
    {
        close(file);
    }
    return result;
}

// foreign_map for a file that decides the link without being an input: a thin archive's member, or what GNU ld's
// DT_NEEDED search reads.
static String8 foreign_map_beside(ForeignLane* lane, const char* path, int* error, ForeignFileIdentity* identity)
{
    struct stat status;
    const String8 result = foreign_map(path, error, &status);
    *identity = result.length != 0 ? foreign_file_identity(&status) : (ForeignFileIdentity){ 0 };
    if (lane->asks)
    {
        // One that doesn't open may be there all the same, without the right to read it.
        const bool there = status.st_ino != 0 || stat(path, &status) == 0;
        foreign_ask(&lane->asked, &lane->arena, path, there ? FOREIGN_ANSWER_READ : FOREIGN_ANSWER_NOTHING, &status);
    }
    return result;
}

// A directory whose names a glob goes by: they change its times.
static void foreign_ask_directory(ForeignLane* lane, const char* path)
{
    struct stat status;
    const ForeignAnswer answer = foreign_answer(stat(path, &status) == 0 ? &status : 0);
    const bool directory = answer == FOREIGN_ANSWER_OTHER && S_ISDIR(status.st_mode);
    foreign_ask(&lane->asked, &lane->arena, path, directory ? FOREIGN_ANSWER_READ : answer, &status);
}

// Before a glob: what decides the names that `pattern` matches. One without a wildcard is a place for a file. Otherwise it
// is the names in the directory before the first part with a wildcard, and, for each part after that one, those in every
// match of the parts before it: for /a/*/b/*.conf, /a, each /a/X and each /a/X/b.
static void foreign_ask_pattern(ForeignLane* lane, char* pattern)
{
    const uint64_t length = strlen(pattern);
    const uint64_t wildcard = strcspn(pattern, "*?[\\");
    if (lane->asks && wildcard == length)
    {
        foreign_exists(lane, pattern);
    }
    else if (lane->asks)
    {
        uint64_t at = wildcard;
        while (at != 0 && pattern[at] != '/')
        {
            at -= 1;
        }
        // The first file's path starts with '/', and so do the patterns; a link with another isn't kept.
        lane->asked.lost = lane->asked.lost || pattern[at] != '/';
        const uint64_t first = at;
        while (pattern[at] == '/')
        {
            pattern[at] = 0;
            if (at == first)
            {
                foreign_ask_directory(lane, at != 0 ? pattern : "/");
            }
            else
            {
                glob_t matches = { 0 };
                const int globbed = glob(pattern, 0, 0, &matches);
                for (size_t i = 0; globbed == 0 && i < matches.gl_pathc; i += 1)
                {
                    foreign_ask_directory(lane, matches.gl_pathv[i]);
                }
                lane->asked.lost = lane->asked.lost || (globbed != 0 && globbed != GLOB_NOMATCH);
                globfree(&matches);
            }
            pattern[at] = '/';
            at += 1;
            while (at < length && pattern[at] != '/')
            {
                at += 1;
            }
        }
    }
}

// One -b binary input's synthetic object (#5034): a .data holding `content` and the globals
// _binary_<name>_start/_end (in it) and _size (absolute), <name> the input's path with every byte that is
// not a letter, digit or underscore turned into one, as GNU ld's binary target names them. In `arena`, or
// empty when it has no room.
static String8 foreign_binary_object(Arena* arena, String8 path, String8 content)
{
    static const char shstrtab[] = "\0.data\0.symtab\0.strtab\0.shstrtab\0";
    const uint64_t prefix = 8;  // "_binary_"
    const uint64_t mangled = path.length;
    const uint64_t strtab_size = 1 + (prefix + mangled + 5) + (prefix + mangled + 6) + (prefix + mangled + 7);
    const uint64_t data_offset = sizeof(Elf64_Ehdr);
    const uint64_t symtab_offset = (data_offset + content.length + 7) & ~(uint64_t)7;
    const uint64_t strtab_offset = symtab_offset + 5 * sizeof(Elf64_Sym);
    const uint64_t shstrtab_offset = strtab_offset + strtab_size;
    const uint64_t shoff = (shstrtab_offset + sizeof(shstrtab) + 7) & ~(uint64_t)7;
    const uint64_t total = shoff + 5 * sizeof(Elf64_Shdr);
    uint8_t* buffer = total <= UINT64_MAX ? arena_push(arena, total, 8) : 0;
    String8 result = { 0 };
    if (buffer != 0)
    {
        memset(buffer, 0, total);
        Elf64_Ehdr* header = (Elf64_Ehdr*)buffer;
        memcpy(header->e_ident, ELFMAG, SELFMAG);
        header->e_ident[EI_CLASS] = ELFCLASS64;
        header->e_ident[EI_DATA] = ELFDATA2LSB;
        header->e_ident[EI_VERSION] = EV_CURRENT;
        header->e_type = ET_REL;
        header->e_machine = EM_X86_64;
        header->e_version = EV_CURRENT;
        header->e_shoff = shoff;
        header->e_ehsize = sizeof(Elf64_Ehdr);
        header->e_shentsize = sizeof(Elf64_Shdr);
        header->e_shnum = 5;
        header->e_shstrndx = 4;
        memcpy(buffer + data_offset, content.pointer, content.length);
        // The string table: the three names, in the order GNU ld's object lists its globals (_end, _size, _start).
        char* strings = (char*)buffer + strtab_offset;
        uint64_t at = 1;
        const char* suffixes[3] = { "_end", "_size", "_start" };
        uint32_t name_offsets[3] = { 0 };
        for (uint32_t s = 0; s < 3; s += 1)
        {
            name_offsets[s] = (uint32_t)at;
            memcpy(strings + at, "_binary_", prefix);
            at += prefix;
            for (uint64_t c = 0; c < path.length; c += 1)
            {
                const unsigned char ch = (unsigned char)path.pointer[c];
                strings[at++] = (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '_' ? (char)ch : '_';
            }
            const uint64_t suffix_length = strlen(suffixes[s]);
            memcpy(strings + at, suffixes[s], suffix_length);
            at += suffix_length;
            strings[at++] = 0;
        }
        Elf64_Sym* symbols = (Elf64_Sym*)(buffer + symtab_offset);
        symbols[1] = (Elf64_Sym){ .st_info = ELF64_ST_INFO(STB_LOCAL, STT_SECTION), .st_shndx = 1 };
        symbols[2] = (Elf64_Sym){
            .st_name = name_offsets[0],
            .st_info = ELF64_ST_INFO(STB_GLOBAL, STT_NOTYPE),
            .st_value = content.length,
            .st_shndx = 1,
        };
        symbols[3] = (Elf64_Sym){
            .st_name = name_offsets[1],
            .st_info = ELF64_ST_INFO(STB_GLOBAL, STT_NOTYPE),
            .st_value = content.length,
            .st_shndx = SHN_ABS,
        };
        symbols[4] = (Elf64_Sym){
            .st_name = name_offsets[2],
            .st_info = ELF64_ST_INFO(STB_GLOBAL, STT_NOTYPE),
            .st_shndx = 1,
        };
        memcpy(buffer + shstrtab_offset, shstrtab, sizeof(shstrtab));
        Elf64_Shdr* sections = (Elf64_Shdr*)(buffer + shoff);
        sections[1] = (Elf64_Shdr){
            .sh_name = 1,
            .sh_type = SHT_PROGBITS,
            .sh_flags = SHF_WRITE | SHF_ALLOC,
            .sh_offset = data_offset,
            .sh_size = content.length,
            .sh_addralign = 1,
        };
        sections[2] = (Elf64_Shdr){
            .sh_name = 7,
            .sh_type = SHT_SYMTAB,
            .sh_offset = symtab_offset,
            .sh_size = 5 * sizeof(Elf64_Sym),
            .sh_link = 3,
            .sh_info = 2,
            .sh_addralign = 8,
            .sh_entsize = sizeof(Elf64_Sym),
        };
        sections[3] = (Elf64_Shdr){
            .sh_name = 15,
            .sh_type = SHT_STRTAB,
            .sh_offset = strtab_offset,
            .sh_size = strtab_size,
        };
        sections[4] = (Elf64_Shdr){
            .sh_name = 23,
            .sh_type = SHT_STRTAB,
            .sh_offset = shstrtab_offset,
            .sh_size = sizeof(shstrtab),
        };
        result = (String8){ .pointer = (char*)buffer, .length = total };
    }
    return result;
}

// Tells what an input's bytes are, or records why they aren't an input this linker takes.
static void foreign_open_bytes(const Foreign* foreign, ForeignLane* lane, ForeignInput* input, uint64_t position, uint32_t index)
{
    const bool static_refuses = foreign->command->static_refuses_libraries && (input->flags & BUSTER_FOREIGN_INPUT_STATIC) != 0;
    if (foreign_bitcode(input->bytes))
    {
        foreign_fail_plugin(lane, position, index, 0, foreign_string("LLVM bitcode"));
    }
    else
    {
        input->kind = foreign_kind(input->bytes);
        if (input->kind == FOREIGN_KIND_NONE)
        {
            foreign_fail(lane, foreign_failure(FOREIGN_ERROR_FORMAT, position, index, 0));
        }
        else if (input->kind == FOREIGN_KIND_LIBRARY && static_refuses)
        {
            foreign_fail(lane, foreign_failure(FOREIGN_ERROR_STATIC, position, index, 0));
        }
        else if (input->kind == FOREIGN_KIND_OBJECT && (input->flags & BUSTER_FOREIGN_INPUT_LIB) != 0 && (input->flags & BUSTER_FOREIGN_INPUT_BINARY) == 0)
        {
            input->kind = FOREIGN_KIND_ARCHIVE;
            input->lone = true;
        }
    }
}

// Whether an input's fields are settled (its opening lane published them): the acquire pair for the
// release store at foreign_open_input's end, and for the zero value every record starts with.
static bool foreign_input_opened(const ForeignInput* input)
{
    return __atomic_load_n(&input->opened, __ATOMIC_ACQUIRE) != 0;
}

// Finds and maps input `index`, and tells what it is. Its path is a copy in the lane's arena.
static void foreign_open_input(Foreign* foreign, uint32_t index, ForeignLane* lane)
{
    ForeignInput* input = &foreign->inputs[index];
    const uint64_t position = foreign_position(index, 0);
    bool settled = true;
    char path[BUSTER_FOREIGN_PATH_BYTES];
    if (input->given)
    {
        input->path = input->name;
        foreign_open_bytes(foreign, lane, input, position, index);
    }
    else if (!foreign_find(foreign, input, lane, path))
    {
        // A script before this input may yet add the directory it is found in (#5036: SEARCH_DIR): leave
        // it unopened for the next wave, which follows that script's expansion, rather than failing now.
        // An earlier input another lane has not opened yet may be that script, so any of them defers.
        bool deferred = false;
        for (uint32_t j = 0; !deferred && j < index; j += 1)
        {
            const ForeignInput* earlier = &foreign->inputs[j];
            deferred = !foreign_input_opened(earlier) || (earlier->kind == FOREIGN_KIND_SCRIPT && earlier->item == 0);
        }
        settled = !deferred;
        if (!deferred)
        {
            foreign_fail(lane, foreign_failure((input->flags & BUSTER_FOREIGN_INPUT_LIBRARY) != 0 || input->parent != 0 ? FOREIGN_ERROR_NOT_FOUND : FOREIGN_ERROR_FILE, position, index, 0));
            lane->failure.system_error = lane->failure.error == FOREIGN_ERROR_FILE ? ENAMETOOLONG : 0;
        }
    }
    else
    {
        const uint64_t length = strlen(path);
        char* copy = arena_push(&lane->arena, length + 1, 1);
        int error = 0;
        if (copy == 0)
        {
            foreign_fail(lane, foreign_failure(FOREIGN_ERROR_MEMORY, position, index, 0));
        }
        else
        {
            memcpy(copy, path, length + 1);
            input->path = (String8){
                .pointer = copy,
                .length = length,
            };
#if defined(BUSTER_LD_DAEMON) && BUSTER_LD_DAEMON
            if (foreign->cache != 0)
            {
                input->bytes = daemon_cache_map(foreign->cache, copy, &error, &input->identity, &input->times);
                input->borrowed = input->bytes.length != 0 && error == 0;
            }
            else
#endif
            {
                struct stat status;
                input->bytes = foreign_map(copy, &error, &status);
                input->identity = input->bytes.length != 0 ? foreign_file_identity(&status) : (ForeignFileIdentity){ 0 };
                input->borrowed = false;
            }
        }
        if (copy != 0 && error != 0)
        {
            ForeignFailure failure = foreign_failure(FOREIGN_ERROR_FILE, position, index, 0);
            failure.system_error = error;
            foreign_fail(lane, failure);
        }
        else if (copy != 0 && (input->flags & BUSTER_FOREIGN_INPUT_BINARY) != 0)
        {
            // -b binary (#5034): the file's bytes become a synthetic object (foreign_binary_object) in the
            // lane's arena; the file's own mapping is released here, its content copied into .data.
            const String8 content = input->bytes;
            const bool borrowed = input->borrowed;
            input->bytes = foreign_binary_object(&lane->arena, input->path, content);
            if (input->bytes.pointer == 0)
            {
                foreign_fail(lane, foreign_failure(FOREIGN_ERROR_MEMORY, position, index, 0));
            }
            else
            {
                if (!borrowed && content.length != 0)
                {
                    munmap(content.pointer, content.length);
                }
                input->given = true;
                input->borrowed = false;
                foreign_open_bytes(foreign, lane, input, position, index);
            }
        }
        else if (copy != 0)
        {
            foreign_open_bytes(foreign, lane, input, position, index);
        }
    }
    if (settled)
    {
        __atomic_store_n(&input->opened, 1, __ATOMIC_RELEASE);
    }
}

// Appends `added` entries to one of the script directives' arrays in the shared arena (#5036): a fresh
// array of the new size, the old entries and then the new ones copied (both are slices of a script's
// mapped bytes, which outlive the link). False on memory failure, the array unchanged.
static bool foreign_script_strings(String8** array, uint32_t* count, const String8* values, uint32_t added, Arena* arena)
{
    String8* next = added != 0 ? BUSTER_ARENA_PUSH_ARRAY(arena, String8, *count + added) : 0;
    const bool result = added == 0 || next != 0;
    if (result && added != 0)
    {
        if (*count != 0)
        {
            memcpy(next, *array, (uint64_t)*count * sizeof(String8));
        }
        memcpy(next + *count, values, (uint64_t)added * sizeof(String8));
        *array = next;
        *count += added;
    }
    return result;
}

static bool foreign_script_assignments(ImportScriptAssignment** array, uint32_t* count, const ImportScriptAssignment* values, uint32_t added,
                                       Arena* arena)
{
    ImportScriptAssignment* next = added != 0 ? BUSTER_ARENA_PUSH_ARRAY(arena, ImportScriptAssignment, *count + added) : 0;
    const bool result = added == 0 || next != 0;
    if (result && added != 0)
    {
        if (*count != 0)
        {
            memcpy(next, *array, (uint64_t)*count * sizeof(ImportScriptAssignment));
        }
        memcpy(next + *count, values, (uint64_t)added * sizeof(ImportScriptAssignment));
        *array = next;
        *count += added;
    }
    return result;
}

// Lane 0's part: each script not yet read gets its inputs after it, unopened, in a new list. Returns how many inputs
// it added, or UINT32_MAX after a failure.
static uint32_t foreign_expand_scripts(Foreign* foreign, ForeignLane* lane)
{
    uint32_t added = 0;
    uint32_t total = foreign->input_count;
    bool failed = false;
    Scratch scratch = scratch_begin(&lane->arena);
    ImportScript* scripts = BUSTER_ARENA_PUSH_ARRAY(scratch.arena, ImportScript, foreign->input_count);
    failed = scripts == 0 && foreign->input_count != 0;
    for (uint32_t i = 0; !failed && i < foreign->input_count; i += 1)
    {
        ForeignInput* input = &foreign->inputs[i];
        scripts[i] = (ImportScript){ 0 };
        // A script's item is 1 once it has been read.
        if (input->kind == FOREIGN_KIND_SCRIPT && input->item == 0)
        {
            const ImportResult read = import_script(&scripts[i], input->bytes, scratch.arena);
            if (read.error != IMPORT_ERROR_NONE)
            {
                ForeignFailure failure = foreign_failure(FOREIGN_ERROR_MALFORMED, foreign_position(i, 0), i, 0);
                failure.import = read;
                foreign_fail(lane, failure);
                failed = true;
            }
            else if ((scripts[i].input_count != 0 || scripts[i].include_count != 0) && input->depth + 1 >= BUSTER_FOREIGN_MAX_DEPTH)
            {
                foreign_fail(lane, foreign_failure(FOREIGN_ERROR_UNSUPPORTED, foreign_position(i, 0), i, 0));
                failed = true;
            }
            else if (!foreign_script_strings(&foreign->script_directories, &foreign->script_directory_count, scripts[i].searches, scripts[i].search_count,
                                             &foreign->arena) ||
                     !foreign_script_strings(&foreign->script_undefined, &foreign->script_undefined_count, scripts[i].undefined, scripts[i].undefined_count,
                                             &foreign->arena) ||
                     !foreign_script_assignments(&foreign->script_assignments, &foreign->script_assignment_count, scripts[i].assignments,
                                                 scripts[i].assignment_count, &foreign->arena) ||
                     !foreign_script_strings(&foreign->script_version_globals, &foreign->script_version_global_count, scripts[i].version_globals,
                                             scripts[i].version_global_count, &foreign->arena) ||
                     !foreign_script_strings(&foreign->script_version_locals, &foreign->script_version_local_count, scripts[i].version_locals,
                                             scripts[i].version_local_count, &foreign->arena))
            {
                foreign_fail(lane, foreign_failure(FOREIGN_ERROR_MEMORY, 0, 0, 0));
                failed = true;
            }
            else if (scripts[i].entry.length != 0)
            {
                foreign->script_entry = scripts[i].entry;
            }
            added += scripts[i].input_count + scripts[i].include_count;
            total += scripts[i].input_count + scripts[i].include_count;
        }
    }
    ForeignInput* inputs = !failed && added != 0 ? BUSTER_ARENA_PUSH_ARRAY(&foreign->arena, ForeignInput, total) : 0;
    if (!failed && added != 0 && inputs == 0)
    {
        foreign_fail(lane, foreign_failure(FOREIGN_ERROR_MEMORY, 0, 0, 0));
        failed = true;
    }
    if (!failed && added != 0)
    {
        // Old index i is new index place[i]; a script's inputs follow it.
        uint32_t* place = BUSTER_ARENA_PUSH_ARRAY(scratch.arena, uint32_t, foreign->input_count);
        uint32_t at = 0;
        for (uint32_t i = 0; place != 0 && i < foreign->input_count; i += 1)
        {
            place[i] = at;
            at += 1 + (foreign->inputs[i].kind == FOREIGN_KIND_SCRIPT && foreign->inputs[i].item == 0 ? scripts[i].input_count + scripts[i].include_count : 0);
        }
        failed = place == 0;
        at = 0;
        for (uint32_t i = 0; !failed && i < foreign->input_count; i += 1)
        {
            ForeignInput input = foreign->inputs[i];
            const bool expand = input.kind == FOREIGN_KIND_SCRIPT && input.item == 0;
            input.parent = input.parent != 0 ? place[input.parent - 1] + 1 : 0;
            input.item = expand ? 1 : input.item;
            inputs[at] = input;
            at += 1;
            for (uint32_t k = 0; expand && k < scripts[i].input_count; k += 1)
            {
                const ImportScriptInput* named = &scripts[i].inputs[k];
                const uint8_t inherited = input.flags & (BUSTER_FOREIGN_INPUT_WHOLE_ARCHIVE | BUSTER_FOREIGN_INPUT_AS_NEEDED | BUSTER_FOREIGN_INPUT_STATIC | BUSTER_FOREIGN_INPUT_LIB);
                inputs[at] = (ForeignInput){
                    .name = named->name,
                    .flags = (uint8_t)(inherited | (named->library ? BUSTER_FOREIGN_INPUT_LIBRARY : 0) | (named->as_needed ? BUSTER_FOREIGN_INPUT_AS_NEEDED : 0)),
                    .parent = place[i] + 1,
                    .depth = input.depth + 1,
                };
                at += 1;
            }
            // An INCLUDE's file follows the script's own inputs, opened as a script in its turn (#5036).
            for (uint32_t k = 0; expand && k < scripts[i].include_count; k += 1)
            {
                inputs[at] = (ForeignInput){
                    .name = scripts[i].includes[k],
                    .parent = place[i] + 1,
                    .depth = input.depth + 1,
                };
                at += 1;
            }
        }
        foreign->inputs = failed ? foreign->inputs : inputs;
        foreign->input_count = failed ? foreign->input_count : total;
    }
    if (!failed)
    {
        // A script without inputs, or whose inputs are all in place: read.
        for (uint32_t i = 0; i < foreign->input_count; i += 1)
        {
            ForeignInput* input = &foreign->inputs[i];
            input->item = input->kind == FOREIGN_KIND_SCRIPT ? 1 : input->item;
        }
    }
    scratch_end(scratch);
    return failed ? UINT32_MAX : added;
}

// Step 1: the inputs found, mapped and told apart, with every script's inputs in its place.
// How many inputs no lane has opened yet, and how many opened scripts wait for their expansion.
static void foreign_open_counts(const Foreign* foreign, uint32_t* unopened, uint32_t* unread_scripts)
{
    *unopened = 0;
    *unread_scripts = 0;
    for (uint32_t i = 0; i < foreign->input_count; i += 1)
    {
        const ForeignInput* input = &foreign->inputs[i];
        const bool opened = foreign_input_opened(input);
        *unopened += !opened ? 1 : 0;
        *unread_scripts += opened && input->kind == FOREIGN_KIND_SCRIPT && input->item == 0 ? 1 : 0;
    }
}

// The open waves. Lane 0 alone decides whether another wave follows and broadcasts the decision, so every lane runs the
// same waves and takes part in the same syncs: a lane that counted the inputs itself could count another lane's opens
// of the next wave (a lane leaves a broadcast while others still read), decide differently, and leave the others
// waiting at a sync it never reaches. Lane 0 counts where no lane opens: before the first wave, behind a sync, and
// between each wave's sync and its broadcast.
static void foreign_open(Foreign* foreign, ForeignLane* lane)
{
    uint64_t start = foreign_now();
    uint32_t unopened = 0;
    uint32_t unread_scripts = 0;
    if (lane_index() == 0)
    {
        foreign_open_counts(foreign, &unopened, &unread_scripts);
    }
    lane_sync();
    bool more = true;
    while (more)
    {
        const Range64 mine = lane_range(foreign->input_count);
        for (uint64_t i = mine.begin; i < mine.end; i += 1)
        {
            if (!foreign_input_opened(&foreign->inputs[i]))
            {
                foreign_open_input(foreign, (uint32_t)i, lane);
            }
        }
        lane_sync();
        uint64_t decision = 0;
        if (lane_index() == 0)
        {
            const uint32_t added = foreign_failed(foreign) ? 0 : foreign_expand_scripts(foreign, lane);
            uint32_t still = 0;
            uint32_t still_unread = 0;
            foreign_open_counts(foreign, &still, &still_unread);
            bool next = added != 0 && added != UINT32_MAX;
            if (!next && added != UINT32_MAX && !foreign_failed(foreign))
            {
                // An input deferred for a script's SEARCH_DIR (#5036) waits for another wave once this one
                // opened or expanded anything (progress), so it is retried with the script's directories
                // merged; the retry hard-fails when no earlier input is still unopened.
                next = still != 0 && (still < unopened || still_unread < unread_scripts);
            }
            unopened = still;
            unread_scripts = still_unread;
            decision = next ? 1 : 0;
        }
        more = lane_broadcast(decision, 0) != 0;
    }
    start = foreign_time(lane, FOREIGN_PHASE_OPEN, start);
    BUSTER_UNUSED(start);
}

// ---------------------------------------------------------------------------------------------------------------------
// Archives' and libraries' indices
//
// Each archive's symbol index is read alone (import_archive_lazy, on both paths):
// none of its members, whose headers a later round reads when it loads them, as GNU ld seeks to the members its scan
// loads. An archive under --whole-archive is read whole (import_archive, on both paths too). Each index entry's
// name gets its link_hash (link_hash_names eight at a time, or one link_hash at a time), and the entries an
// ImportNameIndex by hash, in which a name's owner is found. Each library's exports (import_library, the one reader on
// both paths) come indexed. The lanes split the archives and libraries by bytes.

// Lane 0, after opening: the archives and libraries listed in link order, and each input's item.
static bool foreign_list_inputs(Foreign* foreign, ForeignLane* lane)
{
    uint32_t archives = 0;
    uint32_t libraries = 0;
    for (uint32_t i = 0; i < foreign->input_count; i += 1)
    {
        archives += foreign->inputs[i].kind == FOREIGN_KIND_ARCHIVE ? 1 : 0;
        libraries += foreign->inputs[i].kind == FOREIGN_KIND_LIBRARY ? 1 : 0;
    }
    foreign->archives = BUSTER_ARENA_PUSH_ARRAY(&foreign->arena, ForeignArchive, archives + 1);
    foreign->libraries = BUSTER_ARENA_PUSH_ARRAY(&foreign->arena, ForeignLibrary, libraries + 1);
    const bool result = foreign->archives != 0 && foreign->libraries != 0;
    for (uint32_t i = 0; result && i < foreign->input_count; i += 1)
    {
        ForeignInput* input = &foreign->inputs[i];
        if (input->kind == FOREIGN_KIND_ARCHIVE)
        {
            input->item = foreign->archive_count;
            foreign->archives[foreign->archive_count] = (ForeignArchive){
                .input = i,
                .whole = (input->flags & BUSTER_FOREIGN_INPUT_WHOLE_ARCHIVE) != 0 && !input->lone,
                .lone = input->lone,
                .direct = input->lone || (input->flags & BUSTER_FOREIGN_INPUT_WHOLE_ARCHIVE) != 0,
            };
            foreign->archive_count += 1;
        }
        else if (input->kind == FOREIGN_KIND_LIBRARY)
        {
            const bool as_needed = (input->flags & BUSTER_FOREIGN_INPUT_AS_NEEDED) != 0;
            input->item = foreign->library_count;
            foreign->libraries[foreign->library_count] = (ForeignLibrary){
                .input = i,
                .as_needed = as_needed,
            };
            foreign->library_count += 1;
            foreign->as_needed_waiting += as_needed ? 1 : 0;
        }
    }
    foreign->archives_begin = result && foreign->archive_count != 0 ? foreign_position(foreign->archives[0].input, 1) : BUSTER_FOREIGN_NO_POSITION;
    foreign->libraries_begin = result && foreign->library_count != 0 ? foreign_position(foreign->libraries[0].input, 0) : BUSTER_FOREIGN_NO_POSITION;
    if (!result)
    {
        foreign_fail(lane, foreign_failure(FOREIGN_ERROR_MEMORY, 0, 0, 0));
    }
    return result;
}

static ForeignFailure foreign_import_failure(ImportResult read, uint64_t position, uint32_t input, uint32_t member)
{
    const ForeignError error = read.error == IMPORT_ERROR_MEMORY ? FOREIGN_ERROR_MEMORY : read.error == IMPORT_ERROR_UNSUPPORTED ? FOREIGN_ERROR_UNSUPPORTED : FOREIGN_ERROR_MALFORMED;
    ForeignFailure result = foreign_failure(error, position, input, member);
    result.import = read;
    return result;
}

static String8 foreign_thin_member(const ForeignInput* input, const ImportMember* member, ForeignLane* lane, String8* mapping, int* error);

// An archive with members but no index (#4985): mold synthesizes the index by scanning members, where GNU ld
// refuses the archive ("archive has no index; run ranlib to add one"). The members are walked whole
// (import_archive), then each member's defined global/weak symbols are indexed by rank, their names copied
// into the lane's arena (a thin member's file is unmapped again once read, as in foreign_member_defines_data).
// A member that cannot be read fails the lane as its load would; a member that is no readable object defines
// nothing. On success the archive's members, offsets and synthesized index are in place. A lone object's (#5848) is
// made the same way, its one member the file. Out of line: few links run it, and inside foreign_lane_main it made the
// rounds' symbols, exchange and resolution 10 to 17% slower on 8 lanes (#5848).
static __attribute__((noinline)) bool foreign_synthesize_index(ForeignArchive* archive, const ForeignInput* input, ForeignLane* lane)
{
    bool result = false;
    ImportMember file = { .bytes = input->bytes };
    ImportArchive whole = { .members = &file, .member_count = 1 };
    const ImportResult read = archive->lone ? (ImportResult){ 0 } : import_archive(&whole, input->bytes, &lane->arena);
    ImportArchiveSymbol* symbols = 0;
    uint32_t count = 0;
    uint32_t capacity = 0;
    if (read.error == IMPORT_ERROR_NONE)
    {
        // Copied, not aliased: the caller zeroes archive->members after a lazy read (its slots are filled
        // at load), which must not reach the walk's array or anything allocated after it.
        archive->members = BUSTER_ARENA_PUSH_ARRAY(&lane->arena, ImportMember, (uint64_t)whole.member_count + 1);
        archive->member_count = whole.member_count;
        archive->index.member_offsets = BUSTER_ARENA_PUSH_ARRAY(&lane->arena, uint64_t, (uint64_t)whole.member_count + 1);
        result = archive->members != 0 && archive->index.member_offsets != 0;
        if (result && whole.member_count != 0)
        {
            memcpy(archive->members, whole.members, (uint64_t)whole.member_count * sizeof(ImportMember));
        }
    }
    const uint64_t position = foreign_position(archive->input, 0);
    for (uint32_t m = 0; result && m < whole.member_count; m += 1)
    {
        ImportMember* member = &whole.members[m];
        archive->index.member_offsets[m] = member->offset;
        String8 bytes = member->bytes;
        String8 mapping = { 0 };
        int error = 0;
        if (archive->thin)
        {
            bytes = foreign_thin_member(input, member, lane, &mapping, &error);
        }
        if (error != 0)
        {
            ForeignFailure failure = foreign_failure(FOREIGN_ERROR_FILE, position, archive->input, m + 1);
            failure.system_error = error;
            foreign_fail(lane, failure);
            result = false;
        }
        else
        {
            ImportElf elf = { 0 };
            ImportSymbols symbols_in = { 0 };
            const bool readable = import_elf(&elf, bytes, ET_REL, NULL).error == IMPORT_ERROR_NONE && import_symbols(&elf, &symbols_in).error == IMPORT_ERROR_NONE &&
                                  symbols_in.section != 0;
            const uint32_t first = readable ? import_section_header(&elf, symbols_in.section).sh_info : 0;
            if (readable && first >= 1 && first <= symbols_in.count)
            {
                for (uint32_t i = first; result && i < symbols_in.count; i += 1)
                {
                    const Elf64_Sym symbol = import_symbol(&symbols_in, i);
                    const uint32_t binding = ELF64_ST_BIND(symbol.st_info);
                    String8 name = { 0 };
                    if (symbol.st_shndx != SHN_UNDEF && (binding == STB_GLOBAL || binding == STB_WEAK || binding >= STB_LOOS) &&
                        import_string(symbols_in.names, symbol.st_name, &name) && name.length != 0)
                    {
                        if (count == capacity)
                        {
                            capacity = capacity != 0 ? capacity * 2 : 16;
                            ImportArchiveSymbol* grown = BUSTER_ARENA_PUSH_ARRAY(&lane->arena, ImportArchiveSymbol, capacity);
                            result = grown != 0;
                            if (result && count != 0)
                            {
                                memcpy(grown, symbols, (uint64_t)count * sizeof(ImportArchiveSymbol));
                            }
                            symbols = result ? grown : symbols;
                        }
                        char* copy = result ? arena_push(&lane->arena, name.length + 1, 1) : 0;
                        result = copy != 0;
                        if (result)
                        {
                            memcpy(copy, name.pointer, name.length);
                            copy[name.length] = 0;
                            symbols[count++] = (ImportArchiveSymbol){ .name = { .pointer = copy, .length = name.length }, .member = m };
                        }
                    }
                }
            }
        }
        if (mapping.length != 0)
        {
            munmap(mapping.pointer, mapping.length);
        }
    }
    if (result)
    {
        archive->index.symbols = symbols;
        archive->index.symbol_count = count;
        archive->index.member_count = whole.member_count;
        archive->index.indexed = true;
    }
    return result;
}

// How many of an archive's index's names have an '@' (name@VERSION, name@@VERSION). An index's names lie one behind the other
// in the file, so one search over them all is nearly always enough; those of a synthesized index are searched one by one.
static uint32_t foreign_index_versioned(const ForeignArchive* archive)
{
    const uint32_t count = archive->index.symbol_count;
    const ImportArchiveSymbol* symbols = archive->index.symbols;
    const char* first = count != 0 ? symbols[0].name.pointer : 0;
    const char* last = count != 0 ? symbols[count - 1].name.pointer + symbols[count - 1].name.length : 0;
    uint32_t result = 0;
    if (count != 0 && (last < first || memchr(first, '@', (uint64_t)(last - first)) != 0))
    {
        for (uint32_t i = 0; i < count; i += 1)
        {
            result += memchr(symbols[i].name.pointer, '@', symbols[i].name.length) != 0 ? 1 : 0;
        }
    }
    return result;
}

// The keys of an index's names with an '@', past those of all names: name@VERSION loads its member only for a reference with
// that version. name@@VERSION loads it for the bare name and for name@VERSION, as with GNU ld, so it has two.
__attribute__((cold, noinline)) static bool foreign_index_versions(ForeignArchive* archive, const uint8_t** names, uint32_t* lengths, uint32_t* holders, Arena* arena)
{
    const uint32_t count = archive->index.symbol_count;
    uint32_t added = count;
    bool result = true;
    for (uint32_t i = 0; result && i < count; i += 1)
    {
        const uint8_t* name = names[i];
        const uint32_t length = lengths[i];
        const uint8_t* at = memchr(name, '@', length);
        const uint32_t base = at != 0 ? (uint32_t)(at - name) : length;
        const bool twice = base + 1 < length && name[base + 1] == '@';
        if (at != 0)
        {
            // Without a version of its own a name keeps its key, and the second one is the same.
            const bool versioned = base != 0 && base + (twice ? 2 : 1) < length;
            const uint8_t* text = versioned && twice ? foreign_version_text(name, base, length, arena) : name;
            const uint32_t whole = versioned && twice ? length - 1 : length;
            result = text != 0;
            names[added] = text;
            lengths[added] = whole;
            holders[added] = holders[i];
            archive->hashes[added] = !versioned ? archive->hashes[i] : result ? foreign_versioned_hash(text, base, whole) : 0;
            if (versioned)
            {
                lengths[i] = twice ? base : whole;
                archive->hashes[i] = twice ? link_hash(name, base) : archive->hashes[added];
            }
            added += 1;
        }
    }
    return result;
}

// Reads archive `a`: its index alone, or under --whole-archive every member; then its index's names hashed and
// indexed.
static void foreign_read_archive(Foreign* foreign, uint32_t a, ForeignLane* lane)
{
    ForeignArchive* archive = &foreign->archives[a];
    const ForeignInput* input = &foreign->inputs[archive->input];
    const uint64_t position = foreign_position(archive->input, 0);
    ImportResult read = { 0 };
    bool synthesized = false;
    if (archive->whole)
    {
        ImportArchive whole;
        read = import_archive(&whole, input->bytes, &lane->arena);
        archive->thin = whole.thin;
        archive->members = whole.members;
        archive->member_count = read.error == IMPORT_ERROR_NONE ? whole.member_count : 0;
        if (archive->members == 0)
        {
            // An archive of the magic alone (glibc's empty placeholder archives under --whole-archive) reads
            // no members array; have one, as the lazy path below allocates.
            archive->members = BUSTER_ARENA_PUSH_ARRAY(&lane->arena, ImportMember, (uint64_t)archive->member_count + 1);
        }
    }
    else
    {
        if (archive->lone)
        {
            archive->index = (ImportArchiveIndex){ .members = true };
        }
        else
        {
            read = import_archive_lazy(&archive->index, input->bytes, &lane->arena);
        }
        archive->thin = archive->index.thin;
        if (read.error == IMPORT_ERROR_NONE && !archive->index.indexed && archive->index.members)
        {
            synthesized = foreign_synthesize_index(archive, input, lane);
            if (!synthesized && lane->failure.error == FOREIGN_ERROR_NONE)
            {
                foreign_fail(lane, foreign_failure(FOREIGN_ERROR_MEMORY, position, archive->input, 0));
            }
        }
        archive->member_count = read.error == IMPORT_ERROR_NONE ? archive->index.member_count : 0;
        if (archive->members == 0)
        {
            archive->members = BUSTER_ARENA_PUSH_ARRAY(&lane->arena, ImportMember, (uint64_t)archive->member_count + 1);
        }
    }
    const uint32_t symbols = archive->index.symbol_count;
    const uint32_t versioned = foreign_index_versioned(archive);
    const uint32_t count = symbols + versioned;
    const uint32_t members = archive->member_count;
    // An archive with members but no index and no synthesized one (#4985): its synthesis above already
    // recorded why (a member it could not read, or memory), so nothing more is recorded here.
    const bool unindexed = !archive->whole && read.error == IMPORT_ERROR_NONE && !archive->index.indexed && archive->index.members;
    archive->hashes = BUSTER_ARENA_PUSH_ARRAY(&lane->arena, uint64_t, (uint64_t)count + 1);
    archive->loaded = BUSTER_ARENA_PUSH_ARRAY(&lane->arena, uint64_t, members / 64 + 1);
    archive->member_objects = BUSTER_ARENA_PUSH_ARRAY(&lane->arena, uint32_t, (uint64_t)members + 1);
    if (read.error != IMPORT_ERROR_NONE)
    {
        foreign_fail(lane, foreign_import_failure(read, position, archive->input, 0));
    }
    else if (unindexed)
    {
        // foreign_synthesize_index above recorded the failure (or the memory failure beside it).
    }
    else if (archive->members == 0 || archive->hashes == 0 || archive->loaded == 0 || archive->member_objects == 0)
    {
        foreign_fail(lane, foreign_failure(FOREIGN_ERROR_MEMORY, position, archive->input, 0));
    }
    else
    {
        memset(archive->loaded, 0, (members / 64 + 1) * sizeof(uint64_t));
        memset(archive->member_objects, 0, ((uint64_t)members + 1) * sizeof(uint32_t));
        if (!archive->whole && !synthesized)
        {
            memset(archive->members, 0, ((uint64_t)members + 1) * sizeof(ImportMember));
        }
        Scratch scratch = scratch_begin(&lane->arena);
        const uint8_t** names = BUSTER_ARENA_PUSH_ARRAY(scratch.arena, const uint8_t*, (uint64_t)count + 1);
        uint32_t* lengths = BUSTER_ARENA_PUSH_ARRAY(scratch.arena, uint32_t, (uint64_t)count + 1);
        uint32_t* holders = BUSTER_ARENA_PUSH_ARRAY(scratch.arena, uint32_t, (uint64_t)count + 1);
        bool fits = names != 0 && lengths != 0 && holders != 0;
        for (uint32_t i = 0; fits && i < symbols; i += 1)
        {
            const String8 name = archive->index.symbols[i].name;
            fits = name.length <= UINT32_MAX;
            names[i] = (const uint8_t*)name.pointer;
            lengths[i] = (uint32_t)name.length;
            holders[i] = archive->index.symbols[i].member;
        }
        if (fits)
        {
            link_hash_names(names, lengths, symbols, archive->hashes);
        }
        if (fits && versioned != 0)
        {
            fits = foreign_index_versions(archive, names, lengths, holders, &lane->arena);
        }
        fits = fits && import_index_build(&archive->lookup, archive->hashes, count, &lane->arena);
        archive->lookup_names = fits ? BUSTER_ARENA_PUSH_ARRAY(&lane->arena, const uint8_t*, (uint64_t)count + 1) : 0;
        archive->lookup_lengths = fits ? BUSTER_ARENA_PUSH_ARRAY(&lane->arena, uint32_t, (uint64_t)count + 1) : 0;
        archive->lookup_members = fits ? BUSTER_ARENA_PUSH_ARRAY(&lane->arena, uint32_t, (uint64_t)count + 1) : 0;
        fits = archive->lookup_names != 0 && archive->lookup_lengths != 0 && archive->lookup_members != 0;
        for (uint32_t place = 0; fits && place < count; place += 1)
        {
            const uint32_t i = archive->lookup.order[place];
            archive->lookup_names[place] = names[i];
            archive->lookup_lengths[place] = lengths[i];
            archive->lookup_members[place] = holders[i];
        }
        if (!fits)
        {
            foreign_fail(lane, foreign_failure(FOREIGN_ERROR_MEMORY, position, archive->input, 0));
        }
        scratch_end(scratch);
    }
}

static void foreign_read_library(Foreign* foreign, uint32_t l, ForeignLane* lane)
{
    ForeignLibrary* library = &foreign->libraries[l];
    const ForeignInput* input = &foreign->inputs[library->input];
    ImportResult read = import_library(&library->library, input->bytes, &lane->arena);
    // With ForeignCommand.library_versions, what the import leaves out of the library's versions, read as the direct
    // path reads its -l libraries' (runtime_library_dependencies and runtime_library_versions, a walk of the section
    // headers, the few DT_NEEDED entries and version needs, and the references' and hidden exports' columns, shared by
    // both paths), and the hidden exports indexed by hash, as the exports are (import_library_index): version needs that
    // don't read, or a reference's index that names nothing, are malformed, as the direct path refuses them. The
    // library's version indices are its own, moved past nothing.
    if (read.error == IMPORT_ERROR_NONE && foreign->command->library_versions)
    {
        ImportResult versions = import_fail(IMPORT_ERROR_BOUNDS, 0);
        RuntimeError error = runtime_library_dependencies(input->bytes, &lane->arena, &library->versions);
        error = error == RUNTIME_ERROR_NONE ? runtime_library_versions(&library->library, input->bytes, 0, &lane->arena, &library->versions, &versions) : error;
        const RuntimeHiddenExports* hidden = &library->versions.hidden;
        error = error == RUNTIME_ERROR_NONE && !import_index_build(&library->hidden, hidden->hash, hidden->count, &lane->arena) ? RUNTIME_ERROR_MEMORY : error;
        read = error == RUNTIME_ERROR_NONE ? read : error == RUNTIME_ERROR_MEMORY ? import_fail(IMPORT_ERROR_MEMORY, 0) : versions;
    }
    if (read.error != IMPORT_ERROR_NONE)
    {
        foreign_fail(lane, foreign_import_failure(read, foreign_position(library->input, 0), library->input, 0));
    }
}

// The archives and libraries read, split across the lanes by their bytes: archive a is item a, library l item
// archive_count + l.
static void foreign_read_indices(Foreign* foreign, ForeignLane* lane)
{
    const uint32_t items = foreign->archive_count + foreign->library_count;
    Scratch scratch = scratch_begin(&lane->arena);
    uint64_t* cost = BUSTER_ARENA_PUSH_ARRAY(scratch.arena, uint64_t, items + 1);
    uint64_t total = 0;
    for (uint32_t i = 0; cost != 0 && i < items; i += 1)
    {
        const uint32_t input = i < foreign->archive_count ? foreign->archives[i].input : foreign->libraries[i - foreign->archive_count].input;
        total += foreign->inputs[input].bytes.length;
        cost[i] = total;
    }
    const Range64 mine = cost != 0 ? lane_range_by_cost(cost, items) : lane_range(items);
    for (uint64_t i = mine.begin; i < mine.end; i += 1)
    {
        if (i < foreign->archive_count)
        {
            foreign_read_archive(foreign, (uint32_t)i, lane);
        }
        else
        {
            foreign_read_library(foreign, (uint32_t)(i - foreign->archive_count), lane);
        }
    }
    scratch_end(scratch);
}

// ---------------------------------------------------------------------------------------------------------------------
// Libraries' names
//
// The loader gets one file for each DT_NEEDED name, so libraries that give one name are one library (#4194), as GNU ld
// and lld take them: a library whose name an earlier needed one has is skipped by GNU ld, and lld keeps the first of a
// soname. Once the libraries are read, lane 0 indexes them by their names' hashes and links each to the next of its
// name (foreign_name_libraries); a library that becomes needed shadows the later ones of its name
// (foreign_shadow_named), which then bind nothing, are never needed and are skipped where the decisions look for
// exports, and a later one needed already (a reference between the two needed it first) isn't any more, as GNU ld keeps
// the earlier one. So at most one library of a name is needed, and the output lists each needed one (linker/convert.c)
// with no search for an earlier one of its name (#4211). A library shadowed once the decisions have begun may have
// been decided on: an entry's probe found it, a name's reference needed it (in the same round as the earlier one,
// say), or a library's reference had it for its provider. So the next round, even one that loads nothing, decides
// every entry again, each probe that found a shadowed library made again (foreign_redecide), and finds every provider
// again (foreign_retain_providers): the names go to the next library that exports them, or the archive member after
// it, as GNU ld skips the shadowed one. Shadowing only grows, so the rounds end. A library's needed one eclipses the
// earlier ones of its name for the providers, which aren't decided left to right, except for a referring library before
// the eclipsed one, whose reference GNU ld has when it comes (foreign_library_export_at); a newly eclipsed library sends
// the next round to find every provider again too. Nor does an eclipsed library that nothing before a name's reference
// needed, as GNU ld had dropped it when it came, keep an archive member after it from loading for the reference: as a
// later round may bring an earlier reference that needs it, which GNU ld had when it came, the member waits until the
// rounds and the providers have settled (foreign_member_eclipsed, foreign_settle). Within a round, the libraries it
// makes needed claim their names in link order before any library's providers are followed (foreign_retain_providers),
// so a library shadowed in the round retains no provider, and the version checks read the needed library of a name
// (foreign_library_loaded). A shadowed library's references that joined the resolution before it was shadowed stay in
// it: the same file's are the earlier library's too; and a library or archive member loaded for a library shadowed only
// in a later round stays.

// The name a DT_NEEDED entry gives `library` by, the output's (foreign_link_libraries) and another library's: its
// soname, or without one the basename of a -l search's path and the full path of a positional input, as GNU ld and lld
// name it. A searched library must remain relocatable through the loader's search directories.
static String8 foreign_library_name(const Foreign* foreign, const ForeignLibrary* library)
{
    const ForeignInput* input = &foreign->inputs[library->input];
    String8 name = library->library.soname.length != 0 ? library->library.soname : input->path;
    if (library->library.soname.length == 0 && (input->flags & BUSTER_FOREIGN_INPUT_LIBRARY) != 0)
    {
        for (uint64_t i = name.length; i != 0; i -= 1)
        {
            if (name.pointer[i - 1] == '/')
            {
                name.pointer += i;
                name.length -= i;
                break;
            }
        }
    }
    return name;
}

// The first library on the line by the name `name` (foreign_library_name), or UINT32_MAX: the index's bucket for the
// name's hash, whose places are in link order, about one library each.
static uint32_t foreign_library_named(const Foreign* foreign, String8 name)
{
    const ImportNameIndex* index = &foreign->library_names;
    const uint64_t hash = link_hash((const uint8_t*)name.pointer, name.length);
    uint32_t begin = 0;
    uint32_t end = 0;
    import_index_bucket(index, hash, &begin, &end);
    uint32_t result = UINT32_MAX;
    for (uint32_t place = begin; result == UINT32_MAX && place < end; place += 1)
    {
        const uint32_t m = index->order[place];
        const bool hashed = index->hash[place] == hash;
        const String8 other = hashed ? foreign_library_name(foreign, &foreign->libraries[m]) : name;
        result = hashed && other.length == name.length && memcmp(other.pointer, name.pointer, name.length) == 0 ? m : UINT32_MAX;
    }
    return result;
}

// The library by the name `name` that the loader gets for it, or UINT32_MAX: the needed one, the only one of its name
// (foreign_shadow_named), which a DT_NEEDED entry or a version need of that name finds at run time; and otherwise the
// first (foreign_library_named). The walk ends past the last of the name, whose next_named is 0.
static uint32_t foreign_library_loaded(const Foreign* foreign, String8 name)
{
    const uint32_t first = foreign_library_named(foreign, name);
    uint32_t result = first;
    for (uint32_t m = first; m != UINT32_MAX && !foreign->libraries[result].needed; m = foreign->libraries[m].next_named - 1)
    {
        result = foreign->libraries[m].needed ? m : result;
    }
    return result;
}

// Lane 0, once the libraries are read: the libraries indexed by their names, and each linked to the next by its name
// (ForeignLibrary.next_named). False, with the failure, without the memory.
static bool foreign_name_libraries(Foreign* foreign, ForeignLane* lane)
{
    const uint32_t count = foreign->library_count;
    Arena* arena = &foreign->arena;
    uint64_t* hashes = BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, (uint64_t)count + 1);
    // The last library so far by each first library's name, plus 1.
    uint32_t* last = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, (uint64_t)count + 1);
    bool result = hashes != 0 && last != 0;
    for (uint32_t l = 0; result && l < count; l += 1)
    {
        const String8 name = foreign_library_name(foreign, &foreign->libraries[l]);
        hashes[l] = link_hash((const uint8_t*)name.pointer, name.length);
    }
    result = result && (count == 0 || import_index_build(&foreign->library_names, hashes, count, arena));
    for (uint32_t l = 0; result && l < count; l += 1)
    {
        const uint32_t first = foreign_library_named(foreign, foreign_library_name(foreign, &foreign->libraries[l]));
        if (first != l)
        {
            foreign->libraries[last[first] - 1].next_named = l + 1;
        }
        foreign->listing = foreign->listing || first != l;
        foreign->libraries[l].first_named = first;
        last[first] = l + 1;
    }
    // The names that DT_NEEDED entries give (read with ForeignCommand.library_versions alone), marked on the first
    // library of each: GNU ld's needed list may name such a library whether another one has its name or not (#4652).
    for (uint32_t l = 0; result && l < count; l += 1)
    {
        const RuntimeLibraryVersions* versions = &foreign->libraries[l].versions;
        for (uint32_t d = 0; d < versions->dependency_count; d += 1)
        {
            const uint32_t m = foreign_library_named(foreign, versions->dependencies[d]);
            bool as_needed = false;
            for (uint32_t n = m; n != UINT32_MAX && !as_needed; n = foreign->libraries[n].next_named - 1)
            {
                as_needed = foreign->libraries[n].as_needed;
            }
            if (as_needed)
            {
                foreign->libraries[m].depended = true;
                foreign->listing = true;
            }
        }
    }
    if (!result)
    {
        foreign_fail(lane, foreign_failure(FOREIGN_ERROR_MEMORY, 0, 0, 0));
    }
    return result;
}

// Whether GNU ld's needed list can pass over library `l` (ForeignLibrary.listed): another library on the line has its
// name (#4194), or a library's DT_NEEDED entries name it (ForeignLibrary.depended, #4652). GNU ld's on_needed_list asks
// for neither, only for the name on the list; a library that no entry names and no other library shares a name with is
// never on it, and keeps the rules that cost nothing.
static bool foreign_library_listable(const Foreign* foreign, uint32_t l)
{
    const ForeignLibrary* library = &foreign->libraries[l];
    return library->first_named != l || library->next_named != 0 || foreign->libraries[library->first_named].depended;
}

// Whether `library`'s DT_NEEDED entries name `name`.
static bool foreign_library_lists(const ForeignLibrary* library, String8 name)
{
    bool listed = false;
    for (uint32_t d = 0; !listed && d < library->versions.dependency_count; d += 1)
    {
        const String8 dependency = library->versions.dependencies[d];
        listed = dependency.length == name.length && memcmp(dependency.pointer, name.pointer, name.length) == 0;
    }
    return listed;
}

// Lane 0, with ForeignCommand.library_versions: each library's `listed`, whether GNU ld's needed list names it when it
// comes (elflink.c's on_needed_list): a library before it on the line lists its name among its DT_NEEDED entries, one
// that GNU ld has needed when it comes: without --as-needed (shadowed or not, as GNU ld lists a skipped library's
// entries too), a root, placed (ForeignLibrary.placed), or listed itself; not one needed only for a later library's
// reference. GNU ld then needs a library under --as-needed for no library's reference, and the name goes to a later
// library of it, or to the listing library's loader. It is read only where it can pass over a library
// (Foreign.listing): one pass in link order, each name marked on the first library of it. And in the same pass, as GNU
// ld has the list when a library comes, the providers (`providers`) of a root or placed library's strong references,
// versioned or not, after it are placed, where they are needed (or made needed in the round, `needed`, or 0) and not
// listed: GNU ld needs a library for such a reference when it comes, whatever else the link needs it for. One that
// became a root or placed after its references were followed (foreign_retain_providers) places them too; not for a
// reference that a definition before the provider satisfies (foreign_defined_before), which GNU ld binds there. A
// library placed so is no longer once every such reference that places it has a definition before it, which a later
// round may load (an archive member's), or once none does while every placing library before it is followed, as a
// reference that placed it may have gone to a library a later round needs: the libraries the list kept out meanwhile
// are decided again (Foreign.redecide). A library the list can name (foreign_library_listable) that comes to be listed
// takes the list's next epoch (ForeignLibrary.listed_at): the choices of it made before may be stale
// (foreign_refollow_lapsed).
static void foreign_list_names(Foreign* foreign, const uint8_t* needed, ForeignLane* lane)
{
    const uint32_t count = foreign->listing ? foreign->library_count : 0;
    Scratch scratch = scratch_begin(&lane->arena);
    // Per library: 1, its name is marked; 2, a placing library's reference has it for its provider; 4, one that a
    // definition before it satisfies does.
    uint8_t* marked = count != 0 ? BUSTER_ARENA_PUSH_ARRAY(scratch.arena, uint8_t, (uint64_t)count + 1) : 0;
    if (count != 0 && marked == 0)
    {
        foreign_fail(lane, foreign_failure(FOREIGN_ERROR_MEMORY, 0, 0, 0));
    }
    else if (marked != 0)
    {
        memset(marked, 0, (uint64_t)count + 1);
    }
    const uint32_t epoch = foreign->list_epoch + 1;
    bool relisted = false;
    // Whether a placing library so far has references that aren't followed (ForeignLibrary.followed), which may place
    // a later one.
    bool unfollowed = false;
    for (uint32_t l = 0; marked != 0 && l < count; l += 1)
    {
        ForeignLibrary* library = &foreign->libraries[l];
        const bool listed = (marked[library->first_named] & 1) != 0;
        const bool newly = listed && !library->listed && foreign_library_listable(foreign, l);
        library->listed_at = newly ? epoch : library->listed_at;
        relisted = relisted || newly;
        library->listed = listed;
        const bool placed = (marked[l] & 2) != 0 && !library->root && !library->shadowed && !(library->listed && foreign_library_listable(foreign, l));
        const bool unmarked = (marked[l] & 6) == 4 || (!unfollowed && (marked[l] & 6) == 0);
        const bool unplaced = library->placed && !library->pinned && unmarked;
        foreign->shadowing = foreign->shadowing || unplaced;
        library->placed = (library->placed && !unplaced) || placed;
        const bool placing = (library->root || library->placed) && !library->shadowed;
        const bool has = !library->as_needed || placing || library->listed;
        const RuntimeLibraryVersions* versions = &library->versions;
        for (uint32_t d = 0; has && d < versions->dependency_count; d += 1)
        {
            const uint32_t m = foreign_library_named(foreign, versions->dependencies[d]);
            if (m != UINT32_MAX)
            {
                marked[m] |= 1;
            }
        }
        const uint32_t reference_count = placing && library->followed && library->providers != 0 ? library->library.references.count : 0;
        unfollowed = unfollowed || (placing && reference_count == 0 && library->library.references.count != 0);
        for (uint32_t r = 0; r < reference_count; r += 1)
        {
            const uint32_t m = library->providers[r];
            const ForeignLibrary* provider = m != UINT32_MAX && m != l ? &foreign->libraries[m] : 0;
            // An unversioned reference's provider is needed only by the unversioned providers' pass, after the rounds;
            // GNU ld needs it when it comes, and has its names on the list for the versioned references decided
            // meanwhile (#4325).
            const bool unversioned = provider != 0 && library->versions.reference_versions[r].length == 0 && !provider->shadowed;
            const bool kept = provider != 0 && library->input < provider->input && (provider->needed || (needed != 0 && needed[m] != 0) || unversioned);
            if (kept && !foreign_library_lists(library, foreign_library_name(foreign, provider)))
            {
                marked[m] |= foreign_defined_before(foreign, library, r, m) ? 4 : 2;
            }
        }
    }
    foreign->list_epoch = relisted ? epoch : foreign->list_epoch;
    foreign->relisted = foreign->relisted || relisted;
    scratch_end(scratch);
}

// Whether library `referrer`'s reference needs library `provider`, under --as-needed and not needed yet: not when the
// referrer's own DT_NEEDED names it, which the loader then loads for it, as bind_library_edges takes it; nor, for a
// library the list can name (foreign_library_listable), when GNU ld's needed list names it (ForeignLibrary.listed):
// GNU ld leaves it then, and needing it would shadow a later one of its name that the link may need (#4194), or, with a
// name of its own, list a library GNU ld leaves to the listing library's loader (#4652).
static bool foreign_library_retains(const Foreign* foreign, const ForeignLibrary* referrer, uint32_t provider)
{
    const ForeignLibrary* library = &foreign->libraries[provider];
    const bool listed = library->listed && foreign_library_listable(foreign, provider);
    return !listed && !foreign_library_lists(referrer, foreign_library_name(foreign, library));
}

// Whether library `referrer`'s reference would make `provider` placed (ForeignLibrary.placed), as foreign_library_retains
// decides: the referrer comes before it and is a root or placed, and it isn't yet. Only where GNU ld's needed list can
// pass over a library (Foreign.listing), which alone reads it (foreign_list_names).
static bool foreign_library_unplaced(const Foreign* foreign, const ForeignLibrary* referrer, const ForeignLibrary* provider)
{
    const bool placing = referrer->root || referrer->placed;
    return foreign->listing && placing && referrer->input < provider->input && !provider->root && !provider->placed && !provider->shadowed;
}

// Whether a library before library `l` on the line, needed or not, lists its name among its DT_NEEDED entries: GNU ld's
// needed list may hold the name when `l` comes, as a library needed in the same round may list it, which the round
// can't know yet (foreign_list_names). The rare case of foreign_needed_library.
__attribute__((cold, noinline)) static bool foreign_library_mentioned(const Foreign* foreign, uint32_t l)
{
    const String8 name = foreign_library_name(foreign, &foreign->libraries[l]);
    bool mentioned = false;
    for (uint32_t m = 0; !mentioned && m < l; m += 1)
    {
        mentioned = foreign_library_lists(&foreign->libraries[m], name);
    }
    return mentioned;
}

// Lane 0: library `l` is needed: the earlier libraries by its name are eclipsed, and the later ones shadowed. Either
// change may make a provider already found stale (Foreign.shadowing).
static void foreign_shadow_named(Foreign* foreign, uint32_t l)
{
    for (uint32_t m = foreign->libraries[l].first_named; m != l; m = foreign->libraries[m].next_named - 1)
    {
        foreign->shadowing = foreign->shadowing || !foreign->libraries[m].eclipsed;
        foreign->libraries[m].eclipsed = true;
    }
    for (uint32_t next = foreign->libraries[l].next_named; next != 0; next = foreign->libraries[next - 1].next_named)
    {
        ForeignLibrary* later = &foreign->libraries[next - 1];
        foreign->as_needed_waiting -= later->as_needed && !later->needed && !later->shadowed ? 1 : 0;
        foreign->shadowing = foreign->shadowing || !later->shadowed;
        later->shadowed = true;
        later->needed = false;
        later->root = false;
        later->placed = false;
        later->pinned = false;
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// The first round
//
// Round 0 loads object 0 (the command line's references, -u), every command-line object and every member of an archive
// under --whole-archive, in position order. The objects get room for every object the link could load; each round's
// symbols, groups and records get columns of their own once its headers have counted them (ForeignRound), and round 0's
// count decides the partitions (foreign_partitions).

// The name, by its id, of the command line's reference `index` (ForeignCommand.undefined's order), as the resolution matched
// it: whoever asks for it again needn't know how a name is written or hashed there.
static BUSTER_MAYBE_UNUSED uint32_t foreign_command_name(const Foreign* foreign, uint32_t index)
{
    const uint32_t symbol = foreign->objects[0].global_begin + index;
    const ForeignRound* round = foreign_symbol_round(foreign, symbol);
    return round->symbols.name_id[symbol - round->first_symbol];
}

// Whether --exclude-libs names the archive `path`: by ALL or by its file name, with its .a or without it, as GNU ld compares
// them. lld takes only the whole name; neither takes a path or a -l name.
static bool foreign_archive_excluded(const ForeignCommand* command, String8 path)
{
    const char* const slash = strrchr(path.pointer, '/');
    const uint64_t directory = slash != 0 ? (uint64_t)(slash + 1 - path.pointer) : 0;
    const char* const file = path.pointer + directory;
    const uint64_t length = path.length - directory;
    const uint64_t stem = length >= 2 && memcmp(file + length - 2, ".a", 2) == 0 ? length - 2 : length;
    bool result = false;
    for (uint32_t i = 0; !result && i < command->exclude_lib_count; i += 1)
    {
        const String8 name = command->exclude_libs[i];
        result = ((name.length == length || name.length == stem) && memcmp(name.pointer, file, name.length) == 0) ||
                 (name.length == 3 && memcmp(name.pointer, "ALL", 3) == 0);
    }
    return result;
}

// Lane 0: round 0's objects listed, and the objects and rounds pushed. Room for every object the link could load: the
// command line's, the archives' members, and an object of references per shared library.
static bool foreign_first_round(Foreign* foreign, ForeignLane* lane)
{
    const ForeignCommand* command = foreign->command;
    uint64_t objects = 1 + (uint64_t)foreign->library_count;
    for (uint32_t i = 0; i < foreign->input_count; i += 1)
    {
        objects += foreign->inputs[i].kind == FOREIGN_KIND_OBJECT ? 1 : 0;
    }
    for (uint32_t a = 0; a < foreign->archive_count; a += 1)
    {
        objects += foreign->archives[a].member_count;
    }
    bool result = objects < BUSTER_FOREIGN_MAX_OBJECTS;
    if (!result)
    {
        foreign_fail(lane, foreign_failure(FOREIGN_ERROR_UNSUPPORTED, 0, 0, 0));
    }
    result = result && foreign_name_libraries(foreign, lane);
    Arena* arena = &foreign->arena;
    if (result)
    {
        foreign->objects = BUSTER_ARENA_PUSH_ARRAY(arena, ForeignObject, objects);
        foreign->positions = BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, objects);
        foreign->discarding = BUSTER_ARENA_PUSH_ARRAY(arena, uint8_t, objects);
        // A round loads one member or more, but the last, which loads none, and one that decides again
        // (Foreign.redecide), which a library shadowed or no longer placed starts: room for two of those a library.
        const uint64_t rounds = objects + 1 + 2 * (uint64_t)foreign->library_count;
        foreign->rounds = BUSTER_ARENA_PUSH_ARRAY(arena, ForeignRound, rounds);
        foreign->round_capacity = (uint32_t)rounds;
        const bool excluding = command->exclude_lib_count != 0;
        foreign->excluded = excluding ? BUSTER_ARENA_PUSH_ARRAY(arena, uint8_t, foreign->input_count + 1) : 0;
        result = foreign->objects != 0 && foreign->positions != 0 && foreign->discarding != 0 && foreign->rounds != 0 && (!excluding || foreign->excluded != 0);
        if (!result)
        {
            foreign_fail(lane, foreign_failure(FOREIGN_ERROR_MEMORY, 0, 0, 0));
        }
        for (uint32_t i = 0; result && excluding && i < foreign->input_count; i += 1)
        {
            const ForeignInput* input = &foreign->inputs[i];
            foreign->excluded[i] = input->kind == FOREIGN_KIND_ARCHIVE && !input->lone && foreign_archive_excluded(command, input->path);
        }
    }
    if (result)
    {
        // Object 0: the command line's references, one undefined symbol each, which round 0's placement fills.
        foreign->objects[0] = (ForeignObject){
            .position = BUSTER_FOREIGN_COMMAND_POSITION,
            .input = UINT32_MAX,
            .global_count = command->undefined_count + foreign->script_undefined_count,
        };
        foreign->object_count = 1;
        foreign->undefined_entry = command->undefined_entry;
        for (uint32_t i = 0; i < foreign->input_count; i += 1)
        {
            const ForeignInput* input = &foreign->inputs[i];
            if (input->kind == FOREIGN_KIND_OBJECT)
            {
                foreign->objects[foreign->object_count] = (ForeignObject){
                    .position = foreign_position(i, 0),
                    .input = i,
                    .bytes = input->bytes,
                };
                foreign->object_count += 1;
            }
            const ForeignArchive* archive = input->kind == FOREIGN_KIND_ARCHIVE ? &foreign->archives[input->item] : 0;
            const uint32_t members = archive != 0 && archive->whole ? archive->member_count : 0;
            for (uint32_t m = 0; m < members; m += 1)
            {
                archive->loaded[m / 64] |= 1ull << (m % 64);
                archive->member_objects[m] = foreign->object_count + 1;
                foreign->objects[foreign->object_count] = (ForeignObject){
                    .position = foreign_position(i, m + 1),
                    .input = i,
                    .member = m + 1,
                    .bytes = archive->members[m].bytes,
                };
                foreign->object_count += 1;
            }
            // A library without --as-needed is needed from the start, unless an earlier one by its name is: its
            // references are round 0's, where it is.
            ForeignLibrary* library = input->kind == FOREIGN_KIND_LIBRARY ? &foreign->libraries[input->item] : 0;
            if (library != 0 && !library->as_needed && !library->shadowed)
            {
                library->needed = true;
                library->root = true;
                foreign_shadow_named(foreign, input->item);
            }
            if (library != 0 && library->needed && library->library.references.count != 0)
            {
                library->object = foreign->object_count + 1;
                foreign->objects[foreign->object_count] = (ForeignObject){
                    .position = foreign_position(i, 0),
                    .input = i,
                    .library = input->item + 1,
                };
                foreign->object_count += 1;
            }
        }
        for (uint32_t id = 0; id < foreign->object_count; id += 1)
        {
            foreign->positions[id] = foreign->objects[id].position;
        }
        foreign->rounds[0] = (ForeignRound){
            .first_object = 0,
            .end_object = foreign->object_count,
        };
        foreign->round_count = 0;
        // Nothing has been decided yet.
        foreign->shadowing = false;
    }
    return result;
}

// ---------------------------------------------------------------------------------------------------------------------
// The parse (step 2)
//
// A round's objects are parsed in two phases, which count, place and fill (rule 3):
//   - Headers, split across the lanes by object: an archive member's header first (import_archive_member; a thin
//     archive's member is then mapped from its file), then the ELF header and section table (import_elf: every
//     section within the file, the names' table), the symbol table (import_symbols) and its first global symbol
//     (sh_info), each relocation section's header (linked to the symbol table, for a section of the object, at most one
//     per section) and how many COMDAT groups there are. The vector path checks eight section headers at a time,
//     transposed (link_transpose_words), and lists the symbol tables, extended indices and relocation sections by
//     compression; anything out of the ordinary sends the object to the exact path, which says what is wrong and
//     where.
//   - Then every lane places the round's objects' global symbols and groups by prefix sums of their counts, lane 0
//     pushes the round's columns, and the symbols are filled split across the lanes by symbol, across objects'
//     boundaries: each one's name, its length and link_hash, value, size, section index, st_info and st_other. The
//     vector path reads eight symbols at a time (import_load_records3), checks them in masks, finds each name's NUL with
//     a masked 64-byte load and hashes eight names at a time (link_hash_rows); a batch with anything out of the
//     ordinary is the exact path's, a symbol at a time. Each object's groups are read by import_object_groups, by the
//     lane that read its headers: an object has few, so both paths read them a group at a time.

// GNU's binding for a symbol unique in the process (STB_GNU_UNIQUE), which g++ gives inline functions' static
// variables, in COMDAT groups.
#define BUSTER_FOREIGN_UNIQUE STB_GNU_UNIQUE

// A thin archive's member's bytes: the file its name gives, from the archive's directory (or the name alone if
// absolute), or for a member of another archive (ImportMember.nested), that member's bytes in the archive the name
// gives, a regular one: its header at the offset, whole, and its bytes after it. *mapping gets the file's mapping, to
// unmap, and both stay empty, with *error set, on failure.
static String8 foreign_thin_member(const ForeignInput* input, const ImportMember* member, ForeignLane* lane, String8* mapping, int* error)
{
    const String8 none = { 0 };
    char path[BUSTER_FOREIGN_PATH_BYTES];
    const bool absolute = member->name.length != 0 && member->name.pointer[0] == '/';
    const uint64_t magic = sizeof(BUSTER_IMPORT_ARCHIVE_MAGIC) - 1;
    String8 result = { 0 };
    *mapping = none;
    *error = ENAMETOOLONG;
    // A relative member name is as the archive's maker wrote it: from the working directory (Chromium's
    // GN ar, run from its output directory, names members so), else beside the archive as GNU ar's users
    // write them (the name beside the archive it was made in).
    bool formed = absolute ? foreign_join(path, none, "", member->name, "") : foreign_join(path, none, "", member->name, "") && foreign_exists(lane, path);
    if (!formed)
    {
        formed = foreign_beside(path, input->path, member->name);
    }
    if (formed)
    {
        ForeignFileIdentity identity;
        *mapping = foreign_map_beside(lane, path, error, &identity);
        *error = *error == 0 && mapping->length == 0 ? EINVAL : *error;
        result = *mapping;
    }
    if (*error == 0 && member->nested != 0)
    {
        const uint64_t at = member->nested - 1;
        const char* header = mapping->pointer + at;
        uint64_t size = 0;
        const bool valid = mapping->length >= magic && memcmp(mapping->pointer, BUSTER_IMPORT_ARCHIVE_MAGIC, magic) == 0 && at >= magic &&
                           import_within(mapping->length, at, BUSTER_IMPORT_ARCHIVE_HEADER_BYTES) && header[58] == '`' && header[59] == '\n' &&
                           import_archive_size(header + 48, &size) && import_within(mapping->length, at + BUSTER_IMPORT_ARCHIVE_HEADER_BYTES, size);
        result.pointer = valid ? (char*)header + BUSTER_IMPORT_ARCHIVE_HEADER_BYTES : 0;
        result.length = valid ? size : 0;
        *error = valid ? 0 : EINVAL;
        if (!valid)
        {
            munmap(mapping->pointer, mapping->length);
            *mapping = none;
        }
    }
    return result;
}

// Archive `archive`'s member `member`: its header read (import_archive_member) into the archive's members, for a
// lazy archive, and its bytes, a thin archive's mapped (*mapping then holds the mapping). False, with *failure, if
// either fails.
static bool foreign_member_bytes(const ForeignArchive* archive, const ForeignInput* input, uint32_t member, ForeignLane* lane, String8* bytes, String8* mapping, ForeignFailure* failure)
{
    const uint64_t position = foreign_position(archive->input, member + 1);
    ImportResult read = { 0 };
    bool result = true;
    *mapping = (String8){ 0 };
    if (!archive->direct)
    {
        read = import_archive_member(&archive->members[member], input->bytes, &archive->index, member);
        result = read.error == IMPORT_ERROR_NONE;
        *failure = foreign_import_failure(read, position, archive->input, member + 1);
    }
    *bytes = archive->members[member].bytes;
    if (result && archive->thin)
    {
        int error = 0;
        *bytes = foreign_thin_member(input, &archive->members[member], lane, mapping, &error);
        result = error == 0;
        *failure = foreign_failure(FOREIGN_ERROR_FILE, position, archive->input, member + 1);
        failure->system_error = error;
    }
    return result;
}

static ImportResult foreign_section_failure(ImportError error, const ImportElf* elf, uint32_t section)
{
    ImportResult result = import_fail(error, elf->section_offset + (uint64_t)section * sizeof(Elf64_Shdr));
    result.section = section;
    return result;
}

// The first section from `from` on whose relocations the link would lose, SHT_REL's or SHT_CREL's
// (import_relocations_unread), or 0. The header pass finds the first of those types, which clang's call-graph profile
// may be (#6305), with one that matters after it.
static __attribute__((noinline)) uint32_t foreign_unread_relocations(const ImportElf* elf, uint32_t from)
{
    uint32_t result = 0;
    for (uint32_t index = from; result == 0 && index < elf->section_count; index += 1)
    {
        const Elf64_Shdr header = import_section_header(elf, index);
        result = import_relocations_unread(elf, &header) ? index : 0;
    }
    return result;
}

// What both paths check after the section table: the symbol table's sh_info (its first global symbol: from 1, the null
// symbol being local, to its count) and each relocation section's header, from the list of them in section order: an
// Elf64_Rela table linked to the symbol table, for a section of the object, at most one per section. `unread_section` is
// the object's first section of relocations that aren't read here (foreign_unread_relocations), or 0: the first of it and
// a bad relocation section in section order is reported.
static ImportResult foreign_check_tables(ForeignObject* object, uint32_t unread_section, Arena* arena, Arena* scratch)
{
    const ImportElf* elf = &object->elf;
    const ImportSymbols* symbols = &object->symbols;
    ImportResult result = { 0 };
    object->first_global = 0;
    object->reloc_targets = 0;
    object->reloc_sizes = 0;
    if (symbols->section != 0)
    {
        const Elf64_Shdr header = import_section_header(elf, symbols->section);
        object->first_global = header.sh_info;
        if (header.sh_info == 0 || header.sh_info > symbols->count)
        {
            result = foreign_section_failure(IMPORT_ERROR_BOUNDS, elf, symbols->section);
        }
    }
    uint64_t* targets = BUSTER_ARENA_PUSH_ARRAY(scratch, uint64_t, elf->section_count / 64 + 1);
    uint32_t* reloc_targets = object->relocation_count != 0 ? BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, object->relocation_count) : 0;
    uint64_t* reloc_sizes = object->relocation_count != 0 ? BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, object->relocation_count) : 0;
    if (targets == 0 || (object->relocation_count != 0 && (reloc_targets == 0 || reloc_sizes == 0)))
    {
        result = result.error == IMPORT_ERROR_NONE ? import_fail(IMPORT_ERROR_MEMORY, 0) : result;
    }
    else
    {
        memset(targets, 0, (elf->section_count / 64 + 1) * sizeof(uint64_t));
    }
    for (uint32_t r = 0; result.error == IMPORT_ERROR_NONE && r < object->relocation_count; r += 1)
    {
        const uint32_t index = object->relocations[r];
        const Elf64_Shdr header = import_section_header(elf, index);
        uint64_t count = 0;
        const bool table = import_table(&header, sizeof(Elf64_Rela), &count) && count <= UINT32_MAX;
        const uint32_t target = header.sh_info;
        if (unread_section != 0 && unread_section < index)
        {
            result = foreign_section_failure(IMPORT_ERROR_UNSUPPORTED, elf, unread_section);
            result.type = import_section_header(elf, unread_section).sh_type;
        }
        else if (!table || symbols->section == 0 || header.sh_link != symbols->section || target == SHN_UNDEF || target >= elf->section_count)
        {
            result = foreign_section_failure(IMPORT_ERROR_BOUNDS, elf, index);
        }
        else if ((targets[target / 64] >> (target % 64) & 1) != 0)
        {
            result = foreign_section_failure(IMPORT_ERROR_UNSUPPORTED, elf, index);
            result.type = SHT_RELA;
        }
        else
        {
            targets[target / 64] |= 1ull << (target % 64);
            reloc_targets[r] = target;
            reloc_sizes[r] = header.sh_size;
            if (object->eh_frame_section != 0 && object->eh_frame_section != UINT32_MAX && target == object->eh_frame_section)
            {
                object->eh_frame_rela_section = index;
            }
        }
    }
    if (result.error == IMPORT_ERROR_NONE)
    {
        object->reloc_targets = reloc_targets;
        object->reloc_sizes = reloc_sizes;
    }
    if (result.error == IMPORT_ERROR_NONE && unread_section != 0)
    {
        result = foreign_section_failure(IMPORT_ERROR_UNSUPPORTED, elf, unread_section);
        result.type = import_section_header(elf, unread_section).sh_type;
    }
    object->global_count = result.error == IMPORT_ERROR_NONE && symbols->section != 0 ? symbols->count - object->first_global : 0;
    return result;
}

// The vector path's checks of foreign_check_tables, on the lists of the header pass: true when they pass, and then each
// relocation section's target and size are the lists' rela_infos and rela_sizes, which the caller keeps; false for the
// exact checks to tell what failed. It takes no memory of the lane's (buster#4359): a bit per section on the stack for
// an object of up to 256 sections, cleared by a whole store (memset clears a few bytes with a masked store, and a load
// after one waits for it to retire), and from `scratch` for a larger one.
static bool foreign_check_tables_vector(ForeignObject* object, const uint32_t* rela_links, const uint32_t* rela_infos, const uint64_t* rela_sizes, Arena* scratch,
                                        bool* memory_failed)
{
    const ImportElf* elf = &object->elf;
    const ImportSymbols* symbols = &object->symbols;
    *memory_failed = false;
    bool result = true;
    object->first_global = 0;
    object->reloc_targets = 0;
    object->reloc_sizes = 0;
    if (symbols->section != 0)
    {
        const Elf64_Shdr header = import_section_header(elf, symbols->section);
        object->first_global = header.sh_info;
        result = header.sh_info != 0 && header.sh_info <= symbols->count;
    }
    const uint64_t target_words = elf->section_count / 64 + 1;
    uint64_t few[4];
    _mm256_storeu_si256((__m256i*)(void*)few, _mm256_setzero_si256());
    uint64_t* targets = result && target_words > 4 ? BUSTER_ARENA_PUSH_ARRAY(scratch, uint64_t, target_words) : few;
    if (result && targets == 0)
    {
        *memory_failed = true;
        result = false;
    }
    else if (result && target_words > 4)
    {
        memset(targets, 0, target_words * sizeof(uint64_t));
    }
    for (uint32_t r = 0; result && r < object->relocation_count; r += 1)
    {
        const uint64_t sz = rela_sizes[r];
        const uint32_t target = rela_infos[r];
        const bool valid_size = sz % sizeof(Elf64_Rela) == 0 && sz / sizeof(Elf64_Rela) <= UINT32_MAX;
        if (!valid_size || symbols->section == 0 || rela_links[r] != symbols->section || target == SHN_UNDEF || target >= elf->section_count ||
            (targets[target / 64] >> (target % 64) & 1) != 0)
        {
            result = false;
        }
        else
        {
            targets[target / 64] |= 1ull << (target % 64);
            if (object->eh_frame_section != 0 && object->eh_frame_section != UINT32_MAX && target == object->eh_frame_section)
            {
                object->eh_frame_rela_section = object->relocations[r];
            }
        }
    }
    if (result)
    {
        object->global_count = symbols->section != 0 ? symbols->count - object->first_global : 0;
    }
    return result;
}

// The section names only an LTO plugin can link: GCC's .gnu.lto_* prefix and clang's exact .llvm.lto. The exact path
// compares their bytes; the vector path compares the first 16 bytes of each section's name with these, the same way its
// section pass compares the names it classifies.
#define BUSTER_FOREIGN_LTO_PATTERNS 2
static const char foreign_lto_patterns[BUSTER_FOREIGN_LTO_PATTERNS][BUSTER_IMPORT_PATTERN_BYTES] = {
    ".gnu.lto_",
    ".llvm.lto",
};
static const uint8_t foreign_lto_pattern_bytes[BUSTER_FOREIGN_LTO_PATTERNS] = {
    sizeof(".gnu.lto_") - 1,
    sizeof(".llvm.lto"),
};
static const uint8_t foreign_lto_pattern_masks[BUSTER_FOREIGN_LTO_PATTERNS][BUSTER_IMPORT_PATTERN_BYTES] __attribute__((aligned(32))) = {
    BUSTER_IMPORT_PATTERN_MASK(sizeof(".gnu.lto_") - 1),
    BUSTER_IMPORT_PATTERN_MASK(sizeof(".llvm.lto")),
};

// .note.ABI-tag with its NUL as the vector header pass compares it: its bytes 0 to 7, and its bytes 8 to 13 under a
// mask of them.
#define BUSTER_FOREIGN_ABI_NOTE_UNKNOWN UINT32_MAX
#define BUSTER_FOREIGN_ABI_NOTE_WORD0 0x42412e65746f6e2ell
#define BUSTER_FOREIGN_ABI_NOTE_WORD1 0x00006761742d49ll
#define BUSTER_FOREIGN_ABI_NOTE_MASK1 0xffffffffffffll
_Static_assert(sizeof(".note.ABI-tag") == 14, "the ABI note's name and NUL are 14 bytes");
// ForeignObject.rare's names: ".gnu.war" whole, ".debug" and ".zdebug" under masks of their bytes.
#define BUSTER_FOREIGN_WARNING_WORD 0x7261772e756e672ell
#define BUSTER_FOREIGN_DEBUG_WORD 0x000067756265642ell
#define BUSTER_FOREIGN_DEBUG_MASK 0x0000ffffffffffffll
#define BUSTER_FOREIGN_ZDEBUG_WORD 0x0067756265647a2ell
#define BUSTER_FOREIGN_ZDEBUG_MASK 0x00ffffffffffffffll

// How far ahead of the header pass the section names are asked for, in sections: with 16 to 64 the pass took 5.8 to
// 7.0 ms of #4273's 129 C++ objects' 357,000 sections on one lane of the 7940HS, and 9.7 to 10.5 ms without.
#define BUSTER_FOREIGN_NAME_PREFETCH (8 * BUSTER_IMPORT_BATCH)
// How many of the next object's section headers are asked for while an object's headers are read (#4393): all of an
// object of a few sections, and the first batch of a larger one. Within an object the headers aren't asked for ahead:
// a page of them on lies in a page of the lazily mapped file no load has touched, where a prefetch is dropped, and on
// the 9700X asking for the batch 64 sections on made the pass 5% slower on four objects of 10,013 sections
// (buster-performance's foreign-header-prefetch-4393-2026-12-08).
#define BUSTER_FOREIGN_OBJECT_PREFETCH BUSTER_IMPORT_BATCH

// Asks for the lines of section headers `from` to `to` (excluded) of the table at `table`: a line per header and the
// line of the last one's last byte. With the table 8-aligned and not 64-aligned, each header's tail is in the next one's
// first line, and the last one's in a line of its own, which the vector header pass loads with the others at once,
// before any prefetcher of the core's could ask for it (buster#4359): on 4,097 objects of nine sections, as GCC writes
// them, the pass waited for that line from DRAM at most objects, and took 416 µs without it and 249 with it on the
// 9700X, where the exact pass, which reads the headers in order, takes 256.
static void foreign_prefetch_sections(const char* table, uint32_t from, uint32_t to)
{
    for (uint32_t i = from; i < to; i += 1)
    {
        _mm_prefetch(table + (uint64_t)i * sizeof(Elf64_Shdr), _MM_HINT_T0);
    }
    if (from < to)
    {
        _mm_prefetch(table + (uint64_t)to * sizeof(Elf64_Shdr) - 1, _MM_HINT_T0);
    }
}

// How many objects ahead the header pass asks for each object's file header, its first section headers and its section
// names (buster#4359): each from what the step before brought, the header from its bytes, the section headers from the
// header and the names from their table's section header.
#define BUSTER_FOREIGN_PREFETCH_HEADER 4
#define BUSTER_FOREIGN_PREFETCH_SECTIONS 2
#define BUSTER_FOREIGN_PREFETCH_NAMES 1

// Asks for what the header pass reads first of the objects after object `id`, up to `end` (excluded) (#4393): the file
// header of the one BUSTER_FOREIGN_PREFETCH_HEADER on, the first section headers of the one
// BUSTER_FOREIGN_PREFETCH_SECTIONS on, from its e_shoff and e_shnum, and the section names of the one
// BUSTER_FOREIGN_PREFETCH_NAMES on, from its e_shstrndx's section header: each read within the object's bytes, from
// lines asked for objects ago. An object whose bytes aren't known yet (a lazy archive's member, a thin archive's) is
// skipped; one whose header lies outside them too, its own pass failing it.
static void foreign_prefetch_objects(const Foreign* foreign, uint32_t id, uint32_t end)
{
    const uint32_t far = id + BUSTER_FOREIGN_PREFETCH_HEADER;
    if (far < end && foreign->objects[far].bytes.length >= sizeof(Elf64_Ehdr))
    {
        _mm_prefetch(foreign->objects[far].bytes.pointer, _MM_HINT_T0);
    }
    const uint32_t middle = id + BUSTER_FOREIGN_PREFETCH_SECTIONS;
    const String8 bytes = middle < end ? foreign->objects[middle].bytes : (String8){ 0 };
    if (bytes.length >= sizeof(Elf64_Ehdr))
    {
        uint64_t offset;
        uint16_t sections;
        uint16_t index;
        memcpy(&offset, bytes.pointer + offsetof(Elf64_Ehdr, e_shoff), sizeof(offset));
        memcpy(&sections, bytes.pointer + offsetof(Elf64_Ehdr, e_shnum), sizeof(sections));
        memcpy(&index, bytes.pointer + offsetof(Elf64_Ehdr, e_shstrndx), sizeof(index));
        // An e_shnum of 0 (an object of 65,280 sections or more) gives no lines. The first batch is sections 1 to 8, and
        // import_elf_header reads section 0.
        const uint32_t asked = sections < BUSTER_FOREIGN_OBJECT_PREFETCH + 1 ? sections : BUSTER_FOREIGN_OBJECT_PREFETCH + 1;
        const bool within = offset <= bytes.length && (uint64_t)asked * sizeof(Elf64_Shdr) <= bytes.length - offset;
        // The offset is added only when the table is within the bytes: a pointer past them is undefined even unread.
        foreign_prefetch_sections(bytes.pointer + (within ? offset : 0), 0, within ? asked : 0);
        // The names' table's section header, which the names' step reads an object later: in the first batch's lines
        // for an object of nine sections, and past them for a larger one.
        const bool named = index < SHN_LORESERVE && offset <= bytes.length && ((uint64_t)index + 1) * sizeof(Elf64_Shdr) <= bytes.length - offset;
        if (named && index >= asked)
        {
            _mm_prefetch(bytes.pointer + offset + (uint64_t)index * sizeof(Elf64_Shdr), _MM_HINT_T0);
        }
    }
    const uint32_t near = id + BUSTER_FOREIGN_PREFETCH_NAMES;
    const String8 named = near < end ? foreign->objects[near].bytes : (String8){ 0 };
    if (named.length >= sizeof(Elf64_Ehdr))
    {
        uint64_t offset;
        uint16_t index;
        memcpy(&offset, named.pointer + offsetof(Elf64_Ehdr, e_shoff), sizeof(offset));
        memcpy(&index, named.pointer + offsetof(Elf64_Ehdr, e_shstrndx), sizeof(index));
        // SHN_XINDEX's table is found through section 0, which isn't asked for here.
        const bool within = index < SHN_LORESERVE && offset <= named.length && ((uint64_t)index + 1) * sizeof(Elf64_Shdr) <= named.length - offset;
        uint64_t names = 0;
        if (within)
        {
            memcpy(&names, named.pointer + offset + (uint64_t)index * sizeof(Elf64_Shdr) + offsetof(Elf64_Shdr, sh_offset), sizeof(names));
        }
        if (within && names < named.length)
        {
            _mm_prefetch(named.pointer + names, _MM_HINT_T0);
        }
    }
}

// A batch's lanes (sections first to first + 7, first one past a multiple of 8) into a bitset of sections: byte first / 8
// takes the batch's first seven and the last of the batch before (`carry`), and the byte after it the batch's last,
// which the next batch's store writes again. A bitset has room for a byte past its last section's. Returns the carry.
static uint32_t foreign_store_bits(uint8_t* bits, uint32_t first, uint32_t lanes, uint32_t carry)
{
    const uint16_t value = (uint16_t)(lanes << 1 | carry);
    memcpy(bits + (first >> 3), &value, sizeof(value));
    return lanes >> 7 & 1;
}

// The vector path: the header (import_elf_header) and names' table, then the sections eight at a time: each one's
// contents within the file (but a NOBITS section's), and the symbol tables, extended index tables and relocation
// sections listed by compressing their indices, the groups counted, and what each name matches of the importer's
// patterns kept (name_matches). It reads what the exact path reads; false, with *failure what the exact path reports
// (written then alone), in its order: the header, the first section outside the file, the names' table, the symbol
// tables, then foreign_check_tables' checks.
static bool foreign_headers_vector(ForeignObject* object, Arena* arena, ImportResult* failure)
{
    uint32_t names = 0;
    object->elf = (ImportElf){ 0 };
    object->symbols = (ImportSymbols){ 0 };
    object->group_headers = 0;
    object->shf_group_bits = 0;
    object->alloc_bits = 0;
    object->classed_bits = 0;
    object->excluded_bits = 0;
    object->group_member_words = 0;
    object->group_count = 0;
    object->alloc_section_count = 0;
    object->discarded_alloc_count = 0;
    object->priority_section_count = 0;
    object->relocation_count = 0;
    object->reloc_targets = 0;
    object->reloc_sizes = 0;
    object->relocation_bytes = 0;
    object->lto_section = 0;
    object->abi_note_section = 0;
    object->rare = 0;
    object->unallocated_first = UINT32_MAX;
    object->unallocated_last = 0;
    object->excluded_section = 0;
    object->excluded_count = 0;
    object->excluded_allocated = false;
    object->link_order_section = 0;
    object->name_matches = 0;
    object->sections_validated = false;
    object->no_debug = false;
    object->debug_section_begin = 0;
    object->debug_section_end = 0;
    object->debug_relocations = 0;
    object->debug_relocation_count = 0;
    object->debug_relocations_known = false;
    const ImportResult opened = import_elf_header(&object->elf, object->bytes, ET_REL, &names, arena);
    const bool header = opened.error == IMPORT_ERROR_NONE;
    // Without a names' table no name matches; the exact path reports it after the sections, so they are read first.
    const bool named = header && import_elf_names(&object->elf, names);
    const ImportElf* elf = &object->elf;
    const uint32_t count = header ? elf->section_count : 0;
    Scratch scratch = scratch_begin(arena);
    // Each list has room for a batch's stores past its count, plus bitsets of SHF_GROUP, SHF_ALLOC, classed atoms, and
    // SHF_EXCLUDE: all in the scratch arena, which every object reuses. What the conversion keeps of the pass is in the
    // lane's arena, which is new memory at each object: the sections' name matches, written there, and after the pass,
    // in one push of their sizes, the relocation sections with their targets and sizes and the bitsets of classed and
    // excluded sections, 52 bytes for an object of nine sections where four pushes, with a list's room past its count,
    // took 130; the conversion's names step, which reads them, went from 165 to 149 µs on 4,097 such objects and from
    // 1,542 to 1,388 on four objects of 10,013 sections (buster#4359).
    const uint64_t room = (uint64_t)count + BUSTER_IMPORT_BATCH;
    const uint64_t shf_group_bytes = ((uint64_t)count + 7) / 8;
    // Each bitset has room for a byte past its last (foreign_store_bits).
    const uint64_t shf_group_words = (shf_group_bytes + sizeof(uint32_t)) / sizeof(uint32_t);
    uint32_t* lists = header ? BUSTER_ARENA_PUSH_ARRAY(scratch.arena, uint32_t, 6 * room + 4 * shf_group_words) : 0;
    uint64_t* rela_sizes = header ? BUSTER_ARENA_PUSH_ARRAY(scratch.arena, uint64_t, room) : 0;
    ImportNameMatches* name_matches = header ? BUSTER_ARENA_PUSH_ARRAY(arena, ImportNameMatches, count) : 0;
    uint32_t* symbol_tables = lists;
    uint32_t* extended = lists != 0 ? lists + room : 0;
    uint32_t* group_headers = lists != 0 ? lists + 2 * room : 0;
    uint32_t* rela_links = lists != 0 ? lists + 3 * room : 0;
    uint32_t* rela_infos = lists != 0 ? lists + 4 * room : 0;
    uint32_t* relocation_list = lists != 0 ? lists + 5 * room : 0;
    uint8_t* shf_group_bits = lists != 0 ? (uint8_t*)(lists + 6 * room) : 0;
    uint8_t* alloc_bits = lists != 0 ? shf_group_bits + shf_group_words * sizeof(uint32_t) : 0;
    uint8_t* classed_bits = lists != 0 ? alloc_bits + shf_group_words * sizeof(uint32_t) : 0;
    uint8_t* excluded_bits = lists != 0 ? classed_bits + shf_group_words * sizeof(uint32_t) : 0;
    object->relocations = relocation_list;
    object->eh_frame_section = 0;
    object->eh_frame_rela_section = 0;
    const bool room_made = lists != 0 && rela_sizes != 0 && name_matches != 0;
    ImportVectorSections found = {
        .symbol_tables = symbol_tables,
        .extended = extended,
        .relocations = object->relocations,
    };
    const char* table = elf->bytes.pointer + elf->section_offset;
    const __m512i one = _mm512_set1_epi64(1);
    const __m512i file_bytes = _mm512_set1_epi64((long long)elf->bytes.length);
    const __m512i lane_index = _mm512_set_epi64(7, 6, 5, 4, 3, 2, 1, 0);
    const String8 section_names = elf->section_names;
    // A name is a string of the table up to its last NUL, which is all of a table that ends with one. An offset past
    // it names no string, and is read as an empty name, which matches no pattern.
    const bool names_terminated = section_names.length != 0 && section_names.pointer[section_names.length - 1] == 0;
    const String8 strings = {
        .pointer = section_names.pointer,
        .length = names_terminated ? section_names.length : import_strings_end(section_names),
    };
    // The first section of a type of relocations that isn't read here.
    uint32_t unread_section = 0;
    // The pass stops after a batch with a section outside the file, `outside` its lanes: the loop carries those alone,
    // and what failed is told after it.
    uint32_t outside = 0;
    bool sections_validated = named;
    bool rela_entsizes_ok = true;
    bool found_debug = false;
    uint32_t debug_begin = 0;
    uint32_t debug_end = 0;
    // The batches start at section 1, after the null section, which no pass reads: an object of nine sections, as
    // many compilers' smallest are, is one batch (buster#4359). Each bitset's bit of it is clear.
    uint32_t excluded_carry = 0;
    uint32_t classed_carry = 0;
    uint32_t grouped_carry = 0;
    uint32_t alloc_carry = 0;
    if (room_made && count != 0)
    {
        name_matches[0] = 0;
        excluded_bits[0] = 0;
        classed_bits[0] = 0;
        shf_group_bits[0] = 0;
        alloc_bits[0] = 0;
    }
    uint32_t first = 1;
    for (; room_made && outside == 0 && first < count; first += BUSTER_IMPORT_BATCH)
    {
        const uint32_t n = count - first < BUSTER_IMPORT_BATCH ? count - first : BUSTER_IMPORT_BATCH;
        const uint32_t active = import_lane_mask(n);
        __m512i rows[BUSTER_IMPORT_BATCH];
        __m512i words[BUSTER_IMPORT_BATCH];
        if (n == BUSTER_IMPORT_BATCH)
        {
            for (uint32_t r = 0; r < BUSTER_IMPORT_BATCH; r += 1)
            {
                rows[r] = _mm512_loadu_si512(table + (uint64_t)(first + r) * sizeof(Elf64_Shdr));
            }
        }
        else
        {
            for (uint32_t r = 0; r < BUSTER_IMPORT_BATCH; r += 1)
            {
                // A row past the last reads the first's place: a load masked to no lanes still reads its lines.
                rows[r] = _mm512_maskz_loadu_epi64(r < n ? 0xff : 0, table + (uint64_t)(first + (r < n ? r : 0)) * sizeof(Elf64_Shdr));
            }
        }
        link_transpose_words(rows, words);
        // The names lie all over the string table, and each one's first read misses the caches: the names of the
        // batch four on are asked for while this one's are compared.
        if (first + BUSTER_FOREIGN_NAME_PREFETCH + BUSTER_IMPORT_BATCH <= count)
        {
            const char* pf = table + (uint64_t)(first + BUSTER_FOREIGN_NAME_PREFETCH) * sizeof(Elf64_Shdr);
            if (first + BUSTER_FOREIGN_NAME_PREFETCH + 16 + BUSTER_IMPORT_BATCH <= count)
            {
                for (uint32_t r = 0; r < BUSTER_IMPORT_BATCH; r += 1)
                {
                    _mm_prefetch(pf + (uint64_t)(16 + r) * sizeof(Elf64_Shdr), _MM_HINT_T0);
                }
            }
            for (uint32_t r = 0; r < BUSTER_IMPORT_BATCH; r += 1)
            {
                uint32_t name;
                memcpy(&name, pf + (uint64_t)r * sizeof(Elf64_Shdr), sizeof(name));
                _mm_prefetch(section_names.pointer + (name < section_names.length ? name : 0), _MM_HINT_T0);
            }
        }
        else
        {
            for (uint32_t r = 0; r < BUSTER_IMPORT_BATCH && first + BUSTER_FOREIGN_NAME_PREFETCH + r < count; r += 1)
            {
                uint32_t name;
                memcpy(&name, table + (uint64_t)(first + BUSTER_FOREIGN_NAME_PREFETCH + r) * sizeof(Elf64_Shdr), sizeof(name));
                _mm_prefetch(section_names.pointer + (name < section_names.length ? name : 0), _MM_HINT_T0);
            }
        }
        // Each name's first 16 bytes, read here alone: what they match of the importer's patterns is kept for the
        // conversion's section pass.
        __m512i first_bytes;
        __m512i second_bytes;
        import_section_name_rows_batch(strings, table + (uint64_t)first * sizeof(Elf64_Shdr), rows, active, &first_bytes, &second_bytes);
        const __m512i name_bits = import_name_matches(first_bytes, second_bytes);
        if (first + BUSTER_IMPORT_BATCH <= count)
        {
            _mm_storeu_si128((__m128i*)(void*)(name_matches + first), _mm512_cvtepi64_epi16(name_bits));
        }
        else
        {
            import_store16(name_matches + first, name_bits, n);
        }
        uint32_t matches[IMPORT_PATTERNS] = { 0 };
        const __mmask8 any_special = _mm512_test_epi64_mask(name_bits, _mm512_set1_epi64(~(1ll << IMPORT_PATTERN_DOT)));
        if (BUSTER_UNLIKELY(any_special != 0))
        {
            for (uint32_t p = 0; p < IMPORT_PATTERNS; p += 1)
            {
                matches[p] = _mm512_test_epi64_mask(name_bits, _mm512_set1_epi64(1ll << p));
            }
        }
        const uint32_t reversed = active & (matches[IMPORT_PATTERN_CTORS] | matches[IMPORT_PATTERN_CTORS_DOT] | matches[IMPORT_PATTERN_DTORS] | matches[IMPORT_PATTERN_DTORS_DOT]);
        object->rare |= reversed != 0 ? BUSTER_FOREIGN_RARE_REVERSED : 0;
        if (object->lto_section == 0)
        {
            const __m512i prefix4 = _mm512_and_si512(first_bytes, _mm512_set1_epi64(0xffffffffll));
            const __mmask8 lto_cand = (__mmask8)active & (_mm512_cmpeq_epi64_mask(prefix4, _mm512_set1_epi64(0x756e672ell)) |
                                                          _mm512_cmpeq_epi64_mask(prefix4, _mm512_set1_epi64(0x766c6c2ell)));
            if (BUSTER_UNLIKELY(lto_cand != 0))
            {
                uint32_t lto_matches = 0;
                for (uint32_t p = 0; p < BUSTER_FOREIGN_LTO_PATTERNS; p += 1)
                {
                    lto_matches |= import_match_names(first_bytes, second_bytes, foreign_lto_patterns[p], foreign_lto_pattern_masks[p], foreign_lto_pattern_bytes[p]);
                }
                lto_matches &= active;
                if (lto_matches != 0)
                {
                    object->lto_section = first + (uint32_t)__builtin_ctz(lto_matches);
                }
            }
        }
        // .note.ABI-tag and its NUL are the name's first 14 bytes; a name that starts .note is rare.
        const uint32_t notes = active & matches[IMPORT_PATTERN_NOTE];
        if (BUSTER_UNLIKELY(notes != 0) && object->abi_note_section == 0)
        {
            const uint32_t abi_note = notes & _mm512_cmpeq_epi64_mask(first_bytes, _mm512_set1_epi64(BUSTER_FOREIGN_ABI_NOTE_WORD0)) &
                                      _mm512_cmpeq_epi64_mask(_mm512_and_si512(second_bytes, _mm512_set1_epi64(BUSTER_FOREIGN_ABI_NOTE_MASK1)),
                                                              _mm512_set1_epi64(BUSTER_FOREIGN_ABI_NOTE_WORD1));
            object->abi_note_section = abi_note != 0 ? first + (uint32_t)__builtin_ctz(abi_note) : 0;
        }
        // Elf64_Shdr's words: sh_name and sh_type, sh_flags, sh_addr, sh_offset, sh_size, sh_link and sh_info,
        // sh_addralign, sh_entsize.
        const __m512i type = _mm512_srli_epi64(words[0], 32);
        const __m512i flags = words[1];
        // What the later passes would read every section for: see ForeignObject.rare. Two sections of most objects are
        // PROGBITS and not allocated, besides debug information.
        const uint32_t note_sections = active & import_lanes_equal(type, SHT_NOTE);
        const uint32_t warnings = active & _mm512_cmpeq_epi64_mask(first_bytes, _mm512_set1_epi64(BUSTER_FOREIGN_WARNING_WORD));
        const uint32_t unallocated = active & import_lanes_equal(type, SHT_PROGBITS) & ~import_lanes_have(flags, SHF_ALLOC);
        if (BUSTER_UNLIKELY((note_sections | warnings) != 0))
        {
            object->rare |= (uint8_t)((note_sections != 0 ? BUSTER_FOREIGN_RARE_NOTE : 0) | (warnings != 0 ? BUSTER_FOREIGN_RARE_WARNING : 0));
        }
        if (unallocated != 0)
        {
            const uint32_t dotted = import_lanes_equal(_mm512_and_si512(first_bytes, _mm512_set1_epi64(0xff)), '.');
            const uint32_t debug_names = _mm512_cmpeq_epi64_mask(_mm512_and_si512(first_bytes, _mm512_set1_epi64(BUSTER_FOREIGN_DEBUG_MASK)), _mm512_set1_epi64(BUSTER_FOREIGN_DEBUG_WORD)) |
                                         _mm512_cmpeq_epi64_mask(_mm512_and_si512(first_bytes, _mm512_set1_epi64(BUSTER_FOREIGN_ZDEBUG_MASK)), _mm512_set1_epi64(BUSTER_FOREIGN_ZDEBUG_WORD));
            const uint32_t by_symbol = unallocated & dotted & ~debug_names;
            object->rare |= (unallocated & ~dotted) != 0 ? BUSTER_FOREIGN_RARE_UNALLOCATED : 0;
            if (by_symbol != 0)
            {
                const uint32_t last = first + 31 - (uint32_t)__builtin_clz(by_symbol);
                object->unallocated_first = object->unallocated_first == UINT32_MAX ? first + (uint32_t)__builtin_ctz(by_symbol) : object->unallocated_first;
                object->unallocated_last = last;
            }
        }
        const uint32_t excluded = active & import_lanes_have(flags, SHF_EXCLUDE);
        object->excluded_section = object->excluded_section == 0 && excluded != 0 ? first + (uint32_t)__builtin_ctz(excluded) : object->excluded_section;
        object->excluded_count += (uint32_t)__builtin_popcount(excluded);
        excluded_carry = foreign_store_bits(excluded_bits, first, excluded, excluded_carry);
        object->excluded_allocated = object->excluded_allocated || (excluded & import_lanes_have(flags, SHF_ALLOC)) != 0;
        // sh_link is the low half of words[5].
        const uint32_t link_order = active & ~excluded & import_lanes_have(flags, SHF_ALLOC) & import_lanes_have(flags, SHF_LINK_ORDER) &
                                    _mm512_test_epi64_mask(words[5], _mm512_set1_epi64(UINT32_MAX));
        object->link_order_section = object->link_order_section == 0 && link_order != 0 ? first + (uint32_t)__builtin_ctz(link_order) : object->link_order_section;
        const __m512i offset = words[3];
        const __m512i size = words[4];
        const uint32_t nobits = import_lanes_equal(type, SHT_NOBITS);
        const uint32_t within = _mm512_cmple_epu64_mask(size, file_bytes) & _mm512_cmple_epu64_mask(offset, _mm512_sub_epi64(file_bytes, size));
        outside = active & ~nobits & ~within;
        const __m512i index = _mm512_add_epi64(lane_index, _mm512_set1_epi64(first));
        const uint32_t symtab = active & import_lanes_equal(type, SHT_SYMTAB);
        const uint32_t shndx = active & import_lanes_equal(type, SHT_SYMTAB_SHNDX);
        const uint32_t rela = active & import_lanes_equal(type, SHT_RELA);
        const uint32_t unread = active & (import_lanes_equal(type, SHT_REL) | import_lanes_equal(type, BUSTER_IMPORT_SHT_CREL));
        const uint32_t group = active & import_lanes_equal(type, SHT_GROUP);
        const uint32_t grouped_flag = active & import_lanes_have(flags, SHF_GROUP);
        const uint32_t alloc = active & import_lanes_have(flags, SHF_ALLOC);
        const uint32_t init_array = import_lanes_equal(type, SHT_INIT_ARRAY);
        const uint32_t fini_array = import_lanes_equal(type, SHT_FINI_ARRAY);
        const uint32_t preinit_array = import_lanes_equal(type, SHT_PREINIT_ARRAY);
        const uint32_t priority = alloc & (init_array | fini_array);
        {
            const uint32_t debug_prefix = import_lanes_equal(_mm512_and_si512(first_bytes, _mm512_set1_epi64(0x00ffffffffffffffll)),
                                                             (int64_t)0x005f67756265642eULL);
            const uint32_t debug_sections = debug_prefix & active & ~excluded & ~alloc & import_lanes_equal(type, SHT_PROGBITS);
            if (debug_sections != 0)
            {
                const uint32_t lo = first + (uint32_t)__builtin_ctz(debug_sections);
                const uint32_t hi = first + (uint32_t)(31 - __builtin_clz(debug_sections)) + 1;
                debug_begin = debug_begin == 0 ? lo : debug_begin;
                debug_end = hi;
                found_debug = true;
            }
        }
        // Pre-validate every batch identically to import_vector_sections and record which sections become atoms.
        const __m512i alignment = _mm512_max_epu64(words[6], one);
        const uint32_t named_lanes = _mm512_cmplt_epu64_mask(_mm512_and_si512(words[0], _mm512_set1_epi64(BUSTER_IMPORT_LOW32)),
                                                              _mm512_set1_epi64((long long)strings.length));
        const uint32_t power_of_two = _mm512_testn_epi64_mask(alignment, _mm512_sub_epi64(alignment, one));
        const __m512i alignment_log2 = _mm512_sub_epi64(_mm512_set1_epi64(63), _mm512_lzcnt_epi64(alignment));
        const uint32_t aligned = power_of_two & _mm512_cmple_epu64_mask(alignment_log2, _mm512_set1_epi64(BUSTER_LINK_MAX_ALIGNMENT_LOG2));
        const uint32_t unwind = import_lanes_equal(type, SHT_X86_64_UNWIND);
        const uint32_t contents = import_lanes_equal(type, SHT_PROGBITS) | nobits | init_array | fini_array | preinit_array | unwind | import_lanes_equal(type, SHT_NOTE);
        // A writable+executable section is refused, as the exact pass refuses it (#5022).
        const uint32_t unsupported = ~excluded & import_lanes_have(flags, SHF_ALLOC) & import_lanes_have(flags, SHF_WRITE) & import_lanes_have(flags, SHF_EXECINSTR) & contents;
        // Relocations that aren't read are refused after the pass (foreign_unread_relocations), or don't matter.
        const uint32_t dropped = excluded | ~alloc | group | unread | import_lanes_equal(type, BUSTER_IMPORT_SHT_GNU_SFRAME) | matches[IMPORT_PATTERN_SFRAME];
        uint32_t left = active & ~unsupported & ~dropped;
        const uint32_t no_contents = left & ~contents;
        left &= contents;
        const uint32_t eh_frame = left & (unwind | matches[IMPORT_PATTERN_EH_FRAME]);
        if (eh_frame != 0)
        {
            object->eh_frame_section = object->eh_frame_section == 0 && (eh_frame & (eh_frame - 1)) == 0 ? first + (uint32_t)__builtin_ctz(eh_frame) : UINT32_MAX;
        }
        left &= ~eh_frame;
        const uint32_t progbits = import_lanes_equal(type, SHT_PROGBITS);
        const uint32_t ctors_init = left & (matches[IMPORT_PATTERN_CTORS] | matches[IMPORT_PATTERN_CTORS_DOT]) & (progbits | init_array);
        left &= ~ctors_init;
        const uint32_t dtors_fini = left & (matches[IMPORT_PATTERN_DTORS] | matches[IMPORT_PATTERN_DTORS_DOT]) & (progbits | fini_array);
        left &= ~dtors_fini;
        const uint32_t init_arrays = (left & init_array) | ctors_init;
        left &= ~init_array;
        const uint32_t fini_arrays = (left & fini_array) | dtors_fini;
        left &= ~fini_array;
        const uint32_t preinit_arrays = left & preinit_array;
        left &= ~preinit_arrays;
        const uint32_t tls = left & import_lanes_have(flags, SHF_TLS);
        left &= ~tls;
        const uint32_t code = left & import_lanes_have(flags, SHF_EXECINSTR);
        left &= ~code;
        const uint32_t data = left & import_lanes_have(flags, SHF_WRITE);
        left &= ~data;
        const uint32_t read_only_nobits = left & nobits;
        left &= ~read_only_nobits;
        const uint32_t classed = eh_frame | init_arrays | fini_arrays | preinit_arrays | tls | code | data | left;
        const uint32_t zero_fill = (tls | data) & nobits;
        const uint32_t mismatched = classed & ~zero_fill & nobits;
        const uint32_t malformed = active & ((~within & ~nobits) | ~named_lanes | ~aligned);
        const uint32_t prioritized = active & named_lanes & ((init_arrays & ~matches[IMPORT_PATTERN_INIT_ARRAY]) |
                                                             (fini_arrays & ~matches[IMPORT_PATTERN_FINI_ARRAY]));
        const uint32_t classless = active & (unsupported | no_contents | read_only_nobits | mismatched);
        const uint32_t exec_stack = active & matches[IMPORT_PATTERN_GNU_STACK] & import_lanes_have(flags, SHF_EXECINSTR);
        sections_validated = sections_validated && (malformed | classless | prioritized | exec_stack) == 0;
        classed_carry = foreign_store_bits(classed_bits, first, classed, classed_carry);
        if (symtab != 0)
        {
            const uint32_t count_symtab = (uint32_t)__builtin_popcount(symtab);
            // Whole stores, which a list has room for: import_vector_symbol_table reads the first entry at once, and a
            // load after a masked store waits for it to retire (buster#4359).
            import_store32_batch(symbol_tables + found.symbol_table_count, _mm512_maskz_compress_epi64((__mmask8)symtab, index));
            found.symbol_table_count += count_symtab;
        }
        if (shndx != 0)
        {
            const uint32_t count_shndx = (uint32_t)__builtin_popcount(shndx);
            import_store32_batch(extended + found.extended_count, _mm512_maskz_compress_epi64((__mmask8)shndx, index));
            found.extended_count += count_shndx;
        }
        if (rela != 0)
        {
            const uint32_t count_rela = (uint32_t)__builtin_popcount(rela);
            import_store32_batch(object->relocations + found.relocation_count, _mm512_maskz_compress_epi64((__mmask8)rela, index));
            import_store32_batch(rela_links + found.relocation_count, _mm512_maskz_compress_epi64((__mmask8)rela, words[5]));
            import_store32_batch(rela_infos + found.relocation_count, _mm512_maskz_compress_epi64((__mmask8)rela, _mm512_srli_epi64(words[5], 32)));
            _mm512_storeu_si512(rela_sizes + found.relocation_count, _mm512_maskz_compress_epi64((__mmask8)rela, size));
            const uint32_t es_ok = import_lanes_equal(words[7], sizeof(Elf64_Rela)) | _mm512_testn_epi64_mask(words[7], words[7]);
            rela_entsizes_ok = rela_entsizes_ok && (rela & ~es_ok) == 0;
            found.relocation_count += count_rela;
            object->relocation_bytes += (uint64_t)_mm512_mask_reduce_add_epi64((__mmask8)rela, size);
        }
        if (group != 0)
        {
            const uint32_t count_group = (uint32_t)__builtin_popcount(group);
            import_store32_batch(group_headers + object->group_count, _mm512_maskz_compress_epi64((__mmask8)group, index));
            object->group_count += count_group;
            object->group_member_words += (uint64_t)_mm512_mask_reduce_add_epi64((__mmask8)group, _mm512_srli_epi64(size, 2));
        }
        object->alloc_section_count += (uint32_t)__builtin_popcount(alloc);
        object->priority_section_count += (uint32_t)__builtin_popcount(priority);
        grouped_carry = foreign_store_bits(shf_group_bits, first, grouped_flag, grouped_carry);
        alloc_carry = foreign_store_bits(alloc_bits, first, alloc, alloc_carry);
        unread_section = unread_section == 0 && unread != 0 ? first + (uint32_t)__builtin_ctz(unread) : unread_section;
    }
    object->relocation_count = found.relocation_count;
    bool result = header && room_made && outside == 0 && named;
    // Whether the vector checks passed, and so the lists hold the relocation sections' targets and sizes.
    bool vector_checked = false;
    if (result)
    {
        // import_symbols' checks, on the lists; then foreign_check_tables'.
        result = import_vector_symbol_table(elf, &found, &object->symbols, failure);
        if (result)
        {
            bool tables_ok = false;
            bool memory_failed = false;
            unread_section = BUSTER_UNLIKELY(unread_section != 0) ? foreign_unread_relocations(elf, unread_section) : 0;
            if (unread_section == 0 && rela_entsizes_ok)
            {
                tables_ok = foreign_check_tables_vector(object, rela_links, rela_infos, rela_sizes, scratch.arena, &memory_failed);
            }
            vector_checked = tables_ok;
            if (memory_failed)
            {
                result = false;
                *failure = import_fail(IMPORT_ERROR_MEMORY, 0);
            }
            else if (!tables_ok)
            {
                object->eh_frame_rela_section = 0;
                const ImportResult tables = foreign_check_tables(object, unread_section, arena, scratch.arena);
                result = tables.error == IMPORT_ERROR_NONE;
                if (!result)
                {
                    *failure = tables;
                }
            }
        }
        if (result && object->group_count != 0)
        {
            uint32_t* kept_groups = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, object->group_count);
            uint8_t* kept_bits = BUSTER_ARENA_PUSH_ARRAY(arena, uint8_t, shf_group_bytes);
            uint8_t* kept_alloc_bits = BUSTER_ARENA_PUSH_ARRAY(arena, uint8_t, shf_group_bytes);
            if (kept_groups == 0 || kept_bits == 0 || kept_alloc_bits == 0)
            {
                result = false;
                *failure = import_fail(IMPORT_ERROR_MEMORY, 0);
            }
            else
            {
                memcpy(kept_groups, group_headers, (uint64_t)object->group_count * sizeof(uint32_t));
                memcpy(kept_bits, shf_group_bits, shf_group_bytes);
                memcpy(kept_alloc_bits, alloc_bits, shf_group_bytes);
                object->group_headers = kept_groups;
                object->shf_group_bits = kept_bits;
                object->alloc_bits = kept_alloc_bits;
            }
        }
        if (result)
        {
            // What the conversion keeps of the pass, in one push: each relocation section's size, index and target (the
            // exact checks, where they ran, kept the targets and sizes), and the bitsets of classed and excluded sections.
            const uint64_t relocations = object->relocation_count;
            const uint64_t checked = vector_checked ? relocations : 0;
            const bool classed = sections_validated && count != 0;
            const bool excluded = object->excluded_count > 1 && count != 0;
            const uint64_t bytes = checked * (sizeof(uint64_t) + sizeof(uint32_t)) + relocations * sizeof(uint32_t) + (classed ? shf_group_bytes : 0) +
                                   (excluded ? shf_group_bytes : 0);
            uint8_t* kept = (uint8_t*)arena_push(arena, bytes, _Alignof(uint64_t));
            if (kept == 0)
            {
                result = false;
                *failure = import_fail(IMPORT_ERROR_MEMORY, 0);
            }
            else
            {
                uint8_t* at = kept;
                memcpy(at, rela_sizes, checked * sizeof(uint64_t));
                object->reloc_sizes = checked != 0 ? (uint64_t*)(void*)at : object->reloc_sizes;
                at += checked * sizeof(uint64_t);
                memcpy(at, relocation_list, relocations * sizeof(uint32_t));
                object->relocations = (uint32_t*)(void*)at;
                at += relocations * sizeof(uint32_t);
                memcpy(at, rela_infos, checked * sizeof(uint32_t));
                object->reloc_targets = checked != 0 ? (uint32_t*)(void*)at : object->reloc_targets;
                at += checked * sizeof(uint32_t);
                if (classed)
                {
                    memcpy(at, classed_bits, shf_group_bytes);
                    object->classed_bits = at;
                    object->sections_validated = true;
                    at += shf_group_bytes;
                }
                if (excluded)
                {
                    memcpy(at, excluded_bits, shf_group_bytes);
                    object->excluded_bits = at;
                }
            }
        }
        if (result)
        {
            object->no_debug = !found_debug;
            object->debug_section_begin = debug_begin;
            object->debug_section_end = debug_end;
            object->debug_relocations_known = true;
            if (found_debug && object->relocation_count != 0)
            {
                uint32_t* dbg_relocs = BUSTER_ARENA_PUSH_ARRAY(scratch.arena, uint32_t, object->relocation_count);
                if (dbg_relocs == 0)
                {
                    result = false;
                    *failure = import_fail(IMPORT_ERROR_MEMORY, 0);
                }
                else
                {
                    uint32_t dbg_count = 0;
                    for (uint32_t r = 0; r < object->relocation_count; r += 1)
                    {
                        const uint32_t section = object->relocations[r];
                        const uint32_t target = object->reloc_targets[r];
                        if (target >= debug_begin && target < debug_end)
                        {
                            dbg_relocs[dbg_count] = section;
                            dbg_count += 1;
                        }
                    }
                    if (dbg_count != 0)
                    {
                        object->debug_relocations = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, dbg_count);
                        if (object->debug_relocations == 0)
                        {
                            result = false;
                            *failure = import_fail(IMPORT_ERROR_MEMORY, 0);
                        }
                        else
                        {
                            memcpy(object->debug_relocations, dbg_relocs, (uint64_t)dbg_count * sizeof(uint32_t));
                            object->debug_relocation_count = dbg_count;
                        }
                    }
                }
            }
        }
    }
    else if (!header)
    {
        *failure = opened;
    }
    else if (!room_made)
    {
        *failure = import_fail(IMPORT_ERROR_MEMORY, 0);
    }
    else if (outside != 0)
    {
        // `first` is one batch past the one that stopped the pass.
        *failure = foreign_section_failure(IMPORT_ERROR_BOUNDS, elf, first - BUSTER_IMPORT_BATCH + (uint32_t)__builtin_ctz(outside));
    }
    else
    {
        *failure = import_fail(IMPORT_ERROR_BOUNDS, offsetof(Elf64_Ehdr, e_shstrndx));
    }
    // A refused object keeps nothing of the scratch arena's.
    object->relocations = result ? object->relocations : 0;
    object->relocation_count = result ? object->relocation_count : 0;
    object->name_matches = result ? name_matches : 0;
    scratch_end(scratch);
    return result;
}

// Whether `object` is a slim GCC LTO object: it defines the common symbol __gnu_lto_slim, the marker GCC writes only
// where the ordinary sections carry no code, so the LTO sections are the object. A fat object defines no such symbol
// and links from its ordinary sections, its SHF_EXCLUDE .gnu.lto_* sections dropped, as GNU ld links it without the
// plugin (buster#5032).
static bool foreign_object_slim(const ForeignObject* object)
{
    static const char slim[] = "__gnu_lto_slim";
    const ImportSymbols* table = &object->symbols;
    bool result = false;
    for (uint32_t index = 1; index < table->count && !result; index += 1)
    {
        const Elf64_Sym symbol = import_symbol(table, index);
        String8 name = { 0 };
        result = symbol.st_shndx != SHN_UNDEF && import_string(table->names, symbol.st_name, &name) &&
                 name.length == sizeof(slim) - 1 && memcmp(name.pointer, slim, sizeof(slim) - 1) == 0;
    }
    return result;
}

// An object's headers, by the path's way; an archive member's header and bytes first. A library's object of references
// has no headers: its global symbols are the library's references.
static void foreign_object_headers(Foreign* foreign, uint32_t id, ForeignLane* lane)
{
    ForeignObject* object = &foreign->objects[id];
    const ForeignInput* input = &foreign->inputs[object->input];
    ForeignFailure failure = { 0 };
    bool readable = true;
    if (object->member != 0)
    {
        readable = foreign_member_bytes(&foreign->archives[input->item], input, object->member - 1, lane, &object->bytes, &object->mapping, &failure);
    }
    if (object->library != 0)
    {
        object->global_count = foreign->libraries[object->library - 1].library.references.count;
    }
    else if (!readable)
    {
        foreign_fail(lane, failure);
    }
    else if (foreign_bitcode(object->bytes))
    {
        foreign_fail_plugin(lane, object->position, object->input, object->member, foreign_string("LLVM bitcode"));
    }
    else if (foreign_kind(object->bytes) != FOREIGN_KIND_OBJECT)
    {
        // A member that isn't a relocatable object: another archive or a shared library.
        foreign_fail(lane, foreign_failure(object->member != 0 ? FOREIGN_ERROR_UNSUPPORTED : FOREIGN_ERROR_FORMAT, object->position, object->input, object->member));
    }
    else
    {
        ImportResult read;
        bool headers = false;
        headers = foreign_headers_vector(object, &lane->arena, &read);
        const String8 path = foreign->inputs[object->input].path;
        object->rare |= memmem(path.pointer, path.length, "crt1", 4) != 0 ? BUSTER_FOREIGN_RARE_CRT : 0;
        if (!headers)
        {
            ForeignFailure refused = foreign_import_failure(read, object->position, object->input, object->member);
            String8 section = { 0 };
            if (refused.error == FOREIGN_ERROR_UNSUPPORTED && read.section != 0 && read.section < object->elf.section_count)
            {
                const Elf64_Shdr header = import_section_header(&object->elf, read.section);
                (void)import_section_name(&object->elf, &header, &section);
            }
            foreign_failure_detail(&refused, section);
            foreign_fail(lane, refused);
        }
        if (headers && object->lto_section != 0 && foreign_object_slim(object))
        {
            const Elf64_Shdr header = import_section_header(&object->elf, object->lto_section);
            String8 lto = { 0 };
            const bool named = import_section_name(&object->elf, &header, &lto);
            foreign_fail_plugin(lane, object->position, object->input, object->member, named ? lto : foreign_string("LTO section"));
        }
    }
}

// What a global symbol is to the resolution, from its binding and section index (which the checks allow).
static ForeignClass foreign_class(uint8_t info, uint32_t section)
{
    const uint32_t binding = ELF64_ST_BIND(info);
    ForeignClass result = FOREIGN_CLASS_STRONG;
    if (section == BUSTER_FOREIGN_SECTION_EXCLUDED)
    {
        result = binding == STB_GLOBAL ? FOREIGN_CLASS_EXCLUDED : FOREIGN_CLASS_EXCLUDED_WEAK;
    }
    else if (section == SHN_UNDEF)
    {
        result = binding == STB_WEAK ? FOREIGN_CLASS_WEAK_REFERENCE : FOREIGN_CLASS_REFERENCE;
    }
    else if (section == BUSTER_FOREIGN_SECTION_COMMON)
    {
        result = FOREIGN_CLASS_COMMON;
    }
    else
    {
        result = binding == STB_GLOBAL ? FOREIGN_CLASS_STRONG : FOREIGN_CLASS_WEAK;
    }
    return result;
}

// --wrap's renamed reference (#5034): the name an undefined reference to `base` (length bytes, its version
// suffix already cut) resolves to under the command's wrap list: __wrap_<base> for a wrapped name (copied
// into `names`), the suffix of __real_<wrapped> for the real one's, else the base itself. 0 when the copy
// has no room. *out_length is the effective name's length.
static const uint8_t* foreign_wrap_name(const ForeignCommand* command, const ForeignObject* object, const uint8_t* base, uint32_t length, uint32_t section,
                                        Arena* names, uint32_t* out_length)
{
    const uint8_t* result = base;
    *out_length = length;
    if (object->library == 0 && section == SHN_UNDEF)
    {
        for (uint32_t i = 0; i < command->wrap_count; i += 1)
        {
            const String8 wrapped = command->wrap[i];
            if (wrapped.length == length && memcmp(base, wrapped.pointer, length) == 0)
            {
                uint8_t* copy = arena_push(names, 7 + length + 1, 1);
                if (copy == 0)
                {
                    result = 0;
                }
                else
                {
                    memcpy(copy, "__wrap_", 7);
                    memcpy(copy + 7, base, length);
                    copy[7 + length] = 0;
                    result = copy;
                    *out_length = 7 + length;
                }
                break;
            }
            if (length > 7 && memcmp(base, "__real_", 7) == 0 && wrapped.length == length - 7 && memcmp(base + 7, wrapped.pointer, length - 7) == 0)
            {
                result = base + 7;
                *out_length = length - 7;
                break;
            }
        }
    }
    return result;
}

// What the symbols pass reports for a batch it can't store: the failure for the batch's first
// symbol that fails its checks. `index` is the batch's first symbol, `malformed` the lanes with a name outside the
// table, an extended index without its table, a section index past the table or a common symbol's alignment, and `bad`
// those and the lanes of a binding, type or reserved index that isn't linked. A lane before the first of them fails
// if its name is empty or too long, and its length is read here: the batch's own pass reads none once a lane is bad.
// A local binding is malformed too, and is told from the symbol's own byte. With no such lane the batch's names had no
// room. Out of line: a link meets it once, and then fails.
static __attribute__((noinline)) ImportResult foreign_symbols_refusal(const ForeignObject* object, uint32_t index, uint32_t n, uint32_t malformed, uint32_t bad, String8 names,
                                                                    const uint32_t* offsets)
{
    const ImportSymbols* table = &object->symbols;
    const uint32_t active = import_lane_mask(n);
    const uint32_t first_bad = (bad & active) != 0 ? (uint32_t)__builtin_ctz(bad & active) : n;
    uint32_t lane = first_bad;
    bool unnamed = false;
    for (uint32_t before = 0; !unnamed && before < first_bad; before += 1)
    {
        const uint64_t length = import_name_length(names, offsets[before]);
        unnamed = length == 0 || length > UINT32_MAX;
        lane = unnamed ? before : lane;
    }
    const uint32_t symbol = index + (lane < n ? lane : 0);
    const uint64_t offset = (uint64_t)(table->entries.pointer - object->elf.bytes.pointer) + (uint64_t)symbol * sizeof(Elf64_Sym);
    const uint8_t info = import_symbol(table, symbol).st_info;
    const uint32_t binding = ELF64_ST_BIND(info);
    const bool binding_known = binding == STB_GLOBAL || binding == STB_WEAK || binding == BUSTER_FOREIGN_UNIQUE;
    ImportResult result = import_fail(IMPORT_ERROR_MEMORY, offset);
    if (lane < n && (unnamed || (malformed >> lane & 1) != 0 || binding == STB_LOCAL))
    {
        result = import_fail(IMPORT_ERROR_BOUNDS, offset);
    }
    else if (lane < n)
    {
        result = import_fail(IMPORT_ERROR_UNSUPPORTED, offset);
        result.type = binding_known ? ELF64_ST_TYPE(info) : binding;
    }
    result.symbol = symbol;
    return result;
}

static bool foreign_list_default(Foreign* foreign, const ForeignDefault* definition, ForeignLane* lane)
{
    if (lane->default_count == lane->default_capacity)
    {
        const uint32_t capacity = lane->default_capacity == 0 ? 64 : lane->default_capacity * 2;
        ForeignDefault* defaults = BUSTER_ARENA_PUSH_ARRAY(&lane->arena, ForeignDefault, capacity);
        if (defaults != 0)
        {
            if (lane->default_count != 0)
            {
                memcpy(defaults, lane->defaults, (uint64_t)lane->default_count * sizeof(ForeignDefault));
            }
            lane->defaults = defaults;
            lane->default_capacity = capacity;
        }
    }
    const bool result = lane->default_count < lane->default_capacity;
    if (result)
    {
        lane->defaults[lane->default_count] = *definition;
        lane->default_count += 1;
        __atomic_store_n(&foreign->defaults, true, __ATOMIC_RELAXED);
    }
    return result;
}

// A symbol whose name has an '@', `symbol` of its object and `at` in the round's columns: the definition of a default
// version stands for the bare name, and is listed; any other is a name of its own, which the return says.
__attribute__((cold, noinline)) static bool foreign_version_symbol(Foreign* foreign, const ForeignObject* object, ForeignSymbols* symbols, uint32_t at, uint32_t symbol, ForeignLane* lane)
{
    const uint8_t* name = symbols->name[at];
    const uint32_t length = symbols->length[at];
    const uint32_t base = (uint32_t)((const uint8_t*)memchr(name, '@', length) - name);
    const bool twice = base + 1 < length && name[base + 1] == '@';
    const bool versioned = base != 0 && base + (twice ? 2 : 1) < length;
    const bool standing = twice && symbols->section[at] != SHN_UNDEF;
    const uint32_t whole = twice ? length - 1 : length;
    const uint8_t* text = versioned && twice ? foreign_version_text(name, base, length, &lane->arena) : name;
    bool ready = text != 0;
    if (ready && versioned)
    {
        const uint64_t hash = foreign_versioned_hash(text, base, whole);
        if (standing)
        {
            const ForeignDefault definition = {
                .name = text,
                .hash = hash,
                .length = whole,
                .symbol = object->global_begin + (symbol - object->first_global),
                .object = (uint32_t)(object - foreign->objects),
            };
            ready = foreign_list_default(foreign, &definition, lane);
        }
        else
        {
            __atomic_store_n(&foreign->names.versioned, true, __ATOMIC_RELAXED);
        }
        symbols->name[at] = standing ? name : text;
        symbols->length[at] = standing ? base : whole;
        symbols->hash[at] = standing ? link_hash(name, base) : hash;
        symbols->other[at] |= BUSTER_FOREIGN_OTHER_VERSIONED;
        if (symbols->section[at] == SHN_UNDEF)
        {
            __atomic_store_n(&foreign->version_references, true, __ATOMIC_RELAXED);
        }
    }
    if (!ready)
    {
        foreign_fail(lane, foreign_failure(FOREIGN_ERROR_MEMORY, object->position, object->input, object->member));
    }
    return versioned && !standing;
}

// The symbols pass over [first, first + count) of `object` (indices in its symbol table), stored in the round's
// columns from `at`: eight at a time, the checks as masks, each name's length from a masked 64-byte load, the names
// hashed eight at a time and copied, one push from `names_arena` per batch, each row's bytes with their NUL in one masked
// store. False, with the refusal above (written then alone), at the first batch with a symbol
// that is malformed or not linked here.
static bool foreign_symbols_vector(Foreign* foreign, ForeignObject* object, uint32_t first, uint32_t count, uint32_t at, ForeignSymbols* symbols, ForeignLane* lane,
                                   ImportResult* failure)
{
    const ForeignCommand* command = foreign->command;
    Arena* names_arena = &lane->arena;
    const ImportSymbols* table = &object->symbols;
    // A name is a string of the table up to its last NUL, which is all of a table that ends with one: an offset below
    // that starts a name, so borrowed pointers into the mapped input stay valid and NUL-terminated through release.
    const bool terminated = table->names.length != 0 && table->names.pointer[table->names.length - 1] == 0;
    const String8 names = {
        .pointer = table->names.pointer,
        .length = terminated ? table->names.length : import_strings_end(table->names),
    };
    const uint64_t safe_end = names.length >= 64 ? names.length - 64 : 0;
    const uint32_t sections = object->elf.section_count;
    const __m512i low32 = _mm512_set1_epi64(BUSTER_IMPORT_LOW32);
    const bool long_names = names.length > (uint64_t)object->global_count * 48;
    // ForeignObject.rare's bits of the symbols.
    const __m512i unallocated_first = _mm512_set1_epi64(object->unallocated_first);
    const __m512i unallocated_last = _mm512_set1_epi64(object->unallocated_last);
    uint32_t rare = 0;
    bool result = true;
    uint32_t stored = 0;
    while (result && stored < count)
    {
        const uint32_t index = first + stored;
        const uint32_t n = count - stored < BUSTER_IMPORT_BATCH ? count - stored : BUSTER_IMPORT_BATCH;
        const uint32_t active = import_lane_mask(n);
        if (stored + 24 + BUSTER_IMPORT_BATCH <= count)
        {
            const char* pf = table->entries.pointer + (uint64_t)(index + 24) * sizeof(Elf64_Sym);
            if (long_names)
            {
                for (uint32_t k = 0; k < BUSTER_IMPORT_BATCH; k += 1)
                {
                    uint32_t st_name = 0;
                    memcpy(&st_name, pf + (uint64_t)k * sizeof(Elf64_Sym), sizeof(st_name));
                    if (st_name < names.length)
                    {
                        _mm_prefetch(names.pointer + st_name, _MM_HINT_T0);
                        if ((uint64_t)st_name + 64 < names.length)
                        {
                            _mm_prefetch(names.pointer + st_name + 64, _MM_HINT_T0);
                        }
                        if ((uint64_t)st_name + 128 < names.length)
                        {
                            _mm_prefetch(names.pointer + st_name + 128, _MM_HINT_T0);
                        }
                    }
                }
            }
            else
            {
                for (uint32_t k = 0; k < BUSTER_IMPORT_BATCH; k += 1)
                {
                    uint32_t st_name = 0;
                    memcpy(&st_name, pf + (uint64_t)k * sizeof(Elf64_Sym), sizeof(st_name));
                    if (st_name < names.length)
                    {
                        _mm_prefetch(names.pointer + st_name, _MM_HINT_T0);
                    }
                }
            }
        }
        else if (stored + 24 < count)
        {
            const uint32_t pf_base = index + 24;
            const uint32_t pf_n = count - (stored + 24);
            for (uint32_t k = 0; k < pf_n; k += 1)
            {
                uint32_t st_name = 0;
                memcpy(&st_name, table->entries.pointer + (uint64_t)(pf_base + k) * sizeof(Elf64_Sym), sizeof(st_name));
                if (st_name < names.length)
                {
                    _mm_prefetch(names.pointer + st_name, _MM_HINT_T0);
                    if (long_names)
                    {
                        if ((uint64_t)st_name + 64 < names.length)
                        {
                            _mm_prefetch(names.pointer + st_name + 64, _MM_HINT_T0);
                        }
                        if ((uint64_t)st_name + 128 < names.length)
                        {
                            _mm_prefetch(names.pointer + st_name + 128, _MM_HINT_T0);
                        }
                    }
                }
            }
        }
        __m512i words[3];
        uint32_t indirect = 0;
        import_load_records3(table->entries.pointer + (uint64_t)index * sizeof(Elf64_Sym), n, words);
        // Elf64_Sym's words: st_name, st_info, st_other and st_shndx; st_value; st_size.
        const __m512i section = import_vector_symbol_sections(words[0], table, index, n, &indirect);
        const __m512i name = _mm512_and_si512(words[0], low32);
        const __m512i info = _mm512_and_si512(_mm512_srli_epi64(words[0], 32), _mm512_set1_epi64(0xff));
        const __m512i other = _mm512_and_si512(_mm512_srli_epi64(words[0], 40), _mm512_set1_epi64(0xff & ~BUSTER_FOREIGN_OTHER_VERSIONED));
        const __m512i type = _mm512_and_si512(info, _mm512_set1_epi64(0x0f));
        const __m512i binding = _mm512_srli_epi64(info, 4);
        const __m512i value = words[1];
        const uint32_t reserved = _mm512_cmpge_epu64_mask(section, _mm512_set1_epi64(SHN_LORESERVE)) & ~indirect;
        const uint32_t undefined = _mm512_testn_epi64_mask(section, section);
        const uint32_t common = reserved & import_lanes_equal(section, SHN_COMMON);
        const uint32_t absolute = reserved & import_lanes_equal(section, SHN_ABS);
        const uint32_t global_binding = import_lanes_equal(binding, STB_GLOBAL);
        const uint32_t unique = import_lanes_equal(binding, BUSTER_FOREIGN_UNIQUE);
        const uint32_t binding_known = global_binding | import_lanes_equal(binding, STB_WEAK) | unique;
        const uint32_t type_known = import_lanes_equal(type, STT_NOTYPE) | import_lanes_equal(type, STT_OBJECT) | import_lanes_equal(type, STT_FUNC) |
                                    import_lanes_equal(type, STT_TLS) | import_lanes_equal(type, STT_GNU_IFUNC) | import_lanes_equal(type, STT_COMMON);
        const uint32_t outside = ~reserved & ~undefined & _mm512_cmpge_epu64_mask(section, _mm512_set1_epi64(sections));
        // A power of two: nonzero, and value & (value - 1) zero.
        const uint32_t aligned = _mm512_test_epi64_mask(value, value) & _mm512_testn_epi64_mask(value, _mm512_sub_epi64(value, _mm512_set1_epi64(1)));
        const uint32_t named = _mm512_test_epi64_mask(name, name) & _mm512_cmplt_epu64_mask(name, _mm512_set1_epi64((long long)names.length));
        const uint32_t malformed = (indirect & (table->extended.length == 0 ? 0xff : 0)) | ~named | outside | (common & ~aligned);
        const uint32_t bad = malformed | ~binding_known | ~type_known | (reserved & ~common & ~absolute) | (common & ~global_binding) | (undefined & unique);
        // The names' lengths and chunk-0 hash rows fused in one pass: every valid table ends with a NUL, and bad == 0 guarantees offset < names.length.
        // Each lane's length, name and first 16 bytes go into their vectors by a masked broadcast: a vector load of
        // what the lanes stored one at a time isn't forwarded, and waits for the stores to retire (buster#4359: the pass
        // went from 227 to 193 µs on 4,097 objects of one global symbol on the 9700X). The arrays are the long names'.
        uint32_t offsets[BUSTER_IMPORT_BATCH];
        uint32_t lengths[BUSTER_IMPORT_BATCH] = { 0 };
        __m128i short_rows[BUSTER_IMPORT_BATCH];
        __m512i rows[BUSTER_IMPORT_BATCH];
        __m512i rows1[BUSTER_IMPORT_BATCH];
        const uint8_t* name_pointers[BUSTER_IMPORT_BATCH];
        __m512i length_vec = _mm512_setzero_si512();
        __m512i words0 = _mm512_setzero_si512();
        __m512i words1 = _mm512_setzero_si512();
        __m512i pointers = _mm512_setzero_si512();
        import_store32_batch(offsets, name);
        uint32_t empty = 0;
        uint32_t has_rows1 = 0;
        uint32_t wide_mask = 0;
        uint32_t max_len = 0;
        // The lanes whose name has an '@'.
        uint32_t versioned = 0;
        for (uint32_t lane = 0; (bad & active) == 0 && lane < n; lane += 1)
        {
            const uint32_t offset = offsets[lane];
            const char* ptr = names.pointer + offset;
            const __mmask8 bit = (__mmask8)(1u << lane);
            name_pointers[lane] = (const uint8_t*)ptr;
            pointers = _mm512_mask_set1_epi64(pointers, bit, (long long)(uintptr_t)ptr);
            const uint64_t remaining = names.length - offset;
            __m512i r0;
            uint64_t nuls0 = 0;
            if (offset <= safe_end)
            {
                r0 = _mm512_loadu_si512(ptr);
                nuls0 = _mm512_testn_epi8_mask(r0, r0);
            }
            else
            {
                const __mmask64 m0 = _bzhi_u64(~0ull, (uint32_t)remaining);
                r0 = _mm512_maskz_loadu_epi8(m0, ptr);
                nuls0 = _mm512_mask_testn_epi8_mask(m0, r0, r0);
            }
            // An '@' before the first NUL: below it, nuls0 - 1 has every bit, and above it only other NULs'.
            uint64_t ats = _mm512_cmpeq_epi8_mask(r0, _mm512_set1_epi8('@')) & (nuls0 - 1);
            uint64_t length = 0;
            if (nuls0 != 0)
            {
                length = _tzcnt_u64(nuls0);
                if (length <= 16)
                {
                    const __m128i s = _mm_maskz_mov_epi8((__mmask16)_bzhi_u32(0xffffu, (uint32_t)length), _mm512_castsi512_si128(r0));
                    short_rows[lane] = s;
                    words0 = _mm512_mask_broadcastq_epi64(words0, bit, s);
                    words1 = _mm512_mask_broadcastq_epi64(words1, bit, _mm_unpackhi_epi64(s, s));
                }
                else
                {
                    rows[lane] = _mm512_maskz_mov_epi8(_bzhi_u64(~0ull, (uint32_t)length), r0);
                    wide_mask |= 1u << lane;
                }
            }
            else
            {
                rows[lane] = r0;
                wide_mask |= 1u << lane;
                uint64_t at = 64;
                uint64_t found_nul = 0;
                while (at < remaining && found_nul == 0)
                {
                    __m512i chunk;
                    if ((uint64_t)offset + at <= safe_end)
                    {
                        chunk = _mm512_loadu_si512(ptr + at);
                        found_nul = _mm512_testn_epi8_mask(chunk, chunk);
                    }
                    else
                    {
                        const uint64_t left = remaining - at;
                        const __mmask64 mk = _bzhi_u64(~0ull, (uint32_t)left);
                        chunk = _mm512_maskz_loadu_epi8(mk, ptr + at);
                        found_nul = _mm512_mask_testn_epi8_mask(mk, chunk, chunk);
                    }
                    ats |= _mm512_cmpeq_epi8_mask(chunk, _mm512_set1_epi8('@')) & (found_nul - 1);
                    if (at == 64)
                    {
                        rows1[lane] = found_nul != 0 ? _mm512_maskz_mov_epi8(_bzhi_u64(~0ull, (uint32_t)_tzcnt_u64(found_nul)), chunk) : chunk;
                        has_rows1 |= 1u << lane;
                    }
                    if (found_nul != 0)
                    {
                        length = at + _tzcnt_u64(found_nul);
                    }
                    else
                    {
                        at += 64;
                    }
                }
                if (found_nul == 0)
                {
                    length = remaining;
                }
            }
            const uint32_t len32 = (uint32_t)(length <= UINT32_MAX ? length : 0);
            lengths[lane] = len32;
            length_vec = _mm512_mask_set1_epi64(length_vec, bit, (long long)len32);
            empty |= (len32 == 0 ? 1u : 0u) << lane;
            versioned |= (ats != 0 ? 1u : 0u) << lane;
            max_len = len32 > max_len ? len32 : max_len;
        }
        result = ((bad | empty) & active) == 0;
        if (result)
        {
            __m512i final_hash;
            if (BUSTER_LIKELY(wide_mask == 0))
            {
                const __m512i mult = _mm512_set1_epi64((long long)BUSTER_LINK_HASH_MULTIPLIER);
                __m512i h = _mm512_xor_si512(_mm512_set1_epi64((long long)BUSTER_LINK_HASH_SEED), length_vec);
                h = _mm512_mullo_epi64(_mm512_xor_si512(h, words0), mult);
                h = _mm512_xor_si512(h, _mm512_srli_epi64(h, 32));
                if (max_len > 8)
                {
                    const __mmask8 gt8 = _mm512_cmpgt_epu64_mask(length_vec, _mm512_set1_epi64(8));
                    __m512i h1 = _mm512_mullo_epi64(_mm512_xor_si512(h, words1), mult);
                    h1 = _mm512_xor_si512(h1, _mm512_srli_epi64(h1, 32));
                    h = _mm512_mask_mov_epi64(h, gt8, h1);
                }
                final_hash = link_hash_finish_vector(h);
            }
            else
            {
                for (uint32_t m = active & ~wide_mask; m != 0; m &= m - 1)
                {
                    const uint32_t lane = (uint32_t)__builtin_ctz(m);
                    rows[lane] = _mm512_zextsi128_si512(short_rows[lane]);
                }
                for (uint32_t lane = n; lane < BUSTER_IMPORT_BATCH; lane += 1)
                {
                    rows[lane] = _mm512_setzero_si512();
                }
                if (has_rows1 != 0)
                {
                    for (uint32_t m = 0xffu & ~has_rows1; m != 0; m &= m - 1)
                    {
                        rows1[(uint32_t)__builtin_ctz(m)] = _mm512_setzero_si512();
                    }
                    final_hash = link_hash_batch_rows2(rows, rows1, length_vec, name_pointers, lengths, n);
                }
                else
                {
                    final_hash = link_hash_batch_rows(rows, length_vec, name_pointers, lengths, n);
                }
            }
            const uint32_t place = at + stored;
            _mm512_mask_storeu_epi64((void*)(symbols->name + place), (__mmask8)active, pointers);
            __m512i indices = _mm512_mask_or_epi64(section, (__mmask8)reserved, section, _mm512_set1_epi64(BUSTER_FOREIGN_SECTION_RESERVED));
            if (object->excluded_count == 1)
            {
                const __mmask8 ordinary = (__mmask8)(active & ~reserved & ~undefined);
                const __mmask8 excl = ordinary & _mm512_cmpeq_epi64_mask(section, _mm512_set1_epi64(object->excluded_section));
                indices = _mm512_mask_set1_epi64(indices, excl, BUSTER_FOREIGN_SECTION_EXCLUDED);
            }
            else if (object->excluded_count > 1)
            {
                uint32_t secs[BUSTER_IMPORT_BATCH];
                import_store32_batch(secs, section);
                uint32_t excl = 0;
                for (uint32_t m = active & ~reserved & ~undefined; m != 0; m &= m - 1)
                {
                    const uint32_t lane = (uint32_t)__builtin_ctz(m);
                    const uint32_t s = secs[lane];
                    excl |= ((uint32_t)(object->excluded_bits[s >> 3] >> (s & 7)) & 1u) << lane;
                }
                indices = _mm512_mask_set1_epi64(indices, (__mmask8)excl, BUSTER_FOREIGN_SECTION_EXCLUDED);
            }
            if (n == BUSTER_IMPORT_BATCH)
            {
                _mm512_storeu_si512(symbols->hash + place, final_hash);
                import_store32_batch(symbols->length + place, length_vec);
                import_store32_batch(symbols->section + place, indices);
                _mm_storel_epi64((__m128i*)(void*)(symbols->info + place), _mm512_cvtepi64_epi8(info));
                _mm_storel_epi64((__m128i*)(void*)(symbols->other + place), _mm512_cvtepi64_epi8(other));
            }
            else
            {
                _mm512_mask_storeu_epi64(symbols->hash + place, (__mmask8)active, final_hash);
                import_store32(symbols->length + place, length_vec, n);
                import_store32(symbols->section + place, indices, n);
                import_store8(symbols->info + place, info, n);
                import_store8(symbols->other + place, other, n);
            }
            const uint32_t defined = active & ~reserved & ~undefined;
            const uint32_t in_unallocated = defined & _mm512_cmpge_epu64_mask(section, unallocated_first) & _mm512_cmple_epu64_mask(section, unallocated_last);
            rare |= in_unallocated != 0 ? BUSTER_FOREIGN_RARE_UNALLOCATED : 0;
            rare |= (versioned & ~undefined) != 0 ? BUSTER_FOREIGN_RARE_VERSIONED : 0;
            // Only a name with an '@' and, under --wrap, an undefined one have anything to do here.
            for (uint32_t left = versioned | (command->wrap_count != 0 ? active & undefined : 0); result && left != 0; left &= left - 1)
            {
                const uint32_t k = (uint32_t)__builtin_ctz(left);
                const bool own_version = (versioned >> k & 1) != 0 && foreign_version_symbol(foreign, object, symbols, place + k, index + k, lane);
                // --wrap renames an undefined reference, as the exact path's does (#5034): a __wrap_ copy
                // into the names arena, a __real_ suffix into the borrowed string.
                if (!own_version && symbols->section[place + k] == SHN_UNDEF && command->wrap_count != 0)
                {
                    uint32_t effective_length = symbols->length[place + k];
                    const uint8_t* effective = foreign_wrap_name(command, object, symbols->name[place + k], effective_length, SHN_UNDEF, names_arena, &effective_length);
                    if (effective == 0)
                    {
                        *failure = import_fail(IMPORT_ERROR_MEMORY,
                                               (uint64_t)(table->entries.pointer - object->elf.bytes.pointer) + (uint64_t)(index + k) * sizeof(Elf64_Sym));
                        failure->symbol = index + k;
                        result = false;
                    }
                    else
                    {
                        symbols->name[place + k] = effective;
                        symbols->length[place + k] = effective_length;
                        symbols->hash[place + k] = link_hash(effective, effective_length);
                    }
                }
            }
            stored += n;
        }
        else
        {
            *failure = foreign_symbols_refusal(object, index, n, malformed, bad, names, offsets);
        }
    }
    if (BUSTER_UNLIKELY(rare != 0))
    {
        __atomic_fetch_or(&object->rare, (uint8_t)rare, __ATOMIC_RELAXED);
    }
    return result;
}

// A library's references [first, first + count), into the round's columns from `at`: each undefined, weak or not,
// with its name where the library's string table has it. A scalar loop on both paths: a library refers to tens of
// names (libc.so.6 to 21 of the loader's), against the thousands of global symbols the objects have.
static void foreign_library_symbols(const ForeignLibrary* library, uint32_t first, uint32_t count, uint32_t at, ForeignSymbols* symbols)
{
    const ImportReferences* references = &library->library.references;
    for (uint32_t k = 0; k < count; k += 1)
    {
        const uint32_t reference = first + k;
        symbols->name[at + k] = references->name[reference];
        symbols->length[at + k] = references->length[reference];
        symbols->hash[at + k] = references->hash[reference];
        symbols->section[at + k] = SHN_UNDEF;
        symbols->info[at + k] = ELF64_ST_INFO(references->weak[reference] != 0 ? STB_WEAK : STB_GLOBAL, STT_NOTYPE);
        symbols->other[at + k] = STV_DEFAULT;
    }
}

// The object of round `round` that holds global symbol `symbol`: the last whose global_begin is at most it (an object
// without globals begins where the next does, so the last such holds it).
static uint32_t foreign_round_object(const Foreign* foreign, const ForeignRound* round, uint64_t symbol)
{
    uint32_t low = round->first_object;
    uint32_t high = round->end_object;
    while (high - low > 1)
    {
        const uint32_t middle = low + (high - low) / 2;
        if (foreign->objects[middle].global_begin <= symbol)
        {
            low = middle;
        }
        else
        {
            high = middle;
        }
    }
    return low;
}

// A lane's part of a round's global symbols, [begin, end) by place in the round, across objects' boundaries: each
// object's stretch by the path's way, which reports a failure.
static void foreign_fill_symbols(Foreign* foreign, ForeignRound* round, uint64_t begin, uint64_t end, ForeignLane* lane)
{
    uint64_t place = begin;
    uint32_t id = place < end ? foreign_round_object(foreign, round, round->first_symbol + place) : round->end_object;
    bool failed = false;
    for (; !failed && place < end && id < round->end_object; id += 1)
    {
        ForeignObject* object = &foreign->objects[id];
        const uint64_t object_end = (uint64_t)object->global_begin + object->global_count - round->first_symbol;
        const uint64_t stretch_end = object_end < end ? object_end : end;
        if (id != 0 && place < stretch_end && object->library != 0)
        {
            foreign_library_symbols(&foreign->libraries[object->library - 1], (uint32_t)(round->first_symbol + place - object->global_begin), (uint32_t)(stretch_end - place),
                                    (uint32_t)place, &round->symbols);
        }
        else if (id != 0 && place < stretch_end)
        {
            const uint32_t index = object->first_global + (uint32_t)(round->first_symbol + place - object->global_begin);
            const uint32_t count = (uint32_t)(stretch_end - place);
            ImportResult read;
            failed = !foreign_symbols_vector(foreign, object, index, count, (uint32_t)place, &round->symbols, lane, &read);
            if (failed)
            {
                foreign_fail(lane, foreign_import_failure(read, object->position, object->input, object->member));
            }
        }
        place = stretch_end > place ? stretch_end : place;
    }
}

// An object's COMDAT groups (import_vector_groups on vector path, import_object_groups otherwise), into the round's
// group columns from its place: each one's signature, its batched link_hash, and its object.
static void foreign_object_groups(Foreign* foreign, ForeignRound* round, uint32_t id, ForeignLane* lane)
{
    ForeignObject* object = &foreign->objects[id];
    ImportObject imported = { 0 };
    ForeignGroups* groups = &round->groups;
    const uint32_t first_at = object->group_begin - round->first_group;
    uint8_t stack_hashed[512];
    Scratch scratch = { 0 };
    uint8_t* hashed = object->group_count <= BUSTER_ARRAY_LENGTH(stack_hashed) ? stack_hashed : 0;
    if (hashed == 0)
    {
        scratch = scratch_begin(0);
        hashed = BUSTER_ARENA_PUSH_ARRAY(scratch.arena, uint8_t, object->group_count);
    }
    const ImportGroupGlobalCache global_cache = {
        .names = object->global_count != 0 ? round->symbols.name + (object->global_begin - round->first_symbol) : 0,
        .lengths = object->global_count != 0 ? round->symbols.length + (object->global_begin - round->first_symbol) : 0,
        .hashes = object->global_count != 0 ? round->symbols.hash + (object->global_begin - round->first_symbol) : 0,
        .first_global = object->first_global,
        .count = object->global_count,
    };
    const bool use_vector = object->group_headers != 0;
    const ImportResult read = hashed == 0 ? import_fail(IMPORT_ERROR_MEMORY, 0) :
                              use_vector  ? import_vector_groups_cached(&object->elf, &object->symbols, object->group_headers, object->group_count,
                                                                        object->group_member_words, object->shf_group_bits,
                                                                        global_cache.names != 0 ? &global_cache : 0,
                                                                        &imported, groups->hash + first_at, hashed, &lane->arena) :
                                            import_object_groups(&object->elf, &object->symbols, &imported, &lane->arena);
    if (read.error != IMPORT_ERROR_NONE || imported.group_count != object->group_count)
    {
        foreign_fail(lane, foreign_import_failure(read, object->position, object->input, object->member));
    }
    else
    {
        object->group_list = imported.groups;
        object->group_sections = imported.group_sections;
        uint32_t unhashed = 0;
        for (uint32_t g = 0; g < object->group_count; g += 1)
        {
            const uint32_t at = first_at + g;
            const String8 signature = imported.groups[g].signature;
            groups->signature[at] = (const uint8_t*)signature.pointer;
            groups->length[at] = (uint32_t)signature.length;
            groups->object[at] = id;
            groups->kept[at] = 0;
            if (!use_vector || hashed[g] == 0)
            {
                unhashed += 1;
            }
        }
        if (object->group_count != 0 && unhashed != 0)
        {
            if (unhashed == object->group_count)
            {
                link_hash_names(groups->signature + first_at, groups->length + first_at, object->group_count, groups->hash + first_at);
            }
            else
            {
                for (uint32_t g = 0; g < object->group_count; g += 1)
                {
                    if (hashed[g] == 0)
                    {
                        const uint32_t at = first_at + g;
                        groups->hash[at] = link_hash(groups->signature[at], groups->length[at]);
                    }
                }
            }
        }
        // A group without GRP_COMDAT is never deduplicated (buster#5048): mix its place into its hash, so its record
        // wins its own entry and the group is kept whole, whatever signature another input's group carries.
        for (uint32_t g = 0; g < object->group_count; g += 1)
        {
            if (!imported.groups[g].comdat)
            {
                groups->hash[first_at + g] ^= 0x9e3779b97f4a7c15ULL * ((uint64_t)id + 1) ^ 0xbf58476d1ce4e5b9ULL * ((uint64_t)g + 1);
            }
        }
    }
    if (scratch.arena != 0)
    {
        scratch_end(scratch);
    }
}

// The partitions, by how many records the link could have: round 0's, counted, and a symbol for each entry of the
// archives' indices, each a global definition a member could bring (the references it brings too are left out, as
// the members a link leaves are): about BUSTER_FOREIGN_PARTITION_RECORDS each (or the command's partition_records),
// from 1 to 2^BUSTER_FOREIGN_MAX_PARTITION_BITS. They depend on the input, never on the lanes (rule 5).
#define BUSTER_FOREIGN_PARTITION_RECORDS 8192
#define BUSTER_FOREIGN_MAX_PARTITION_BITS 12

// Lane 0, once round 0's headers have counted its records: the partitions, their tables and the lanes' counts of them.
static bool foreign_partitions(Foreign* foreign, const ForeignRound* round)
{
    uint64_t estimate = (uint64_t)round->symbol_count + round->group_count;
    for (uint32_t a = 0; a < foreign->archive_count; a += 1)
    {
        estimate += foreign->archives[a].whole ? 0 : foreign->archives[a].index.symbol_count;
    }
    uint32_t bits = 0;
    const uint64_t target = foreign->command->partition_records != 0 ? foreign->command->partition_records : BUSTER_FOREIGN_PARTITION_RECORDS;
    while (bits < BUSTER_FOREIGN_MAX_PARTITION_BITS && (target << bits) < estimate)
    {
        bits += 1;
    }
    if (foreign->command->partition_records == 0 && estimate >= 16384 && bits < 4)
    {
        bits = 4;
    }
    foreign->partition_bits = bits;
    foreign->partition_count = 1u << bits;
    const uint32_t partitions = foreign->partition_count;
    foreign->counts = BUSTER_ARENA_PUSH_ARRAY(&foreign->arena, uint32_t, (uint64_t)foreign->lanes * partitions);
    foreign->tables = BUSTER_ARENA_PUSH_ARRAY(&foreign->arena, ForeignTable, partitions);
    const bool result = foreign->counts != 0 && foreign->tables != 0;
    if (result)
    {
        memset(foreign->tables, 0, partitions * sizeof(ForeignTable));
    }
    return result;
}

// Lane 0: a round's columns and records, for its counted symbols and groups, and object 0's symbols in round 0.
static bool foreign_round_columns(Foreign* foreign, ForeignRound* round)
{
    Arena* arena = &foreign->arena;
    const uint64_t symbols = round->symbol_count;
    const uint64_t groups = round->group_count;
    ForeignSymbols* columns = &round->symbols;
    columns->name = BUSTER_ARENA_PUSH_ARRAY(arena, const uint8_t*, symbols + 1);
    columns->length = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, symbols + 1);
    columns->hash = BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, symbols + 1);
    columns->section = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, symbols + 1);
    columns->info = BUSTER_ARENA_PUSH_ARRAY(arena, uint8_t, symbols + 1);
    columns->other = BUSTER_ARENA_PUSH_ARRAY(arena, uint8_t, symbols + 1);
    columns->name_id = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, symbols + 1);
    ForeignGroups* group_columns = &round->groups;
    group_columns->signature = BUSTER_ARENA_PUSH_ARRAY(arena, const uint8_t*, groups + 1);
    group_columns->length = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, groups + 1);
    group_columns->hash = BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, groups + 1);
    group_columns->object = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, groups + 1);
    group_columns->kept = BUSTER_ARENA_PUSH_ARRAY(arena, uint8_t, groups + 1);
    round->records = BUSTER_ARENA_PUSH_ARRAY(arena, ForeignRecord, symbols + groups + 1);
    round->partition_begin = BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, (uint64_t)foreign->partition_count + 1);
    const uint64_t lane_partitions = (uint64_t)foreign->lanes * foreign->partition_count;
    round->lane_partition_begin = BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, lane_partitions + 1);
    round->lane_partition_count = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, lane_partitions + 1);
    bool result = columns->name != 0 && columns->length != 0 && columns->hash != 0 && columns->section != 0 &&
                  columns->info != 0 && columns->other != 0 && columns->name_id != 0 && group_columns->signature != 0 && group_columns->length != 0 &&
                  group_columns->hash != 0 && group_columns->object != 0 && group_columns->kept != 0 && round->records != 0 && round->partition_begin != 0 &&
                  round->lane_partition_begin != 0 && round->lane_partition_count != 0;
    const ForeignCommand* command = foreign->command;
    for (uint32_t u = 0; result && round->first_object == 0 && u < command->undefined_count + foreign->script_undefined_count; u += 1)
    {
        const String8 name = u < command->undefined_count ? command->undefined[u] : foreign->script_undefined[u - command->undefined_count];
        uint8_t* copy = arena_push(arena, name.length + 1, 1);
        if (copy == 0)
        {
            result = false;
        }
        else
        {
            if (name.length != 0)
            {
                memcpy(copy, name.pointer, name.length);
            }
            copy[name.length] = 0;
            columns->name[u] = copy;
            columns->length[u] = (uint32_t)name.length;
            const uint8_t* at = memchr(copy, '@', name.length);
            const uint32_t base = at != 0 ? (uint32_t)(at - copy) : 0;
            const bool versioned = base != 0 && base + 1 < name.length && copy[base + 1] != '@';
            columns->hash[u] = versioned ? foreign_versioned_hash(copy, base, (uint32_t)name.length) : link_hash(copy, name.length);
            foreign->names.versioned = foreign->names.versioned || versioned;
            columns->section[u] = SHN_UNDEF;
            const bool weak = u < command->undefined_count && u >= command->undefined_count - command->undefined_weak_count;
            columns->info[u] = ELF64_ST_INFO(weak ? STB_WEAK : STB_GLOBAL, STT_NOTYPE);
            columns->other[u] = STV_DEFAULT;
        }
    }
    return result;
}

// Step 2 for round `round`'s objects: their headers, then (after a sync) their places, the round's columns (lane 0),
// and after another their symbols and groups. Every lane places every object of the round and writes its own objects'
// places: the symbols after the rounds' before, and the groups likewise.
static void foreign_parse(Foreign* foreign, uint32_t index, ForeignLane* lane)
{
    uint64_t start = foreign_now();
    ForeignRound* round = &foreign->rounds[index];
    const uint32_t first_object = round->first_object;
    const uint32_t end_object = round->end_object;
    const uint32_t round_objects = end_object - first_object;
    Range64 objects = lane_range(round_objects);
    if (index == 0 && lane_count() > 1 && round_objects > 1)
    {
        Scratch scratch = scratch_begin(&lane->arena);
        uint64_t* costs = BUSTER_ARENA_PUSH_ARRAY(scratch.arena, uint64_t, round_objects);
        if (costs != 0)
        {
            uint64_t sum = 0;
            for (uint32_t i = 0; i < round_objects; i += 1)
            {
                const ForeignObject* object = &foreign->objects[first_object + i];
                uint64_t size = 0;
                if (object->input < foreign->input_count && object->library == 0)
                {
                    const ForeignInput* input = &foreign->inputs[object->input];
                    if (object->member == 0)
                    {
                        size = input->bytes.length;
                    }
                    else if (input->kind == FOREIGN_KIND_ARCHIVE)
                    {
                        const ForeignArchive* archive = &foreign->archives[input->item];
                        if (archive->whole && !archive->thin)
                        {
                            size = archive->members[object->member - 1].bytes.length;
                        }
                    }
                }
                sum += size + 4096;
                costs[i] = sum;
            }
            objects = lane_range_by_cost(costs, round_objects);
        }
        scratch_end(scratch);
    }
    for (uint64_t i = objects.begin; i < objects.end; i += 1)
    {
        const uint32_t id = first_object + (uint32_t)i;
        foreign_prefetch_objects(foreign, id, first_object + (uint32_t)objects.end);
        if (id != 0)
        {
            foreign_object_headers(foreign, id, lane);
        }
    }
    start = foreign_time(lane, FOREIGN_PHASE_HEADERS, start);
    lane_sync();
    const bool failed = foreign_failed(foreign);
    const ForeignRound* previous = index != 0 ? &foreign->rounds[index - 1] : 0;
    const uint64_t first_symbol = previous != 0 ? (uint64_t)previous->first_symbol + previous->symbol_count : 0;
    const uint64_t first_group = previous != 0 ? (uint64_t)previous->first_group + previous->group_count : 0;
    uint64_t global = first_symbol;
    uint64_t group = first_group;
    for (uint32_t id = first_object; !failed && id < end_object; id += 1)
    {
        ForeignObject* object = &foreign->objects[id];
        const bool mine = id - first_object >= objects.begin && id - first_object < objects.end;
        if (mine)
        {
            object->global_begin = (uint32_t)global;
            object->group_begin = (uint32_t)group;
        }
        global += object->global_count;
        group += object->group_count;
    }
    if (!failed && (global >= 0x7fffffffu || group >= UINT32_MAX))
    {
        foreign_fail(lane, foreign_failure(FOREIGN_ERROR_UNSUPPORTED, 0, 0, 0));
    }
    else if (!failed && lane_index() == 0)
    {
        round->first_symbol = (uint32_t)first_symbol;
        round->symbol_count = (uint32_t)(global - first_symbol);
        round->first_group = (uint32_t)first_group;
        round->group_count = (uint32_t)(group - first_group);
        foreign->has_groups = foreign->has_groups || round->group_count != 0;
        if ((index == 0 && !foreign_partitions(foreign, round)) || !foreign_round_columns(foreign, round))
        {
            foreign_fail(lane, foreign_failure(FOREIGN_ERROR_MEMORY, 0, 0, 0));
        }
    }
    lane_sync();
    if (!foreign_failed(foreign))
    {
        // Object 0's symbols, the command line's, are lane 0's.
        const uint64_t begin = index == 0 ? foreign->objects[0].global_count : 0;
        const Range64 symbols = lane_range(round->symbol_count - begin);
        foreign_fill_symbols(foreign, round, begin + symbols.begin, begin + symbols.end, lane);
        if (round->group_count != 0)
        {
            lane_sync();
        }
        if (!foreign_failed(foreign))
        {
            for (uint64_t i = objects.begin; i < objects.end; i += 1)
            {
                const uint32_t id = first_object + (uint32_t)i;
                if (id != 0 && foreign->objects[id].group_count != 0)
                {
                    foreign_object_groups(foreign, round, id, lane);
                }
            }
        }
    }
    start = foreign_time(lane, FOREIGN_PHASE_SYMBOLS, start);
    BUSTER_UNUSED(start);
    lane_sync();
}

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

static uint32_t foreign_partition(const Foreign* foreign, uint64_t hash)
{
    return foreign->partition_bits == 0 ? 0 : (uint32_t)(hash >> (64 - foreign->partition_bits));
}

static uint32_t foreign_tag(ForeignClass class, uint8_t other, uint32_t object)
{
    return (uint32_t)class | (uint32_t)(other & 0x03) << BUSTER_FOREIGN_TAG_VISIBILITY_SHIFT | object << BUSTER_FOREIGN_TAG_OBJECT_SHIFT;
}

// The tag's bits that its object decides: its id, and BUSTER_FOREIGN_TAG_LIBRARY for a library's object of references.
static uint32_t foreign_object_tag(const Foreign* foreign, uint32_t object)
{
    return object << BUSTER_FOREIGN_TAG_OBJECT_SHIFT | (foreign->objects[object].library != 0 ? BUSTER_FOREIGN_TAG_LIBRARY : 0);
}

// The record of the round's symbol at place `at`, of `object`: the exact path's.
static ForeignRecord foreign_symbol_record(const Foreign* foreign, const ForeignRound* round, uint32_t at, uint32_t object)
{
    const ForeignSymbols* symbols = &round->symbols;
    const bool mark = symbols->section[at] == SHN_UNDEF ? ELF64_ST_TYPE(symbols->info[at]) == STT_TLS : (symbols->other[at] & BUSTER_FOREIGN_OTHER_VERSIONED) != 0;
    const ForeignRecord result = {
        .hash = symbols->hash[at],
        .name = symbols->name[at],
        .length = symbols->length[at],
        .item = at,
        .tag = foreign_tag(foreign_class(symbols->info[at], symbols->section[at]), symbols->other[at], 0) | foreign_object_tag(foreign, object) | (mark ? BUSTER_FOREIGN_TAG_MARK : 0),
        .section = symbols->section[at],
    };
    return result;
}

static ForeignRecord foreign_group_record(const ForeignRound* round, uint32_t at)
{
    const ForeignRecord result = {
        .hash = round->groups.hash[at] ^ BUSTER_FOREIGN_GROUP_SALT,
        .name = round->groups.signature[at],
        .length = round->groups.length[at],
        .item = at,
        .tag = foreign_tag(FOREIGN_CLASS_GROUP, 0, round->groups.object[at]),
        .section = 0,
    };
    return result;
}

// Up to eight records of `object`'s symbols from place `at`, `count` of them, in order two to a vector of `pairs` (record
// 2k in pair k's low half, 2k + 1 in its high half), and their partitions: foreign_class's classes as masks, the tags in
// vectors, and the records' four words each (the hash, the name, the length and the item, the tag and the section) put
// together by a transpose: unpacks of the words' vectors in pairs, two-input permutes of their 128-bit chunks, then the
// halves.
static void foreign_records_vector(const Foreign* foreign, const ForeignRound* round, uint32_t at, uint32_t count, uint32_t object, __m512i* pairs, uint32_t* partitions)
{
    const ForeignSymbols* symbols = &round->symbols;
    const __mmask8 loaded = (__mmask8)import_lane_mask(count);
    const __m512i hash = _mm512_maskz_loadu_epi64(loaded, symbols->hash + at);
    const __m512i name = _mm512_maskz_loadu_epi64(loaded, symbols->name + at);
    const __m512i length = _mm512_cvtepu32_epi64(_mm256_maskz_loadu_epi32(loaded, symbols->length + at));
    const __m512i section = _mm512_cvtepu32_epi64(_mm256_maskz_loadu_epi32(loaded, symbols->section + at));
    const __m512i info = _mm512_cvtepu8_epi64(_mm_maskz_loadu_epi8(loaded, symbols->info + at));
    const __m512i other = _mm512_cvtepu8_epi64(_mm_maskz_loadu_epi8(loaded, symbols->other + at));
    const __m512i binding = _mm512_srli_epi64(info, 4);
    const uint32_t undefined = _mm512_testn_epi64_mask(section, section);
    const uint32_t common = import_lanes_equal(section, BUSTER_FOREIGN_SECTION_COMMON);
    const uint32_t weak = import_lanes_equal(binding, STB_WEAK);
    const uint32_t global = import_lanes_equal(binding, STB_GLOBAL);
    // FOREIGN_CLASS_STRONG is 0: a definition with a global binding.
    __m512i class = _mm512_maskz_mov_epi64((__mmask8)(~undefined & ~common & ~global), _mm512_set1_epi64(FOREIGN_CLASS_WEAK));
    class = _mm512_mask_mov_epi64(class, (__mmask8)common, _mm512_set1_epi64(FOREIGN_CLASS_COMMON));
    class = _mm512_mask_mov_epi64(class, (__mmask8)(undefined & ~weak), _mm512_set1_epi64(FOREIGN_CLASS_REFERENCE));
    class = _mm512_mask_mov_epi64(class, (__mmask8)(undefined & weak), _mm512_set1_epi64(FOREIGN_CLASS_WEAK_REFERENCE));
    const uint32_t excluded = import_lanes_equal(section, BUSTER_FOREIGN_SECTION_EXCLUDED);
    class = _mm512_mask_mov_epi64(class, (__mmask8)(excluded & global), _mm512_set1_epi64(FOREIGN_CLASS_EXCLUDED));
    class = _mm512_mask_mov_epi64(class, (__mmask8)(excluded & ~global), _mm512_set1_epi64(FOREIGN_CLASS_EXCLUDED_WEAK));
    const __m512i visibility = _mm512_slli_epi64(_mm512_and_si512(other, _mm512_set1_epi64(0x03)), BUSTER_FOREIGN_TAG_VISIBILITY_SHIFT);
    const uint32_t tls = import_lanes_equal(_mm512_and_si512(info, _mm512_set1_epi64(0x0f)), STT_TLS);
    // A definition's bit from its st_other, and a reference's from its type.
    const __m512i mark = _mm512_mask_and_epi64(_mm512_maskz_set1_epi64((__mmask8)tls, BUSTER_FOREIGN_TAG_MARK), (__mmask8)~undefined, other,
                                               _mm512_set1_epi64(BUSTER_FOREIGN_OTHER_VERSIONED));
    const __m512i tag = _mm512_or_si512(_mm512_ternarylogic_epi64(class, visibility, mark, 0xfe), _mm512_set1_epi64((long long)foreign_object_tag(foreign, object)));
    const __m512i item = _mm512_add_epi64(_mm512_set_epi64(7, 6, 5, 4, 3, 2, 1, 0), _mm512_set1_epi64(at));
    // The records' third and fourth words: the length below the item, and the tag below the section.
    const __m512i third = _mm512_or_si512(length, _mm512_slli_epi64(item, 32));
    const __m512i fourth = _mm512_or_si512(tag, _mm512_slli_epi64(section, 32));
    // Each 128-bit chunk k of these holds lane 2k's two words (low) or lane 2k + 1's (high).
    const __m512i first_low = _mm512_unpacklo_epi64(hash, name);
    const __m512i first_high = _mm512_unpackhi_epi64(hash, name);
    const __m512i second_low = _mm512_unpacklo_epi64(third, fourth);
    const __m512i second_high = _mm512_unpackhi_epi64(third, fourth);
    // Chunks 0 and 1 of each pair, then 2 and 3, the first's and the second's alternating.
    const __m512i front = _mm512_set_epi64(11, 10, 3, 2, 9, 8, 1, 0);
    const __m512i back = _mm512_set_epi64(15, 14, 7, 6, 13, 12, 5, 4);
    const __m512i low_front = _mm512_permutex2var_epi64(first_low, front, second_low);
    const __m512i high_front = _mm512_permutex2var_epi64(first_high, front, second_high);
    const __m512i low_back = _mm512_permutex2var_epi64(first_low, back, second_low);
    const __m512i high_back = _mm512_permutex2var_epi64(first_high, back, second_high);
    pairs[0] = _mm512_shuffle_i64x2(low_front, high_front, 0x44);
    pairs[1] = _mm512_shuffle_i64x2(low_front, high_front, 0xee);
    pairs[2] = _mm512_shuffle_i64x2(low_back, high_back, 0x44);
    pairs[3] = _mm512_shuffle_i64x2(low_back, high_back, 0xee);
    const __m512i partition = foreign->partition_bits == 0 ? _mm512_setzero_si512() : _mm512_srli_epi64(hash, 64 - foreign->partition_bits);
    import_store32_batch(partitions, partition);
}

// The round's items [begin, end), its symbols then its groups, counted per partition: a histogram of their hashes' top
// bits, a load and an increment each, on both paths, since the increments are the work and they are scalar either way.
static void foreign_count_items(const Foreign* foreign, const ForeignRound* round, uint64_t begin, uint64_t end, uint32_t* counts)
{
    const uint64_t symbols = round->symbol_count;
    const uint64_t symbol_end = end < symbols ? end : symbols;
    const uint32_t bits = foreign->partition_bits;
    if (bits == 0)
    {
        counts[0] += (uint32_t)(end - begin);
    }
    else
    {
        const uint32_t shift = 64 - bits;
        const uint64_t* hashes = round->symbols.hash;
        if (foreign->partition_count <= 128 && symbol_end > begin && symbol_end - begin >= 256)
        {
            uint32_t c0[128] = { 0 };
            uint32_t c1[128] = { 0 };
            uint64_t item = begin;
            for (; item + 2 <= symbol_end; item += 2)
            {
                c0[hashes[item + 0] >> shift] += 1;
                c1[hashes[item + 1] >> shift] += 1;
            }
            if (item < symbol_end)
            {
                c0[hashes[item] >> shift] += 1;
            }
            const uint32_t part_count = foreign->partition_count;
            for (uint32_t p = 0; p < part_count; p += 1)
            {
                counts[p] += c0[p] + c1[p];
            }
        }
        else
        {
            for (uint64_t item = begin; item < symbol_end; item += 1)
            {
                counts[hashes[item] >> shift] += 1;
            }
        }
        for (uint64_t item = begin > symbols ? begin : symbols; item < end; item += 1)
        {
            counts[(round->groups.hash[item - symbols] ^ BUSTER_FOREIGN_GROUP_SALT) >> shift] += 1;
        }
    }
}

// One record into the exchange, at its partition's next place, which moves on.
static void foreign_place_record(ForeignRecord* records, uint64_t* next, ForeignRecord record, uint32_t partition)
{
    records[next[partition]] = record;
    next[partition] += 1;
}

// A pair's two records into the exchange, each at its partition's next place, straight from the register: a batch
// stored to memory and copied a record at a time read each record back from a store twice its size.
static void foreign_place_pair(ForeignRecord* records, uint64_t* next, __m512i pair, uint32_t low, uint32_t high)
{
    _mm256_storeu_si256((__m256i*)(records + next[low]), _mm512_castsi512_si256(pair));
    next[low] += 1;
    _mm256_storeu_si256((__m256i*)(records + next[high]), _mm512_extracti64x4_epi64(pair, 1));
    next[high] += 1;
}

// The round's items [begin, end), its symbols then its groups, stored directly into the exchange.
static void foreign_exchange_items_direct(const Foreign* foreign, ForeignRound* round, uint64_t begin, uint64_t end, uint64_t* next)
{
    const uint64_t symbols = round->symbol_count;
    const uint64_t symbol_end = end < symbols ? end : symbols;
    uint64_t item = begin;
    uint32_t object = item < symbol_end ? foreign_round_object(foreign, round, round->first_symbol + item) : round->end_object;
    while (item < symbol_end)
    {
        const ForeignObject* holder = &foreign->objects[object];
        const uint64_t object_end = (uint64_t)holder->global_begin + holder->global_count - round->first_symbol;
        const uint64_t stretch = object_end < symbol_end ? object_end : symbol_end;
        while (item + BUSTER_IMPORT_BATCH <= stretch)
        {
            __m512i pairs[4];
            uint32_t partitions[BUSTER_IMPORT_BATCH];
            foreign_records_vector(foreign, round, (uint32_t)item, BUSTER_IMPORT_BATCH, object, pairs, partitions);
            foreign_place_pair(round->records, next, pairs[0], partitions[0], partitions[1]);
            foreign_place_pair(round->records, next, pairs[1], partitions[2], partitions[3]);
            foreign_place_pair(round->records, next, pairs[2], partitions[4], partitions[5]);
            foreign_place_pair(round->records, next, pairs[3], partitions[6], partitions[7]);
            item += BUSTER_IMPORT_BATCH;
        }
        // An object's last few symbols (less than a batch): placed one at a time — building eight
        // records in vectors and copying them through memory costs more than placing a handful.
        for (; item < stretch; item += 1)
        {
            const ForeignRecord record = foreign_symbol_record(foreign, round, (uint32_t)item, object);
            const uint32_t partition = foreign_partition(foreign, record.hash);
            foreign_place_record(round->records, next, record, partition);
        }
        object += 1;
    }
    for (item = item > symbols ? item : symbols; item < end; item += 1)
    {
        const ForeignRecord record = foreign_group_record(round, (uint32_t)(item - symbols));
        const uint32_t partition = foreign_partition(foreign, record.hash);
        foreign_place_record(round->records, next, record, partition);
    }
}

// The round's records into their partitions: count, place, fill.
static void foreign_exchange(Foreign* foreign, uint32_t index, ForeignLane* lane)
{
    uint64_t start = foreign_now();
    ForeignRound* round = &foreign->rounds[index];
    const uint32_t partitions = foreign->partition_count;
    const uint32_t lanes = lane_count();
    const uint32_t me = lane_index();
    const Range64 mine = lane_range((uint64_t)round->symbol_count + round->group_count);
    uint32_t* counts = foreign->counts + (uint64_t)me * partitions;
    memset(counts, 0, partitions * sizeof(uint32_t));
    foreign_count_items(foreign, round, mine.begin, mine.end, counts);
    lane_sync();
    Scratch scratch = scratch_begin(&lane->arena);
    uint64_t* next = BUSTER_ARENA_PUSH_ARRAY(scratch.arena, uint64_t, partitions + 1);
    const Range64 written = lane_range(partitions + 1);
    uint64_t offset = 0;
    if (lanes == 1)
    {
        for (uint32_t p = 0; next != 0 && p < partitions; p += 1)
        {
            const uint32_t count = counts[p];
            round->partition_begin[p] = offset;
            next[p] = offset;
            round->lane_partition_begin[p] = offset;
            round->lane_partition_count[p] = count;
            offset += count;
        }
    }
    else
    {
        for (uint32_t p = 0; next != 0 && p < partitions; p += 1)
        {
            if (p >= written.begin && p < written.end)
            {
                round->partition_begin[p] = offset;
            }
            for (uint32_t l = 0; l < lanes; l += 1)
            {
                const uint32_t count = foreign->counts[(uint64_t)l * partitions + p];
                if (l == me)
                {
                    next[p] = offset;
                    round->lane_partition_begin[(uint64_t)me * partitions + p] = offset;
                    round->lane_partition_count[(uint64_t)me * partitions + p] = count;
                }
                offset += count;
            }
        }
    }
    if (next == 0)
    {
        foreign_fail(lane, foreign_failure(FOREIGN_ERROR_MEMORY, 0, 0, 0));
    }
    else
    {
        // The lane whose range holds the last bound writes it; lanes with empty ranges past the end don't.
        if (written.begin < written.end && written.end == partitions + 1)
        {
            round->partition_begin[partitions] = offset;
        }
        // Records go straight to their partitions: staging them in L1 slots first (a store, a load
        // back and a second store per record) lost to the direct exchange on the 9700X at every
        // large shape, at one lane and at four (#5000's gate).
        foreign_exchange_items_direct(foreign, round, mine.begin, mine.end, next);
    }
    scratch_end(scratch);
    start = foreign_time(lane, FOREIGN_PHASE_EXCHANGE, start);
    BUSTER_UNUSED(start);
    lane_sync();
}

// ---------------------------------------------------------------------------------------------------------------------
// Resolution (step 3) and archive members (step 4)
//
// Each lane owns a range of the partitions (lane_range: the same in every round, so that a partition's tables stay with
// its lane) and takes each round's records of them, which come from every lane in input order. A name's entry keeps
// what loading needs (ForeignEntry): its earliest strong reference, definition and common symbol by position, the most
// constraining visibility, once a round touched it with a strong reference before every definition the archive member
// that defines it first before them (by position: the first archive in link order whose index has it, and its lowest
// member among the entries there), and once a decision or the winners need it, the first shared library that exports
// it. A decision needs only the libraries
// before the member and the reference: a link whose first object refers to every name of an archive after it (the
// benchmark's members kind) would otherwise look each name up in every library after it too, three lookups for the
// archive's one. A group signature's entry keeps its earliest group by position. The tables add names in the order of
// their first records, and each record's entry takes its length's place in the record (foreign_fold), where the groups
// and the winners find it.
//
// Then each entry the round touched decides whether its first member must be loaded: as lld and mold decide where GNU
// ld's result depends on the archives' order, and so as GNU ld does where it doesn't (an archive after the inputs that
// need it). The member loads if a strong reference refers to the name and both the member and the earliest strong
// reference come before the name's earliest definition, which a shared library's export is too when every symbol of
// the name has default visibility (GNU ld and lld bind no other to a shared library). A definition after the reference
// doesn't stop it: GNU ld loads the member that an archive between the two offers. A weak reference loads nothing.
// As GNU ld does, a common symbol with no strong definition loads the first member after it, in index order, that
// defines the name as global data (STB_GLOBAL or GNU_UNIQUE, not a function, not common); lld loads nothing for a
// common symbol, and mold any member that defines it. A library under --as-needed is needed once a regular object's
// strong reference with default visibility finds the name undefined before it: the first such library after the
// reference that exports the name, before the name's earliest definition and the member that loads for it, unless a
// needed library before the reference exports it already (foreign_needed_library, as GNU ld decides it left to right).
// A shared library's own references don't count, as lld takes them and as GNU ld does for a library in the referring
// one's DT_NEEDED list (libc.so.6's references to the loader that libc.so's script names as needed). Each lane lists the members
// and libraries it needs; lane 0 marks the members in their archives' bitsets after a sync, and the next round loads
// those not loaded before and the newly needed libraries' references, in position order. Loading only ever adds: a
// member a round loaded stays loaded whatever a later round finds.

#define BUSTER_FOREIGN_ENTRY_ARCHIVES_PROBED 0x01
#define BUSTER_FOREIGN_ENTRY_STRONG_DEFINED 0x02
#define BUSTER_FOREIGN_ENTRY_WEAK_DEFINED 0x04
#define BUSTER_FOREIGN_ENTRY_COMMON 0x08
// A strong reference from a regular object or the command line, not only a shared library's.
#define BUSTER_FOREIGN_ENTRY_REGULAR_REFERENCED 0x10
#define BUSTER_FOREIGN_ENTRY_WEAK_REFERENCED 0x20
#define BUSTER_FOREIGN_ENTRY_DATA_PROBED 0x40
#define BUSTER_FOREIGN_ENTRY_LIBRARIES_PROBED 0x80
// A table starts with room for this many entries, then doubles; its slots are twice its entries.
#define BUSTER_FOREIGN_TABLE_ENTRIES 16

// A visibility's rank by constraint: default, protected, hidden, internal; and back.
static const uint8_t foreign_visibility_ranks[4] = {
    [STV_DEFAULT] = 0,
    [STV_INTERNAL] = 3,
    [STV_HIDDEN] = 2,
    [STV_PROTECTED] = 1,
};

static const uint8_t foreign_rank_visibilities[4] = {
    STV_DEFAULT,
    STV_PROTECTED,
    STV_HIDDEN,
    STV_INTERNAL,
};

static uint64_t foreign_min(uint64_t a, uint64_t b)
{
    return a < b ? a : b;
}

static uint64_t foreign_max(uint64_t a, uint64_t b)
{
    return a > b ? a : b;
}

__attribute__((cold, noinline)) static ForeignEntryOwner* foreign_ensure_owners(ForeignTable* table, Arena* arena)
{
    if (table->owners == 0 && table->capacity != 0)
    {
        ForeignEntryOwner* owners = BUSTER_ARENA_PUSH_ARRAY(arena, ForeignEntryOwner, table->capacity);
        if (owners != 0)
        {
            memset(owners, 0, (uint64_t)table->capacity * sizeof(ForeignEntryOwner));
            table->owners = owners;
        }
    }
    return table->owners;
}

// Grows a table's entries and slots to at least `target` (power of two), reinserting every entry: false if the arena can't hold them.
__attribute__((cold, noinline)) static bool foreign_grow_to(ForeignTable* table, uint32_t target, bool keep_winners, Arena* arena)
{
    uint32_t capacity = table->capacity == 0 ? BUSTER_FOREIGN_TABLE_ENTRIES : table->capacity * 2;
    while (capacity < target && capacity <= (UINT32_MAX >> 2))
    {
        capacity *= 2;
    }
    const bool valid = table->capacity <= (UINT32_MAX >> 2) && capacity < UINT32_MAX / 2;
    const uint32_t slot_count = capacity * 2;
    const bool keep_owners = table->owners != 0;
    ForeignEntry* entries = valid ? BUSTER_ARENA_PUSH_ARRAY(arena, ForeignEntry, capacity) : 0;
    ForeignEntryOwner* owners = valid && keep_owners ? BUSTER_ARENA_PUSH_ARRAY(arena, ForeignEntryOwner, capacity) : 0;
    ForeignWinner* winners = valid && keep_winners ? BUSTER_ARENA_PUSH_ARRAY(arena, ForeignWinner, capacity) : 0;
    uint32_t* slots = valid ? BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, slot_count) : 0;
    const bool result = valid && entries != 0 && (!keep_owners || owners != 0) && (!keep_winners || winners != 0) && slots != 0;
    if (result)
    {
        // A table that grows from nothing has no entries to copy (and no array to copy them from).
        if (table->count != 0)
        {
            memcpy(entries, table->entries, (uint64_t)table->count * sizeof(ForeignEntry));
            if (keep_owners)
            {
                memcpy(owners, table->owners, (uint64_t)table->count * sizeof(ForeignEntryOwner));
            }
            if (keep_winners && table->winners != 0)
            {
                memcpy(winners, table->winners, (uint64_t)table->count * sizeof(ForeignWinner));
            }
        }
        memset(slots, 0, (uint64_t)slot_count * sizeof(uint32_t));
        for (uint32_t e = 0; e < table->count; e += 1)
        {
            uint32_t slot = (uint32_t)entries[e].hash & (slot_count - 1);
            while (slots[slot] != 0)
            {
                slot = (slot + 1) & (slot_count - 1);
            }
            slots[slot] = e + 1;
        }
        table->entries = entries;
        table->owners = owners;
        table->winners = winners;
        table->slots = slots;
        table->slot_mask = slot_count - 1;
        table->capacity = capacity;
    }
    return result;
}

__attribute__((cold, noinline)) static bool foreign_grow(ForeignTable* table, bool keep_winners, Arena* arena)
{
    return foreign_grow_to(table, 0, keep_winners, arena);
}

__attribute__((cold, noinline)) static bool foreign_grow_groups_to(ForeignTable* table, uint32_t target, Arena* arena)
{
    uint32_t capacity = table->group_capacity == 0 ? BUSTER_FOREIGN_TABLE_ENTRIES : table->group_capacity * 2;
    while (capacity < target && capacity <= (UINT32_MAX >> 2))
    {
        capacity *= 2;
    }
    const bool valid = table->group_capacity <= (UINT32_MAX >> 2) && capacity < UINT32_MAX / 2;
    const uint32_t slot_count = capacity * 2;
    ForeignGroupEntry* groups = valid ? BUSTER_ARENA_PUSH_ARRAY(arena, ForeignGroupEntry, capacity) : 0;
    uint32_t* slots = valid ? BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, slot_count) : 0;
    const bool result = valid && groups != 0 && slots != 0;
    if (result)
    {
        if (table->group_count != 0)
        {
            memcpy(groups, table->groups, (uint64_t)table->group_count * sizeof(ForeignGroupEntry));
        }
        memset(slots, 0, (uint64_t)slot_count * sizeof(uint32_t));
        for (uint32_t e = 0; e < table->group_count; e += 1)
        {
            uint32_t slot = (uint32_t)groups[e].hash & (slot_count - 1);
            while (slots[slot] != 0)
            {
                slot = (slot + 1) & (slot_count - 1);
            }
            slots[slot] = e + 1;
        }
        table->groups = groups;
        table->group_slots = slots;
        table->group_slot_mask = slot_count - 1;
        table->group_capacity = capacity;
    }
    return result;
}

__attribute__((cold, noinline)) static bool foreign_grow_groups(ForeignTable* table, Arena* arena)
{
    return foreign_grow_groups_to(table, 0, arena);
}

static inline __attribute__((always_inline)) void foreign_load_head16(const uint8_t* name, uint32_t length, uint64_t* out0, uint64_t* out1)
{
    if (length >= 16)
    {
        memcpy(out0, name, 8);
        memcpy(out1, name + 8, 8);
    }
    else
    {
        const __mmask16 mask = (__mmask16)((1u << length) - 1u);
        const __m128i head = _mm_maskz_loadu_epi8(mask, name);
        *out0 = (uint64_t)_mm_cvtsi128_si64(head);
        *out1 = (uint64_t)_mm_extract_epi64(head, 1);
    }
}

// The entry of a name in a partition's table, added if it has none: its index, or UINT32_MAX if the table can't grow.
// A hash match is checked against the first 16 bytes inline and any remaining tail bytes.
static inline __attribute__((always_inline)) uint32_t foreign_entry(ForeignTable* table, uint64_t hash, const uint8_t* name, uint32_t length, bool keep_winners, Arena* arena)
{
    uint32_t result = UINT32_MAX;
    if (table->count < table->capacity || foreign_grow(table, keep_winners, arena))
    {
        uint64_t h0 = 0;
        uint64_t h1 = 0;
        foreign_load_head16(name, length, &h0, &h1);
        uint32_t slot = (uint32_t)hash & table->slot_mask;
        bool searching = true;
        while (searching && table->slots[slot] != 0)
        {
            const uint32_t e = table->slots[slot] - 1;
            const ForeignEntry* entry = &table->entries[e];
            const bool head_same = entry->hash == hash && entry->length == length && ((entry->inline0 ^ h0) | (entry->inline1 ^ h1)) == 0;
            const bool same = head_same && (length <= 16 || import_same_bytes(entry->name + 16, name + 16, length - 16));
            result = same ? e : result;
            searching = !same;
            slot = same ? slot : (slot + 1) & table->slot_mask;
        }
        if (searching)
        {
            result = table->count;
            table->entries[result] = (ForeignEntry){
                .hash = hash,
                .inline0 = h0,
                .inline1 = h1,
                .name = name,
                .length = length,
                .reference = BUSTER_FOREIGN_NO_POSITION,
                .defined = BUSTER_FOREIGN_NO_POSITION,
                .common = BUSTER_FOREIGN_NO_POSITION,
            };
            if (BUSTER_UNLIKELY(table->owners != 0))
            {
                table->owners[result] = (ForeignEntryOwner){ 0 };
            }
            if (table->winners != 0)
            {
                table->winners[result] = (ForeignWinner){ 0 };
            }
            table->slots[slot] = result + 1;
            table->count += 1;
        }
    }
    return result;
}

// The same for a group signature in the partition's group table.
static inline __attribute__((always_inline)) uint32_t foreign_group_entry(ForeignTable* table, uint64_t hash, const uint8_t* signature, uint32_t length, Arena* arena)
{
    uint32_t result = UINT32_MAX;
    if (table->group_count < table->group_capacity || foreign_grow_groups(table, arena))
    {
        uint32_t slot = (uint32_t)hash & table->group_slot_mask;
        bool searching = true;
        while (searching && table->group_slots[slot] != 0)
        {
            const uint32_t e = table->group_slots[slot] - 1;
            const ForeignGroupEntry* entry = &table->groups[e];
            const bool same = entry->hash == hash && entry->length == length && import_same_bytes(entry->signature, signature, length);
            result = same ? e : result;
            searching = !same;
            slot = same ? slot : (slot + 1) & table->group_slot_mask;
        }
        if (searching)
        {
            result = table->group_count;
            table->groups[result] = (ForeignGroupEntry){
                .hash = hash,
                .signature = signature,
                .length = length,
                .group = UINT32_MAX,
                .position = BUSTER_FOREIGN_NO_POSITION,
            };
            table->group_slots[slot] = result + 1;
            table->group_count += 1;
        }
    }
    return result;
}

// Adds a record to its entry: the positions, flags and visibility, and the round's list of touched entries.
static void foreign_touch(ForeignTable* table, uint32_t e, uint32_t tag, uint64_t position, uint32_t round)
{
    ForeignEntry* entry = &table->entries[e];
    const ForeignClass class = (ForeignClass)(tag & BUSTER_FOREIGN_TAG_CLASS);
    const uint8_t rank = foreign_visibility_ranks[tag >> BUSTER_FOREIGN_TAG_VISIBILITY_SHIFT & 0x03];
    const bool definition = class == FOREIGN_CLASS_STRONG || class == FOREIGN_CLASS_COMMON || class == FOREIGN_CLASS_WEAK ||
                            class == FOREIGN_CLASS_EXCLUDED || class == FOREIGN_CLASS_EXCLUDED_WEAK;
    static const uint8_t flags[FOREIGN_CLASSES] = {
        [FOREIGN_CLASS_STRONG] = BUSTER_FOREIGN_ENTRY_STRONG_DEFINED,
        [FOREIGN_CLASS_COMMON] = BUSTER_FOREIGN_ENTRY_COMMON,
        [FOREIGN_CLASS_WEAK] = BUSTER_FOREIGN_ENTRY_WEAK_DEFINED,
        [FOREIGN_CLASS_REFERENCE] = BUSTER_FOREIGN_ENTRY_REGULAR_REFERENCED,
        [FOREIGN_CLASS_WEAK_REFERENCE] = BUSTER_FOREIGN_ENTRY_WEAK_REFERENCED,
        [FOREIGN_CLASS_GROUP] = 0,
        [FOREIGN_CLASS_EXCLUDED] = BUSTER_FOREIGN_ENTRY_STRONG_DEFINED,
        [FOREIGN_CLASS_EXCLUDED_WEAK] = BUSTER_FOREIGN_ENTRY_WEAK_DEFINED,
    };
    const uint8_t library = (tag & BUSTER_FOREIGN_TAG_LIBRARY) != 0 ? BUSTER_FOREIGN_ENTRY_REGULAR_REFERENCED : 0;
    entry->visibility = rank > entry->visibility ? rank : entry->visibility;
    entry->flags |= flags[class] & ~library;
    entry->defined = definition ? foreign_min(entry->defined, position) : entry->defined;
    entry->common = class == FOREIGN_CLASS_COMMON ? foreign_min(entry->common, position) : entry->common;
    entry->reference = class == FOREIGN_CLASS_REFERENCE ? foreign_min(entry->reference, position) : entry->reference;
    if (entry->round != round + 1)
    {
        entry->round = (uint16_t)(round + 1);
        table->touched[table->touched_count] = e;
        table->touched_count += 1;
    }
}

// A group record: the signature's earliest group by position, then by id.
static void foreign_touch_group(ForeignTable* table, uint32_t e, uint32_t group, uint64_t position)
{
    ForeignGroupEntry* entry = &table->groups[e];
    const bool earlier = position < entry->position || (position == entry->position && group < entry->group);
    entry->position = earlier ? position : entry->position;
    entry->group = earlier ? group : entry->group;
}

// Room for this round's touched entries: one per record at most.
static bool foreign_touched_room(ForeignTable* table, uint64_t records, Arena* arena)
{
    bool result = true;
    if (records > table->touched_capacity)
    {
        const uint64_t capacity = records > 2ull * table->touched_capacity ? records : 2ull * table->touched_capacity;
        table->touched = capacity <= UINT32_MAX ? BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, capacity) : 0;
        table->touched_capacity = table->touched != 0 ? (uint32_t)capacity : 0;
        result = table->touched != 0;
    }
    table->touched_count = 0;
    return result;
}

__attribute__((cold, noinline)) static bool foreign_common_grow(ForeignCommonPool* pool)
{
    bool result = !pool->failed && pool->count < 0xffffffu;
    if (result && pool->count == pool->capacity)
    {
        const uint32_t next = pool->capacity != 0 ? pool->capacity * 2 : 64;
        const uint32_t capped = next <= 0xffffffu ? next : 0xffffffu;
        ForeignCommonWinner* entries = BUSTER_ARENA_PUSH_ARRAY(pool->arena, ForeignCommonWinner, capped);
        result = entries != 0;
        if (result && pool->count != 0)
        {
            memcpy(entries, pool->entries, (uint64_t)pool->count * sizeof(ForeignCommonWinner));
        }
        if (result)
        {
            pool->entries = entries;
            pool->capacity = capped;
        }
    }
    if (!result)
    {
        pool->failed = true;
    }
    return result;
}

// ForeignWinner.strong_count's top bit: the winner is a versioned definition, which only stands in; and the next one: it
// is the name's default version (name@@VER).
#define BUSTER_FOREIGN_STRONG_VERSIONED 0x80000000u
#define BUSTER_FOREIGN_STRONG_DEFAULT 0x40000000u

// A strong definition that is versioned (`versioned`), or whose name's winner is. A plain definition and the default version's
// (name@@VER) stand for the bare name, and the first of them in the link wins it, or the plain one of an object that has
// both, as `.symver name,name@@VER` makes them. Two in other objects fail the link (foreign_link_version_conflicts) unless it
// allows several. A hidden version (name@VER, canonicalized to its base at the
// records, #5025) wins only where there is neither. The count is of the plain ones.
__attribute__((cold, noinline)) static void foreign_win_versioned(ForeignWinner* winner, const Foreign* foreign, const ForeignSymbols* symbols, uint32_t at, uint32_t symbol,
                                                                  uint32_t object, bool versioned)
{
    // The suffix follows the base name in the string table, past the name's length.
    const uint8_t* suffix = symbols->name[at] + symbols->length[at];
    const bool is_default = versioned && suffix[0] == '@' && suffix[1] == '@';
    const uint32_t flags = winner->strong_count & (BUSTER_FOREIGN_STRONG_VERSIONED | BUSTER_FOREIGN_STRONG_DEFAULT);
    const uint32_t count = (winner->strong_count & ~flags) + (versioned ? 0 : 1);
    const bool bare = !versioned || is_default;
    const bool winner_bare = flags != BUSTER_FOREIGN_STRONG_VERSIONED;
    const uint64_t position = foreign->positions[object];
    const uint64_t winner_position = winner->strong != 0 ? foreign->positions[winner->strong_object] : 0;
    const bool earlier = position < winner_position || (position == winner_position && symbol + 1 < winner->strong);
    const bool beside = bare && winner_bare && winner->strong_object == object && versioned != ((flags & BUSTER_FOREIGN_STRONG_VERSIONED) != 0);
    const bool wins = winner->strong == 0 || (bare && !winner_bare) || (bare == winner_bare && (beside ? !versioned : earlier));
    if (wins)
    {
        winner->strong = symbol + 1;
        winner->strong_object = object;
    }
    winner->strong_count = count | (!wins ? flags : versioned ? BUSTER_FOREIGN_STRONG_VERSIONED | (is_default ? BUSTER_FOREIGN_STRONG_DEFAULT : 0) : 0);
}

// Folds a record of round `round` into its name's winners (symbols as global ids plus 1, 0 for none).
static inline __attribute__((always_inline)) void foreign_win_record(ForeignWinner* winner, ForeignCommonPool* commons, const Foreign* foreign, const ForeignRound* round,
                                                                     const ForeignRecord* record, bool check_discard)
{
    const uint32_t at = record->item;
    const uint32_t symbol = round->first_symbol + at;
    const uint32_t first = ((uint32_t)((record->tag & BUSTER_FOREIGN_TAG_LIBRARY) != 0) << 31) | (symbol + 1);
    winner->first = winner->first == 0 || first < winner->first ? first : winner->first;
    const uint32_t object = record->tag >> BUSTER_FOREIGN_TAG_OBJECT_SHIFT;
    const uint64_t position = foreign->positions[object];
    bool discarded = false;
    if (check_discard && foreign->discarding[object] != 0)
    {
        const uint32_t section = record->section;
        const ForeignObject* holder = &foreign->objects[object];
        discarded = section != SHN_UNDEF && section < holder->elf.section_count && holder->discarded[section] != 0;
    }
    ForeignClass class = (ForeignClass)(record->tag & BUSTER_FOREIGN_TAG_CLASS);
    if ((class == FOREIGN_CLASS_STRONG || class == FOREIGN_CLASS_WEAK) && discarded)
    {
        class = class == FOREIGN_CLASS_STRONG ? FOREIGN_CLASS_REFERENCE : FOREIGN_CLASS_WEAK_REFERENCE;
    }
    // Excluded definitions blocked archive extraction but cannot win final definitions. A retained relocation must
    // still observe their binding: an excluded global plus a live weak reference is a strong undefined name. A live
    // direct definition can win instead, following GNU ld (lld retains a discarded-section reference in that case).
    if (class == FOREIGN_CLASS_EXCLUDED || class == FOREIGN_CLASS_EXCLUDED_WEAK)
    {
        class = class == FOREIGN_CLASS_EXCLUDED ? FOREIGN_CLASS_REFERENCE : FOREIGN_CLASS_WEAK_REFERENCE;
    }
    const bool marked = (record->tag & BUSTER_FOREIGN_TAG_MARK) != 0;
    if (class == FOREIGN_CLASS_STRONG)
    {
        // A versioned definition, or one that stands, is out of the way (foreign_win_versioned): few links have one.
        if (BUSTER_UNLIKELY(marked || (winner->strong_count & BUSTER_FOREIGN_STRONG_VERSIONED) != 0))
        {
            foreign_win_versioned(winner, foreign, &round->symbols, at, symbol, object, marked);
        }
        else
        {
            const uint64_t cur_pos = winner->strong != 0 ? foreign->positions[winner->strong_object] : 0;
            const bool earlier = winner->strong == 0 || position < cur_pos || (position == cur_pos && symbol + 1 < winner->strong);
            // The second earliest, for a duplicate's report: the displaced first, or this one if it isn't earlier.
            const uint32_t displaced = earlier ? winner->strong : symbol + 1;
            const bool second = displaced != 0 && (winner->second == 0 || earlier || displaced < winner->second);
            winner->second = second ? displaced : winner->second;
            winner->strong = earlier ? symbol + 1 : winner->strong;
            winner->strong_object = earlier ? object : winner->strong_object;
            winner->strong_count += 1;
        }
    }
    else if (class == FOREIGN_CLASS_COMMON)
    {
        uint32_t cidx = winner->common_and_flags >> 8;
        if (cidx == 0 && foreign_common_grow(commons))
        {
            cidx = commons->count + 1;
            commons->entries[cidx - 1] = (ForeignCommonWinner){ 0 };
            commons->count = cidx;
            winner->common_and_flags = (cidx << 8) | (winner->common_and_flags & 0xffu);
        }
        if (cidx != 0)
        {
            const ForeignObject* holder = &foreign->objects[object];
            const uint32_t obj_sym = holder->first_global + (symbol - holder->global_begin);
            const Elf64_Sym raw = import_symbol(&holder->symbols, obj_sym);
            const uint64_t size = raw.st_size;
            const uint8_t alignment = (uint8_t)__builtin_ctzll(raw.st_value);
            ForeignCommonWinner* cw = &commons->entries[cidx - 1];
            const bool better = cw->symbol == 0 || size > cw->size || (size == cw->size && position < foreign->positions[cw->object]);
            cw->size = better ? size : cw->size;
            cw->symbol = better ? symbol + 1 : cw->symbol;
            cw->object = better ? object : cw->object;
            cw->alignment = alignment > cw->alignment ? alignment : cw->alignment;
        }
    }
    else if (class == FOREIGN_CLASS_WEAK)
    {
        const uint64_t cur_pos = winner->weak != 0 ? foreign->positions[winner->weak_object] : 0;
        const bool earlier = winner->weak == 0 || position < cur_pos || (position == cur_pos && symbol + 1 < winner->weak);
        winner->weak = earlier ? symbol + 1 : winner->weak;
        winner->weak_object = earlier ? object : winner->weak_object;
    }
    else
    {
        const bool regular = (record->tag & BUSTER_FOREIGN_TAG_LIBRARY) == 0;
        uint8_t flags = (uint8_t)(class == FOREIGN_CLASS_REFERENCE ? BUSTER_FOREIGN_NAME_REFERENCED : BUSTER_FOREIGN_NAME_WEAK_REFERENCED);
        flags |= (uint8_t)(!regular ? 0 : class == FOREIGN_CLASS_REFERENCE ? BUSTER_FOREIGN_NAME_REGULAR_REFERENCED : BUSTER_FOREIGN_NAME_REGULAR_WEAK_REFERENCED);
        // The mark is a reference's type; a definition taken as a reference (discarded or excluded) has its own read.
        const bool referenced = (record->tag & BUSTER_FOREIGN_TAG_CLASS) == (uint32_t)class;
        const bool tls_reference = referenced ? marked : ELF64_ST_TYPE(round->symbols.info[at]) == STT_TLS;
        flags |= (uint8_t)(tls_reference ? BUSTER_FOREIGN_NAME_TLS_REFERENCED : regular ? BUSTER_FOREIGN_NAME_PLAIN_REFERENCED : 0);
        winner->common_and_flags |= flags;
    }
}

// A record folded into its entry, whose index then takes the record's length's place. Inlined as foreign_entry is: left to
// clang it became a call for each record, 5% of resolve.resolve on the 9700X, once foreign_win_record had grown (#6033).
static inline __attribute__((always_inline)) void foreign_fold(Foreign* foreign, ForeignRound* round, ForeignTable* table, uint32_t e, ForeignRecord* record, uint32_t index)
{
    const uint32_t tag = record->tag;
    const uint32_t object = tag >> BUSTER_FOREIGN_TAG_OBJECT_SHIFT;
    uint64_t position = foreign->positions[object];
    if ((tag & BUSTER_FOREIGN_TAG_CLASS) == FOREIGN_CLASS_GROUP)
    {
        foreign_touch_group(table, e, round->first_group + record->item, position);
    }
    else
    {
        if ((tag & (BUSTER_FOREIGN_TAG_LIBRARY | BUSTER_FOREIGN_TAG_CLASS)) == (BUSTER_FOREIGN_TAG_LIBRARY | FOREIGN_CLASS_REFERENCE))
        {
            const ForeignObject* holder = &foreign->objects[object];
            const ImportReferences* references = &foreign->libraries[holder->library - 1].library.references;
            const uint32_t reference = round->first_symbol + record->item - holder->global_begin;
            // A library's foo@VERSION must not extract an archive's unversioned foo. Keep the record's bare name and
            // class for the winners and executable exports, but give this reference no archive-loading position.
            position = references->version[reference] > VER_NDX_GLOBAL ? BUSTER_FOREIGN_NO_POSITION : position;
        }
        foreign_touch(table, e, tag, position, index);
    }
    record->entry = e;
}

// How many records ahead the resolution fetches what a record's probe and compare read: its name, which is read once,
// from wherever its object's copies are (a partition's records come from every object); and in a partition whose table
// held names before the round, the slot the record's hash names first, the entry that slot holds and that entry's name,
// in three stages. A later round's records find the entries an earlier round made, which are cold by then, and most
// probes end at their first slot; a first round's find the entries its records just made, still in cache, where the
// stages only cost (on the 9700X, 5.8 against 4.9 ms for the synth-size link, and 9.5 against 10.4 ms for its members
// kind, whose second round finds the first's entries).
#define BUSTER_FOREIGN_PREFETCH_NAME 16
#define BUSTER_FOREIGN_PREFETCH_SLOT 24
#define BUSTER_FOREIGN_PREFETCH_ENTRY 16
#define BUSTER_FOREIGN_PREFETCH_ENTRY_NAME 8

static inline __attribute__((always_inline)) void foreign_prefetch_record_name(const ForeignRecord* record)
{
    const uint8_t* name = record->name;
    const uint32_t length = record->length;
    const uint32_t tail_offset = length > 64 ? 64u : (length > 1 ? length - 1 : 0u);
    _mm_prefetch((const char*)name, _MM_HINT_T0);
    _mm_prefetch((const char*)(name + tail_offset), _MM_HINT_T0);
}

// The partition's round of records in turn, each one's entry found or added and updated, on both paths. A probe is a few
// loads in the partition's table, and a record's cost is the compare of its name with its entry's, which waits for both
// names' bytes: each fetched ahead (BUSTER_FOREIGN_PREFETCH_*). A vector path that grouped a partition's records by
// name first (a radix sort by hash, each name's records checked against its first's bytes, then a probe per name) did
// the same compares and saved only probes that hit L1, and cost more than it saved ("Steps 1 to 5, as built").
static bool foreign_resolve_records(Foreign* foreign, ForeignRound* round, uint32_t index, ForeignTable* table, ForeignRecord* records, uint64_t count, Arena* arena)
{
    bool result = true;
    table->commons.arena = arena;
    const bool keep_winners = !foreign->has_groups;
    const bool fold_winners = keep_winners && table->winners != 0;
    const bool earlier = table->count != 0;
    const bool prefetch_table = earlier && count >= 256 && table->slots != 0;
    if (!prefetch_table)
    {
        if (round->group_count == 0)
        {
            if (fold_winners)
            {
                for (uint64_t i = 0; result && i < count; i += 1)
                {
                    if (i + BUSTER_FOREIGN_PREFETCH_NAME < count)
                    {
                        _mm_prefetch((const char*)records[i + BUSTER_FOREIGN_PREFETCH_NAME].name, _MM_HINT_T0);
                    }
                    ForeignRecord* record = &records[i];
                    const uint32_t e = foreign_entry(table, record->hash, record->name, record->length, keep_winners, arena);
                    result = e != UINT32_MAX;
                    if (result)
                    {
                        foreign_fold(foreign, round, table, e, record, index);
                        foreign_win_record(&table->winners[e], &table->commons, foreign, round, record, false);
                        result = !table->commons.failed;
                    }
                }
            }
            else
            {
                for (uint64_t i = 0; result && i < count; i += 1)
                {
                    if (i + BUSTER_FOREIGN_PREFETCH_NAME < count)
                    {
                        _mm_prefetch((const char*)records[i + BUSTER_FOREIGN_PREFETCH_NAME].name, _MM_HINT_T0);
                    }
                    ForeignRecord* record = &records[i];
                    const uint32_t e = foreign_entry(table, record->hash, record->name, record->length, keep_winners, arena);
                    result = e != UINT32_MAX;
                    if (result)
                    {
                        foreign_fold(foreign, round, table, e, record, index);
                    }
                }
            }
        }
        else
        {
            for (uint64_t i = 0; result && i < count; i += 1)
            {
                if (i + BUSTER_FOREIGN_PREFETCH_NAME < count)
                {
                    foreign_prefetch_record_name(&records[i + BUSTER_FOREIGN_PREFETCH_NAME]);
                }
                if (i + BUSTER_FOREIGN_PREFETCH_ENTRY_NAME < count)
                {
                    const ForeignRecord* pf_ename = &records[i + BUSTER_FOREIGN_PREFETCH_ENTRY_NAME];
                    if ((pf_ename->tag & BUSTER_FOREIGN_TAG_CLASS) != FOREIGN_CLASS_GROUP)
                    {
                        if (pf_ename->length > 16)
                        {
                            const uint32_t slot = table->slots[(uint32_t)pf_ename->hash & table->slot_mask];
                            if (slot != 0 && slot <= table->count)
                            {
                                const uint8_t* ename = table->entries[slot - 1].name;
                                const uint32_t tail_off = pf_ename->length > 80 ? 80u : 16u;
                                _mm_prefetch((const char*)(ename + 16), _MM_HINT_T0);
                                _mm_prefetch((const char*)(ename + tail_off), _MM_HINT_T0);
                            }
                        }
                    }
                    else if (table->group_slots != 0)
                    {
                        const uint32_t gslot = table->group_slots[(uint32_t)pf_ename->hash & table->group_slot_mask];
                        if (gslot != 0 && gslot <= table->group_count)
                        {
                            const uint8_t* gsig = table->groups[gslot - 1].signature;
                            const uint32_t tail_off = pf_ename->length > 64 ? 64u : 0u;
                            _mm_prefetch((const char*)gsig, _MM_HINT_T0);
                            _mm_prefetch((const char*)(gsig + tail_off), _MM_HINT_T0);
                        }
                    }
                }
                ForeignRecord* record = &records[i];
                const bool group = (record->tag & BUSTER_FOREIGN_TAG_CLASS) == FOREIGN_CLASS_GROUP;
                const uint32_t e = group ? foreign_group_entry(table, record->hash, record->name, record->length, arena) :
                                           foreign_entry(table, record->hash, record->name, record->length, keep_winners, arena);
                result = e != UINT32_MAX;
                if (result)
                {
                    foreign_fold(foreign, round, table, e, record, index);
                }
            }
        }
    }
    else if (round->group_count == 0)
    {
        uint64_t i = 0;
        if (fold_winners)
        {
            for (; result && i + BUSTER_FOREIGN_PREFETCH_SLOT < count; i += 1)
            {
                _mm_prefetch((const char*)(table->slots + ((uint32_t)records[i + BUSTER_FOREIGN_PREFETCH_SLOT].hash & table->slot_mask)), _MM_HINT_T0);
                const ForeignRecord* pf_entry = &records[i + BUSTER_FOREIGN_PREFETCH_ENTRY];
                _mm_prefetch((const char*)pf_entry->name, _MM_HINT_T0);
                const uint32_t slot = table->slots[(uint32_t)pf_entry->hash & table->slot_mask];
                if (slot != 0 && slot <= table->count)
                {
                    _mm_prefetch((const char*)(table->entries + slot - 1), _MM_HINT_T0);
                    _mm_prefetch((const char*)(table->winners + slot - 1), _MM_HINT_T0);
                }
                const ForeignRecord* pf_ename = &records[i + BUSTER_FOREIGN_PREFETCH_ENTRY_NAME];
                if (pf_ename->length > 16)
                {
                    const uint32_t eslot = table->slots[(uint32_t)pf_ename->hash & table->slot_mask];
                    if (eslot != 0 && eslot <= table->count)
                    {
                        const uint8_t* ename = table->entries[eslot - 1].name;
                        const uint32_t tail_off = pf_ename->length > 80 ? 80u : 16u;
                        _mm_prefetch((const char*)(ename + 16), _MM_HINT_T0);
                        _mm_prefetch((const char*)(ename + tail_off), _MM_HINT_T0);
                    }
                }
                ForeignRecord* record = &records[i];
                const uint32_t e = foreign_entry(table, record->hash, record->name, record->length, keep_winners, arena);
                result = e != UINT32_MAX;
                if (result)
                {
                    foreign_fold(foreign, round, table, e, record, index);
                    foreign_win_record(&table->winners[e], &table->commons, foreign, round, record, false);
                    result = !table->commons.failed;
                }
            }
            for (; result && i < count; i += 1)
            {
                if (i + BUSTER_FOREIGN_PREFETCH_ENTRY < count)
                {
                    const ForeignRecord* pf_entry = &records[i + BUSTER_FOREIGN_PREFETCH_ENTRY];
                    _mm_prefetch((const char*)pf_entry->name, _MM_HINT_T0);
                    const uint32_t slot = table->slots[(uint32_t)pf_entry->hash & table->slot_mask];
                    if (slot != 0 && slot <= table->count)
                    {
                        _mm_prefetch((const char*)(table->entries + slot - 1), _MM_HINT_T0);
                        _mm_prefetch((const char*)(table->winners + slot - 1), _MM_HINT_T0);
                    }
                }
                if (i + BUSTER_FOREIGN_PREFETCH_ENTRY_NAME < count)
                {
                    const ForeignRecord* pf_ename = &records[i + BUSTER_FOREIGN_PREFETCH_ENTRY_NAME];
                    if (pf_ename->length > 16)
                    {
                        const uint32_t eslot = table->slots[(uint32_t)pf_ename->hash & table->slot_mask];
                        if (eslot != 0 && eslot <= table->count)
                        {
                            const uint8_t* ename = table->entries[eslot - 1].name;
                            const uint32_t tail_off = pf_ename->length > 80 ? 80u : 16u;
                            _mm_prefetch((const char*)(ename + 16), _MM_HINT_T0);
                            _mm_prefetch((const char*)(ename + tail_off), _MM_HINT_T0);
                        }
                    }
                }
                ForeignRecord* record = &records[i];
                const uint32_t e = foreign_entry(table, record->hash, record->name, record->length, keep_winners, arena);
                result = e != UINT32_MAX;
                if (result)
                {
                    foreign_fold(foreign, round, table, e, record, index);
                    foreign_win_record(&table->winners[e], &table->commons, foreign, round, record, false);
                    result = !table->commons.failed;
                }
            }
        }
        else
        {
            for (; result && i + BUSTER_FOREIGN_PREFETCH_SLOT < count; i += 1)
            {
                _mm_prefetch((const char*)(table->slots + ((uint32_t)records[i + BUSTER_FOREIGN_PREFETCH_SLOT].hash & table->slot_mask)), _MM_HINT_T0);
                const ForeignRecord* pf_entry = &records[i + BUSTER_FOREIGN_PREFETCH_ENTRY];
                _mm_prefetch((const char*)pf_entry->name, _MM_HINT_T0);
                const uint32_t slot = table->slots[(uint32_t)pf_entry->hash & table->slot_mask];
                if (slot != 0 && slot <= table->count)
                {
                    _mm_prefetch((const char*)(table->entries + slot - 1), _MM_HINT_T0);
                }
                const ForeignRecord* pf_ename = &records[i + BUSTER_FOREIGN_PREFETCH_ENTRY_NAME];
                if (pf_ename->length > 16)
                {
                    const uint32_t eslot = table->slots[(uint32_t)pf_ename->hash & table->slot_mask];
                    if (eslot != 0 && eslot <= table->count)
                    {
                        const uint8_t* ename = table->entries[eslot - 1].name;
                        const uint32_t tail_off = pf_ename->length > 80 ? 80u : 16u;
                        _mm_prefetch((const char*)(ename + 16), _MM_HINT_T0);
                        _mm_prefetch((const char*)(ename + tail_off), _MM_HINT_T0);
                    }
                }
                ForeignRecord* record = &records[i];
                const uint32_t e = foreign_entry(table, record->hash, record->name, record->length, keep_winners, arena);
                result = e != UINT32_MAX;
                if (result)
                {
                    foreign_fold(foreign, round, table, e, record, index);
                }
            }
            for (; result && i < count; i += 1)
            {
                if (i + BUSTER_FOREIGN_PREFETCH_ENTRY < count)
                {
                    const ForeignRecord* pf_entry = &records[i + BUSTER_FOREIGN_PREFETCH_ENTRY];
                    _mm_prefetch((const char*)pf_entry->name, _MM_HINT_T0);
                    const uint32_t slot = table->slots[(uint32_t)pf_entry->hash & table->slot_mask];
                    if (slot != 0 && slot <= table->count)
                    {
                        _mm_prefetch((const char*)(table->entries + slot - 1), _MM_HINT_T0);
                    }
                }
                if (i + BUSTER_FOREIGN_PREFETCH_ENTRY_NAME < count)
                {
                    const ForeignRecord* pf_ename = &records[i + BUSTER_FOREIGN_PREFETCH_ENTRY_NAME];
                    if (pf_ename->length > 16)
                    {
                        const uint32_t eslot = table->slots[(uint32_t)pf_ename->hash & table->slot_mask];
                        if (eslot != 0 && eslot <= table->count)
                        {
                            const uint8_t* ename = table->entries[eslot - 1].name;
                            const uint32_t tail_off = pf_ename->length > 80 ? 80u : 16u;
                            _mm_prefetch((const char*)(ename + 16), _MM_HINT_T0);
                            _mm_prefetch((const char*)(ename + tail_off), _MM_HINT_T0);
                        }
                    }
                }
                ForeignRecord* record = &records[i];
                const uint32_t e = foreign_entry(table, record->hash, record->name, record->length, keep_winners, arena);
                result = e != UINT32_MAX;
                if (result)
                {
                    foreign_fold(foreign, round, table, e, record, index);
                }
            }
        }
    }
    else
    {
        uint64_t i = 0;
        for (; result && i + BUSTER_FOREIGN_PREFETCH_SLOT < count; i += 1)
        {
            const ForeignRecord* pf_slot = &records[i + BUSTER_FOREIGN_PREFETCH_SLOT];
            if ((pf_slot->tag & BUSTER_FOREIGN_TAG_CLASS) != FOREIGN_CLASS_GROUP)
            {
                _mm_prefetch((const char*)(table->slots + ((uint32_t)pf_slot->hash & table->slot_mask)), _MM_HINT_T0);
            }
            else if (table->group_slots != 0)
            {
                _mm_prefetch((const char*)(table->group_slots + ((uint32_t)pf_slot->hash & table->group_slot_mask)), _MM_HINT_T0);
            }
            const ForeignRecord* pf_entry = &records[i + BUSTER_FOREIGN_PREFETCH_ENTRY];
            foreign_prefetch_record_name(pf_entry);
            if ((pf_entry->tag & BUSTER_FOREIGN_TAG_CLASS) != FOREIGN_CLASS_GROUP)
            {
                const uint32_t slot = table->slots[(uint32_t)pf_entry->hash & table->slot_mask];
                if (slot != 0 && slot <= table->count)
                {
                    _mm_prefetch((const char*)(table->entries + slot - 1), _MM_HINT_T0);
                    if (fold_winners)
                    {
                        _mm_prefetch((const char*)(table->winners + slot - 1), _MM_HINT_T0);
                    }
                }
            }
            else if (table->group_slots != 0)
            {
                const uint32_t gslot = table->group_slots[(uint32_t)pf_entry->hash & table->group_slot_mask];
                if (gslot != 0 && gslot <= table->group_count)
                {
                    _mm_prefetch((const char*)(table->groups + gslot - 1), _MM_HINT_T0);
                }
            }
            const ForeignRecord* pf_ename = &records[i + BUSTER_FOREIGN_PREFETCH_ENTRY_NAME];
            if ((pf_ename->tag & BUSTER_FOREIGN_TAG_CLASS) != FOREIGN_CLASS_GROUP)
            {
                if (pf_ename->length > 16)
                {
                    const uint32_t slot = table->slots[(uint32_t)pf_ename->hash & table->slot_mask];
                    if (slot != 0 && slot <= table->count)
                    {
                        const uint8_t* ename = table->entries[slot - 1].name;
                        const uint32_t tail_off = pf_ename->length > 80 ? 80u : 16u;
                        _mm_prefetch((const char*)(ename + 16), _MM_HINT_T0);
                        _mm_prefetch((const char*)(ename + tail_off), _MM_HINT_T0);
                    }
                }
            }
            else if (table->group_slots != 0)
            {
                const uint32_t gslot = table->group_slots[(uint32_t)pf_ename->hash & table->group_slot_mask];
                if (gslot != 0 && gslot <= table->group_count)
                {
                    const uint8_t* gsig = table->groups[gslot - 1].signature;
                    const uint32_t tail_off = pf_ename->length > 64 ? 64u : 0u;
                    _mm_prefetch((const char*)gsig, _MM_HINT_T0);
                    _mm_prefetch((const char*)(gsig + tail_off), _MM_HINT_T0);
                }
            }
            ForeignRecord* record = &records[i];
            const bool group = (record->tag & BUSTER_FOREIGN_TAG_CLASS) == FOREIGN_CLASS_GROUP;
            const uint32_t e = group ? foreign_group_entry(table, record->hash, record->name, record->length, arena) :
                                       foreign_entry(table, record->hash, record->name, record->length, keep_winners, arena);
            result = e != UINT32_MAX;
            if (result)
            {
                foreign_fold(foreign, round, table, e, record, index);
                if (fold_winners && !group)
                {
                    foreign_win_record(&table->winners[e], &table->commons, foreign, round, record, false);
                    result = !table->commons.failed;
                }
            }
        }
        for (; result && i < count; i += 1)
        {
            if (i + BUSTER_FOREIGN_PREFETCH_ENTRY < count)
            {
                const ForeignRecord* pf_entry = &records[i + BUSTER_FOREIGN_PREFETCH_ENTRY];
                foreign_prefetch_record_name(pf_entry);
                if ((pf_entry->tag & BUSTER_FOREIGN_TAG_CLASS) != FOREIGN_CLASS_GROUP)
                {
                    const uint32_t slot = table->slots[(uint32_t)pf_entry->hash & table->slot_mask];
                    if (slot != 0 && slot <= table->count)
                    {
                        _mm_prefetch((const char*)(table->entries + slot - 1), _MM_HINT_T0);
                        if (fold_winners)
                        {
                            _mm_prefetch((const char*)(table->winners + slot - 1), _MM_HINT_T0);
                        }
                    }
                }
                else if (table->group_slots != 0)
                {
                    const uint32_t gslot = table->group_slots[(uint32_t)pf_entry->hash & table->group_slot_mask];
                    if (gslot != 0 && gslot <= table->group_count)
                    {
                        _mm_prefetch((const char*)(table->groups + gslot - 1), _MM_HINT_T0);
                    }
                }
            }
            if (i + BUSTER_FOREIGN_PREFETCH_ENTRY_NAME < count)
            {
                const ForeignRecord* pf_ename = &records[i + BUSTER_FOREIGN_PREFETCH_ENTRY_NAME];
                if ((pf_ename->tag & BUSTER_FOREIGN_TAG_CLASS) != FOREIGN_CLASS_GROUP)
                {
                    if (pf_ename->length > 16)
                    {
                        const uint32_t slot = table->slots[(uint32_t)pf_ename->hash & table->slot_mask];
                        if (slot != 0 && slot <= table->count)
                        {
                            const uint8_t* ename = table->entries[slot - 1].name;
                            const uint32_t tail_off = pf_ename->length > 80 ? 80u : 16u;
                            _mm_prefetch((const char*)(ename + 16), _MM_HINT_T0);
                            _mm_prefetch((const char*)(ename + tail_off), _MM_HINT_T0);
                        }
                    }
                }
                else if (table->group_slots != 0)
                {
                    const uint32_t gslot = table->group_slots[(uint32_t)pf_ename->hash & table->group_slot_mask];
                    if (gslot != 0 && gslot <= table->group_count)
                    {
                        const uint8_t* gsig = table->groups[gslot - 1].signature;
                        const uint32_t tail_off = pf_ename->length > 64 ? 64u : 0u;
                        _mm_prefetch((const char*)gsig, _MM_HINT_T0);
                        _mm_prefetch((const char*)(gsig + tail_off), _MM_HINT_T0);
                    }
                }
            }
            ForeignRecord* record = &records[i];
            const bool group = (record->tag & BUSTER_FOREIGN_TAG_CLASS) == FOREIGN_CLASS_GROUP;
            const uint32_t e = group ? foreign_group_entry(table, record->hash, record->name, record->length, arena) :
                                       foreign_entry(table, record->hash, record->name, record->length, keep_winners, arena);
            result = e != UINT32_MAX;
            if (result)
            {
                foreign_fold(foreign, round, table, e, record, index);
                if (fold_winners && !group)
                {
                    foreign_win_record(&table->winners[e], &table->commons, foreign, round, record, false);
                    result = !table->commons.failed;
                }
            }
        }
    }
    return result;
}

// Looks a name up in the archives' indices, in link order, those with members before `bound`, the name's earliest
// definition: its first member by position. A member after every definition can't load for the name, and definitions
// only come earlier as rounds go, so the archives past the bound never will matter, and the entry is probed for good.
// An archive under --whole-archive has no index to look in: its members are all loaded.
__attribute__((cold, noinline)) static void foreign_probe_archives(const Foreign* foreign, ForeignTable* table, uint32_t e, uint64_t bound, ForeignLane* lane)
{
    ForeignEntry* entry = &table->entries[e];
    uint32_t found_archive = table->owners != 0 ? table->owners[e].owner_archive : 0;
    uint32_t found_member = table->owners != 0 ? table->owners[e].owner_member : 0;
    for (uint32_t a = 0; found_archive == 0 && a < foreign->archive_count && foreign_position(foreign->archives[a].input, 1) < bound; a += 1)
    {
        const ForeignArchive* archive = &foreign->archives[a];
        uint32_t begin = 0;
        uint32_t end = 0;
        uint32_t member = UINT32_MAX;
        import_index_bucket(&archive->lookup, entry->hash, &begin, &end);
        for (uint32_t place = begin; place < end; place += 1)
        {
            const bool same = archive->lookup.hash[place] == entry->hash && archive->lookup_lengths[place] == entry->length &&
                              import_same_bytes(archive->lookup_names[place], entry->name, entry->length);
            const uint32_t candidate = archive->lookup_members[place];
            member = same && candidate < member ? candidate : member;
        }
        found_archive = member != UINT32_MAX ? a + 1 : 0;
        found_member = member != UINT32_MAX ? member : 0;
    }
    if (found_archive != 0)
    {
        ForeignEntryOwner* owners = foreign_ensure_owners(table, &lane->arena);
        if (owners != 0)
        {
            owners[e].owner_archive = found_archive;
            owners[e].owner_member = found_member;
        }
        else
        {
            foreign_fail(lane, foreign_failure(FOREIGN_ERROR_MEMORY, 0, 0, 0));
        }
    }
    entry->flags |= BUSTER_FOREIGN_ENTRY_ARCHIVES_PROBED;
}

// One library's export for a versioned name (name@VERSION, of which `base` bytes are the name): the one at that version, its
// name's default or not, among the exports of the bare name. 0 when the library has none.
__attribute__((cold, noinline)) static uint32_t foreign_library_version(const ImportLibrary* shared, const ForeignEntry* entry, uint32_t base)
{
    uint32_t result = 0;
    const uint8_t* version = entry->name + base + 1;
    const uint32_t version_length = entry->length - base - 1;
    const uint64_t hash = link_hash(entry->name, base);
    const ImportExports* exports = &shared->exports;
    uint32_t begin = 0;
    uint32_t end = 0;
    import_index_bucket(&shared->index, hash, &begin, &end);
    for (uint32_t place = begin; result == 0 && place < end; place += 1)
    {
        const uint32_t e = shared->index.order[place];
        const bool same = shared->index.hash[place] == hash && exports->length[e] == base && import_same_bytes(exports->name[e], entry->name, base);
        const uint16_t wanted = same ? (uint16_t)(exports->version[e] & 0x7fff) : 0;
        for (uint32_t v = 0; same && result == 0 && v < shared->version_count; v += 1)
        {
            const ImportVersion* definition = &shared->versions[v];
            const bool found = definition->index == wanted && definition->name.length == version_length && memcmp(definition->name.pointer, version, version_length) == 0;
            result = found ? e + 1 : 0;
        }
    }
    return result;
}

// One library's export for `entry`, plus 1, or 0: by name, the name index's first match; for a versioned name, the
// export at its version.
static uint32_t foreign_probe_library(const ForeignLibrary* library, const ForeignEntry* entry)
{
    const uint32_t base = foreign_base_length(entry->name, entry->length, entry->hash);
    return base != entry->length ? foreign_library_version(&library->library, entry, base) : import_library_find(&library->library, entry->name, entry->length, entry->hash);
}

// Looks a name up in the shared libraries' exports, in link order, those before `bound` but the shadowed ones: the
// first that exports it is the first of all, which the entry keeps. Once one does, or every library has been looked in, what the entry knows is
// final; a lookup stopped at the bound tells only that no library before it exports the name.
__attribute__((cold, noinline)) static void foreign_probe_libraries(const Foreign* foreign, ForeignEntry* entry, ForeignEntryOwner* owner, uint64_t bound)
{
    uint32_t l = 0;
    bool found = false;
    bool within = true;
    while ((entry->flags & BUSTER_FOREIGN_ENTRY_LIBRARIES_PROBED) == 0 && !found && within && l < foreign->library_count)
    {
        const ForeignLibrary* library = &foreign->libraries[l];
        within = foreign_position(library->input, 0) < bound;
        const uint32_t export = within && !library->shadowed ? foreign_probe_library(library, entry) : 0;
        found = export != 0;
        owner->shared_library = found ? l + 1 : 0;
        owner->shared_export = found ? export - 1 : 0;
        l += 1;
    }
    if (found || (within && l == foreign->library_count))
    {
        entry->flags |= BUSTER_FOREIGN_ENTRY_LIBRARIES_PROBED;
    }
}

// Whether archive member `member` defines the name as GNU ld's common rule asks (is_global_data_symbol_definition): the
// first symbol of the name among its global ones, if defined: with STB_GLOBAL or an OS binding (GNU_UNIQUE), not a
// function or an IFUNC, not common, and not in a reserved section but SHN_ABS. The member isn't loaded: its header and
// symbol table are read here into locals, a symbol at a time, on both paths, since the rule is rare. A member that
// doesn't read doesn't define it.
__attribute__((cold, noinline)) static bool foreign_member_defines_data(const Foreign* foreign, const ForeignArchive* archive, uint32_t member, const ForeignEntry* entry, ForeignLane* lane)
{
    const ForeignInput* input = &foreign->inputs[archive->input];
    ImportMember header = archive->members[member];
    int error = archive->direct ? 0 : import_archive_member(&header, input->bytes, &archive->index, member).error == IMPORT_ERROR_NONE ? 0 : EINVAL;
    String8 bytes = header.bytes;
    String8 mapping = { 0 };
    if (error == 0 && archive->thin)
    {
        bytes = foreign_thin_member(input, &header, lane, &mapping, &error);
    }
    ImportElf elf = { 0 };
    ImportSymbols symbols = { 0 };
    bool readable = error == 0 && import_elf(&elf, bytes, ET_REL, NULL).error == IMPORT_ERROR_NONE && import_symbols(&elf, &symbols).error == IMPORT_ERROR_NONE && symbols.section != 0;
    const uint32_t first = readable ? import_section_header(&elf, symbols.section).sh_info : 0;
    readable = readable && first >= 1 && first <= symbols.count;
    bool result = false;
    bool found = false;
    for (uint32_t i = first; readable && !found && i < symbols.count; i += 1)
    {
        const Elf64_Sym symbol = import_symbol(&symbols, i);
        String8 name = { 0 };
        found = import_string(symbols.names, symbol.st_name, &name) && name.length == entry->length && import_same_bytes((const uint8_t*)name.pointer, entry->name, name.length) &&
                symbol.st_shndx != SHN_UNDEF;
        const uint32_t binding = ELF64_ST_BIND(symbol.st_info);
        const uint32_t type = ELF64_ST_TYPE(symbol.st_info);
        const bool reserved = symbol.st_shndx >= SHN_LORESERVE && symbol.st_shndx < SHN_ABS;
        result = found && (binding == STB_GLOBAL || binding >= STB_LOOS) && type != STT_FUNC && type != STT_GNU_IFUNC && symbol.st_shndx != SHN_COMMON && !reserved;
    }
    if (mapping.length != 0)
    {
        munmap(mapping.pointer, mapping.length);
    }
    return result;
}

// Adds archive `a`'s member `member` to this lane's needs.
static void foreign_need(ForeignLane* lane, uint32_t a, uint32_t member)
{
    if (lane->need_count == lane->need_capacity)
    {
        const uint32_t capacity = lane->need_capacity == 0 ? 64 : lane->need_capacity * 2;
        uint64_t* needs = BUSTER_ARENA_PUSH_ARRAY(&lane->arena, uint64_t, capacity);
        if (needs != 0)
        {
            if (lane->need_count != 0)
            {
                memcpy(needs, lane->needs, lane->need_count * sizeof(uint64_t));
            }
            lane->needs = needs;
            lane->need_capacity = capacity;
        }
    }
    if (lane->need_count < lane->need_capacity)
    {
        lane->needs[lane->need_count] = (uint64_t)a << 32 | member;
        lane->need_count += 1;
    }
    else
    {
        foreign_fail(lane, foreign_failure(FOREIGN_ERROR_MEMORY, 0, 0, 0));
    }
}

static bool foreign_member_loaded(const ForeignArchive* archive, uint32_t member)
{
    return (archive->loaded[member / 64] >> (member % 64) & 1) != 0;
}

// The position of the shared library an entry's name binds to: the first that exports it (as far as the libraries have
// been looked in), if every symbol of the name has default visibility; none otherwise.
static uint64_t foreign_shared_position(const Foreign* foreign, const ForeignEntry* entry, const ForeignEntryOwner* owner)
{
    const bool bindable = owner->shared_library != 0 && entry->visibility == 0;
    return bindable ? foreign_position(foreign->libraries[owner->shared_library - 1].input, 0) : BUSTER_FOREIGN_NO_POSITION;
}

// Whether GNU ld had dropped a library when an entry's reference came (#4194): a library that a later one of its name
// eclipses, not needed and before the reference, as nothing before it needed it (foreign_needed_library).
static bool foreign_library_dropped(const ForeignLibrary* library, const ForeignEntry* entry)
{
    return library->eclipsed && !library->needed && foreign_position(library->input, 0) < entry->reference;
}

// The library, plus 1, that a name with no definition of the executable's binds to when the first library that exports
// it (ForeignEntryOwner.shared_library) isn't needed: the first needed library that exports it, as GNU ld drops a library
// under --as-needed that nothing needed when it came, and its exports with it (a later library by its name may be the
// needed one, #4194); else that first one, unless a library by its name has shadowed it since; else 0. *export gets
// the export's index. The winners' rare case, out of their loop.
__attribute__((cold, noinline)) static uint32_t foreign_bound_library(const Foreign* foreign, const ForeignEntry* entry, const ForeignEntryOwner* owner, uint32_t* export)
{
    uint32_t result = 0;
    for (uint32_t l = 0; result == 0 && l < foreign->library_count; l += 1)
    {
        const ForeignLibrary* library = &foreign->libraries[l];
        const uint32_t found = library->needed ? foreign_probe_library(library, entry) : 0;
        result = found != 0 ? l + 1 : 0;
        *export = found != 0 ? found - 1 : *export;
    }
    const bool first = result == 0 && !foreign->libraries[owner->shared_library - 1].shadowed;
    *export = first ? owner->shared_export : *export;
    result = first ? owner->shared_library : result;
    return result;
}

// A need of a library's rather than an archive member's (ForeignLane.needs: the library's index below it).
#define BUSTER_FOREIGN_LIBRARY_NEED UINT32_MAX

// Where a round decides an entry: its partition's table, the partition and the round, whose records and those of the
// rounds before it are folded (ForeignRecord.entry).
typedef struct ForeignPlace ForeignPlace;
struct ForeignPlace
{
    const ForeignTable* table;
    uint32_t partition;
    uint32_t round;
};

// Whether `position` is a library's object of references (foreign_load_library): its input's first place.
static bool foreign_library_position(const Foreign* foreign, uint64_t position)
{
    const uint64_t input = position >> 32;
    return (position & UINT32_MAX) == 0 && input != 0 && input <= foreign->input_count && foreign->inputs[input - 1].kind == FOREIGN_KIND_LIBRARY;
}

// The position of an entry's earliest strong reference from a regular object or the command line, not a library's,
// or BUSTER_FOREIGN_NO_POSITION: ForeignEntry.reference is the earliest of both. Its partition's records of the rounds
// so far, read again; only a library whose name another one has asks for it (foreign_needed_library), with a library's
// reference first.
__attribute__((cold, noinline)) static uint64_t foreign_regular_reference(const Foreign* foreign, const ForeignEntry* entry, const ForeignPlace* place)
{
    const uint32_t e = (uint32_t)(entry - place->table->entries);
    uint64_t result = BUSTER_FOREIGN_NO_POSITION;
    for (uint32_t r = 0; r <= place->round; r += 1)
    {
        const ForeignRound* round = &foreign->rounds[r];
        for (uint64_t i = round->partition_begin[place->partition]; i < round->partition_begin[place->partition + 1]; i += 1)
        {
            const ForeignRecord* record = &round->records[i];
            const uint32_t tag = record->tag;
            const bool regular = (tag & (BUSTER_FOREIGN_TAG_LIBRARY | BUSTER_FOREIGN_TAG_CLASS)) == FOREIGN_CLASS_REFERENCE;
            const uint64_t position = regular && record->entry == e ? foreign->positions[tag >> BUSTER_FOREIGN_TAG_OBJECT_SHIFT] : BUSTER_FOREIGN_NO_POSITION;
            result = foreign_min(result, position);
        }
    }
    return result;
}

// Whether GNU ld passes over library `l` for a library's reference before it (#4194): the list can name it
// (foreign_library_listable, #4652), GNU ld's needed list names it when it comes (ForeignLibrary.listed,
// on_needed_list), and nothing holds it needed there, an object's reference (a root) or the lack of --as-needed; one
// needed only for a library's reference is passed over too, as the keep pass drops it. The name stays undefined past it
// (foreign_library_export_at, foreign_member_eclipsed).
static bool foreign_library_passed(const Foreign* foreign, uint32_t l)
{
    const ForeignLibrary* library = &foreign->libraries[l];
    const bool held = library->needed && (library->root || !library->as_needed);
    return library->listed && !library->shadowed && !held && foreign_library_listable(foreign, l);
}

// Whether only libraries GNU ld had dropped (foreign_library_dropped) or passes over keep a member from loading for an
// entry's reference (foreign_shared_position), before `bound`, the member's place after the reference: its first
// library that exports the name, and every later one that does but those shadowed. A library passes over (#4630) where
// it comes after the reference (a library's: one of an object would need it) and before every object's reference
// (foreign_regular_reference, of the partition and rounds of `place`), and foreign_library_passed says so. GNU ld then
// loads the member after them for the reference, which is undefined when it reaches the archive; for a reference after
// the archive it loads none, nor does lld, which keeps the first library of a soname. But a later round may bring an
// earlier reference, which needs the first library when it comes, and then GNU ld keeps the member out: the member
// waits for the rounds to settle (ForeignLane.deferred, foreign_settle). The rare case of foreign_decide.
__attribute__((cold, noinline)) static bool foreign_member_eclipsed(const Foreign* foreign, const ForeignEntry* entry, const ForeignEntryOwner* owner, uint64_t bound, const ForeignPlace* place)
{
    bool result = entry->reference < bound;
    bool scanned = false;
    uint64_t regular = entry->reference;
    for (uint32_t l = owner->shared_library - 1; result && l < foreign->library_count && foreign_position(foreign->libraries[l].input, 0) < bound; l += 1)
    {
        const ForeignLibrary* library = &foreign->libraries[l];
        const uint64_t position = foreign_position(library->input, 0);
        const bool exports = !library->shadowed && foreign_probe_library(library, entry) != 0;
        const bool dropped = foreign_library_dropped(library, entry);
        const bool passing = exports && !dropped && position > entry->reference && foreign_library_passed(foreign, l);
        if (passing && !scanned)
        {
            regular = foreign_library_position(foreign, entry->reference) ? foreign_regular_reference(foreign, entry, place) : entry->reference;
            scanned = true;
        }
        result = !exports || dropped || (passing && position < regular);
    }
    return result;
}

// The library under --as-needed, not needed yet, that a name's strong reference makes needed, as GNU ld decides it left
// to right: the first library after the reference and before `bound` (the name's earliest definition, or the member
// that loads for it) that exports the name, unless a library before the reference that is needed exports it already,
// which the reference binds to (GNU ld has dropped one under --as-needed that wasn't needed when it came). A shadowed
// library counts for nothing. UINT32_MAX for none. lld counts a library's references whether or not it is needed, and
// loads members for those of one that isn't (documented in the tests). A library whose name another one has too counts
// after a library's reference only where the referring library is a root or placed and no library before it lists its
// name (foreign_library_mentioned), as GNU ld then needs it for the reference when it comes; otherwise, as needing it
// shadows the other (#4194), only after a regular object's reference (foreign_regular_reference), and the library's
// reference needs it only as the providers decide (foreign_library_export_at, foreign_library_retains), which GNU ld may
// not. And a needed library that isn't a root, for a regular reference before it, which makes it one (foreign_load).
__attribute__((cold, noinline)) static uint32_t foreign_needed_library(const Foreign* foreign, const ForeignEntry* entry, uint64_t bound, const ForeignPlace* place)
{
    uint32_t result = UINT32_MAX;
    bool binds = false;
    // The regular reference, once a library that shares a name asks for it; and the library whose reference is first.
    const bool library_first = foreign->listing && foreign_library_position(foreign, entry->reference);
    const ForeignLibrary* referrer = library_first ? &foreign->libraries[foreign->inputs[(entry->reference >> 32) - 1].item] : 0;
    const bool placing = referrer != 0 && (referrer->root || referrer->placed);
    bool scanned = false;
    uint64_t regular = entry->reference;
    for (uint32_t l = 0; !binds && l < foreign->library_count && foreign_position(foreign->libraries[l].input, 0) < bound; l += 1)
    {
        const ForeignLibrary* library = &foreign->libraries[l];
        const bool needed = library->needed;
        const uint64_t position = foreign_position(library->input, 0);
        const bool twice = library_first && !needed && !library->shadowed && position > entry->reference && foreign_library_listable(foreign, l);
        // Left to the providers: only a regular reference counts it here.
        const bool deferred = twice && !(placing && !foreign_library_mentioned(foreign, l));
        if (deferred && !scanned)
        {
            regular = foreign_regular_reference(foreign, entry, place);
            scanned = true;
        }
        const bool counted = !library->shadowed && (needed || position > (deferred ? regular : entry->reference));
        binds = counted && foreign_probe_library(library, entry) != 0;
        // A needed library that isn't a root, needed for a library's reference, becomes one for a regular reference
        // before it, as GNU ld needs it when it comes and lists its names (foreign_list_names).
        const bool rooting = binds && needed && foreign->listing && !library->root;
        if (rooting && library_first && !scanned)
        {
            regular = foreign_regular_reference(foreign, entry, place);
            scanned = true;
        }
        result = binds && (!needed || (rooting && position > regular)) ? l : result;
    }
    return result;
}

// GNU ld's common rule, for a name whose common symbol has no strong definition: the first member after its earliest
// common symbol, in index order, that defines the name as global data loads. Out of foreign_decide's loop, as the
// probes are: a decision rarely takes them, and inlined they slowed every other's.
__attribute__((cold, noinline)) static void foreign_common_member(const Foreign* foreign, ForeignEntry* entry, ForeignLane* lane)
{
    entry->flags |= BUSTER_FOREIGN_ENTRY_DATA_PROBED;
    bool found = false;
    for (uint32_t a = 0; !found && a < foreign->archive_count; a += 1)
    {
        const ForeignArchive* archive = &foreign->archives[a];
        uint32_t begin = 0;
        uint32_t end = 0;
        import_index_bucket(&archive->lookup, entry->hash, &begin, &end);
        // The bucket's entries are in index order.
        for (uint32_t place = begin; !found && place < end; place += 1)
        {
            const uint32_t member = archive->lookup_members[place];
            const bool same = archive->lookup.hash[place] == entry->hash && archive->lookup_lengths[place] == entry->length &&
                              import_same_bytes(archive->lookup_names[place], entry->name, entry->length);
            const bool after = foreign_position(archive->input, member + 1) > entry->common;
            found = same && after && !foreign_member_loaded(archive, member) && foreign_member_defines_data(foreign, archive, member, entry, lane);
            if (found)
            {
                foreign_need(lane, a, member);
            }
        }
    }
}

// What an entry the round touched loads (see the section's comment): its first member, and by GNU ld's common rule the
// first member after its earliest common symbol that defines it as global data.
static void foreign_decide(const Foreign* foreign, ForeignTable* table, uint32_t e, const ForeignPlace* place, ForeignLane* lane)
{
    ForeignEntry* entry = &table->entries[e];
    // Where a member that loads for the name will define it, if one does.
    uint64_t loading = BUSTER_FOREIGN_NO_POSITION;
    // A member can load for a strong reference before every definition of the name, a later one included: GNU ld
    // takes the member that an archive between the two offers. Only an archive before the definition can offer one, so
    // a name defined before every archive isn't probed: one test that is mostly false, in place of the reference's
    // place against the definition's, which a program's names take either way.
    const bool probe = ((entry->flags & BUSTER_FOREIGN_ENTRY_ARCHIVES_PROBED) == 0) & (foreign->archives_begin < entry->defined) & (entry->reference < entry->defined);
    if (probe)
    {
        foreign_probe_archives(foreign, table, e, entry->defined, lane);
    }
    if ((entry->flags & BUSTER_FOREIGN_ENTRY_ARCHIVES_PROBED) != 0 && table->owners != 0 && table->owners[e].owner_archive != 0 && entry->reference != BUSTER_FOREIGN_NO_POSITION)
    {
        ForeignEntryOwner* owner = &table->owners[e];
        const ForeignArchive* archive = &foreign->archives[owner->owner_archive - 1];
        const uint64_t member_pos = foreign_position(archive->input, owner->owner_member + 1);
        // Both come before every definition; then a shared library before both shadows the member.
        const uint64_t bound = foreign_max(member_pos, entry->reference);
        const bool before = !foreign_member_loaded(archive, owner->owner_member) && bound < entry->defined;
        if (before && entry->visibility == 0)
        {
            foreign_probe_libraries(foreign, entry, owner, bound);
        }
        if (before && bound < foreign_shared_position(foreign, entry, owner))
        {
            foreign_need(lane, owner->owner_archive - 1, owner->owner_member);
            loading = member_pos;
        }
        else if (before && foreign->listing && foreign_member_eclipsed(foreign, entry, owner, bound, place))
        {
            // The member that the settling loads, unless a library is needed for an earlier reference by then: no
            // library after it is needed for the name meanwhile.
            lane->deferred = true;
            loading = member_pos;
        }
    }
    // A library under --as-needed is needed once a strong reference before it finds a name it exports still undefined:
    // a library before the name's definition and the member that loads for it, if any.
    const uint64_t undefined_until = foreign_min(entry->defined, loading);
    const bool waiting = (foreign->as_needed_waiting != 0) & (foreign->libraries_begin < undefined_until) & (entry->reference != BUSTER_FOREIGN_NO_POSITION) &
                         (entry->visibility == 0) & ((entry->flags & BUSTER_FOREIGN_ENTRY_REGULAR_REFERENCED) != 0);
    if (waiting)
    {
        const uint32_t library = foreign_needed_library(foreign, entry, undefined_until, place);
        if (library != UINT32_MAX)
        {
            foreign_need(lane, BUSTER_FOREIGN_LIBRARY_NEED, library);
        }
    }
    const bool common_rule = (entry->flags & BUSTER_FOREIGN_ENTRY_COMMON) != 0 && (entry->flags & (BUSTER_FOREIGN_ENTRY_STRONG_DEFINED | BUSTER_FOREIGN_ENTRY_DATA_PROBED)) == 0;
    if (common_rule)
    {
        foreign_common_member(foreign, entry, lane);
    }
}

// After a library was shadowed (Foreign.redecide): every entry of the partition decided again, its probe of the
// libraries made again if it found a shadowed one. A decision taken before only needs again what is loaded or needed
// already, which the load skips. The rare case, out of the round's loop.
__attribute__((cold, noinline)) static void foreign_redecide(const Foreign* foreign, ForeignTable* table, const ForeignPlace* place, ForeignLane* lane)
{
    for (uint32_t e = 0; e < table->count; e += 1)
    {
        ForeignEntry* entry = &table->entries[e];
        if (table->owners != 0 && table->owners[e].shared_library != 0 && foreign->libraries[table->owners[e].shared_library - 1].shadowed)
        {
            entry->flags &= (uint8_t)~BUSTER_FOREIGN_ENTRY_LIBRARIES_PROBED;
            table->owners[e].shared_library = 0;
            table->owners[e].shared_export = 0;
        }
        foreign_decide(foreign, table, e, place, lane);
    }
}

// The entry of `name` in a partition's table, or UINT32_MAX.
static uint32_t foreign_table_find(const ForeignTable* table, const uint8_t* name, uint32_t length, uint64_t hash)
{
    uint32_t result = UINT32_MAX;
    uint32_t slot = (uint32_t)hash & table->slot_mask;
    while (result == UINT32_MAX && table->slots != 0 && table->slots[slot] != 0)
    {
        const ForeignEntry* entry = &table->entries[table->slots[slot] - 1];
        result = entry->hash == hash && entry->length == length && import_same_bytes(entry->name, name, length) ? table->slots[slot] - 1 : UINT32_MAX;
        slot = (slot + 1) & table->slot_mask;
    }
    return result;
}

// The default versions that objects define so far are definitions of name@VERSION too: a reference to it loads no member
// after them, and needs no library.
__attribute__((cold, noinline)) static void foreign_define_defaults(const Foreign* foreign, ForeignTable* table, uint32_t partition)
{
    for (uint32_t l = 0; l < foreign->lanes; l += 1)
    {
        const ForeignLane* lane = &foreign->lane_states[l];
        for (uint32_t d = 0; d < lane->default_count; d += 1)
        {
            const ForeignDefault* definition = &lane->defaults[d];
            const uint32_t e = foreign_partition(foreign, definition->hash) == partition ? foreign_table_find(table, definition->name, definition->length, definition->hash) : UINT32_MAX;
            if (e != UINT32_MAX)
            {
                table->entries[e].defined = foreign_min(table->entries[e].defined, foreign->positions[definition->object]);
            }
        }
    }
}

// The partition's records of the round into its tables, then each touched entry's decision, or every entry's after a
// library was shadowed.
static void foreign_resolve_partition(Foreign* foreign, uint32_t partition, uint32_t index, ForeignLane* lane)
{
    ForeignRound* round = &foreign->rounds[index];
    ForeignTable* table = &foreign->tables[partition];
    const uint64_t first = round->partition_begin[partition];
    const uint64_t count = round->partition_begin[partition + 1] - first;
    // A later round's partitions are mostly empty: nothing to touch, and nothing to decide.
    table->touched_count = 0;
    bool result = count == 0 || foreign_touched_room(table, count, &lane->arena);
    if (result && count != 0)
    {
        const uint64_t total_items = (uint64_t)round->symbol_count + round->group_count;
        if (table->capacity == 0 && round->symbol_count != 0)
        {
            const uint64_t sym_count = total_items != 0 ? (count * round->symbol_count) / total_items : count;
            const uint64_t est = sym_count / (round->group_count != 0 ? 12 : 6);
            const uint32_t sym_target = est > (1u << 20) ? (1u << 20) : est > BUSTER_FOREIGN_TABLE_ENTRIES ? (uint32_t)est : BUSTER_FOREIGN_TABLE_ENTRIES;
            result = foreign_grow_to(table, sym_target, !foreign->has_groups, &lane->arena);
        }
        if (result && table->group_capacity == 0 && round->group_count >= foreign->partition_count)
        {
            const uint64_t grp_count = total_items != 0 ? (count * round->group_count) / total_items : count;
            const uint64_t est = grp_count / 12;
            const uint32_t grp_target = est > (1u << 20) ? (1u << 20) : est > BUSTER_FOREIGN_TABLE_ENTRIES ? (uint32_t)est : BUSTER_FOREIGN_TABLE_ENTRIES;
            result = foreign_grow_groups_to(table, grp_target, &lane->arena);
        }
    }
    if (result && count != 0)
    {
        result = foreign_resolve_records(foreign, round, index, table, round->records + first, count, &lane->arena);
    }
    if (BUSTER_UNLIKELY(foreign->defaults) && result && (count != 0 || foreign->redecide))
    {
        foreign_define_defaults(foreign, table, partition);
    }
    const bool every = foreign->redecide;
    const ForeignPlace place = {
        .table = table,
        .partition = partition,
        .round = index,
    };
    for (uint32_t t = 0; result && !every && t < table->touched_count; t += 1)
    {
        foreign_decide(foreign, table, table->touched[t], &place, lane);
    }
    if (result && every)
    {
        foreign_redecide(foreign, table, &place, lane);
    }
    if (!result)
    {
        foreign_fail(lane, foreign_failure(FOREIGN_ERROR_MEMORY, 0, 0, 0));
    }
}

static void foreign_resolve(Foreign* foreign, uint32_t index, ForeignLane* lane)
{
    uint64_t start = foreign_now();
    lane->need_count = 0;
    const Range64 partitions = lane_range(foreign->partition_count);
    for (uint64_t p = partitions.begin; p < partitions.end; p += 1)
    {
        foreign_resolve_partition(foreign, (uint32_t)p, index, lane);
    }
    start = foreign_time(lane, FOREIGN_PHASE_RESOLVE, start);
    BUSTER_UNUSED(start);
    lane_sync();
}

// Whether a lane deferred a member (ForeignLane.deferred), which then all are cleared of. Lane 0, between syncs.
static bool foreign_deferred(Foreign* foreign)
{
    bool deferred = false;
    for (uint32_t l = 0; l < foreign->lanes; l += 1)
    {
        deferred = deferred || foreign->lane_states[l].deferred;
        foreign->lane_states[l].deferred = false;
    }
    return deferred;
}

// Every lane, once the rounds and the providers have settled and a decision deferred a member (foreign_member_eclipsed):
// its partitions' members that only libraries GNU ld had dropped keep out, needed now. No later round can bring a
// reference before those libraries then, but from the members themselves, which come after them. Every entry is read,
// as foreign_redecide reads them, in the rare link that defers one.
__attribute__((cold, noinline)) static void foreign_settle(Foreign* foreign, ForeignLane* lane)
{
    uint64_t start = foreign_now();
    lane->need_count = 0;
    const Range64 partitions = lane_range(foreign->partition_count);
    for (uint64_t p = partitions.begin; p < partitions.end; p += 1)
    {
        const ForeignTable* table = &foreign->tables[p];
        // Every round's records so far, which hold the objects' references (foreign_regular_reference).
        const ForeignPlace place = {
            .table = table,
            .partition = (uint32_t)p,
            .round = foreign->round_count - 1,
        };
        for (uint32_t e = 0; table->owners != 0 && e < table->count; e += 1)
        {
            const ForeignEntry* entry = &table->entries[e];
            const ForeignEntryOwner* owner = &table->owners[e];
            const ForeignArchive* archive = (entry->flags & BUSTER_FOREIGN_ENTRY_ARCHIVES_PROBED) != 0 && owner->owner_archive != 0 && entry->reference != BUSTER_FOREIGN_NO_POSITION ? &foreign->archives[owner->owner_archive - 1] : 0;
            const uint64_t bound = archive != 0 ? foreign_max(foreign_position(archive->input, owner->owner_member + 1), entry->reference) : BUSTER_FOREIGN_NO_POSITION;
            const bool before = archive != 0 && !foreign_member_loaded(archive, owner->owner_member) && bound < entry->defined;
            if (before && bound >= foreign_shared_position(foreign, entry, owner) && foreign_member_eclipsed(foreign, entry, owner, bound, &place))
            {
                foreign_need(lane, owner->owner_archive - 1, owner->owner_member);
            }
        }
    }
    start = foreign_time(lane, FOREIGN_PHASE_RESOLVE, start);
    BUSTER_UNUSED(start);
    lane_sync();
}

// ---------------------------------------------------------------------------------------------------------------------
// Shared libraries' references and versions (#1590, #2910)
//
// With ForeignCommand.library_versions, which the source driver's mixed links ask for, the shared libraries' references
// and version needs are checked as the direct path checks its -l libraries' (bind_needed_libraries and bind_library_versions),
// so that a mixed link refuses what the direct link of the same libraries refuses, and writes no program that the loader
// refuses at startup. Each library's file is read beside its import (foreign_read_library): its DT_NEEDED names, each
// reference's version and the file it requires it of, its exports at versions other than their names' defaults, and
// its version needs. Then:
//   - A needed library's strong reference that requires a version binds, as GNU ld and lld bind it, only to an export
//     at that version, its name's default or not (foreign_library_exports_at), of the first library on the line that
//     has one, before the referring library or after it, as bind_library_edges counts them. A library under
//     --as-needed is needed for it, unless the referring library's own DT_NEEDED names it, which the loader then loads
//     for it, as GNU ld keeps it (foreign_retain_providers): each round, lane 0 follows the references of the libraries
//     needed so far, once each, and the libraries they need join the next round as a needed library's do.
//   - An unversioned strong reference uses a default export, or a surviving executable definition of default or
//     protected visibility. Its providers wait until archive resolution, COMDAT selection and the winners finish
//     (foreign_retain_unversioned): retaining them earlier could pull in an unnecessary provider's archive members.
//     Newly needed providers append reference objects and resume the rounds, one frontier at a time. A provider's
//     own references wait for its archive definitions before retaining further unversioned providers.
//   - With the final winners, retention is rebuilt from the regular roots (foreign_keep_libraries), suppressing
//     executable-satisfied edges. Archive extraction stays monotone, as elsewhere in this resolver. Then an unmatched
//     strong reference is refused (FOREIGN_ERROR_LIBRARY_UNDEFINED), unless, for an executable, a library that GNU ld's
//     DT_NEEDED search loads off the line exports it; the references of the libraries that search loads are checked
//     too (foreign_check_versions, foreign_search_offline, #4325). Executable definitions satisfy no versioned
//     reference. Each
//     version need of a loaded library, including the DT_NEEDED closure, is checked against the library its file names,
//     which must define it by name and vd_hash, unless it defines no versions or the need is weak (VER_FLG_WEAK), both
//     of which the loader only warns about (FOREIGN_ERROR_LIBRARY_VERSION).
// The resolution's names stay unversioned, and a library's versioned reference loads no archive member by its bare
// name (foreign_fold, #2911). These decisions share the scalar index probes of both paths: each needed library's strong
// reference finds its provider once, cached across frontiers and final validation. The existing partitioned winners
// supply executable definitions; no second index of the executable is built. Raw link-foreign leaves library_versions
// off and keeps its old behavior.

// Whether `version` is the name of `library`'s version definition at `index`.
static bool foreign_library_version_is(const ImportLibrary* library, uint16_t index, String8 version)
{
    const String8 at = runtime_library_version_name(library, index);
    return at.length != 0 && at.length == version.length && memcmp(at.pointer, version.pointer, version.length) == 0;
}

// Whether `library` exports the name at `version`: its name's default export, at that version if one is required, or
// with a version, an export at it that isn't its name's default (ImportLibrary.hidden, indexed by hash).
// Two probes of an index, and a version's name compared only for an export of
// the name: on a C program's mixed link, a lookup scanned libc.so.6's version definitions and 537 hidden exports, and
// the lookups were most of the 307,000 instructions the checks first added to it.
static bool foreign_library_exports_at(const ForeignLibrary* library, const uint8_t* name, uint32_t length, uint64_t hash, String8 version)
{
    const ImportLibrary* imported = &library->library;
    const uint32_t found = import_library_find(imported, name, length, hash);
    bool exported = found != 0 && (version.length == 0 || foreign_library_version_is(imported, imported->exports.version[found - 1], version));
    const RuntimeHiddenExports* others = &library->versions.hidden;
    uint32_t begin = 0;
    uint32_t end = 0;
    if (!exported && version.length != 0)
    {
        import_index_bucket(&library->hidden, hash, &begin, &end);
    }
    for (uint32_t place = begin; !exported && place < end; place += 1)
    {
        const uint32_t h = library->hidden.order[place];
        const bool same = library->hidden.hash[place] == hash && others->length[h] == length && memcmp(others->name[h], name, length) == 0;
        exported = same && foreign_library_version_is(imported, others->version[h], version);
    }
    return exported;
}

// Whether an archive after input `begin` and before input `end` has a member that defines the name, by its index (as
// foreign_probe_archives looks). The rare case of foreign_library_export_at, past a library passed over.
__attribute__((cold, noinline)) static bool foreign_archive_defines(const Foreign* foreign, const uint8_t* name, uint32_t length, uint64_t hash, uint32_t begin, uint32_t end)
{
    bool found = false;
    for (uint32_t a = 0; !found && a < foreign->archive_count; a += 1)
    {
        const ForeignArchive* archive = &foreign->archives[a];
        const bool between = archive->input > begin && archive->input < end;
        uint32_t first = 0;
        uint32_t last = 0;
        if (between)
        {
            import_index_bucket(&archive->lookup, hash, &first, &last);
        }
        for (uint32_t place = first; !found && place < last; place += 1)
        {
            found = archive->lookup.hash[place] == hash && archive->lookup_lengths[place] == length && import_same_bytes(archive->lookup_names[place], name, length);
        }
    }
    return found;
}

// The first library on the line that exports the name at `version` (foreign_library_exports_at) for library
// `referrer`'s reference, or UINT32_MAX: not a shadowed one, nor one that a later library of its name eclipses while it
// isn't needed itself (#4194), unless it comes after the referrer and GNU ld's needed list doesn't name it
// (ForeignLibrary.listed). GNU ld decides left to right: such a library comes when the reference is there, and is
// needed for it, which then shadows the later one of its name; one that the needed list names is not, and the later
// one gets the name. So a library after the referrer whose name another one has too, and that the list names, is
// passed over for a later exporter, eclipsed or not, as GNU ld's on_needed_list leaves it, unless it is needed, or
// made needed in the round (`needed`, or 0), for an object's reference (ForeignLibrary.root) or without --as-needed;
// where no later library exports the name, the first such one that isn't eclipsed is taken, whose file the loader gets
// for the list. One needed only for a library's reference is passed over too, once the list names it (#4325): a
// library that a later round needs for a regular reference, an archive member's say, may list its name, which GNU ld
// had on the list when it came to it; the keep pass then drops it (foreign_keep_libraries). And an unversioned
// reference has none where an archive after a library passed over, and before the next that is taken, has a member
// that defines the name (foreign_archive_defines, #4630): GNU ld loads it for the name, still undefined there.
static uint32_t foreign_library_export_at(const Foreign* foreign, const uint8_t* needed, uint32_t referrer, const uint8_t* name, uint32_t length, uint64_t hash, String8 version)
{
    uint32_t result = UINT32_MAX;
    uint32_t passed = UINT32_MAX;
    // The first library passed over that exports the name, eclipsed or not: the archives after it are looked in.
    uint32_t skipped = UINT32_MAX;
    const uint32_t count = foreign->library_count;
    const uint32_t referrer_input = foreign->libraries[referrer].input;
    for (uint32_t m = 0; result == UINT32_MAX && m < count; m += 1)
    {
        const ForeignLibrary* library = &foreign->libraries[m];
        const bool after = referrer_input < library->input;
        const bool listed = after && library->listed && foreign_library_listable(foreign, m);
        const bool now = library->needed || (needed != 0 && needed[m] != 0);
        const bool held = now && (!listed || library->root || !library->as_needed);
        const bool named = !library->shadowed && (held || (after ? !listed : !library->eclipsed));
        const bool kept = !library->shadowed && !held && !library->eclipsed && listed && passed == UINT32_MAX;
        const bool over = !library->shadowed && !held && listed && skipped == UINT32_MAX;
        const bool exports = (named || kept || over) && foreign_library_exports_at(library, name, length, hash, version);
        result = named && exports ? m : UINT32_MAX;
        passed = kept && exports ? m : passed;
        skipped = over && exports ? m : skipped;
    }
    // GNU ld reaches an archive after a library it passed over with the name still undefined, and loads the member that
    // defines it (#4630), as foreign_member_eclipsed decides: the reference then has no library for its provider, and the
    // member's definition satisfies it. Only an unversioned reference loads a member (#2911).
    const uint32_t end = result != UINT32_MAX ? foreign->libraries[result].input : foreign->input_count;
    const bool member = skipped != UINT32_MAX && version.length == 0 && foreign_archive_defines(foreign, name, length, hash, foreign->libraries[skipped].input, end);
    return member ? UINT32_MAX : result != UINT32_MAX ? result : passed;
}

// A library's bits in foreign_retain_providers's `wanted`, where two libraries share a name: a reference followed in
// the pass has it for a fresh provider (BUSTER_FOREIGN_WANTED), a reference of a library that doesn't list its name
// (BUSTER_FOREIGN_WANTED_BY).
#define BUSTER_FOREIGN_WANTED 1u
#define BUSTER_FOREIGN_WANTED_BY 2u
// In foreign_retain_unversioned's `wanted`: a reference that wants it would place it.
#define BUSTER_FOREIGN_WANTED_PLACING 32u

// Whether library `l`'s reference `r`, whose provider (ForeignLibrary.providers) comes after it, would now go to
// another library (foreign_library_export_at, with the libraries made needed in the round, `needed`, or 0): GNU ld's
// needed list names the provider by then, and GNU ld passes over it (#4194). A choice that moves is followed again; one
// that can't move, as no other library exports the name, stays.
__attribute__((cold, noinline)) static bool foreign_reference_lapsed(const Foreign* foreign, const uint8_t* needed, uint32_t l, uint32_t r)
{
    const ForeignLibrary* library = &foreign->libraries[l];
    const ImportReferences* references = &library->library.references;
    const uint32_t m = library->providers[r];
    const bool after = m != UINT32_MAX && library->input < foreign->libraries[m].input;
    return after && foreign_library_export_at(foreign, needed, l, references->name[r], references->length[r], references->hash[r], library->versions.reference_versions[r]) != m;
}

// Where two libraries share a name and GNU ld's needed list has come to name a library since the choices were last
// checked (Foreign.relisted): the followed libraries with a choice of a provider that the list came to name after they
// were followed (ForeignLibrary.listed_at, .followed_at) are followed again where one now moves
// (foreign_reference_lapsed), at most `budget` of them; the others' choices hold at the list's epoch. Only such a
// choice is read: one made while the list named its provider stands. The libraries past the budget are read at the
// next check (Foreign.relisted stays). Returns how many libraries are followed again.
__attribute__((cold, noinline)) static uint64_t foreign_refollow_lapsed(Foreign* foreign, const uint8_t* needed, uint64_t budget)
{
    uint64_t refollowed = 0;
    uint32_t l = 0;
    for (; refollowed < budget && l < foreign->library_count; l += 1)
    {
        ForeignLibrary* library = &foreign->libraries[l];
        const uint32_t reference_count = library->followed && library->providers != 0 ? library->library.references.count : 0;
        bool chose = false;
        for (uint32_t r = 0; !chose && r < reference_count; r += 1)
        {
            const uint32_t m = library->providers[r];
            const ForeignLibrary* provider = m != UINT32_MAX ? &foreign->libraries[m] : 0;
            const bool relisted = provider != 0 && provider->listed && provider->listed_at > library->followed_at;
            chose = relisted && foreign_reference_lapsed(foreign, needed, l, r);
        }
        library->followed = library->followed && !chose;
        library->followed_at = reference_count != 0 ? foreign->list_epoch : library->followed_at;
        refollowed += chose ? 1 : 0;
    }
    foreign->relisted = l < foreign->library_count;
    return refollowed;
}

// Lane 0, in foreign_retain_providers: library `l`'s strong references followed to their providers
// (foreign_library_export_at), where it is needed (or made needed in the round, `needed`) and not followed yet or since a
// choice of it lapsed. A versioned reference's fresh provider, one not needed yet, is wanted (`wanted`, where two
// libraries share a name) for foreign_decide_providers, or else retained at once where foreign_library_retains says.
// Returns whether it retained one.
static bool foreign_follow_library(Foreign* foreign, uint8_t* needed, uint8_t* wanted, uint32_t l, ForeignLane* lane)
{
    ForeignLibrary* library = &foreign->libraries[l];
    const bool follow = !library->followed && !library->shadowed && (library->needed || needed[l] != 0);
    const ImportReferences* references = &library->library.references;
    const uint32_t reference_count = references->count;
    bool more = false;
    // Found again, a library's providers take the room they had.
    if (follow && library->providers == 0)
    {
        library->providers = BUSTER_ARENA_PUSH_ARRAY(&foreign->arena, uint32_t, (uint64_t)reference_count + 1);
        if (library->providers == 0)
        {
            foreign_fail(lane, foreign_failure(FOREIGN_ERROR_MEMORY, 0, 0, 0));
        }
    }
    for (uint32_t r = 0; follow && library->providers != 0 && r < reference_count; r += 1)
    {
        const String8 version = library->versions.reference_versions[r];
        const uint32_t m = references->weak[r] == 0 ?
                               foreign_library_export_at(foreign, needed, l, references->name[r], references->length[r], references->hash[r], version) :
                               UINT32_MAX;
        library->providers[r] = m;
        const bool provided = version.length != 0 && m != UINT32_MAX && m != l;
        ForeignLibrary* provider = &foreign->libraries[provided ? m : l];
        const bool fresh = provided && !provider->needed && needed[m] == 0;
        if (fresh && wanted != 0)
        {
            const bool by = !foreign_library_lists(library, foreign_library_name(foreign, provider));
            wanted[m] |= BUSTER_FOREIGN_WANTED | (by ? BUSTER_FOREIGN_WANTED_BY : 0);
        }
        else if (fresh && foreign_library_retains(foreign, library, m))
        {
            needed[m] = 1;
            more = true;
        }
    }
    library->followed_at = follow ? foreign->list_epoch : library->followed_at;
    library->followed = library->followed || (follow && library->providers != 0);
    return more;
}

// foreign_retain_providers's `wanted` bits for library `m`, read again from the choices: a followed library that is
// needed (or made needed in the round, `needed`) and chose it for a versioned reference while it isn't needed. For
// foreign_decide_providers, after a choice was followed again, which may have moved away from it.
__attribute__((cold, noinline)) static uint8_t foreign_wanted_again(const Foreign* foreign, const uint8_t* needed, uint32_t m)
{
    uint8_t result = 0;
    const ForeignLibrary* provider = &foreign->libraries[m];
    const bool fresh = !provider->needed && needed[m] == 0;
    for (uint32_t l = 0; fresh && l < foreign->library_count; l += 1)
    {
        const ForeignLibrary* library = &foreign->libraries[l];
        const bool live = library->followed && library->providers != 0 && !library->shadowed && (library->needed || needed[l] != 0);
        const uint32_t reference_count = live && l != m ? library->library.references.count : 0;
        for (uint32_t r = 0; r < reference_count; r += 1)
        {
            if (library->providers[r] == m && library->versions.reference_versions[r].length != 0)
            {
                const bool by = !foreign_library_lists(library, foreign_library_name(foreign, provider));
                result |= BUSTER_FOREIGN_WANTED | (by ? BUSTER_FOREIGN_WANTED_BY : 0);
            }
        }
    }
    return result;
}

// In foreign_decide_providers's sweep, where two libraries share a name and the list came to name a library since the
// choices were last checked (Foreign.relisted): each followed library's choice of a provider after it that the list
// came to name after it was followed is read again (foreign_library_export_at), and where it moves, the reference takes
// the new one, whose fresh provider a versioned reference wants, as foreign_follow_library wants it. Only such a
// reference is read again, not the library's others, which foreign_refollow_lapsed would follow again whole: a sweep
// reads the list again after each retention, and a library of a thousand references was followed again whole each
// time. At most `budget` libraries have a choice moved; the libraries past it are read at the next check
// (Foreign.relisted stays). Returns how many had one moved.
__attribute__((cold, noinline)) static uint64_t foreign_refollow_stale(Foreign* foreign, uint8_t* needed, uint8_t* wanted, uint64_t budget)
{
    uint64_t moved = 0;
    uint32_t l = 0;
    for (; moved < budget && l < foreign->library_count; l += 1)
    {
        ForeignLibrary* library = &foreign->libraries[l];
        const bool live = library->followed && library->providers != 0 && !library->shadowed && (library->needed || needed[l] != 0);
        const ImportReferences* references = &library->library.references;
        const uint32_t reference_count = live ? references->count : 0;
        bool chose = false;
        for (uint32_t r = 0; r < reference_count; r += 1)
        {
            const uint32_t m = library->providers[r];
            const ForeignLibrary* provider = m != UINT32_MAX && m != l ? &foreign->libraries[m] : 0;
            const bool stale = provider != 0 && provider->listed && provider->listed_at > library->followed_at && library->input < provider->input;
            const String8 version = library->versions.reference_versions[r];
            const uint32_t now = stale ? foreign_library_export_at(foreign, needed, l, references->name[r], references->length[r], references->hash[r], version) : m;
            library->providers[r] = now;
            chose = chose || now != m;
            const bool provided = now != m && version.length != 0 && now != UINT32_MAX && now != l;
            ForeignLibrary* next = provided ? &foreign->libraries[now] : 0;
            if (next != 0 && !next->needed && needed[now] == 0)
            {
                const bool by = !foreign_library_lists(library, foreign_library_name(foreign, next));
                wanted[now] |= BUSTER_FOREIGN_WANTED | (by ? BUSTER_FOREIGN_WANTED_BY : 0);
            }
        }
        library->followed_at = live ? foreign->list_epoch : library->followed_at;
        moved += chose ? 1 : 0;
    }
    foreign->relisted = l < foreign->library_count;
    return moved;
}

// Where two libraries share a name, after a pass of foreign_retain_providers's follows: the fresh providers that the
// pass's references chose (`wanted`) are decided in one sweep in link order, as GNU ld comes to them, each with GNU
// ld's needed list as the libraries before it leave it (foreign_list_names, read again after each retention or follow):
// one that a referrer that doesn't list its name wants and the list doesn't name is retained (`needed`), as
// foreign_library_retains decides, and claims its name (foreign_shadow_named). As GNU ld has a library's references
// when it needs it, a retained one's references are followed at once (#4325), and the providers they choose after it
// are decided later in the same sweep: a library it places there lists its names before GNU ld comes to a later
// provider. A choice of a library that the list came to name since is stale where foreign_library_export_at now passes
// over it (#4194): such a choice is read again (foreign_refollow_stale), also at once, so that the later exporter a
// reference moves to is decided where GNU ld comes to it. Each read moves a choice past a library
// the list came to name, and while the list only grows a library comes to it once, so a call follows again fewer
// libraries than the square of their count; as the list read again may also drop a name, a call follows again at most
// that many (`refollows` counts them), and leaves a stale choice past that to the next check: the next round's, or the
// unversioned providers' pass's, which resumes the rounds. A provider wanted before the sweep's place, by a reference
// followed meanwhile, waits for the next pass. Returns whether there is more to follow.
__attribute__((cold, noinline)) static bool foreign_decide_providers(Foreign* foreign, uint8_t* needed, uint8_t* wanted, uint64_t* refollows, ForeignLane* lane)
{
    const uint32_t count = foreign->library_count;
    const uint64_t limit = (uint64_t)count * count;
    bool more = false;
    bool dirty = true;
    // Whether a choice was followed again in the sweep: a wanted provider is then read again (foreign_wanted_again).
    bool moved = false;
    for (uint32_t m = 0; m <= count; m += 1)
    {
        const bool deciding = m == count || (wanted[m] & BUSTER_FOREIGN_WANTED) != 0;
        if (deciding && dirty)
        {
            foreign_list_names(foreign, needed, lane);
        }
        if (deciding && (dirty || m == count))
        {
            const uint64_t refollowed = foreign->relisted && *refollows < limit ? foreign_refollow_stale(foreign, needed, wanted, limit - *refollows) : 0;
            *refollows += refollowed;
            if (refollowed != 0)
            {
                foreign_list_names(foreign, needed, lane);
            }
            more = more || refollowed != 0;
            moved = moved || refollowed != 0;
        }
        if (moved && m < count && deciding)
        {
            wanted[m] = foreign_wanted_again(foreign, needed, m);
        }
        ForeignLibrary* library = m < count ? &foreign->libraries[m] : 0;
        const bool listed = library != 0 && library->listed && foreign_library_listable(foreign, m);
        const bool retained = library != 0 && deciding && !listed && !library->shadowed && !library->needed && needed[m] == 0 && (wanted[m] & BUSTER_FOREIGN_WANTED_BY) != 0;
        if (library != 0 && deciding)
        {
            wanted[m] = 0;
        }
        // A choice its references make of a library its own DT_NEEDED names put on the list is stale at the next
        // decision, which reads the list again (foreign_refollow_stale).
        if (retained)
        {
            needed[m] = 1;
            foreign_shadow_named(foreign, m);
            more = foreign_follow_library(foreign, needed, wanted, m, lane) || true;
        }
        dirty = deciding ? retained : dirty;
    }
    // A provider wanted before the sweep's place waits for the next pass.
    for (uint32_t m = 0; m < count; m += 1)
    {
        more = more || (wanted[m] & BUSTER_FOREIGN_WANTED) != 0;
    }
    return more;
}

// Lane 0, each round: the versioned strong references of the libraries needed before the round or made needed by it
// (`needed`, a byte each), each library's once, followed to the first library that exports them at their versions
// (foreign_library_export_at); a library under --as-needed that isn't needed yet is made needed in `needed`, as
// foreign_library_retains decides, and its references are followed in turn. Cache every strong reference's
// provider once, including unversioned references, whose retention waits for the executable's winners; but after a
// library was shadowed or eclipsed (Foreign.redecide), every needed library's again, as a provider may have been
// shadowed or eclipsed since. Before following any, the libraries made needed claim their names in link order, as
// foreign_load_library will load them: a later one of a name is shadowed before its references are followed, which
// would retain providers that GNU ld never reaches, and an earlier one is eclipsed before it can be found as a provider;
// and GNU ld's needed list is read again with them, which places the providers (foreign_list_names). Where two
// libraries share a name, the providers a pass's follows make needed are decided after them, in link order
// (foreign_decide_providers): a library followed later in the pass may place one before them, whose DT_NEEDED names
// GNU ld has on its list when it comes to them.
static void foreign_retain_providers(Foreign* foreign, uint8_t* needed, ForeignLane* lane)
{
    const uint32_t count = foreign->library_count;
    for (uint32_t l = 0; foreign->redecide && l < count; l += 1)
    {
        foreign->libraries[l].followed = false;
    }
    Scratch scratch = scratch_begin(&lane->arena);
    uint8_t* wanted = foreign->listing ? BUSTER_ARENA_PUSH_ARRAY(scratch.arena, uint8_t, (uint64_t)count + 1) : 0;
    if (foreign->listing && wanted == 0)
    {
        foreign_fail(lane, foreign_failure(FOREIGN_ERROR_MEMORY, 0, 0, 0));
    }
    else if (wanted != 0)
    {
        memset(wanted, 0, (uint64_t)count + 1);
    }
    uint64_t refollows = 0;
    bool more = true;
    while (more)
    {
        more = false;
        for (uint32_t l = 0; l < count; l += 1)
        {
            if (needed[l] != 0 && !foreign->libraries[l].shadowed)
            {
                foreign_shadow_named(foreign, l);
            }
        }
        foreign_list_names(foreign, needed, lane);
        for (uint32_t l = 0; l < count; l += 1)
        {
            more = foreign_follow_library(foreign, needed, wanted, l, lane) || more;
        }
        more = (wanted != 0 && foreign_decide_providers(foreign, needed, wanted, &refollows, lane)) || more;
    }
    scratch_end(scratch);
    // The providers of the references followed last are placed (foreign_list_names) before the next round decides.
    foreign_list_names(foreign, needed, lane);
}

// After foreign_winners: only a surviving definition visible to the loader satisfies an unversioned reference.
// Hidden/internal definitions, an archive's that --exclude-libs names and non-default versions cannot interpose on it; a
// versioned reference needs its version.
static bool foreign_library_satisfied(const Foreign* foreign, const ForeignLibrary* library, uint32_t reference)
{
    const ImportReferences* references = &library->library.references;
    const bool unversioned = library->versions.reference_versions[reference].length == 0;
    const uint32_t found = unversioned ? foreign_find_name(foreign, references->name[reference], references->length[reference], references->hash[reference]) : 0;
    const ForeignNames* names = &foreign->names;
    const uint8_t resolution = found != 0 ? names->resolution[found - 1] : FOREIGN_RESOLUTION_UNDEFINED;
    const bool defined = resolution == FOREIGN_RESOLUTION_STRONG || resolution == FOREIGN_RESOLUTION_COMMON || resolution == FOREIGN_RESOLUTION_WEAK;
    const uint8_t visibility = found != 0 ? names->visibility[found - 1] : STV_HIDDEN;
    const bool excluded = defined && foreign->excluded != 0 && foreign->excluded[foreign->objects[names->winner[found - 1].object].input] != 0;
    return defined && !excluded && (visibility == STV_DEFAULT || visibility == STV_PROTECTED);
}

// Whether the executable's definition that satisfies library `referrer`'s unversioned reference (foreign_library_satisfied)
// comes after library `provider` on the line. The rare case of foreign_library_unsatisfied: a placed provider's.
__attribute__((cold, noinline)) static bool foreign_definition_after(const Foreign* foreign, const ForeignLibrary* referrer, uint32_t reference, uint32_t provider)
{
    const ImportReferences* references = &referrer->library.references;
    const uint32_t found = foreign_find_name(foreign, references->name[reference], references->length[reference], references->hash[reference]);
    const uint32_t object = found != 0 ? foreign_symbol_object(foreign, foreign->names.symbol[found - 1]) : 0;
    return found != 0 && foreign->positions[object] > foreign_position(foreign->libraries[provider].input, 0);
}

// Whether library `referrer`'s reference still needs its provider `provider` once the winners are final: no visible
// executable definition satisfies it, or, where the provider is placed (ForeignLibrary.placed), the definition comes
// after it: GNU ld needed the provider for the reference when it came, before an archive member loaded later (or an
// object after it) defined the name, keeps it, and keeps its DT_NEEDED names on the needed list (foreign_list_names)
// that later references were decided by. lld counts the definition and drops the provider (#4631).
static bool foreign_library_unsatisfied(const Foreign* foreign, const ForeignLibrary* referrer, uint32_t reference, uint32_t provider)
{
    const bool satisfied = foreign_library_satisfied(foreign, referrer, reference);
    return !satisfied || (foreign->libraries[provider].placed && foreign_definition_after(foreign, referrer, reference, provider));
}

// Lane 0: retain a previously unneeded library and append its reference object, if any, to the next frontier; but not a
// library that an earlier one of its name shadows, needed in the same round, say: the next round decides its names
// again (Foreign.redecide).
static uint32_t foreign_load_library(Foreign* foreign, uint32_t index)
{
    ForeignLibrary* library = &foreign->libraries[index];
    const bool loads = !library->shadowed;
    library->needed = loads;
    foreign->as_needed_waiting -= loads ? 1 : 0;
    if (loads)
    {
        foreign_shadow_named(foreign, index);
    }
    const uint32_t added = loads && library->library.references.count != 0 ? 1 : 0;
    if (added != 0)
    {
        const uint32_t id = foreign->object_count;
        const uint64_t position = foreign_position(library->input, 0);
        library->object = id + 1;
        foreign->objects[id] = (ForeignObject){
            .position = position,
            .input = library->input,
            .library = index + 1,
        };
        foreign->positions[id] = position;
        foreign->object_count += 1;
    }
    return added;
}

// Where two libraries share a name: the unversioned providers that foreign_retain_unversioned's references want
// (`wanted`, BUSTER_FOREIGN_WANTED, and BUSTER_FOREIGN_WANTED_PLACING where a reference would place one, foreign_library_unplaced),
// decided in link order, as GNU ld comes to them, each with GNU ld's needed list as the libraries before it leave it
// (foreign_list_names, read again after each retention): one that the list names is not retained. A choice of a
// library that the list came to name is stale where foreign_library_export_at now passes over it
// (foreign_retain_unversioned's foreign_refollow_lapsed): the rounds resume, and every library's references are
// followed again (Foreign.shadowing, then Foreign.redecide). Returns how many reference objects it added.
__attribute__((cold, noinline)) static uint32_t foreign_decide_unversioned(Foreign* foreign, const uint8_t* wanted, ForeignLane* lane)
{
    uint32_t added = 0;
    bool dirty = false;
    for (uint32_t m = 0; m < foreign->library_count; m += 1)
    {
        if ((wanted[m] & BUSTER_FOREIGN_WANTED) != 0)
        {
            if (dirty)
            {
                foreign_list_names(foreign, 0, lane);
            }
            ForeignLibrary* provider = &foreign->libraries[m];
            const bool listed = provider->listed && foreign_library_listable(foreign, m);
            added += !listed && !provider->needed ? foreign_load_library(foreign, m) : 0;
            provider->pinned = provider->pinned || (!listed && (wanted[m] & BUSTER_FOREIGN_WANTED_PLACING) != 0 && provider->needed);
            provider->placed = provider->placed || provider->pinned;
            dirty = !listed;
        }
    }
    return added;
}

// Lane 0, after archive resolution and the winners: one frontier of unversioned providers. A newly retained
// library is not followed here: its references must first resolve and load any archive definitions, which may make
// another provider unnecessary. Looking before these winners could load an unnecessary provider's archive members.
// Where two libraries share a name, the providers are decided after every reference, in link order
// (foreign_decide_unversioned). Returns how many reference objects it added, and one more when a library was shadowed
// (Foreign.redecide).
static uint32_t foreign_retain_unversioned(Foreign* foreign, ForeignLane* lane)
{
    const uint32_t count = foreign->library_count;
    uint32_t added = 0;
    Scratch scratch = scratch_begin(&lane->arena);
    uint8_t* wanted = foreign->listing ? BUSTER_ARENA_PUSH_ARRAY(scratch.arena, uint8_t, (uint64_t)count + 1) : 0;
    if (foreign->listing && wanted == 0)
    {
        foreign_fail(lane, foreign_failure(FOREIGN_ERROR_MEMORY, 0, 0, 0));
    }
    else if (wanted != 0)
    {
        memset(wanted, 0, (uint64_t)count + 1);
    }
    foreign_list_names(foreign, 0, lane);
    for (uint32_t l = 0; l < count; l += 1)
    {
        const ForeignLibrary* library = &foreign->libraries[l];
        const ImportReferences* references = &library->library.references;
        const uint32_t reference_count = library->needed && library->followed ? references->count : 0;
        for (uint32_t r = 0; r < reference_count; r += 1)
        {
            const uint32_t m = library->providers[r];
            const bool candidate = references->weak[r] == 0 && library->versions.reference_versions[r].length == 0 && m != UINT32_MAX && m != l;
            ForeignLibrary* provider = candidate ? &foreign->libraries[m] : 0;
            const bool unplaced = provider != 0 && foreign_library_unplaced(foreign, library, provider);
            // Where GNU ld has the referrer when the provider comes (a root or placed one before it), a definition
            // after the provider leaves the reference undefined there, and GNU ld needs the provider (#4194), whether
            // its name is its own or not (#4631): an archive member after it may define the name, which lld counts.
            const bool positional = provider != 0 && (library->root || library->placed) && library->input < provider->input;
            const bool unsatisfied = provider != 0 && (!foreign_library_satisfied(foreign, library, r) || (positional && foreign_definition_after(foreign, library, r, m)));
            const bool wants = provider != 0 && (!provider->needed || unplaced) && unsatisfied;
            if (wants && wanted != 0 && !foreign_library_lists(library, foreign_library_name(foreign, provider)))
            {
                wanted[m] |= BUSTER_FOREIGN_WANTED | (unplaced ? BUSTER_FOREIGN_WANTED_PLACING : 0);
            }
            else if (wants && wanted == 0 && foreign_library_retains(foreign, library, m))
            {
                added += provider->needed ? 0 : foreign_load_library(foreign, m);
                provider->pinned = provider->pinned || (unplaced && provider->needed);
                provider->placed = provider->placed || provider->pinned;
            }
            // Where GNU ld's list can pass over no library, foreign_list_names places nothing: a provider GNU ld
            // needs for such a reference when it comes is placed here, so that the keep pass keeps it
            // (foreign_library_unsatisfied) and its own references place theirs in turn.
            if (wanted == 0 && positional && unsatisfied && provider->needed && !foreign_library_lists(library, foreign_library_name(foreign, provider)))
            {
                provider->placed = true;
            }
        }
    }
    added += wanted != 0 ? foreign_decide_unversioned(foreign, wanted, lane) : 0;
    scratch_end(scratch);
    // A library placed here places its versioned references' providers in turn. A choice that the list made stale
    // (foreign_refollow_lapsed) resumes the rounds, and every library's references are followed again.
    foreign_list_names(foreign, 0, lane);
    foreign->shadowing = foreign->shadowing || (foreign->relisted && foreign_refollow_lapsed(foreign, 0, UINT64_MAX) != 0);
    foreign->rounds[foreign->round_count].end_object = foreign->object_count;
    // A retained provider that shadows a library resumes the rounds, as foreign_load's do.
    foreign->redecide = foreign->shadowing;
    foreign->shadowing = false;
    added += foreign->redecide ? 1 : 0;
    return added;
}

// Lane 0, with the final winners: rebuild provider retention from the original regular roots, suppressing edges
// satisfied by the executable. An archive member loaded by a provider may define an earlier library's reference.
// Archive extraction stays monotone, but that reference no longer needs the provider or its otherwise unused closure.
// A library without --as-needed that a needed one of its name shadows keeps that one (#4194): GNU ld never drops a
// DT_NEEDED name, and a library without --as-needed always has its name needed. A placed provider stays for a
// reference that a definition after it satisfies (foreign_library_unsatisfied), whether its name is shared or not.
static void foreign_keep_libraries(Foreign* foreign, ForeignLane* lane)
{
    const uint32_t count = foreign->library_count;
    bool candidates = false;
    for (uint32_t l = 0; l < count; l += 1)
    {
        candidates = candidates || (foreign->libraries[l].needed && !foreign->libraries[l].root);
    }
    if (candidates)
    {
        foreign_list_names(foreign, 0, lane);
        // A provider that was already needed emitted no new need when a later archive's regular reference used it.
        const ForeignNames* names = &foreign->names;
        const uint32_t name_count = names->count;
        for (uint32_t n = 0; n < name_count; n += 1)
        {
            if (names->resolution[n] == FOREIGN_RESOLUTION_SHARED && (names->flags[n] & BUSTER_FOREIGN_NAME_REGULAR_REFERENCED) != 0)
            {
                ForeignLibrary* library = &foreign->libraries[names->library[n]];
                library->root = library->root || library->needed;
            }
        }
        Scratch scratch = scratch_begin(&lane->arena);
        // 0: absent, 1: to follow, 2: followed. Each reachable library's cached edges are read once.
        uint8_t* needed = BUSTER_ARENA_PUSH_ARRAY(scratch.arena, uint8_t, (uint64_t)count + 1);
        if (needed == 0)
        {
            foreign_fail(lane, foreign_failure(FOREIGN_ERROR_MEMORY, 0, 0, 0));
        }
        for (uint32_t l = 0; needed != 0 && l < count; l += 1)
        {
            needed[l] = foreign->libraries[l].root ? 1 : 0;
        }
        for (uint32_t l = 0; needed != 0 && l < count; l += 1)
        {
            const ForeignLibrary* library = &foreign->libraries[l];
            const uint32_t m = library->shadowed && !library->as_needed ? foreign_library_loaded(foreign, foreign_library_name(foreign, library)) : UINT32_MAX;
            if (m != UINT32_MAX && foreign->libraries[m].needed)
            {
                needed[m] = 1;
            }
        }
        bool more = needed != 0;
        while (more)
        {
            more = false;
            for (uint32_t l = 0; l < count; l += 1)
            {
                const ForeignLibrary* library = &foreign->libraries[l];
                const uint32_t reference_count = needed[l] == 1 ? library->library.references.count : 0;
                needed[l] = needed[l] == 1 ? 2 : needed[l];
                for (uint32_t r = 0; r < reference_count; r += 1)
                {
                    const uint32_t m = library->providers[r];
                    if (m != UINT32_MAX && needed[m] == 0 && !foreign->libraries[m].shadowed && foreign_library_unsatisfied(foreign, library, r, m) &&
                        foreign_library_retains(foreign, library, m))
                    {
                        needed[m] = 1;
                        more = true;
                    }
                }
            }
        }
        for (uint32_t l = 0; needed != 0 && l < count; l += 1)
        {
            ForeignLibrary* library = &foreign->libraries[l];
            const bool kept = needed[l] != 0 && !library->shadowed;
            foreign->as_needed_waiting += library->needed && !kept ? 1 : 0;
            library->needed = kept;
        }
        scratch_end(scratch);
    }
}

// Whether a library the program loads (`loaded`, a byte each) exports a library's reference at its version, where the
// loader binds it. Out of the check's loop: only a reference whose provider the program doesn't load asks, as where GNU
// ld's needed list names the provider's name (#4194): GNU ld then binds the reference to the library its DT_NEEDED
// search loads for the name, the needed one or else the first on the line, and refuses it if that one lacks it. With
// `loaded` 0, whether any library on the line exports it, a shadowed or eclipsed one included.
__attribute__((cold, noinline)) static bool foreign_loaded_exports(const Foreign* foreign, const uint8_t* loaded, const ForeignLibrary* library, uint32_t reference)
{
    const ImportReferences* references = &library->library.references;
    const String8 version = library->versions.reference_versions[reference];
    bool found = false;
    for (uint32_t m = 0; !found && m < foreign->library_count; m += 1)
    {
        found = (loaded == 0 || loaded[m] != 0) && foreign_library_exports_at(&foreign->libraries[m], references->name[reference], references->length[reference], references->hash[reference], version);
    }
    return found;
}

// The library on the line that GNU ld's DT_NEEDED search takes for a DT_NEEDED entry's `name` (ldelf_check_needed),
// or UINT32_MAX: the first whose file has the name, as the command line gives a path or as a -l search finds it (its
// basename), or whose soname is the name, and a needed one before one that isn't. It is the file the loader opens
// for the name beside the program, where a file on the line is named another library's soname, which
// foreign_library_loaded, by soname alone, passes by. For foreign_check_versions's closure and GNU ld's DT_NEEDED
// search (foreign_search_offline), as rare.
__attribute__((cold, noinline)) static uint32_t foreign_library_searched(const Foreign* foreign, String8 name)
{
    uint32_t result = UINT32_MAX;
    for (uint32_t m = 0; m < foreign->library_count; m += 1)
    {
        const ForeignLibrary* library = &foreign->libraries[m];
        const ForeignInput* input = &foreign->inputs[library->input];
        String8 file = (input->flags & BUSTER_FOREIGN_INPUT_LIBRARY) != 0 ? input->path : input->name;
        for (uint64_t i = file.length; (input->flags & BUSTER_FOREIGN_INPUT_LIBRARY) != 0 && i != 0; i -= 1)
        {
            if (file.pointer[i - 1] == '/')
            {
                file.pointer += i;
                file.length -= i;
                break;
            }
        }
        const String8 soname = library->library.soname;
        const bool named = file.length == name.length && file.length != 0 && memcmp(file.pointer, name.pointer, name.length) == 0;
        const bool sonamed = soname.length == name.length && soname.length != 0 && memcmp(soname.pointer, name.pointer, name.length) == 0;
        const bool better = result == UINT32_MAX || (!foreign->libraries[result].needed && library->needed);
        result = better && (named || sonamed) ? m : result;
    }
    return result;
}

// GNU ld's DT_NEEDED search (#4325, ldelf.c's ldelf_after_open). For an executable, GNU ld looks for each DT_NEEDED name
// of a library the program loads that no file on the line has (foreign_library_searched), loads the first file it
// finds, adds its exports to the link and its DT_NEEDED names to the search, and refuses a reference of a loaded library,
// one it found so included, that nothing then defines; a name it finds no file for is only warned about. It looks, in
// order, in -rpath-link's directories (ForeignCommand.rpath_link, #4958); in -rpath's (ForeignCommand.runpath);
// without them in LD_RUN_PATH's; in LD_LIBRARY_PATH's; in the
// DT_RUNPATH, or without one the DT_RPATH, of the library that names it; in /etc/ld.so.conf's; and in its linker
// script's own SEARCH_DIRs (below), never -L's. $ORIGIN in any of them is the naming library's directory, and $LIB is
// lib64. A file whose soname, or whose file, is an input's is that input, which adds nothing, as GNU ld's
// ldelf_check_needed and ldelf_stat_needed find it. With a --sysroot (#6365), the absolute ones of -rpath's directories,
// of the naming library's, of ld.so.conf's and of the script's are below it, as GNU ld takes them, and so are ld.so.conf
// and what it includes: -rpath-link's and the environment's are as written, and $ORIGIN is where the library was found.
// All of it runs once, only where a library the program loads names
// a file the line hasn't, and only for an executable.

// GNU ld 2.42's SEARCH_DIRs for elf_x86_64 on these systems (`ld --verbose`), without a sysroot.
static const char* const foreign_search_directories[] = {
    "/usr/local/lib/x86_64-linux-gnu",
    "/lib/x86_64-linux-gnu",
    "/usr/lib/x86_64-linux-gnu",
    "/usr/lib/x86_64-linux-gnu64",
    "/usr/local/lib64",
    "/lib64",
    "/usr/lib64",
    "/usr/local/lib",
    "/lib",
    "/usr/lib",
    "/usr/x86_64-linux-gnu/lib64",
    "/usr/x86_64-linux-gnu/lib",
};

// At most this many DT_NEEDED names searched, and libraries loaded off the line, in a link; ld.so.conf's directories
// joined into at most this many bytes, and its includes this deep. A link past the names or the libraries is refused as
// unsupported. Sized past Chromium-scale closures (#5172: its transitive DT_NEEDED closure passes the old 1024/256).
#define BUSTER_FOREIGN_SEARCH_NAMES 16384
#define BUSTER_FOREIGN_SEARCH_LIBRARIES 8192
#define BUSTER_FOREIGN_SEARCH_CONF_BYTES 65536
#define BUSTER_FOREIGN_SEARCH_CONF_DEPTH 8
#define BUSTER_FOREIGN_SEARCH_PATH_BYTES 4096

// One ld.so.conf file being read in foreign_search_conf: its path, its bytes, the line it is at, and the files the
// include on that line matched, with the next of them to read.
typedef struct ForeignSearchConfFile ForeignSearchConfFile;
struct ForeignSearchConfFile
{
    char path[BUSTER_FOREIGN_SEARCH_PATH_BYTES];
    String8 bytes;
    uint64_t line;
    glob_t matches;
    size_t match;
    bool globbed;
};

typedef struct ForeignSearch ForeignSearch;
struct ForeignSearch
{
    // The names to search, in GNU ld's order, each with the library that names it: one on the line, or library_count
    // plus one found off it. Names already queued aren't again.
    String8 names[BUSTER_FOREIGN_SEARCH_NAMES];
    uint32_t by[BUSTER_FOREIGN_SEARCH_NAMES];
    uint32_t count;
    // ld.so.conf's directories, joined by ':', read on the first name that gets that far.
    char conf[BUSTER_FOREIGN_SEARCH_CONF_BYTES];
    uint64_t conf_length;
    // The files foreign_search_conf has open, the including ones below the included.
    ForeignSearchConfFile conf_files[BUSTER_FOREIGN_SEARCH_CONF_DEPTH];
    bool conf_read;
    bool full;
};

// Appends the directories of ld.so.conf file `path`, and of the files it includes, to the search's, as GNU ld's
// ldelf_parse_ld_so_conf reads them: a '#' to the line's end is a comment; "include PATTERN..." reads the files each
// glob pattern matches, there and in order, one not starting with '/' beside the including file; a "hwcap" line is
// skipped; any other line's words, split at blanks, ':' and ',', and each cut at '=', are directories. The includes
// are read depth first from a stack of files, at most BUSTER_FOREIGN_SEARCH_CONF_DEPTH deep, without recursion. An
// absolute pattern is below `sysroot`, where GNU ld 2.42 reads the host's files for one.
static void foreign_search_conf(ForeignSearch* search, const char* path, String8 sysroot, ForeignLane* lane)
{
    ForeignSearchConfFile* stack = search->conf_files;
    uint32_t depth = 0;
    const uint64_t first = strlen(path);
    if (first < BUSTER_FOREIGN_SEARCH_PATH_BYTES)
    {
        int error = 0;
        ForeignFileIdentity identity;
        memcpy(stack[0].path, path, first + 1);
        stack[0].bytes = foreign_map_beside(lane, stack[0].path, &error, &identity);
        stack[0].line = 0;
        stack[0].globbed = false;
        depth = 1;
    }
    while (depth != 0)
    {
        ForeignSearchConfFile* file = &stack[depth - 1];
        // An include's next matched file opens above this one before its next line is read.
        if (file->globbed && file->match < file->matches.gl_pathc)
        {
            const char* next = file->matches.gl_pathv[file->match];
            const uint64_t length = strlen(next);
            file->match += 1;
            if (depth < BUSTER_FOREIGN_SEARCH_CONF_DEPTH && length < BUSTER_FOREIGN_SEARCH_PATH_BYTES)
            {
                int error = 0;
                ForeignFileIdentity identity;
                ForeignSearchConfFile* above = &stack[depth];
                memcpy(above->path, next, length + 1);
                above->bytes = foreign_map_beside(lane, above->path, &error, &identity);
                above->line = 0;
                above->globbed = false;
                depth += 1;
            }
            continue;
        }
        if (file->globbed)
        {
            globfree(&file->matches);
            file->globbed = false;
        }
        const String8 bytes = file->bytes;
        if (file->line >= bytes.length)
        {
            if (bytes.length != 0)
            {
                munmap(bytes.pointer, bytes.length);
            }
            depth -= 1;
            continue;
        }
        const uint64_t line = file->line;
        uint64_t end = line;
        while (end < bytes.length && bytes.pointer[end] != '\n')
        {
            end += 1;
        }
        file->line = end + 1;
        uint64_t stop = line;
        while (stop < end && bytes.pointer[stop] != '#')
        {
            stop += 1;
        }
        uint64_t word = line;
        while (word < stop && (bytes.pointer[word] == ' ' || bytes.pointer[word] == '\t'))
        {
            word += 1;
        }
        const bool include = stop - word > 8 && memcmp(bytes.pointer + word, "include", 7) == 0 && (bytes.pointer[word + 7] == ' ' || bytes.pointer[word + 7] == '\t');
        const bool hwcap = stop - word > 6 && memcmp(bytes.pointer + word, "hwcap", 5) == 0 && (bytes.pointer[word + 5] == ' ' || bytes.pointer[word + 5] == '\t');
        const char* directory_end = strrchr(file->path, '/');
        word += include ? 7 : 0;
        // An include line's patterns are globbed together, in order (GLOB_APPEND), and read before the next line.
        bool appended = false;
        while (!hwcap && word < stop)
        {
            const char c = bytes.pointer[word];
            const bool separator = c == ' ' || c == '\t' || c == '\r' || (!include && (c == ':' || c == ','));
            uint64_t after = word;
            while (!separator && after < stop)
            {
                const char d = bytes.pointer[after];
                const bool ends = d == ' ' || d == '\t' || d == '\r' || (!include && (d == ':' || d == ',' || d == '='));
                if (ends)
                {
                    break;
                }
                after += 1;
            }
            if (!separator && include)
            {
                char pattern[BUSTER_FOREIGN_SEARCH_PATH_BYTES];
                const bool absolute = bytes.pointer[word] == '/';
                const uint64_t prefix = absolute ? sysroot.length : directory_end != 0 ? (uint64_t)(directory_end - file->path) + 1 : 0;
                if (prefix + (after - word) < sizeof(pattern))
                {
                    if (prefix != 0)
                    {
                        memcpy(pattern, absolute ? sysroot.pointer : file->path, prefix);
                    }
                    memcpy(pattern + prefix, bytes.pointer + word, after - word);
                    pattern[prefix + (after - word)] = 0;
                    foreign_ask_pattern(lane, pattern);
                    const int globbed = glob(pattern, appended ? GLOB_APPEND : 0, 0, &file->matches);
                    appended = appended || globbed == 0 || globbed == GLOB_NOMATCH;
                }
            }
            else if (!separator && search->conf_length + (after - word) + 1 < sizeof(search->conf))
            {
                if (search->conf_length != 0)
                {
                    search->conf[search->conf_length] = ':';
                    search->conf_length += 1;
                }
                memcpy(search->conf + search->conf_length, bytes.pointer + word, after - word);
                search->conf_length += after - word;
            }
            // A directory's "=TYPE" is skipped to the next separator.
            while (!separator && !include && after < stop && bytes.pointer[after] == '=')
            {
                while (after < stop && bytes.pointer[after] != ' ' && bytes.pointer[after] != '\t' && bytes.pointer[after] != ':' && bytes.pointer[after] != ',')
                {
                    after += 1;
                }
            }
            word = separator ? word + 1 : after;
        }
        file->globbed = appended;
        file->match = 0;
    }
}

// The library GNU ld's search finds for a candidate file, `path`: UINT32_MAX for none (no such file, not a shared
// library this link takes), the input on the line or the library off it that it is (by soname, file or identity), or a
// new library off the line, plus library_count, read as foreign_read_library reads one on the line. Failure only for
// memory or past BUSTER_FOREIGN_SEARCH_LIBRARIES.
static uint32_t foreign_search_try(Foreign* foreign, ForeignSearch* search, const char* path, ForeignLane* lane)
{
    int error = 0;
    ForeignFileIdentity identity;
    String8 bytes = foreign_map_beside(lane, path, &error, &identity);
    ForeignLibrary library = { 0 };
    bool dynamic = bytes.length != 0 && import_library(&library.library, bytes, &foreign->arena).error == IMPORT_ERROR_NONE;
    uint32_t result = UINT32_MAX;
    bool kept = false;
    for (uint32_t i = 0; dynamic && result == UINT32_MAX && i < foreign->input_count; i += 1)
    {
        const ForeignInput* input = &foreign->inputs[i];
        result = input->identity.device == identity.device && input->identity.inode == identity.inode && input->kind == FOREIGN_KIND_LIBRARY ? input->item : UINT32_MAX;
    }
    const String8 soname = library.library.soname;
    result = dynamic && result == UINT32_MAX && soname.length != 0 ? foreign_library_searched(foreign, soname) : result;
    const uint32_t count = foreign->library_count;
    for (uint32_t s = 0; dynamic && result == UINT32_MAX && s < foreign->searched_count; s += 1)
    {
        const String8 other = foreign->searched[s].library.soname;
        const bool same = soname.length != 0 && other.length == soname.length && memcmp(other.pointer, soname.pointer, soname.length) == 0;
        result = same ? count + s : result;
    }
    if (dynamic && result == UINT32_MAX)
    {
        ImportResult versions = import_fail(IMPORT_ERROR_BOUNDS, 0);
        RuntimeError read = runtime_library_dependencies(bytes, &foreign->arena, &library.versions);
        read = read == RUNTIME_ERROR_NONE ? runtime_library_versions(&library.library, bytes, 0, &foreign->arena, &library.versions, &versions) : read;
        const RuntimeHiddenExports* hidden = &library.versions.hidden;
        read = read == RUNTIME_ERROR_NONE && !import_index_build(&library.hidden, hidden->hash, hidden->count, &foreign->arena) ? RUNTIME_ERROR_MEMORY : read;
        const uint64_t length = strlen(path);
        char* copy = read == RUNTIME_ERROR_NONE ? BUSTER_ARENA_PUSH_ARRAY(&foreign->arena, char, length + 1) : 0;
        const bool room = foreign->searched_count < BUSTER_FOREIGN_SEARCH_LIBRARIES;
        if (read == RUNTIME_ERROR_MEMORY || (read == RUNTIME_ERROR_NONE && copy == 0))
        {
            foreign_fail(lane, foreign_failure(FOREIGN_ERROR_MEMORY, 0, 0, 0));
        }
        else if (read == RUNTIME_ERROR_NONE && !room)
        {
            foreign_fail(lane, foreign_failure(FOREIGN_ERROR_UNSUPPORTED, 0, 0, 0));
        }
        dynamic = read == RUNTIME_ERROR_NONE && copy != 0 && room;
        if (dynamic)
        {
            memcpy(copy, path, length + 1);
            const uint32_t s = foreign->searched_count;
            library.input = UINT32_MAX;
            library.needed = true;
            foreign->searched[s] = library;
            foreign->searched_paths[s] = (String8){ .pointer = copy, .length = length };
            foreign->searched_mappings[s] = bytes;
            foreign->searched_count += 1;
            result = count + s;
            kept = true;
            // The library's own DT_NEEDED names join the search, in order.
            for (uint32_t d = 0; d < library.versions.dependency_count; d += 1)
            {
                const String8 name = library.versions.dependencies[d];
                bool queued = foreign_library_searched(foreign, name) != UINT32_MAX;
                for (uint32_t q = 0; !queued && q < search->count; q += 1)
                {
                    queued = search->names[q].length == name.length && memcmp(search->names[q].pointer, name.pointer, name.length) == 0;
                }
                search->full = search->full || (!queued && search->count == BUSTER_FOREIGN_SEARCH_NAMES);
                if (!queued && search->count < BUSTER_FOREIGN_SEARCH_NAMES)
                {
                    search->names[search->count] = name;
                    search->by[search->count] = result;
                    search->count += 1;
                }
            }
        }
    }
    if (bytes.length != 0 && !kept)
    {
        munmap(bytes.pointer, bytes.length);
    }
    return result;
}

// Looks for DT_NEEDED name `name` in each directory of `list`, joined by ':', as GNU ld's ldelf_search_needed does: an
// empty one is the working directory, and $ORIGIN (or ${ORIGIN}) is `origin`, the naming library's directory, and $LIB
// lib64. An absolute one is below `sysroot`. The first library found (foreign_search_try), or UINT32_MAX.
static uint32_t foreign_search_list(Foreign* foreign, ForeignSearch* search, String8 list, String8 sysroot, String8 origin, String8 name, ForeignLane* lane)
{
    uint32_t result = UINT32_MAX;
    uint64_t begin = 0;
    while (result == UINT32_MAX && begin <= list.length && list.length != 0)
    {
        uint64_t end = begin;
        while (end < list.length && list.pointer[end] != ':')
        {
            end += 1;
        }
        char path[BUSTER_FOREIGN_SEARCH_PATH_BYTES];
        const bool rooted = begin < end && list.pointer[begin] == '/' && sysroot.length != 0;
        uint64_t length = rooted ? sysroot.length : 0;
        bool fits = length < sizeof(path);
        if (rooted && fits)
        {
            memcpy(path, sysroot.pointer, sysroot.length);
        }
        for (uint64_t i = begin; fits && i < end;)
        {
            const String8 rest = { .pointer = list.pointer + i, .length = end - i };
            const bool brace_origin = rest.length >= 9 && memcmp(rest.pointer, "${ORIGIN}", 9) == 0;
            const bool plain_origin = rest.length >= 7 && memcmp(rest.pointer, "$ORIGIN", 7) == 0;
            const bool brace_lib = rest.length >= 6 && memcmp(rest.pointer, "${LIB}", 6) == 0;
            const bool plain_lib = rest.length >= 4 && memcmp(rest.pointer, "$LIB", 4) == 0;
            const String8 lib = { .pointer = (char*)"lib64", .length = 5 };
            const String8 literal = { .pointer = rest.pointer, .length = 1 };
            const String8 with = brace_origin || plain_origin ? origin : brace_lib || plain_lib ? lib : literal;
            const uint64_t taken = brace_origin ? 9 : plain_origin ? 7 : brace_lib ? 6 : plain_lib ? 4 : 1;
            fits = length + with.length < sizeof(path);
            if (fits)
            {
                memcpy(path + length, with.pointer, with.length);
                length += with.length;
            }
            i += taken;
        }
        fits = fits && length + 1 + name.length < sizeof(path);
        if (fits)
        {
            path[length] = '/';
            length += length != 0 ? 1 : 0;
            memcpy(path + length, name.pointer, name.length);
            path[length + name.length] = 0;
            result = foreign_search_try(foreign, search, path, lane);
        }
        begin = end + 1;
    }
    return result;
}

// The variable `name` as the search reads it: `given`, or this process's own without one. Empty is as good as not set.
static String8 foreign_search_variable(String8 given, const char* name)
{
    const char* const own = given.pointer == 0 ? getenv(name) : 0;
    return own != 0 ? foreign_string(own) : given;
}

// Lane 0, for an executable with ForeignCommand.library_versions: GNU ld's DT_NEEDED search for the names of the
// libraries the program loads (`loaded`) that no file on the line has, and of the libraries it finds, into
// Foreign.searched. Only where there is such a name.
__attribute__((cold, noinline)) static void foreign_search_offline(Foreign* foreign, const uint8_t* loaded, ForeignLane* lane)
{
    const uint32_t count = foreign->library_count;
    bool any = false;
    for (uint32_t l = 0; !any && l < count; l += 1)
    {
        const RuntimeLibraryVersions* versions = &foreign->libraries[l].versions;
        for (uint32_t d = 0; loaded[l] != 0 && !any && d < versions->dependency_count; d += 1)
        {
            any = foreign_library_searched(foreign, versions->dependencies[d]) == UINT32_MAX;
        }
    }
    Arena* arena = &foreign->arena;
    ForeignSearch* search = any ? BUSTER_ARENA_PUSH_ARRAY(arena, ForeignSearch, 1) : 0;
    foreign->searched = any ? BUSTER_ARENA_PUSH_ARRAY(arena, ForeignLibrary, BUSTER_FOREIGN_SEARCH_LIBRARIES) : 0;
    foreign->searched_paths = any ? BUSTER_ARENA_PUSH_ARRAY(arena, String8, BUSTER_FOREIGN_SEARCH_LIBRARIES) : 0;
    foreign->searched_mappings = any ? BUSTER_ARENA_PUSH_ARRAY(arena, String8, BUSTER_FOREIGN_SEARCH_LIBRARIES) : 0;
    const bool room = !any || (search != 0 && foreign->searched != 0 && foreign->searched_paths != 0 && foreign->searched_mappings != 0);
    if (!room)
    {
        foreign_fail(lane, foreign_failure(FOREIGN_ERROR_MEMORY, 0, 0, 0));
    }
    if (any && room)
    {
        search->count = 0;
        search->conf_length = 0;
        search->conf_read = false;
        search->full = false;
        for (uint32_t l = 0; l < count; l += 1)
        {
            const RuntimeLibraryVersions* versions = &foreign->libraries[l].versions;
            for (uint32_t d = 0; loaded[l] != 0 && d < versions->dependency_count; d += 1)
            {
                const String8 name = versions->dependencies[d];
                bool queued = foreign_library_searched(foreign, name) != UINT32_MAX;
                for (uint32_t q = 0; !queued && q < search->count; q += 1)
                {
                    queued = search->names[q].length == name.length && memcmp(search->names[q].pointer, name.pointer, name.length) == 0;
                }
                search->full = search->full || (!queued && search->count == BUSTER_FOREIGN_SEARCH_NAMES);
                if (!queued && search->count < BUSTER_FOREIGN_SEARCH_NAMES)
                {
                    search->names[search->count] = name;
                    search->by[search->count] = l;
                    search->count += 1;
                }
            }
        }
        const String8 run_path = foreign->command->runpath.length == 0 ? foreign_search_variable(foreign->command->run_path_variable, "LD_RUN_PATH") : (String8){ 0 };
        const String8 library_path = foreign_search_variable(foreign->command->library_path_variable, "LD_LIBRARY_PATH");
        const String8 none = { 0 };
        // Without the slashes at its end, as what follows it begins with one.
        String8 sysroot = foreign->command->sysroot;
        while (sysroot.length != 0 && sysroot.pointer[sysroot.length - 1] == '/')
        {
            sysroot.length -= 1;
        }
        // The names found off the line add theirs as they are found (foreign_search_try).
        for (uint32_t q = 0; q < search->count && !foreign_failed(foreign); q += 1)
        {
            const String8 name = search->names[q];
            const uint32_t by = search->by[q];
            const bool online = by < count;
            const String8 by_path = online ? foreign->inputs[foreign->libraries[by].input].path : foreign->searched_paths[by - count];
            const RuntimeLibraryVersions* by_versions = online ? &foreign->libraries[by].versions : &foreign->searched[by - count].versions;
            String8 origin = { .pointer = (char*)".", .length = 1 };
            for (uint64_t i = by_path.length; i != 0; i -= 1)
            {
                if (by_path.pointer[i - 1] == '/')
                {
                    origin = (String8){ .pointer = by_path.pointer, .length = i - 1 == 0 ? 1 : i - 1 };
                    break;
                }
            }
            uint32_t found = foreign_search_list(foreign, search, foreign->command->rpath_link, none, origin, name, lane);
            found = found == UINT32_MAX ? foreign_search_list(foreign, search, foreign->command->runpath, sysroot, origin, name, lane) : found;
            found = found == UINT32_MAX ? foreign_search_list(foreign, search, run_path, none, origin, name, lane) : found;
            found = found == UINT32_MAX ? foreign_search_list(foreign, search, library_path, none, origin, name, lane) : found;
            found = found == UINT32_MAX ? foreign_search_list(foreign, search, by_versions->search_path, sysroot, origin, name, lane) : found;
            if (found == UINT32_MAX && !search->conf_read)
            {
                // BUSTER_TEST_LD_SO_CONF is the tests' (src/tests/linker/daemon.c), which can't change the system's.
                const char* const tested = getenv("BUSTER_TEST_LD_SO_CONF");
                char conf[BUSTER_FOREIGN_SEARCH_PATH_BYTES];
                const int written = snprintf(conf, sizeof(conf), "%.*s/etc/ld.so.conf", (int)sysroot.length, sysroot.length != 0 ? sysroot.pointer : "");
                foreign_search_conf(search, tested != 0 && sysroot.length == 0 ? tested : written > 0 && (uint64_t)written < sizeof(conf) ? conf : "", sysroot, lane);
                search->conf_read = true;
            }
            found = found == UINT32_MAX ? foreign_search_list(foreign, search, (String8){ .pointer = search->conf, .length = search->conf_length }, sysroot, origin, name, lane) : found;
            for (uint32_t i = 0; found == UINT32_MAX && i < sizeof(foreign_search_directories) / sizeof(foreign_search_directories[0]); i += 1)
            {
                found = foreign_search_list(foreign, search, foreign_string(foreign_search_directories[i]), sysroot, origin, name, lane);
            }
        }
        if (search->full)
        {
            foreign_fail(lane, foreign_failure(FOREIGN_ERROR_UNSUPPORTED, 0, 0, 0));
        }
    }
}

// Whether a library GNU ld's DT_NEEDED search loaded off the line (Foreign.searched) exports library `library`'s
// reference `reference` at its version.
static bool foreign_searched_exports(const Foreign* foreign, const ForeignLibrary* library, uint32_t reference)
{
    const ImportReferences* references = &library->library.references;
    const String8 version = library->versions.reference_versions[reference];
    bool found = false;
    for (uint32_t s = 0; !found && s < foreign->searched_count; s += 1)
    {
        found = foreign_library_exports_at(&foreign->searched[s], references->name[reference], references->length[reference], references->hash[reference], version);
    }
    return found;
}

// Lane 0, after the final winners and retention: the needed libraries' strong references that no library the program
// loads exports at their versions and no visible executable definition satisfies, then the loaded libraries' version
// needs. Check every reference: an executable-satisfied one must not hide another missing name in the same library.
// For an executable (not ForeignCommand.output_shared), the libraries GNU ld's DT_NEEDED search loads off the line
// (foreign_search_offline, #4325) export names too, and their own strong references are checked alike, as GNU ld
// checks them; a library that names a file nobody finds is checked all the same. For a shared library, only a
// reference that no library on the line exports is refused, of a library whose DT_NEEDED names are all on the line.
static void foreign_check_versions(Foreign* foreign, ForeignLane* lane)
{
    Scratch scratch = scratch_begin(&lane->arena);
    // The libraries the program loads: the needed ones, and those their DT_NEEDED entries name, to the closure; and
    // those GNU ld's DT_NEEDED search loads on the line, through the files it takes for the names
    // (foreign_library_searched), which it checks too (`reached`, 1), and whose names it searches; it searches those of
    // a library without --as-needed that it skipped for its name too, as it lists them, without loading it (2).
    uint8_t* loaded = BUSTER_ARENA_PUSH_ARRAY(scratch.arena, uint8_t, (uint64_t)foreign->library_count + 1);
    uint8_t* reached = BUSTER_ARENA_PUSH_ARRAY(scratch.arena, uint8_t, (uint64_t)foreign->library_count + 1);
    ForeignFailure failure = { 0 };
    if (loaded == 0 || reached == 0)
    {
        failure = foreign_failure(FOREIGN_ERROR_MEMORY, 0, 0, 0);
    }
    for (uint32_t l = 0; loaded != 0 && reached != 0 && l < foreign->library_count; l += 1)
    {
        const ForeignLibrary* library = &foreign->libraries[l];
        loaded[l] = library->needed ? 1 : 0;
        reached[l] = library->needed ? 1 : !library->as_needed && library->shadowed ? 2 : 0;
    }
    bool more = loaded != 0 && reached != 0;
    while (more)
    {
        more = false;
        for (uint32_t l = 0; l < foreign->library_count; l += 1)
        {
            const RuntimeLibraryVersions* versions = &foreign->libraries[l].versions;
            for (uint32_t d = 0; loaded[l] != 0 && d < versions->dependency_count; d += 1)
            {
                const uint32_t m = foreign_library_loaded(foreign, versions->dependencies[d]);
                more = more || (m != UINT32_MAX && loaded[m] == 0);
                if (m != UINT32_MAX)
                {
                    loaded[m] = 1;
                }
            }
            for (uint32_t d = 0; reached[l] != 0 && d < versions->dependency_count; d += 1)
            {
                const uint32_t m = foreign_library_searched(foreign, versions->dependencies[d]);
                const bool fresh = m != UINT32_MAX && reached[m] == 0;
                more = more || fresh;
                if (fresh)
                {
                    reached[m] = 1;
                }
            }
        }
    }
    // A shared output's libraries are left to the loader unless --no-allow-shlib-undefined checks them (#5043).
    const bool checked = !foreign->command->output_shared || foreign->command->refuse_shlib_undefined;
    if (loaded != 0 && reached != 0 && checked)
    {
        foreign_search_offline(foreign, reached, lane);
        // A library the search loaded names files too: an on-line library only it names is loaded beside the
        // program, as GNU ld's search takes the file on the line for its DT_NEEDED entry, so its exports answer
        // the searched libraries' references; the loaded closure then runs on through what it loads.
        for (uint32_t s = 0; s < foreign->searched_count; s += 1)
        {
            const RuntimeLibraryVersions* versions = &foreign->searched[s].versions;
            for (uint32_t d = 0; d < versions->dependency_count; d += 1)
            {
                const uint32_t m = foreign_library_searched(foreign, versions->dependencies[d]);
                if (m != UINT32_MAX)
                {
                    loaded[m] = 1;
                }
            }
        }
        bool more_loaded = true;
        while (more_loaded)
        {
            more_loaded = false;
            for (uint32_t l = 0; l < foreign->library_count; l += 1)
            {
                const RuntimeLibraryVersions* versions = &foreign->libraries[l].versions;
                for (uint32_t d = 0; loaded[l] != 0 && d < versions->dependency_count; d += 1)
                {
                    const uint32_t m = foreign_library_loaded(foreign, versions->dependencies[d]);
                    more_loaded = more_loaded || (m != UINT32_MAX && loaded[m] == 0);
                    if (m != UINT32_MAX)
                    {
                        loaded[m] = 1;
                    }
                }
            }
        }
    }
    for (uint32_t l = 0; loaded != 0 && failure.error == FOREIGN_ERROR_NONE && l < foreign->library_count; l += 1)
    {
        const ForeignLibrary* library = &foreign->libraries[l];
        const RuntimeLibraryVersions* versions = &library->versions;
        // For an executable, a library GNU ld's search loads by a DT_NEEDED name only, one that --as-needed left out,
        // too: it checks its references.
        bool known = library->needed || (checked && reached[l] == 1);
        for (uint32_t d = 0; !checked && known && d < versions->dependency_count; d += 1)
        {
            known = foreign_library_named(foreign, versions->dependencies[d]) != UINT32_MAX;
        }
        const ImportReferences* references = &library->library.references;
        const uint32_t reference_count = references->count;
        for (uint32_t r = 0; known && failure.error == FOREIGN_ERROR_NONE && r < reference_count; r += 1)
        {
            const uint32_t provider = library->providers != 0 ? library->providers[r] : UINT32_MAX;
            const bool unloaded = provider == UINT32_MAX || loaded[provider] == 0;
            // A provider the program doesn't load, or a name that only a shadowed or eclipsed library exports, is
            // checked for an executable, where no library GNU ld's search loads exports it either; for a shared
            // library, a name that no library on the line exports.
            if (references->weak[r] == 0 && unloaded && !foreign_library_satisfied(foreign, library, r) && !foreign_loaded_exports(foreign, loaded, library, r) &&
                !foreign_searched_exports(foreign, library, r) && (checked || (provider == UINT32_MAX && !foreign_loaded_exports(foreign, 0, library, r))))
            {
                failure = foreign_failure(FOREIGN_ERROR_LIBRARY_UNDEFINED, foreign_position(library->input, 0), library->input, 0);
                failure.library = l;
                failure.reference = r;
            }
        }
    }
    // The libraries GNU ld's search loaded: their strong references, as the needed ones'.
    for (uint32_t s = 0; loaded != 0 && failure.error == FOREIGN_ERROR_NONE && s < foreign->searched_count; s += 1)
    {
        const ForeignLibrary* library = &foreign->searched[s];
        const ImportReferences* references = &library->library.references;
        for (uint32_t r = 0; failure.error == FOREIGN_ERROR_NONE && r < references->count; r += 1)
        {
            if (references->weak[r] == 0 && !foreign_library_satisfied(foreign, library, r) && !foreign_loaded_exports(foreign, loaded, library, r) &&
                !foreign_searched_exports(foreign, library, r))
            {
                failure = foreign_failure(FOREIGN_ERROR_LIBRARY_UNDEFINED, BUSTER_FOREIGN_NO_POSITION - 1, 0, 0);
                failure.library = foreign->library_count + s;
                failure.reference = r;
            }
        }
    }
    for (uint32_t l = 0; loaded != 0 && failure.error == FOREIGN_ERROR_NONE && l < foreign->library_count; l += 1)
    {
        const ForeignLibrary* library = &foreign->libraries[l];
        const RuntimeVersionNeeds* needs = &library->versions.needs;
        for (uint32_t n = 0; loaded[l] != 0 && failure.error == FOREIGN_ERROR_NONE && n < needs->count; n += 1)
        {
            const uint32_t provider = needs->weak[n] ? UINT32_MAX : foreign_library_loaded(foreign, needs->file[n]);
            if (provider != UINT32_MAX && !runtime_library_defines_version(&foreign->libraries[provider].library, needs->name[n], needs->hash[n]))
            {
                failure = foreign_failure(FOREIGN_ERROR_LIBRARY_VERSION, foreign_position(library->input, 0), library->input, 0);
                failure.library = l;
                failure.reference = n;
                failure.provider = provider;
            }
        }
    }
    scratch_end(scratch);
    foreign_fail(lane, failure);
}

// Lane 0, after a round's resolution: every lane's needs marked in the archives' bitsets; those not loaded before become
// the next round's objects, in position order (archive by archive, member by member). Returns how many, and one more
// when a library was shadowed (Foreign.redecide). When none, the rounds are over, and the names' columns are pushed:
// every partition's entries are final.
static uint32_t foreign_load(Foreign* foreign, uint32_t index, ForeignLane* lane)
{
    uint64_t start = foreign_now();
    Scratch scratch = scratch_begin(&lane->arena);
    // Each archive's pending members, a bit each, from its first word in `pending`.
    uint64_t* bases = BUSTER_ARENA_PUSH_ARRAY(scratch.arena, uint64_t, (uint64_t)foreign->archive_count + 1);
    uint64_t words = 0;
    for (uint32_t a = 0; bases != 0 && a < foreign->archive_count; a += 1)
    {
        bases[a] = words;
        words += foreign->archives[a].member_count / 64 + 1;
    }
    uint64_t* pending = bases != 0 ? BUSTER_ARENA_PUSH_ARRAY(scratch.arena, uint64_t, words + 1) : 0;
    // The libraries under --as-needed that this round made needed, a byte each.
    uint8_t* needed = BUSTER_ARENA_PUSH_ARRAY(scratch.arena, uint8_t, (uint64_t)foreign->library_count + 1);
    uint32_t added = 0;
    if (pending == 0 || needed == 0)
    {
        foreign_fail(lane, foreign_failure(FOREIGN_ERROR_MEMORY, 0, 0, 0));
    }
    else
    {
        memset(pending, 0, (words + 1) * sizeof(uint64_t));
        memset(needed, 0, (uint64_t)foreign->library_count + 1);
        for (uint32_t l = 0; l < foreign->lanes; l += 1)
        {
            const ForeignLane* other = &foreign->lane_states[l];
            for (uint32_t n = 0; n < other->need_count; n += 1)
            {
                const uint32_t a = (uint32_t)(other->needs[n] >> 32);
                const uint32_t m = (uint32_t)other->needs[n];
                if (a == BUSTER_FOREIGN_LIBRARY_NEED)
                {
                    ForeignLibrary* library = &foreign->libraries[m];
                    needed[m] = library->needed || library->shadowed ? 0 : 1;
                    library->root = library->root || !library->shadowed;
                }
                else if (!foreign_member_loaded(&foreign->archives[a], m))
                {
                    ForeignArchive* archive = &foreign->archives[a];
                    archive->loaded[m / 64] |= 1ull << (m % 64);
                    pending[bases[a] + m / 64] |= 1ull << (m % 64);
                }
            }
        }
        // And the libraries that the needed libraries' versioned references need (#1590).
        if (foreign->command->library_versions)
        {
            foreign_retain_providers(foreign, needed, lane);
        }
        // Input by input, so that the objects come in position order: an archive's pending members, a library's
        // object of references.
        for (uint32_t i = 0; i < foreign->input_count; i += 1)
        {
            const ForeignInput* input = &foreign->inputs[i];
            ForeignArchive* archive = input->kind == FOREIGN_KIND_ARCHIVE ? &foreign->archives[input->item] : 0;
            const uint32_t archive_words = archive != 0 ? archive->member_count / 64 + 1 : 0;
            for (uint32_t w = 0; w < archive_words; w += 1)
            {
                for (uint64_t bits = pending[bases[input->item] + w]; bits != 0; bits &= bits - 1)
                {
                    const uint32_t m = w * 64 + (uint32_t)__builtin_ctzll(bits);
                    const uint32_t id = foreign->object_count;
                    archive->member_objects[m] = id + 1;
                    foreign->objects[id] = (ForeignObject){
                        .position = foreign_position(archive->input, m + 1),
                        .input = archive->input,
                        .member = m + 1,
                    };
                    foreign->positions[id] = foreign->objects[id].position;
                    foreign->object_count += 1;
                    added += 1;
                }
            }
            if (input->kind == FOREIGN_KIND_LIBRARY && needed[input->item] != 0)
            {
                added += foreign_load_library(foreign, input->item);
            }
        }
    }
    scratch_end(scratch);
    // A library shadowed now may have been decided on: the next round, even an empty one, decides again.
    foreign->redecide = foreign->shadowing;
    foreign->shadowing = false;
    added += foreign->redecide ? 1 : 0;
    foreign->round_count = index + 1;
    // A link whose rounds would outgrow their room fails rather than decide on and on.
    const bool room = index + 1 < foreign->round_capacity;
    if (room)
    {
        foreign->rounds[index + 1] = (ForeignRound){
            .first_object = foreign->rounds[index].end_object,
            .end_object = foreign->object_count,
        };
    }
    else
    {
        foreign_fail(lane, foreign_failure(FOREIGN_ERROR_UNSUPPORTED, 0, UINT32_MAX, 0));
        added = 0;
    }
    if (room && added == 0)
    {
        uint64_t names = 0;
        for (uint32_t p = 0; p < foreign->partition_count; p += 1)
        {
            names += foreign->tables[p].count;
        }
        ForeignNames* columns = &foreign->names;
        columns->count = (uint32_t)names;
        // A newly retained unversioned provider may resume the rounds. Reuse these output columns until they need
        // to grow; geometrically growing them bounds arena use across a chain of provider frontiers.
        if (names > columns->capacity || columns->order == 0)
        {
            const uint64_t grown = (uint64_t)columns->capacity * 2;
            const uint64_t capacity = names > grown || grown >= UINT32_MAX ? names : grown;
            Arena* arena = &foreign->arena;
            columns->order = BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, capacity + 1);
            columns->bytes = BUSTER_ARENA_PUSH_ARRAY(arena, const uint8_t*, capacity + 1);
            columns->length = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, capacity + 1);
            columns->hash = BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, capacity + 1);
            columns->resolution = BUSTER_ARENA_PUSH_ARRAY(arena, uint8_t, capacity + 1);
            columns->symbol = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, capacity + 1);
            columns->library = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, capacity + 1);
            columns->winner = BUSTER_ARENA_PUSH_ARRAY(arena, ForeignWinnerMeta, capacity + 1);
            columns->definitions = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, capacity + 1);
            columns->second = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, capacity + 1);
            columns->common_size = BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, capacity + 1);
            columns->common_alignment = BUSTER_ARENA_PUSH_ARRAY(arena, uint8_t, capacity + 1);
            columns->visibility = BUSTER_ARENA_PUSH_ARRAY(arena, uint8_t, capacity + 1);
            columns->flags = BUSTER_ARENA_PUSH_ARRAY(arena, uint8_t, capacity + 1);
            columns->capacity = (uint32_t)capacity;
        }
        const bool pushed = names < UINT32_MAX && columns->order != 0 && columns->bytes != 0 && columns->length != 0 && columns->hash != 0 && columns->resolution != 0 && columns->symbol != 0 &&
                            columns->library != 0 && columns->winner != 0 && columns->definitions != 0 && columns->second != 0 && columns->common_size != 0 &&
                            columns->common_alignment != 0 && columns->visibility != 0 && columns->flags != 0;
        if (!pushed)
        {
            foreign_fail(lane, foreign_failure(FOREIGN_ERROR_MEMORY, 0, 0, 0));
        }
    }
    start = foreign_time(lane, FOREIGN_PHASE_LOAD, start);
    BUSTER_UNUSED(start);
    return added;
}

// ---------------------------------------------------------------------------------------------------------------------
// COMDAT groups (step 5) and the winners
//
// After the last round, each group signature's entry has its earliest group by position: each partition's owner marks
// its groups kept or not, then each lane marks its objects' sections of the groups not kept as discarded. Then each
// partition's owner takes its records of every round again, for the winners of its names: a definition in a discarded
// section counts as a reference of its binding (GNU ld treats it so; loading is over, so it loads nothing). A name's
// winner: its earliest strong definition by position (two or more are a duplicate), else its largest common symbol
// (the earliest of equal sizes, with the largest alignment of them all), else its earliest weak definition, else its
// first shared library's export if every symbol of it has default visibility, else nothing: undefined if a strong
// reference refers to it, 0 if only weak ones do. Every lane places every partition's names by a prefix sum of their
// counts and fills its own partitions' columns, then each symbol's name id. Both paths share this pass: it reads each
// record once, and folds it into its entry's winners by compares.

// The round a global group id belongs to.
static const ForeignRound* foreign_group_round(const Foreign* foreign, uint32_t group)
{
    uint32_t low = 0;
    uint32_t high = foreign->round_count;
    while (high - low > 1)
    {
        const uint32_t middle = low + (high - low) / 2;
        if (foreign->rounds[middle].first_group <= group)
        {
            low = middle;
        }
        else
        {
            high = middle;
        }
    }
    return &foreign->rounds[low];
}

// Eight section headers of `elf` from `first`, by lane: the ones that are allocated SHF_LINK_ORDER sections, not
// excluded, whose sh_link names a section of the table (the mask), and each one's sh_link (`links`). The header table
// is inside the file (import_elf_header checked it), so the gathers read only its rows.
static uint32_t foreign_link_order_lanes(const ImportElf* elf, uint32_t first, __m512i* links)
{
    const uint32_t count = elf->section_count;
    const __mmask8 lanes = first < count ? (__mmask8)_bzhi_u32(0xff, count - first < 8 ? count - first : 8) : 0;
    const char* table = elf->bytes.pointer + elf->section_offset;
    const __m512i rows = _mm512_mullo_epi64(_mm512_add_epi64(_mm512_set_epi64(7, 6, 5, 4, 3, 2, 1, 0), _mm512_set1_epi64(first)), _mm512_set1_epi64(sizeof(Elf64_Shdr)));
    const __m512i flags = _mm512_mask_i64gather_epi64(_mm512_setzero_si512(), lanes, _mm512_add_epi64(rows, _mm512_set1_epi64(offsetof(Elf64_Shdr, sh_flags))), table, 1);
    const __m512i words = _mm512_mask_i64gather_epi64(_mm512_setzero_si512(), lanes, _mm512_add_epi64(rows, _mm512_set1_epi64(offsetof(Elf64_Shdr, sh_link))), table, 1);
    const __m512i link = _mm512_and_si512(words, _mm512_set1_epi64(UINT32_MAX));
    const __mmask8 ordered = _mm512_mask_cmpeq_epi64_mask(lanes, _mm512_and_si512(flags, _mm512_set1_epi64(SHF_ALLOC | SHF_LINK_ORDER | SHF_EXCLUDE)),
                                                          _mm512_set1_epi64(SHF_ALLOC | SHF_LINK_ORDER));
    *links = link;
    return ordered & _mm512_test_epi64_mask(link, link) & _mm512_cmplt_epu64_mask(link, _mm512_set1_epi64(count));
}

// A COMDAT group's discarded copy takes the SHF_LINK_ORDER sections outside it that link to its sections with it, as
// GNU ld discards them (lld refuses such a link): metadata of a function that isn't in the output. Before the
// winners, so that a definition in such a section is one in a discarded section. One pass in section order.
static void foreign_discard_link_orders(ForeignObject* object)
{
    for (uint32_t first = object->link_order_section; object->discarded != 0 && first < object->elf.section_count; first += 8)
    {
        __m512i links;
        uint64_t link_lanes[8];
        uint32_t ordered = foreign_link_order_lanes(&object->elf, first, &links);
        _mm512_storeu_si512(link_lanes, links);
        for (; ordered != 0; ordered &= ordered - 1)
        {
            const uint32_t lane = (uint32_t)__builtin_ctz(ordered);
            // Each is allocated: the conversion's capacity counts it out (ForeignObject.discarded_alloc_count).
            const bool newly = object->discarded[first + lane] == 0 && object->discarded[link_lanes[lane]] != 0;
            object->discarded[first + lane] = object->discarded[first + lane] | object->discarded[link_lanes[lane]];
            object->discarded_alloc_count += newly ? 1 : 0;
        }
    }
}

static void foreign_groups(Foreign* foreign, ForeignLane* lane)
{
    uint64_t start = foreign_now();
    const uint32_t partitions = foreign->partition_count;
    const Range64 mine = lane_range(partitions);
    for (uint64_t p = mine.begin; p < mine.end; p += 1)
    {
        const ForeignTable* table = &foreign->tables[p];
        // The group columns start clear. Each signature already names its winning group across all rounds.
        for (uint32_t e = 0; e < table->group_count; e += 1)
        {
            const uint32_t group = table->groups[e].group;
            const ForeignRound* round = foreign_group_round(foreign, group);
            round->groups.kept[group - round->first_group] = 1;
        }
    }
    lane_sync();
    const Range64 objects = lane_range(foreign->object_count);
    for (uint64_t id = objects.begin; id < objects.end; id += 1)
    {
        ForeignObject* object = &foreign->objects[id];
        const ForeignRound* round = object->group_count != 0 ? foreign_group_round(foreign, object->group_begin) : 0;
        for (uint32_t g = 0; g < object->group_count; g += 1)
        {
            if (round->groups.kept[object->group_begin - round->first_group + g] == 0)
            {
                if (object->discarded == 0)
                {
                    object->discarded = BUSTER_ARENA_PUSH_ARRAY(&lane->arena, uint8_t, object->elf.section_count);
                    if (object->discarded != 0)
                    {
                        memset(object->discarded, 0, object->elf.section_count);
                    }
                }
                const ImportGroup* group = &object->group_list[g];
                for (uint32_t k = 0; object->discarded != 0 && k < group->count; k += 1)
                {
                    const uint32_t section = object->group_sections[group->first + k];
                    if (object->discarded[section] == 0)
                    {
                        object->discarded[section] = 1;
                        if (object->alloc_bits != 0 && ((object->alloc_bits[section >> 3] >> (section & 7)) & 1) != 0)
                        {
                            object->discarded_alloc_count += 1;
                        }
                    }
                }
                if (object->discarded == 0)
                {
                    foreign_fail(lane, foreign_failure(FOREIGN_ERROR_MEMORY, 0, 0, 0));
                }
            }
        }
        if (object->link_order_section != 0)
        {
            foreign_discard_link_orders(object);
        }
        foreign->discarding[id] = object->discarded != 0 ? 1 : 0;
    }
    start = foreign_time(lane, FOREIGN_PHASE_GROUPS, start);
    BUSTER_UNUSED(start);
    lane_sync();
}

#include <buster/linker/order.c>

// All lanes together on the vector path when names->count is large: validates keys, partitions regular vs library-only
// keys in link order across lanes, then runs parallel 4-pass radix sort with L*256 histograms.
static void foreign_name_order_lanes(Foreign* foreign, ForeignLane* lane)
{
    ForeignNames* names = &foreign->names;
    const uint32_t count = names->count;
    const uint32_t li = lane_index();
    const uint32_t lanes = lane_count();
    const Range64 range = lane_range(count);
    uint32_t local_regular = 0;
    uint32_t local_library = 0;
    uint32_t local_any[2] = { 0, 0 };
    uint32_t local_every[2] = { UINT32_MAX, UINT32_MAX };
    bool local_valid = true;
    for (uint64_t id = range.begin; id < range.end; id += 1)
    {
        const uint64_t first = names->order[id];
        const bool ok = first != 0 && first < (2ull << 32) && (uint32_t)first != 0;
        local_valid = local_valid && ok;
        if (ok)
        {
            const uint32_t class = (uint32_t)(first >> 32);
            const uint32_t ordinal = (uint32_t)first - 1;
            local_regular += class == 0 ? 1 : 0;
            local_library += class != 0 ? 1 : 0;
            local_any[class] |= ordinal;
            local_every[class] &= ordinal;
        }
    }
    lane->order_regular = local_regular;
    lane->order_library = local_library;
    lane->order_any[0] = local_any[0];
    lane->order_any[1] = local_any[1];
    lane->order_every[0] = local_every[0];
    lane->order_every[1] = local_every[1];
    lane->order_valid = local_valid;
    lane_sync();
    Scratch scratch = { 0 };
    const uint32_t hist_stride = count >= 32768ull * lanes ? 2048u : 256u;
    if (li == 0)
    {
        uint32_t total_regular = 0;
        uint32_t any[2] = { 0, 0 };
        uint32_t every[2] = { UINT32_MAX, UINT32_MAX };
        bool valid = true;
        for (uint32_t l = 0; l < lanes; l += 1)
        {
            const ForeignLane* state = &foreign->lane_states[l];
            valid = valid && state->order_valid;
            total_regular += state->order_regular;
            any[0] |= state->order_any[0];
            any[1] |= state->order_any[1];
            every[0] &= state->order_every[0];
            every[1] &= state->order_every[1];
        }
        foreign->order_regular = total_regular;
        foreign->order_any[0] = any[0];
        foreign->order_any[1] = any[1];
        foreign->order_every[0] = every[0];
        foreign->order_every[1] = every[1];
        foreign->order_keys = 0;
        foreign->order_histograms = 0;
        if (valid)
        {
            scratch = scratch_begin(&lane->arena);
            foreign->order_keys = BUSTER_ARENA_PUSH_ARRAY(scratch.arena, uint64_t, (uint64_t)count + 1);
            foreign->order_histograms = BUSTER_ARENA_PUSH_ARRAY(scratch.arena, uint32_t, (uint64_t)lanes * hist_stride);
        }
        foreign->order_valid = valid && foreign->order_keys != 0 && foreign->order_histograms != 0;
        if (!foreign->order_valid)
        {
            foreign_fail(lane, foreign_failure(FOREIGN_ERROR_MEMORY, 0, 0, 0));
        }
    }
    lane_sync();
    if (foreign->order_valid)
    {
        uint32_t c0 = 0;
        uint32_t c1 = foreign->order_regular;
        for (uint32_t l = 0; l < li; l += 1)
        {
            const ForeignLane* state = &foreign->lane_states[l];
            c0 += state->order_regular;
            c1 += state->order_library;
        }
        uint64_t* keys = foreign->order_keys;
        for (uint64_t id = range.begin; id < range.end; id += 1)
        {
            const uint64_t first = names->order[id];
            const uint32_t class = (uint32_t)(first >> 32);
            const uint32_t ordinal = (uint32_t)first - 1;
            const uint64_t pair = ((uint64_t)ordinal << 32) | id;
            if (class == 0)
            {
                keys[c0] = pair;
                c0 += 1;
            }
            else
            {
                keys[c1] = pair;
                c1 += 1;
            }
        }
        lane_sync();
        const uint32_t regular_count = foreign->order_regular;
        uint32_t* histograms = foreign->order_histograms;
        for (uint32_t class = 0; class < 2; class += 1)
        {
            const uint32_t begin = class == 0 ? 0 : regular_count;
            const uint32_t class_count = class == 0 ? regular_count : count - regular_count;
            if (class_count >= 4096)
            {
                const uint32_t varying = foreign->order_any[class] ^ foreign->order_every[class];
                uint64_t* order = names->order + begin;
                uint64_t* from = keys + begin;
                uint64_t* to = order;
                const Range64 sub = lane_range(class_count);
                const uint32_t sub_count = (uint32_t)(sub.end - sub.begin);
                static const uint8_t shifts11[3] = { 0, 11, 22 };
                static const uint16_t masks11[3] = { 2047, 2047, 1023 };
                static const uint8_t shifts8[4] = { 0, 8, 16, 24 };
                static const uint16_t masks8[4] = { 255, 255, 255, 255 };
                const bool wide = varying >= (1u << 16) && sub_count >= 32768 && hist_stride >= 2048u;
                const uint32_t pass_count = wide ? 3u : 4u;
                const uint8_t* bit_shifts = wide ? shifts11 : shifts8;
                const uint16_t* masks = wide ? masks11 : masks8;
                for (uint32_t pass = 0; pass < pass_count; pass += 1)
                {
                    const uint32_t bit = bit_shifts[pass];
                    const uint32_t mask = masks[pass];
                    if (((varying >> bit) & mask) != 0)
                    {
                        const uint32_t shift = 32u + bit;
                        const uint32_t buckets = mask + 1u;
                        foreign_order_histogram_direct(from + sub.begin, sub_count, shift, mask, histograms + (uint64_t)li * hist_stride);
                        lane_sync();
                        uint32_t local_histogram[2048];
                        uint32_t total = 0;
                        for (uint32_t bucket = 0; bucket < buckets; bucket += 1)
                        {
                            uint32_t before = 0;
                            uint32_t bucket_total = 0;
                            for (uint32_t l = 0; l < lanes; l += 1)
                            {
                                const uint32_t freq = histograms[(uint64_t)l * hist_stride + bucket];
                                before += l < li ? freq : 0;
                                bucket_total += freq;
                            }
                            local_histogram[bucket] = total + before;
                            total += bucket_total;
                        }
                        foreign_order_scatter_direct(from + sub.begin, to, sub_count, shift, mask, local_histogram);
                        uint64_t* swap = from;
                        from = to;
                        to = swap;
                        lane_sync();
                    }
                }
                if (from != order && sub_count != 0)
                {
                    memcpy(order + sub.begin, from + sub.begin, (uint64_t)sub_count * sizeof(*order));
                }
            }
            else if (class_count != 0 && li == 0)
            {
                const uint32_t varying = foreign->order_any[class] ^ foreign->order_every[class];
                uint64_t* order = names->order + begin;
                const uint64_t* sorted = foreign_order_sort(keys + begin, order, class_count, varying);
                if (sorted != order)
                {
                    memcpy(order, sorted, (uint64_t)class_count * sizeof(*order));
                }
            }
            lane_sync();
        }
    }
    if (scratch.arena != 0)
    {
        scratch_end(scratch);
    }
}

// Before a partition's winners: the references to name@VERSION become the bare name's where an object defines name@@VERSION,
// whose symbol stands for both. Where name@VERSION has a definition of its own, too, a shared library has one name, as with
// GNU ld and lld, since the loader finds one version: that definition becomes the bare name's as well. A strong one then wins
// over a weak default one, for every reference. A weak one never does, whichever comes first, so it is taken as a reference. A
// program keeps the two apart, as with lld and mold. Two strong ones fail the link (foreign_link_version_conflicts) unless it
// allows several. The entry of name@VERSION stays, without a record.
__attribute__((cold, noinline)) static void foreign_bind_defaults(const Foreign* foreign, uint32_t partition, ForeignLane* lane)
{
    ForeignTable* table = &foreign->tables[partition];
    Scratch scratch = scratch_begin(&lane->arena);
    // By entry, the bare name's plus 1, once one is bound.
    uint32_t* bound = 0;
    bool ready = true;
    for (uint32_t l = 0; ready && l < foreign->lanes; l += 1)
    {
        const ForeignLane* other = &foreign->lane_states[l];
        for (uint32_t d = 0; ready && d < other->default_count; d += 1)
        {
            const ForeignDefault* definition = &other->defaults[d];
            const uint32_t e = foreign_partition(foreign, definition->hash) == partition ? foreign_table_find(table, definition->name, definition->length, definition->hash) : UINT32_MAX;
            const ForeignObject* object = &foreign->objects[definition->object];
            const ForeignRound* round = foreign_symbol_round(foreign, definition->symbol);
            const uint32_t section = round->symbols.section[definition->symbol - round->first_symbol];
            const bool discarded = foreign->discarding[definition->object] != 0 && section < object->elf.section_count && object->discarded[section] != 0;
            const uint8_t defined = BUSTER_FOREIGN_ENTRY_STRONG_DEFINED | BUSTER_FOREIGN_ENTRY_WEAK_DEFINED | BUSTER_FOREIGN_ENTRY_COMMON;
            if (e != UINT32_MAX && !discarded && (foreign->command->output_shared || (table->entries[e].flags & defined) == 0))
            {
                const uint32_t base = foreign_base_length(definition->name, definition->length, definition->hash);
                const uint32_t bare = foreign_table_find(table, definition->name, base, link_hash(definition->name, base));
                if (bound == 0)
                {
                    bound = BUSTER_ARENA_PUSH_ARRAY(scratch.arena, uint32_t, table->count);
                    ready = bound != 0;
                    memset(bound, 0, ready ? (uint64_t)table->count * sizeof(uint32_t) : 0);
                }
                if (ready && bare != UINT32_MAX)
                {
                    bound[e] = bare + 1;
                }
            }
        }
    }
    for (uint32_t e = 0; ready && bound != 0 && e < table->count; e += 1)
    {
        if (bound[e] != 0)
        {
            ForeignEntry* bare = &table->entries[bound[e] - 1];
            bare->visibility = bare->visibility > table->entries[e].visibility ? bare->visibility : table->entries[e].visibility;
            table->rebound = true;
        }
    }
    for (uint32_t r = 0; ready && bound != 0 && r < foreign->round_count; r += 1)
    {
        const ForeignRound* round = &foreign->rounds[r];
        for (uint64_t i = round->partition_begin[partition]; i < round->partition_begin[partition + 1]; i += 1)
        {
            ForeignRecord* record = &round->records[i];
            const uint32_t class = record->tag & BUSTER_FOREIGN_TAG_CLASS;
            if (class != FOREIGN_CLASS_GROUP && bound[record->entry] != 0)
            {
                record->entry = bound[record->entry] - 1;
                record->tag = class == FOREIGN_CLASS_WEAK ? (record->tag & ~BUSTER_FOREIGN_TAG_CLASS) | FOREIGN_CLASS_EXCLUDED_WEAK : record->tag;
            }
        }
    }
    if (!ready)
    {
        foreign_fail(lane, foreign_failure(FOREIGN_ERROR_MEMORY, 0, 0, 0));
    }
    scratch_end(scratch);
}

typedef struct ForeignObjectSymtab ForeignObjectSymtab;
struct ForeignObjectSymtab
{
    const uint8_t* entries;
    uint32_t first_global;
    uint32_t global_begin;
};
_Static_assert(sizeof(ForeignObjectSymtab) == 16, "object symtab metadata is 16 bytes");

static void foreign_winners(Foreign* foreign, ForeignLane* lane)
{
    uint64_t start = foreign_now();
    const uint32_t partitions = foreign->partition_count;
    const uint32_t lanes = lane_count();
    const Range64 mine = lane_range(partitions);
    uint32_t base = 0;
    for (uint32_t p = 0; p < partitions; p += 1)
    {
        if (p >= mine.begin && p < mine.end)
        {
            foreign->tables[p].name_base = base;
        }
        base += foreign->tables[p].count;
    }
    bool any_discarded = false;
    for (uint32_t o = 1; !any_discarded && o < foreign->object_count; o += 1)
    {
        any_discarded = foreign->discarding[o] != 0;
    }
    ForeignNames* names = &foreign->names;
    Scratch symtab_scratch = scratch_begin(&lane->arena);
    ForeignObjectSymtab* symtabs = BUSTER_ARENA_PUSH_ARRAY(symtab_scratch.arena, ForeignObjectSymtab, foreign->object_count);
    if (symtabs == 0)
    {
        foreign_fail(lane, foreign_failure(FOREIGN_ERROR_MEMORY, 0, 0, 0));
    }
    else
    {
        for (uint32_t o = 0; o < foreign->object_count; o += 1)
        {
            const ForeignObject* object = &foreign->objects[o];
            symtabs[o] = (ForeignObjectSymtab){
                .entries = (const uint8_t*)object->symbols.entries.pointer,
                .first_global = object->first_global,
                .global_begin = object->global_begin,
            };
        }
    }
    for (uint64_t p = mine.begin; symtabs != 0 && p < mine.end; p += 1)
    {
        ForeignTable* table = &foreign->tables[p];
        if (BUSTER_UNLIKELY(foreign->defaults))
        {
            foreign_bind_defaults(foreign, (uint32_t)p, lane);
        }
        const bool prefolded = !foreign->has_groups && !any_discarded && table->winners != 0 && !table->rebound && !table->commons.failed;
        Scratch scratch = { 0 };
        ForeignWinner* winners = prefolded ? table->winners : 0;
        ForeignCommonPool commons = prefolded ? table->commons : (ForeignCommonPool){ 0 };
        bool ready = true;
        if (!prefolded)
        {
            scratch = scratch_begin(&lane->arena);
            winners = BUSTER_ARENA_PUSH_ARRAY(scratch.arena, ForeignWinner, (uint64_t)table->count + 1);
            commons = (ForeignCommonPool){ .arena = scratch.arena };
            if (winners == 0)
            {
                foreign_fail(lane, foreign_failure(FOREIGN_ERROR_MEMORY, 0, 0, 0));
                ready = false;
            }
            else
            {
                memset(winners, 0, ((uint64_t)table->count + 1) * sizeof(ForeignWinner));
                for (uint32_t r = 0; r < foreign->round_count; r += 1)
                {
                    const ForeignRound* round = &foreign->rounds[r];
                    const uint64_t record_end = round->partition_begin[p + 1];
                    if (!any_discarded)
                    {
                        for (uint64_t i = round->partition_begin[p]; i < record_end; i += 1)
                        {
                            if (i + 16 < record_end)
                            {
                                _mm_prefetch((const char*)&winners[round->records[i + 16].entry], _MM_HINT_T0);
                            }
                            const ForeignRecord* record = &round->records[i];
                            if ((record->tag & BUSTER_FOREIGN_TAG_CLASS) != FOREIGN_CLASS_GROUP)
                            {
                                foreign_win_record(&winners[record->entry], &commons, foreign, round, record, false);
                                if (lanes <= 1)
                                {
                                    // Single lane: write directly; multiple lanes scatter per source slice after the sync so
                                    // each cache line of round->symbols.name_id is written by one lane.
                                    round->symbols.name_id[record->item] = table->name_base + record->entry;
                                }
                            }
                        }
                    }
                    else
                    {
                        for (uint64_t i = round->partition_begin[p]; i < record_end; i += 1)
                        {
                            if (i + 16 < record_end)
                            {
                                _mm_prefetch((const char*)&winners[round->records[i + 16].entry], _MM_HINT_T0);
                            }
                            const ForeignRecord* record = &round->records[i];
                            if ((record->tag & BUSTER_FOREIGN_TAG_CLASS) != FOREIGN_CLASS_GROUP)
                            {
                                foreign_win_record(&winners[record->entry], &commons, foreign, round, record, true);
                                if (lanes <= 1)
                                {
                                    // Single lane: write directly; multiple lanes scatter per source slice after the sync so
                                    // each cache line of round->symbols.name_id is written by one lane.
                                    round->symbols.name_id[record->item] = table->name_base + record->entry;
                                }
                            }
                        }
                    }
                }
                if (commons.failed)
                {
                    foreign_fail(lane, foreign_failure(FOREIGN_ERROR_MEMORY, 0, 0, 0));
                    ready = false;
                }
            }
        }
        else if (lanes <= 1)
        {
            const uint32_t name_base = table->name_base;
            for (uint32_t r = 0; r < foreign->round_count; r += 1)
            {
                const ForeignRound* round = &foreign->rounds[r];
                uint32_t* name_id = round->symbols.name_id;
                const ForeignRecord* records = round->records;
                uint64_t i = round->partition_begin[p];
                const uint64_t record_end = round->partition_begin[p + 1];
                for (; i + 4 <= record_end; i += 4)
                {
                    name_id[records[i + 0].item] = name_base + records[i + 0].entry;
                    name_id[records[i + 1].item] = name_base + records[i + 1].entry;
                    name_id[records[i + 2].item] = name_base + records[i + 2].entry;
                    name_id[records[i + 3].item] = name_base + records[i + 3].entry;
                }
                for (; i < record_end; i += 1)
                {
                    name_id[records[i].item] = name_base + records[i].entry;
                }
            }
        }
        if (ready)
        {
            for (uint32_t e = 0; e < table->count; e += 1)
            {
                if (e + 32 < table->count)
                {
                    const ForeignWinner* pf = &winners[e + 32];
                    const uint32_t pf_cidx = pf->common_and_flags >> 8;
                    if (pf->strong != 0 || pf_cidx != 0 || pf->weak != 0)
                    {
                        const bool pf_s = pf->strong != 0;
                        const bool pf_c = !pf_s && pf_cidx != 0;
                        const ForeignCommonWinner* pf_cw = pf_c ? &commons.entries[pf_cidx - 1] : 0;
                        const uint32_t pf_sym = (pf_s ? pf->strong : pf_c ? pf_cw->symbol : pf->weak) - 1;
                        const uint32_t pf_obj = pf_s ? pf->strong_object : pf_c ? pf_cw->object : pf->weak_object;
                        const ForeignObjectSymtab* pf_st = &symtabs[pf_obj];
                        const uint32_t pf_idx = pf_st->first_global + (pf_sym - pf_st->global_begin);
                        const uint8_t* pf_ptr = pf_st->entries + (uint64_t)pf_idx * sizeof(Elf64_Sym);
                        _mm_prefetch((const char*)pf_ptr, _MM_HINT_T0);
                        _mm_prefetch((const char*)(pf_ptr + sizeof(Elf64_Sym) - 1), _MM_HINT_T0);
                    }
                }
                ForeignEntry* entry = &table->entries[e];
                const ForeignWinner* winner = &winners[e];
                const uint32_t id = table->name_base + e;
                // Until foreign_name_order runs after the join, this column holds the first-record keys by ID.
                // An entry whose records foreign_bind_defaults took has any place: nothing comes of its name.
                const uint32_t first = winner->first != 0 || !foreign->defaults ? winner->first : 1;
                names->order[id] = first != 0 ? (((uint64_t)(first >> 31) << 32) | (first & 0x7fffffffu)) : 0;
                const uint32_t cidx = winner->common_and_flags >> 8;
                const ForeignCommonWinner* cw = cidx != 0 ? &commons.entries[cidx - 1] : 0;
                const uint8_t wflags = (uint8_t)(winner->common_and_flags & 0xffu);
                ForeignResolution resolution = FOREIGN_RESOLUTION_UNDEFINED;
                uint32_t symbol = 0;
                uint32_t library = 0;
                uint32_t winner_object = 0;
                uint32_t winner_section = 0;
                bool versioned = (winner->strong_count & BUSTER_FOREIGN_STRONG_VERSIONED) != 0;
                uint64_t winner_value = 0;
                uint64_t winner_size = 0;
                uint8_t winner_info = 0;
                uint8_t winner_other = 0;
                if (winner->strong != 0 || cw != 0 || winner->weak != 0)
                {
                    const bool strong = winner->strong != 0;
                    const bool common = !strong && cw != 0;
                    resolution = strong ? FOREIGN_RESOLUTION_STRONG : common ? FOREIGN_RESOLUTION_COMMON : FOREIGN_RESOLUTION_WEAK;
                    symbol = (strong ? winner->strong : common ? cw->symbol : winner->weak) - 1;
                    winner_object = strong ? winner->strong_object : common ? cw->object : winner->weak_object;
                    const ForeignObjectSymtab* st = &symtabs[winner_object];
                    const uint32_t obj_sym = st->first_global + (symbol - st->global_begin);
                    Elf64_Sym raw;
                    memcpy(&raw, st->entries + (uint64_t)obj_sym * sizeof(Elf64_Sym), sizeof(raw));
                    uint32_t sec = raw.st_shndx;
                    if (sec == SHN_XINDEX)
                    {
                        import_symbol_section(&foreign->objects[winner_object].symbols, obj_sym, &raw, &sec);
                    }
                    const bool reserved = sec >= SHN_LORESERVE && raw.st_shndx != SHN_XINDEX;
                    winner_section = reserved ? BUSTER_FOREIGN_SECTION_RESERVED | sec : sec;
                    winner_value = raw.st_value;
                    winner_size = raw.st_size;
                    winner_info = raw.st_info;
                    winner_other = raw.st_other;
                    if (resolution == FOREIGN_RESOLUTION_WEAK && BUSTER_UNLIKELY((foreign->objects[winner_object].rare & BUSTER_FOREIGN_RARE_VERSIONED) != 0))
                    {
                        const ForeignRound* round = foreign_symbol_round(foreign, symbol);
                        versioned = (round->symbols.other[symbol - round->first_symbol] & BUSTER_FOREIGN_OTHER_VERSIONED) != 0;
                    }
                }
                else
                {
                    ForeignEntryOwner local_owner = { 0 };
                    ForeignEntryOwner* owner = table->owners != 0 ? &table->owners[e] : &local_owner;
                    if (entry->visibility == 0)
                    {
                        // Only persist BUSTER_FOREIGN_ENTRY_LIBRARIES_PROBED when table->owners holds the cached binding;
                        // otherwise a later foreign_winners pass (foreign_retain_unversioned) would skip probing with an empty local_owner.
                        ForeignEntry probe_entry = *entry;
                        foreign_probe_libraries(foreign, table->owners != 0 ? entry : &probe_entry, owner, BUSTER_FOREIGN_NO_POSITION);
                    }
                    uint32_t bound = foreign_shared_position(foreign, entry, owner) != BUSTER_FOREIGN_NO_POSITION ? owner->shared_library : 0;
                    uint32_t export = owner->shared_export;
                    if (bound != 0 && !foreign->libraries[bound - 1].needed)
                    {
                        bound = foreign_bound_library(foreign, entry, owner, &export);
                    }
                    const bool shared = bound != 0;
                    resolution = shared ? FOREIGN_RESOLUTION_SHARED : (wflags & BUSTER_FOREIGN_NAME_REFERENCED) != 0 ? FOREIGN_RESOLUTION_UNDEFINED :
                                 FOREIGN_RESOLUTION_WEAK_UNDEFINED;
                    symbol = shared ? export : 0;
                    library = shared ? bound - 1 : 0;
                }
                names->bytes[id] = entry->name;
                names->length[id] = foreign_base_length(entry->name, entry->length, entry->hash);
                names->hash[id] = entry->hash;
                names->resolution[id] = (uint8_t)resolution;
                names->symbol[id] = symbol;
                names->library[id] = library;
                names->winner[id] = (ForeignWinnerMeta){
                    .value = winner_value,
                    .size = winner_size,
                    .object = winner_object,
                    .section = winner_section,
                    .info = winner_info,
                    .other = winner_other,
                };
                names->definitions[id] = winner->strong_count & ~(BUSTER_FOREIGN_STRONG_VERSIONED | BUSTER_FOREIGN_STRONG_DEFAULT);
                names->second[id] = winner->second != 0 ? winner->second - 1 : 0;
                names->common_size[id] = cw != 0 ? cw->size : 0;
                names->common_alignment[id] = cw != 0 ? cw->alignment : 0;
                names->visibility[id] = foreign_rank_visibilities[entry->visibility];
                names->flags[id] = (uint8_t)(wflags | (versioned ? BUSTER_FOREIGN_NAME_VERSIONED_ONLY : 0));
            }
        }
        if (scratch.arena != 0)
        {
            scratch_end(scratch);
        }
    }
    scratch_end(symtab_scratch);
    lane_sync();
    if (lanes > 1 && !foreign_failed(foreign))
    {
        const uint32_t me = lane_index();
        for (uint32_t r = 0; r < foreign->round_count; r += 1)
        {
            ForeignRound* round = &foreign->rounds[r];
            const Range64 mine_items = lane_range((uint64_t)round->symbol_count + round->group_count);
            if (mine_items.begin < round->symbol_count)
            {
                const bool symbols_only = mine_items.end <= round->symbol_count;
                uint32_t* name_id = round->symbols.name_id;
                const ForeignRecord* records = round->records;
                const uint64_t* lane_begin = round->lane_partition_begin + (uint64_t)me * partitions;
                const uint32_t* lane_counts = round->lane_partition_count + (uint64_t)me * partitions;
                for (uint32_t p = 0; p < partitions; p += 1)
                {
                    const uint32_t name_base = foreign->tables[p].name_base;
                    uint64_t i = lane_begin[p];
                    const uint64_t end = i + lane_counts[p];
                    if (symbols_only)
                    {
                        for (; i + 4 <= end; i += 4)
                        {
                            name_id[records[i + 0].item] = name_base + records[i + 0].entry;
                            name_id[records[i + 1].item] = name_base + records[i + 1].entry;
                            name_id[records[i + 2].item] = name_base + records[i + 2].entry;
                            name_id[records[i + 3].item] = name_base + records[i + 3].entry;
                        }
                        for (; i < end; i += 1)
                        {
                            name_id[records[i].item] = name_base + records[i].entry;
                        }
                    }
                    else
                    {
                        for (; i < end; i += 1)
                        {
                            if ((records[i].tag & BUSTER_FOREIGN_TAG_CLASS) != FOREIGN_CLASS_GROUP)
                            {
                                name_id[records[i].item] = name_base + records[i].entry;
                            }
                        }
                    }
                }
            }
        }
    }
    if (lanes > 1 && !foreign_failed(foreign) && names->count >= 4096)
    {
        foreign_name_order_lanes(foreign, lane);
    }
    else if (lane_index() == 0 && !foreign_failed(foreign) && !foreign_name_order(names, &lane->arena))
    {
        foreign_fail(lane, foreign_failure(FOREIGN_ERROR_MEMORY, 0, 0, 0));
    }
    start = foreign_time(lane, FOREIGN_PHASE_WINNERS, start);
    BUSTER_UNUSED(start);
    lane_sync();
}

// ---------------------------------------------------------------------------------------------------------------------
// Running

// The lane's arena, and for buster-ld's daemon its list of the places it will look at.
static void foreign_lane_reserve(const Foreign* foreign, ForeignLane* lane)
{
    lane->arena = arena_reserve(BUSTER_FOREIGN_LANE_ARENA_BYTES);
    lane->asks = foreign->cache != 0;
    if (lane->asks)
    {
        lane->asked = (ForeignAskedList){ .begun = foreign_tick() };
    }
}

// Every lane, once the libraries are settled: references to name@VERSION and to the bare name that the same export of the
// same library answers, its default version, become references to one name, the bare one. Two would be imported twice, and a
// copy relocation of the one would leave the other at the library's.
__attribute__((cold, noinline)) static void foreign_bind_shared(Foreign* foreign, ForeignLane* lane)
{
    ForeignNames* names = &foreign->names;
    const Range64 partitions = lane_range(foreign->partition_count);
    for (uint64_t p = partitions.begin; p < partitions.end; p += 1)
    {
        const ForeignTable* table = &foreign->tables[p];
        for (uint32_t e = 0; e < table->count; e += 1)
        {
            const ForeignEntry* entry = &table->entries[e];
            const uint32_t id = table->name_base + e;
            const uint32_t base = names->length[id];
            const uint32_t bare = base != entry->length && names->resolution[id] == FOREIGN_RESOLUTION_SHARED ? foreign_table_find(table, entry->name, base, link_hash(entry->name, base)) : UINT32_MAX;
            const uint32_t to = bare != UINT32_MAX ? table->name_base + bare : id;
            if (to != id && names->resolution[to] == FOREIGN_RESOLUTION_SHARED && names->library[to] == names->library[id] && names->symbol[to] == names->symbol[id])
            {
                names->flags[to] |= names->flags[id];
                names->flags[id] = 0;
                for (uint32_t r = 0; r < foreign->round_count; r += 1)
                {
                    const ForeignRound* round = &foreign->rounds[r];
                    for (uint64_t i = round->partition_begin[p]; i < round->partition_begin[p + 1]; i += 1)
                    {
                        const ForeignRecord* record = &round->records[i];
                        if (record->entry == e && (record->tag & BUSTER_FOREIGN_TAG_CLASS) != FOREIGN_CLASS_GROUP)
                        {
                            round->symbols.name_id[record->item] = to;
                        }
                    }
                }
            }
        }
    }
    BUSTER_UNUSED(lane);
}

static void foreign_lane_main(void* argument)
{
    Foreign* foreign = argument;
    ForeignLane* lane = &foreign->lane_states[lane_index()];
    if (lane_index() == 0)
    {
        foreign->started = true;
    }
    // Lane 0's may be reserved already: foreign_open_first's.
    if (lane->arena.base == 0)
    {
        foreign_lane_reserve(foreign, lane);
    }
    if (lane->arena.base == 0)
    {
        foreign_fail(lane, foreign_failure(FOREIGN_ERROR_MEMORY, 0, 0, 0));
    }
    lane_sync();
    // Every lane calls foreign_proceed at each of these points, each after a sync (or a broadcast); && evaluates it
    // first, on every lane.
    if (foreign_proceed(foreign, lane))
    {
        foreign_open(foreign, lane);
    }
    if (foreign_proceed(foreign, lane))
    {
        uint64_t start = foreign_now();
        if (lane_index() == 0)
        {
            foreign_list_inputs(foreign, lane);
        }
        lane_sync();
        if (foreign_proceed(foreign, lane))
        {
            foreign_read_indices(foreign, lane);
        }
        lane_sync();
        if (foreign_proceed(foreign, lane) && lane_index() == 0)
        {
            foreign_first_round(foreign, lane);
        }
        start = foreign_time(lane, FOREIGN_PHASE_INDICES, start);
        BUSTER_UNUSED(start);
        lane_sync();
    }
    bool more = foreign_proceed(foreign, lane);
    while (more)
    {
        for (uint32_t round = foreign->round_count; more; round += 1)
        {
            foreign_parse(foreign, round, lane);
            more = foreign_proceed(foreign, lane);
            if (more)
            {
                foreign_exchange(foreign, round, lane);
                more = foreign_proceed(foreign, lane);
            }
            if (more)
            {
                foreign_resolve(foreign, round, lane);
                more = foreign_proceed(foreign, lane);
            }
            uint32_t added = 0;
            if (more && lane_index() == 0)
            {
                added = foreign_load(foreign, round, lane);
            }
            added = (uint32_t)lane_broadcast(added, 0);
            more = foreign_proceed(foreign, lane) && added != 0;
        }
        if (foreign_proceed(foreign, lane))
        {
            foreign_groups(foreign, lane);
        }
        if (foreign_proceed(foreign, lane))
        {
            foreign_winners(foreign, lane);
        }
        // Unversioned providers depend on these winners, including definitions loaded from archives and COMDAT
        // selection. Their reference objects extend the empty next round prepared by foreign_load.
        uint32_t added = 0;
        if (foreign_proceed(foreign, lane) && foreign->command->library_versions && lane_index() == 0)
        {
            uint64_t start = foreign_now();
            added = foreign_retain_unversioned(foreign, lane);
            start = foreign_time(lane, FOREIGN_PHASE_LOAD, start);
            BUSTER_UNUSED(start);
        }
        added = (uint32_t)lane_broadcast(added, 0);
        const bool going = foreign_proceed(foreign, lane);
        more = going && added != 0;
        // Settled: the members a decision deferred (foreign_member_eclipsed) join the empty next round, as foreign_load
        // makes it again, and the rounds resume if one loads.
        const bool deferred = going && added == 0 && foreign->listing && lane_broadcast(lane_index() == 0 && foreign_deferred(foreign) ? 1 : 0, 0) != 0;
        if (deferred)
        {
            foreign_settle(foreign, lane);
            uint32_t loaded = 0;
            if (foreign_proceed(foreign, lane) && lane_index() == 0)
            {
                loaded = foreign_load(foreign, foreign->round_count - 1, lane);
            }
            loaded = (uint32_t)lane_broadcast(loaded, 0);
            more = foreign_proceed(foreign, lane) && loaded != 0;
        }
    }
    if (foreign_proceed(foreign, lane) && foreign->command->library_versions && lane_index() == 0)
    {
        uint64_t start = foreign_now();
        foreign_keep_libraries(foreign, lane);
        if (!foreign_failed(foreign))
        {
            foreign_check_versions(foreign, lane);
        }
        start = foreign_time(lane, FOREIGN_PHASE_LOAD, start);
        BUSTER_UNUSED(start);
    }
    lane_sync();
    if (BUSTER_UNLIKELY(foreign->version_references) && foreign_proceed(foreign, lane))
    {
        foreign_bind_shared(foreign, lane);
        lane_sync();
    }
}

static bool foreign_begin(Foreign* foreign, const ForeignCommand* command, uint32_t capacity)
{
    *foreign = (Foreign){
        .lanes = capacity,
        .command = command,
        .arena = arena_reserve(BUSTER_FOREIGN_ARENA_BYTES),
    };
    foreign->lane_states = BUSTER_ARENA_PUSH_ARRAY(&foreign->arena, ForeignLane, capacity);
    foreign->inputs = BUSTER_ARENA_PUSH_ARRAY(&foreign->arena, ForeignInput, (uint64_t)command->argument_count + 1);
    const bool counted = capacity != 0 && capacity <= BUSTER_LANE_MAX_COUNT;
    const bool result = counted && foreign->lane_states != 0 && foreign->inputs != 0;
    if (!result)
    {
        foreign->failure = foreign_failure(!counted ? FOREIGN_ERROR_LANES : FOREIGN_ERROR_MEMORY, 0, 0, 0);
    }
    else
    {
        memset(foreign->lane_states, 0, capacity * sizeof(ForeignLane));
        for (uint32_t i = 0; i < capacity; i += 1)
        {
            foreign->lane_states[i].failed_at = UINT32_MAX;
        }
        for (uint32_t i = 0; i < command->argument_count; i += 1)
        {
            foreign->inputs[i] = (ForeignInput){
                .name = command->arguments[i].name,
                .flags = command->arguments[i].flags,
                .bytes = command->arguments[i].bytes,
                .given = command->arguments[i].bytes.pointer != 0,
            };
        }
        foreign->input_count = command->argument_count;
    }
    return result;
}

// The most a compressed section adds to its object's weight: DWARF32's reach, past which the link refuses it.
#define BUSTER_FOREIGN_WEIGHT_SECTION_BYTES (1ull << 32)
// The archives' symbol indexes, for the choice of the lanes (docs/foreign-driver.md, "The default lanes"): from how many bytes
// of them on they count, all of a link's together, and what a byte counts then, in bytes of objects. The least pays for all
// lanes at once: a link that loads little of its archives is slower on a few lanes than on one.
#define BUSTER_FOREIGN_INDEX_LEAST (5ull << 20)
#define BUSTER_FOREIGN_INDEX_WEIGHT 5

// An object's bytes with each SHF_COMPRESSED section at its decompressed size (its Elf64_Chdr's ch_size) where that is
// the larger: what the link has to read, decompress and write (#5847). `bytes` are a FOREIGN_KIND_OBJECT's, of which
// nothing past the ELF header is checked yet: headers and streams outside the file count nothing here and are refused
// where the link reads them, and ch_size is only added, at most BUSTER_FOREIGN_WEIGHT_SECTION_BYTES a section, so that
// the sum can't overflow. An ELF32 object counts as stored.
static uint64_t foreign_object_weight(String8 bytes)
{
    Elf64_Ehdr header;
    memcpy(&header, bytes.pointer, sizeof(header));
    const bool readable = header.e_ident[EI_CLASS] == ELFCLASS64 && header.e_shentsize == sizeof(Elf64_Shdr) && header.e_shoff <= bytes.length;
    const uint64_t room = readable ? (bytes.length - header.e_shoff) / sizeof(Elf64_Shdr) : 0;
    const uint8_t* const headers = (const uint8_t*)bytes.pointer + (readable ? header.e_shoff : 0);
    uint64_t count = header.e_shnum;
    if (count == 0 && room != 0)
    {
        // More sections than e_shnum holds: section 0's sh_size has their number.
        memcpy(&count, headers + offsetof(Elf64_Shdr, sh_size), sizeof(count));
    }
    count = count < room ? count : room;
    const __m512i rows = _mm512_setr_epi64(0, 1 * sizeof(Elf64_Shdr), 2 * sizeof(Elf64_Shdr), 3 * sizeof(Elf64_Shdr), 4 * sizeof(Elf64_Shdr), 5 * sizeof(Elf64_Shdr),
                                           6 * sizeof(Elf64_Shdr), 7 * sizeof(Elf64_Shdr));
    const __m512i zero = _mm512_setzero_si512();
    const __m512i length = _mm512_set1_epi64((long long)bytes.length);
    const __m512i most = _mm512_set1_epi64((long long)BUSTER_FOREIGN_WEIGHT_SECTION_BYTES);
    uint64_t result = bytes.length;
    for (uint64_t first = 0; first < count; first += 8)
    {
        const uint8_t* const batch = headers + first * sizeof(Elf64_Shdr);
        const __mmask8 active = (__mmask8)_bzhi_u32(0xff, count - first < 8 ? (uint32_t)(count - first) : 8);
        const __m512i flags = _mm512_mask_i64gather_epi64(zero, active, rows, batch + offsetof(Elf64_Shdr, sh_flags), 1);
        const __mmask8 compressed = (__mmask8)import_lanes_have(flags, SHF_COMPRESSED);
        if (BUSTER_UNLIKELY(compressed != 0))
        {
            const __m512i offset = _mm512_mask_i64gather_epi64(zero, compressed, rows, batch + offsetof(Elf64_Shdr, sh_offset), 1);
            const __m512i size = _mm512_mask_i64gather_epi64(zero, compressed, rows, batch + offsetof(Elf64_Shdr, sh_size), 1);
            const __mmask8 within = _mm512_mask_cmpge_epu64_mask(compressed, size, _mm512_set1_epi64(sizeof(Elf64_Chdr))) & _mm512_cmple_epu64_mask(size, length) &
                                    _mm512_cmple_epu64_mask(offset, _mm512_sub_epi64(length, size));
            const __m512i whole = _mm512_mask_i64gather_epi64(zero, within, offset, bytes.pointer + offsetof(Elf64_Chdr, ch_size), 1);
            const __m512i added = _mm512_maskz_sub_epi64(_mm512_cmpgt_epu64_mask(whole, size), whole, size);
            result += (uint64_t)_mm512_reduce_add_epi64(_mm512_min_epu64(added, most));
        }
    }
    return result;
}

// What an archive adds to the bytes that choose a link's lanes, before any member is chosen (#6429): the size of its symbol
// index, to `indexes`, as every link reads all of that, and the larger it is, the more of the archive's code a link tends to
// load. Or as an object's, the return: all of an archive whose members the link reads, under --whole-archive and where it has
// no index, and of a lone object of --start-lib's. Of a thin archive that is the container, with its members' names and not
// their bytes, which lie in files that aren't open yet. One that is empty or whose first headers don't read adds nothing: the
// link itself reports it.
static uint64_t foreign_archive_weight(const ForeignInput* input, uint64_t* indexes)
{
    ImportArchiveIndex index = { 0 };
    ImportArchiveSpecials specials = { 0 };
    const bool all = input->lone || (input->flags & BUSTER_FOREIGN_INPUT_WHOLE_ARCHIVE) != 0;
    const bool read = !all && import_archive_specials(&index, input->bytes, &specials).error == IMPORT_ERROR_NONE;
    *indexes += read && index.indexed ? specials.table.length : 0;
    return all || (read && !index.indexed && index.members) ? input->bytes.length : 0;
}

// What a link's `indexes` count in bytes of objects.
static uint64_t foreign_index_weight(uint64_t indexes)
{
    return indexes >= BUSTER_FOREIGN_INDEX_LEAST ? indexes * BUSTER_FOREIGN_INDEX_WEIGHT : 0;
}

static uint64_t foreign_open_first(Foreign* foreign, uint64_t enough)
{
    ForeignLane* lane = foreign->failure.error == FOREIGN_ERROR_NONE && foreign->lane_states != 0 ? &foreign->lane_states[0] : 0;
    if (lane != 0 && lane->arena.base == 0)
    {
        foreign_lane_reserve(foreign, lane);
    }
    // Without its arena, lane 0 fails in foreign_lane_main, which reserves it again.
    bool going = lane != 0 && lane->arena.base != 0 && lane->failed_at == UINT32_MAX;
    uint64_t bytes = 0;
    uint64_t indexes = 0;
    uint32_t opened = 0;
    for (uint32_t i = 0; going && i < foreign->input_count && bytes + foreign_index_weight(indexes) < enough; i += 1)
    {
        const ForeignInput* input = &foreign->inputs[i];
        if (!foreign_input_opened(input))
        {
            foreign_open_input(foreign, i, lane);
        }
        bytes += input->kind == FOREIGN_KIND_OBJECT ? input->bytes.length : input->kind == FOREIGN_KIND_ARCHIVE ? foreign_archive_weight(input, &indexes) : 0;
        going = lane->failed_at == UINT32_MAX;
        opened = i + 1;
    }
    bytes += foreign_index_weight(indexes);
    // Only where the stored bytes don't come to `enough` does what compression hides matter: a larger link's section
    // headers, which its lanes read, are not read here.
    for (uint32_t i = 0; going && i < opened && bytes < enough; i += 1)
    {
        ForeignInput* input = &foreign->inputs[i];
        if (input->kind == FOREIGN_KIND_OBJECT)
        {
            input->weight = input->weight != 0 ? input->weight : foreign_object_weight(input->bytes);
            bytes += input->weight - input->bytes.length;
        }
    }
    return lane != 0 && lane->failed_at == UINT32_MAX ? bytes : 0;
}

static ForeignFailure foreign_run_lanes(Foreign* foreign, uint32_t lanes, const uint32_t* cpus)
{
    ForeignFailure result = foreign->failure;
    if (result.error == FOREIGN_ERROR_NONE && (lanes == 0 || lanes > foreign->lanes))
    {
        result = foreign_failure(FOREIGN_ERROR_LANES, 0, 0, 0);
    }
    else if (result.error == FOREIGN_ERROR_NONE)
    {
        // The lanes past `lanes` hold nothing: only foreign_open_first, lane 0's, ran before.
        foreign->lanes = lanes;
        if (foreign->flow != 0)
        {
            // link-foreign's: a round of its flow, which every lane runs (#905).
            lane_flow_round_begin(foreign->flow, FOREIGN_FLOW_RESOLVE, foreign, lanes);
            foreign_lane_main(foreign);
            lane_flow_round_end(foreign->flow);
        }
        else
        {
            // lane_run returns false when it couldn't start every lane, and then ran none, and also when a lane couldn't
            // be pinned to its CPU, which only a benchmark asks for: the lanes ran then.
            lane_run(lanes, foreign_lane_main, foreign, cpus);
        }
        if (!foreign->started)
        {
            result = foreign_failure(FOREIGN_ERROR_LANES, 0, 0, 0);
        }
        for (uint32_t i = 0; i < lanes; i += 1)
        {
            const ForeignFailure* failure = &foreign->lane_states[i].failure;
            result = failure->error != FOREIGN_ERROR_NONE && foreign_earlier(failure, &result) ? *failure : result;
        }
    }
    foreign->command = 0;
    foreign->failure = result;
    return result;
}

static ForeignFailure foreign_run(Foreign* foreign, const ForeignCommand* command, uint32_t lanes, const uint32_t* cpus)
{
    foreign_begin(foreign, command, lanes);
    return foreign_run_lanes(foreign, lanes, cpus);
}

static void foreign_release(Foreign* foreign)
{
    for (uint32_t i = 0; foreign->inputs != 0 && i < foreign->input_count; i += 1)
    {
        if (foreign->inputs[i].bytes.length != 0 && !foreign->inputs[i].given && !foreign->inputs[i].borrowed)
        {
            munmap(foreign->inputs[i].bytes.pointer, foreign->inputs[i].bytes.length);
        }
    }
    for (uint32_t id = 0; foreign->objects != 0 && id < foreign->object_count; id += 1)
    {
        if (foreign->objects[id].mapping.length != 0)
        {
            munmap(foreign->objects[id].mapping.pointer, foreign->objects[id].mapping.length);
        }
    }
    for (uint32_t s = 0; s < foreign->searched_count; s += 1)
    {
        munmap(foreign->searched_mappings[s].pointer, foreign->searched_mappings[s].length);
    }
    for (uint32_t i = 0; foreign->lane_states != 0 && i < foreign->lanes; i += 1)
    {
        arena_release(&foreign->lane_states[i].arena);
    }
    arena_release(&foreign->arena);
    *foreign = (Foreign){ 0 };
}

// The last object whose global_begin is at most the symbol: an object without globals begins where the next one does,
// so the last such is the one whose range holds it.
static uint32_t foreign_symbol_object(const Foreign* foreign, uint32_t symbol)
{
    uint32_t low = 0;
    uint32_t high = foreign->object_count;
    while (high - low > 1)
    {
        const uint32_t middle = low + (high - low) / 2;
        if (foreign->objects[middle].global_begin <= symbol)
        {
            low = middle;
        }
        else
        {
            high = middle;
        }
    }
    return low;
}

static const ForeignRound* foreign_symbol_round(const Foreign* foreign, uint32_t symbol)
{
    uint32_t low = 0;
    uint32_t high = foreign->round_count;
    while (high - low > 1)
    {
        const uint32_t middle = low + (high - low) / 2;
        if (foreign->rounds[middle].first_symbol <= symbol)
        {
            low = middle;
        }
        else
        {
            high = middle;
        }
    }
    return &foreign->rounds[low];
}

// The same for a name as the names' columns and the link's have it, whose version, if any, is behind its length.
static BUSTER_MAYBE_UNUSED uint32_t foreign_find_named(const Foreign* foreign, const uint8_t* name, uint32_t length, uint64_t hash)
{
    const bool versioned = (hash & BUSTER_FOREIGN_VERSION_MARK) == BUSTER_FOREIGN_VERSION_MARK && length != 0 && name[length] == '@' && name[length + 1] != '@';
    return foreign_find_name(foreign, name, length + (versioned ? (uint32_t)strlen((const char*)name + length) : 0), hash);
}

static uint32_t foreign_find_name(const Foreign* foreign, const uint8_t* name, uint32_t length, uint64_t hash)
{
    uint32_t result = 0;
    const ForeignTable* table = foreign->tables != 0 ? &foreign->tables[foreign_partition(foreign, hash)] : 0;
    if (table != 0 && table->slots != 0)
    {
        uint64_t h0 = 0;
        uint64_t h1 = 0;
        foreign_load_head16(name, length, &h0, &h1);
        uint32_t slot = (uint32_t)hash & table->slot_mask;
        while (result == 0 && table->slots[slot] != 0)
        {
            const uint32_t e = table->slots[slot] - 1;
            const ForeignEntry* entry = &table->entries[e];
            const bool head_same = entry->hash == hash && entry->length == length && ((entry->inline0 ^ h0) | (entry->inline1 ^ h1)) == 0;
            const bool same = head_same && (length <= 16 || import_same_bytes(entry->name + 16, name + 16, length - 16));
            result = same ? table->name_base + e + 1 : 0;
            slot = (slot + 1) & table->slot_mask;
        }
    }
    return result;
}

// The rare case of foreign_list_names, during the rounds too, from the entries' definitions loaded so far: a definition
// visible to the loader, before the provider; or the name's default export, at any version, of a library before the
// provider that GNU ld has when it comes (a root or placed one). GNU ld binds a versioned reference to it when the
// provider comes, as it makes the provider's definition of the version an indirection to it, and then has the provider
// for nothing; this retains the provider all the same, as a versioned reference needs its version
// (foreign_library_satisfied), but its DT_NEEDED entries are not on GNU ld's list (#4194). Only where the provider's
// export at the reference's version is its name's default (f@@V1): GNU ld makes no other an indirection, and binds the
// reference to an export of the version that isn't (f@V1) whatever comes before it.
__attribute__((cold, noinline)) static bool foreign_defined_before(const Foreign* foreign, const ForeignLibrary* referrer, uint32_t reference, uint32_t provider)
{
    const ImportReferences* references = &referrer->library.references;
    const uint64_t hash = references->hash[reference];
    const ImportLibrary* exporter = &foreign->libraries[provider].library;
    const String8 version = referrer->versions.reference_versions[reference];
    const uint32_t exported = import_library_find(exporter, references->name[reference], references->length[reference], hash);
    const bool indirect = exported != 0 && (version.length == 0 || foreign_library_version_is(exporter, exporter->exports.version[exported - 1], version));
    const uint32_t found = indirect ? foreign_find_name(foreign, references->name[reference], references->length[reference], hash) : 0;
    const ForeignTable* table = found != 0 ? &foreign->tables[foreign_partition(foreign, hash)] : 0;
    const ForeignEntry* entry = table != 0 ? &table->entries[found - 1 - table->name_base] : 0;
    const uint8_t visibility = entry != 0 ? foreign_rank_visibilities[entry->visibility] : STV_HIDDEN;
    const bool visible = visibility == STV_DEFAULT || visibility == STV_PROTECTED;
    const uint32_t input = foreign->libraries[provider].input;
    bool defined = visible && entry->defined < foreign_position(input, 0);
    for (uint32_t m = 0; indirect && !defined && m < foreign->library_count && foreign->libraries[m].input < input; m += 1)
    {
        const ForeignLibrary* library = &foreign->libraries[m];
        const bool had = (library->root || library->placed) && !library->shadowed;
        defined = had && foreign_library_exports_at(library, references->name[reference], references->length[reference], hash, (String8){ 0 });
    }
    return defined;
}
