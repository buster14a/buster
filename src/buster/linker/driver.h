// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// A whole link, from its command line on.
#pragma once

#include <buster/base.h>
#include <buster/string.h>
#include <buster/arena.h>
#include <buster/lane.h>
#include <buster/linker/link.h>
#include <buster/linker/runtime.h>
#include <buster/linker/script.h>
#include <buster/linker/write.h>
#include <buster/linker/options.h>
#include <buster/linker/resolve.h>
#include <buster/linker/converted.h>
#include <buster/linker/literals.h>
#include <buster/linker/place.h>

typedef struct ForeignDriver ForeignDriver;
struct ForeignDriver
{
    ForeignCommand command;
    String8 output;
    String8 entry;
    String8 interpreter;
    String8 soname;
    LinkerOptions linker;
    RuntimeKind kind;
    // --lanes's, or 0 for the lanes the link's objects pay for (foreign_driver_lanes).
    uint32_t lanes;
    // --threads's (#5848), or 0: the most lanes the choice above may take. The last of it and --lanes counts.
    uint32_t most_lanes;
    bool gc;
    bool icf;
    bool print_icf;
    // -r/--relocatable: partial link (linker/relink.c writes the merged object; no entry or kinds).
    bool relink;
    // -m elf_i386: a 32-bit output (the inputs are widened at import; the scripted writer emits ELF32).
    bool elf32;
    // --merge-strings and, below, --dedup-unwind: on, but for -r.
    bool merge_strings;
    // --no-merge-debug-strings: the debug sections' strings are concatenated, not merged (linker/debug_strings.c).
    bool concatenate_debug_strings;
    bool dedup_unwind;
    bool strip_all;
    bool strip_debug;
    bool time;
    bool help;
    // -v/-V/--version (#5033): print the version line and exit, as GNU ld's probes expect.
    bool version;
    // The line is valid but names no input: an error, except after -v/-V (#5844).
    bool no_inputs;
    // Whether -e named the entry point: without it, a shared library takes the default _start only if defined.
    bool entry_given;
    // --startup-applies-irelative: the output's own startup applies a static link's IRELATIVE relocations, which
    // glibc's otherwise must (foreign_link_startup_applies).
    bool startup_irelative;
    // --no-undefined / --no-allow-shlib-undefined and -z defs / -z undefs, last of them across spellings: needed
    // libraries' strong references and version needs are checked (#4954), as the mixed source driver's links check them.
    // Defaulted on at parse (#4947), GNU ld's and lld's executable default.
    bool refuse_shlib_undefined;
    // Whether the last of those options was --no-allow-shlib-undefined: with -shared only that asks for the check, as with
    // GNU ld, lld and mold.
    bool refuse_shlib_undefined_asked;
    // --require-defined's names, in order given (#5034).
    String8* required;
    uint32_t required_count;
    uint32_t required_capacity;
    // --defsym's definitions (#5034), in the order given; the command's own list once arguments are read.
    ForeignDefsym* defsyms;
    uint32_t defsym_count;
    uint32_t defsym_capacity;
    // --wrap's symbols (#5034), in the order given; the command's own list once arguments are read.
    String8* wrap;
    uint32_t wrap_count;
    uint32_t wrap_capacity;
    // --no-undefined and -z defs/-z undefs, last of them across spellings: the link's own references must
    // resolve, in -shared too (#5043). Separate from the needed-libraries check above.
    bool no_undefined;
    // Whether --dynamic-list was given (#6639; distinct from --export-dynamic-symbol/-list, which do not bind
    // unlisted symbols locally in -shared).
    bool has_dynamic_list;
    // --dynamic-list's names, in file order across every list given.
    String8* dynamic_list;
    uint32_t dynamic_list_count;
    uint32_t dynamic_list_capacity;
    // --require-defined's names (#5034): forced references like -u's, checked after the resolution.
    String8* require_defined;
    uint32_t require_defined_count;
    uint32_t require_defined_capacity;
    // --version-script's global and local patterns (#4989), in file order across every script given.
    String8* version_globals;
    uint32_t version_global_count;
    uint32_t version_global_capacity;
    String8* version_locals;
    uint32_t version_local_count;
    uint32_t version_local_capacity;
    // --version-script's named version nodes (#5025), in script order across every script given.
    ForeignVersionNode* version_nodes;
    uint32_t version_node_count;
    uint32_t version_node_capacity;
    // -E/--export-dynamic: export every global a regular object defines (#4973).
    bool export_dynamic;
    // --sysroot's directory (#4983): absolute linker-script members resolve under it.
    String8 sysroot;
    // --script's parsed linker script, or null for the fixed class layout.
    const LinkerScript* script;
    // -T's INSERT scripts and --symbol-ordering-file (#5848), which place atoms within the fixed layout.
    ForeignPlaceRequest place;
    // -dT's INSERT AFTER .note.gnu.build-id sections' names (#5033), in script order, borrowed from the
    // default-script file's bytes; none for no -dT.
    String8 inserted_notes[BUSTER_EXECUTABLE_INSERTED_NOTES];
    uint32_t inserted_note_count;
    // --image-base's value (#5034): the writer's image base, page-aligned down in the layout.
    uint64_t image_base;
    bool has_image_base;
    // Pad the plain .text, .rodata, .data and .bss sections with slack, so that the daemon patches one that grew in
    // place (foreign_driver_slot_sizes).
    bool incremental;
    // -Map/--Map's file (0 for none), --print-map (to stdout) and --cref (#5034): after a successful
    // write the driver emits GNU ld's map (memory configuration, output sections with their inputs,
    // discarded sections, and the cross-reference table with --cref).
    const char* map_path;
    bool print_map;
    bool cref;
    // For buster-ld's daemon: the options' files, and what the choice of the output's kind saw in the -L directories.
    ForeignAskedList asked;
    // --trace (-t): the objects and archive members that the link loads, and the libraries that it needs, to stdout.
    bool trace;
};

void foreign_driver_usage(void);

bool foreign_driver_arguments(ForeignDriver* driver, int argc, char** argv, Arena* arena);

void foreign_driver_write_lane(void* argument);

// The most lanes a link takes without --lanes: on the 9700X, the whole link of synth's shape is fastest on 7 or 8 lanes,
// one per core, and slower on the cores' SMT siblings (docs/linker-scaling.md, "Complete foreign links").
#define BUSTER_FOREIGN_DRIVER_LANES 8

uint32_t foreign_driver_asked_lanes(const ForeignDriver* driver);

uint32_t foreign_driver_cpus(void);

// A link's command as its session's flow runs it (#905): its arguments, parsed before the session starts, the most
// lanes it takes, when its arguments and its session's start ended, the session's lanes, and its exit status.
typedef struct ForeignDriverRun ForeignDriverRun;
struct ForeignDriverRun
{
    uint64_t begin;
    uint64_t arguments_end;
    uint64_t open_pre_end;
    uint64_t lanes_end;
    Arena arena;
    Arena names;
    ForeignDriver driver;
    Foreign foreign;
    uint64_t object_bytes;
    bool preopened;
    bool succeeded;
    uint32_t most;
    uint32_t asked_lanes;
    uint32_t session_lanes;
    // The link's flow of rounds (#905): the resolution's, the conversion's and the write's (ForeignFlowRound).
    LaneFlow flow;
    // A command whose process exits once the link is done (link-foreign's, #4273): the link leaves its inputs' mappings
    // and its arenas to the process's exit, which tears the address space down once (a kworker, or the exit helper of
    // a process without lanes, #1444) rather than unmap them first while the caller waits. Never in a sanitizer build,
    // whose leak check reads what the link kept. Its output's mapping is not left: the writer unmaps it before it closes
    // the output (executable_close, #5055).
    bool terminal;
    int result;
    LaneFlow* flow_override;
    void* cache;
    String8 cached_interpreter;
    ExecutableCapture* capture;
    bool capture_state;
    bool out_captured;
    Foreign out_foreign;
    ForeignLink out_converted;
    ForeignDriver out_driver;
    Arena out_arena;
    Arena out_names;
    ExecutableResult out_written;
    uint64_t* out_slot_sizes;
    uint32_t out_slot_count;
    SymbolId out_entry_symbol;
    // --merge-strings' merge, whose arrays are the link's arena's: without it, all zero.
    ForeignLiterals out_literals;
};

void foreign_driver_thp_begin(uint32_t lanes, bool* changed, int* previous);

void foreign_driver_thp_end(bool changed, int previous);

int foreign_driver_link(ForeignDriverRun* run);

int run_foreign_link(int argc, char** argv);
