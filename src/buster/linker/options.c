// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The output options shared by the C driver and link-foreign. Input ordering and library state belong to each
// caller. Arguments are borrowed NUL-terminated OS strings; retained paths are bounded slices, joined once after
// parsing. No option is accepted speculatively: false means the caller must handle it or diagnose it.
#pragma once

#include <stdlib.h>

typedef struct LinkerOptions LinkerOptions;
struct LinkerOptions
{
    String8 entry;
    String8 runpath;
    String8 rpath_link;
    // -rpath's and -rpath-link's directories in the order given, lists of linker_options_append's.
    String8* paths;
    uint32_t path_count;
    uint32_t path_capacity;
    String8* link_paths;
    uint32_t link_path_count;
    uint32_t link_path_capacity;
    // -z max-page-size=SIZE's value (0 for none): a scripted layout's PT_LOAD alignment.
    uint64_t max_page_size;
    // -z common-page-size=SIZE's value (0 for none): the segment alignment a layout aligns segments to.
    uint64_t common_page_size;
    // -z stack-size=SIZE's value (0 for none): PT_GNU_STACK's p_memsz.
    uint64_t stack_size;
    // -Ttext=ADDR / --section-start=.text=ADDR's value (has_text_base): .text begins there (#5034).
    uint64_t text_base;
    bool has_text_base;
    // -z separate-code / noseparate-code, last of them: 0 unset (the separate layout), 1 separate, 2 noseparate.
    uint32_t separate_code;
    // -x/--discard-all, -X/--discard-locals, --discard-none, last of them: 0 the default (temporary .L locals
    // dropped, as GNU ld's -X), 1 none (every local kept), 2 all (no local in the output symbol table).
    uint32_t discard_locals;
    // --allow-multiple-definition / -z muldefs: the first definition of a duplicated name wins, not an error.
    bool allow_multiple;
    // --exclude-libs' libraries, split at each ',' and ':', of every one given (#6640): the definitions of these
    // archives' members aren't exported.
    String8* exclude_libs;
    uint32_t exclude_lib_count;
    uint32_t exclude_lib_capacity;
    // --orphan-handling's: 0 unset, 1 warn/place, 2 error. Only a scripted layout places orphans.
    uint32_t orphan_handling;
    bool old_dtags;
    bool bind_now;
    // --version (#5033): print the version line and exit, whatever else the line holds.
    bool version;
    // -v/-V (#5844): print the version line, then link the line's inputs; without inputs exit 0, as GNU ld does.
    bool print_version;
    // -V: the supported emulations after the version line.
    bool print_emulations;
    // -z pack-relative-relocs / nopack-relative-relocs, last of them: RELATIVE relocations packed into DT_RELR.
    bool pack_relative_relocs;
    // -Bsymbolic-functions / -Bsymbolic-non-weak-functions / -Bsymbolic, last of them (#5033): 0 none,
    // 1 functions, 2 non-weak functions, 3 every symbol (with DF_SYMBOLIC).
    uint32_t symbolic;
    // -z nodelete/nodlopen/initfirst/interpose/origin's DT_FLAGS_1 bits, accumulated (#5034), and -z norelro.
    uint32_t flags_1;
    bool no_relro;
    // --emit-relocs: keep the inputs' relocations in the output (.rela.* sections rewritten against the output).
    bool emit_relocs;
    // -z notext: ABS64 fixups in sections that aren't written take dynamic relocations instead of a refusal (#5034).
    bool notext;
    // --eh-frame-hdr / --no-eh-frame-hdr, last of them: whether the writer emits .eh_frame_hdr (#5034).
    bool no_eh_frame_hdr;
    // -z origin: DF_ORIGIN in DT_FLAGS and DF_1_ORIGIN in DT_FLAGS_1, as GNU ld writes them (#5034; gem5's scons
    // link passes it, for its $ORIGIN-relative bundled libraries).
    bool origin;
    // --gc-sections/-no-gc-sections, -E/--export-dynamic and -s/-S as the C driver forwards them (#5039; the
    // raw link-foreign command takes these spellings itself and never reads these fields).
    bool gc_sections;
    bool export_dynamic;
    bool strip_all;
    bool strip_debug;
    // --hash-style: 0 gnu (default), 1 sysv, 2 both (#5034).
    uint8_t hash_style;
    // -z nocopyreloc: references to shared data are not satisfied by copy relocations.
    bool nocopyreloc;
    // --no-allow-shlib-undefined / --allow-shlib-undefined, last of them: needed libraries' references must
    // resolve or not. Named (not only value) so link-foreign merges it with those spellings in argument order.
    bool refuse_shlib_undefined;
    bool shlib_undefined_given;
    // --fatal-warnings / --no-fatal-warnings, last of them (#5035): a printed .gnu.warning fails the link.
    bool fatal_warnings;
    // -z execstack / -z noexecstack, last of them: 0 unset (an input's request is refused), 1 an executable stack,
    // 2 a non-executable one (the option overrides any input's request) (#5031).
    uint32_t executable_stack;
    // --build-id's style (#5044), last of them: 0 the writer's own hash (bare --build-id too), 1 sha1, 2 md5,
    // 3 uuid, 4 the 0xHEX bytes decoded into build_id, BUSTER_EXECUTABLE_BUILD_ID_NONE for no note. An unrecognized style warns (build_id_warn)
    // and resets to 0.
    uint32_t build_id_style;
    uint8_t build_id[1024];
    uint32_t build_id_length;
    bool build_id_warn;
    // Any --build-id given but =none, last of them: a final link writes its note anyway, -r only when asked (#5200).
    bool build_id_given;
    // -z defs / --no-undefined and -z undefs undoing it, last of them: the link's own (regular object)
    // references must resolve, in -shared too (#5043). Separate from the needed-libraries check above.
    bool no_undefined;
    bool no_undefined_given;
    const char* error;
    const char* error_value;
    bool missing;
    bool resource;
};

// How a long option takes a value.
typedef enum LinkerOptionKind
{
    // None: one is an error.
    LINKER_OPTION_FLAG,
    // After '=' or in the next argument.
    LINKER_OPTION_VALUE,
    // After '=', or none.
    LINKER_OPTION_OPTIONAL,
    LINKER_OPTION_KIND = 3,
    // Only two dashes spell it.
    LINKER_OPTION_TWO_DASHES = 4,
} LinkerOptionKind;

// Every long option that the linker takes. One dash spells it as two do (#5023), before any short option that could have
// the rest of the word as its value: -emit-relocs isn't -e with the name mit-relocs (#6641). GNU ld and lld read most of
// the names so, and each of them takes a few with two dashes alone. Two dashes are needed here only where both ask for
// them and the word is as likely the short option's: one that starts with -o names the output, and
// -ld-generated-unwind-info a library. The handlers compare an option's name (LinkerOption), so that none can take an
// option that isn't here.
#define BUSTER_LINKER_LONG_OPTIONS(OPTION) \
    OPTION(ALLOW_MULTIPLE_DEFINITION, "allow-multiple-definition", LINKER_OPTION_FLAG) \
    OPTION(ALLOW_SHLIB_UNDEFINED, "allow-shlib-undefined", LINKER_OPTION_FLAG) \
    OPTION(AS_NEEDED, "as-needed", LINKER_OPTION_FLAG) \
    OPTION(BDYNAMIC, "Bdynamic", LINKER_OPTION_FLAG) \
    OPTION(BSHAREABLE, "Bshareable", LINKER_OPTION_FLAG) \
    OPTION(BSTATIC, "Bstatic", LINKER_OPTION_FLAG) \
    OPTION(BSYMBOLIC, "Bsymbolic", LINKER_OPTION_FLAG) \
    OPTION(BSYMBOLIC_FUNCTIONS, "Bsymbolic-functions", LINKER_OPTION_FLAG) \
    OPTION(BSYMBOLIC_NON_WEAK_FUNCTIONS, "Bsymbolic-non-weak-functions", LINKER_OPTION_FLAG) \
    OPTION(BUILD_ID, "build-id", LINKER_OPTION_OPTIONAL) \
    OPTION(CALL_GRAPH_PROFILE_SORT, "call-graph-profile-sort", LINKER_OPTION_OPTIONAL) \
    OPTION(CALL_SHARED, "call_shared", LINKER_OPTION_FLAG) \
    OPTION(COLOR_DIAGNOSTICS, "color-diagnostics", LINKER_OPTION_OPTIONAL) \
    OPTION(COMPRESS_DEBUG_SECTIONS, "compress-debug-sections", LINKER_OPTION_VALUE) \
    OPTION(CREF, "cref", LINKER_OPTION_FLAG) \
    OPTION(DEDUP_UNWIND, "dedup-unwind", LINKER_OPTION_FLAG) \
    OPTION(DEFAULT_SCRIPT, "default-script", LINKER_OPTION_VALUE) \
    OPTION(DEFSYM, "defsym", LINKER_OPTION_VALUE) \
    OPTION(DEMANGLE, "demangle", LINKER_OPTION_OPTIONAL) \
    OPTION(DISABLE_NEW_DTAGS, "disable-new-dtags", LINKER_OPTION_FLAG) \
    OPTION(DISCARD_ALL, "discard-all", LINKER_OPTION_FLAG) \
    OPTION(DISCARD_LOCALS, "discard-locals", LINKER_OPTION_FLAG) \
    OPTION(DISCARD_NONE, "discard-none", LINKER_OPTION_FLAG) \
    OPTION(DN, "dn", LINKER_OPTION_FLAG) \
    OPTION(DY, "dy", LINKER_OPTION_FLAG) \
    OPTION(DYNAMIC_LINKER, "dynamic-linker", LINKER_OPTION_VALUE) \
    OPTION(DYNAMIC_LIST, "dynamic-list", LINKER_OPTION_VALUE) \
    OPTION(EH_FRAME_HDR, "eh-frame-hdr", LINKER_OPTION_FLAG) \
    OPTION(EL, "EL", LINKER_OPTION_FLAG) \
    OPTION(EMIT_RELOCS, "emit-relocs", LINKER_OPTION_FLAG) \
    OPTION(ENABLE_NEW_DTAGS, "enable-new-dtags", LINKER_OPTION_FLAG) \
    OPTION(END_GROUP, "end-group", LINKER_OPTION_FLAG) \
    OPTION(END_LIB, "end-lib", LINKER_OPTION_FLAG) \
    OPTION(ENTRY, "entry", LINKER_OPTION_VALUE) \
    OPTION(EXCLUDE_LIBS, "exclude-libs", LINKER_OPTION_VALUE) \
    OPTION(EXPORT_DYNAMIC, "export-dynamic", LINKER_OPTION_FLAG) \
    OPTION(EXPORT_DYNAMIC_SYMBOL, "export-dynamic-symbol", LINKER_OPTION_VALUE) \
    OPTION(EXPORT_DYNAMIC_SYMBOL_LIST, "export-dynamic-symbol-list", LINKER_OPTION_VALUE) \
    OPTION(FATAL_WARNINGS, "fatal-warnings", LINKER_OPTION_FLAG) \
    OPTION(FORCE_GROUP_ALLOCATION, "force-group-allocation", LINKER_OPTION_FLAG) \
    OPTION(FORMAT, "format", LINKER_OPTION_VALUE) \
    OPTION(GC_SECTIONS, "gc-sections", LINKER_OPTION_FLAG) \
    OPTION(HASH_SIZE, "hash-size", LINKER_OPTION_VALUE) \
    OPTION(HASH_STYLE, "hash-style", LINKER_OPTION_VALUE) \
    OPTION(HELP, "help", LINKER_OPTION_FLAG) \
    OPTION(ICF, "icf", LINKER_OPTION_OPTIONAL) \
    OPTION(IMAGE_BASE, "image-base", LINKER_OPTION_VALUE) \
    OPTION(INCREMENTAL, "incremental", LINKER_OPTION_FLAG) \
    OPTION(LANES, "lanes", LINKER_OPTION_VALUE) \
    OPTION(LD_GENERATED_UNWIND_INFO, "ld-generated-unwind-info", LINKER_OPTION_FLAG | LINKER_OPTION_TWO_DASHES) \
    OPTION(MAP, "Map", LINKER_OPTION_VALUE) \
    OPTION(MERGE_DEBUG_STRINGS, "merge-debug-strings", LINKER_OPTION_FLAG) \
    OPTION(MERGE_STRINGS, "merge-strings", LINKER_OPTION_FLAG) \
    OPTION(MLLVM, "mllvm", LINKER_OPTION_VALUE) \
    OPTION(NO_ALLOW_SHLIB_UNDEFINED, "no-allow-shlib-undefined", LINKER_OPTION_FLAG) \
    OPTION(NO_AS_NEEDED, "no-as-needed", LINKER_OPTION_FLAG) \
    OPTION(NO_CALL_GRAPH_PROFILE_SORT, "no-call-graph-profile-sort", LINKER_OPTION_FLAG) \
    OPTION(NO_COLOR_DIAGNOSTICS, "no-color-diagnostics", LINKER_OPTION_FLAG) \
    OPTION(NO_COPY_DT_NEEDED_ENTRIES, "no-copy-dt-needed-entries", LINKER_OPTION_FLAG) \
    OPTION(NO_DEDUP_UNWIND, "no-dedup-unwind", LINKER_OPTION_FLAG) \
    OPTION(NO_DEMANGLE, "no-demangle", LINKER_OPTION_FLAG) \
    OPTION(NO_DYNAMIC_LINKER, "no-dynamic-linker", LINKER_OPTION_FLAG) \
    OPTION(NO_EH_FRAME_HDR, "no-eh-frame-hdr", LINKER_OPTION_FLAG) \
    OPTION(NO_EXPORT_DYNAMIC, "no-export-dynamic", LINKER_OPTION_FLAG) \
    OPTION(NO_FATAL_WARNINGS, "no-fatal-warnings", LINKER_OPTION_FLAG) \
    OPTION(NO_GC_SECTIONS, "no-gc-sections", LINKER_OPTION_FLAG) \
    OPTION(NO_INCREMENTAL, "no-incremental", LINKER_OPTION_FLAG) \
    OPTION(NO_LD_GENERATED_UNWIND_INFO, "no-ld-generated-unwind-info", LINKER_OPTION_FLAG) \
    OPTION(NO_MERGE_DEBUG_STRINGS, "no-merge-debug-strings", LINKER_OPTION_FLAG) \
    OPTION(NO_MERGE_STRINGS, "no-merge-strings", LINKER_OPTION_FLAG) \
    OPTION(NO_PIC_EXECUTABLE, "no-pic-executable", LINKER_OPTION_FLAG) \
    OPTION(NO_PIE, "no-pie", LINKER_OPTION_FLAG) \
    OPTION(NO_PRINT_GC_SECTIONS, "no-print-gc-sections", LINKER_OPTION_FLAG) \
    OPTION(NO_PRINT_ICF_SECTIONS, "no-print-icf-sections", LINKER_OPTION_FLAG) \
    OPTION(NO_SORT_COMMON, "no-sort-common", LINKER_OPTION_FLAG) \
    OPTION(NO_STATS, "no-stats", LINKER_OPTION_FLAG) \
    OPTION(NO_UNDEFINED, "no-undefined", LINKER_OPTION_FLAG) \
    OPTION(NO_UNDEFINED_VERSION, "no-undefined-version", LINKER_OPTION_FLAG) \
    OPTION(NO_WARN_COMMON, "no-warn-common", LINKER_OPTION_FLAG) \
    OPTION(NO_WARN_RWX_SEGMENTS, "no-warn-rwx-segments", LINKER_OPTION_FLAG) \
    OPTION(NO_WARN_SYMBOL_ORDERING, "no-warn-symbol-ordering", LINKER_OPTION_FLAG) \
    OPTION(NO_WHOLE_ARCHIVE, "no-whole-archive", LINKER_OPTION_FLAG) \
    OPTION(NON_SHARED, "non_shared", LINKER_OPTION_FLAG) \
    OPTION(NOSTDLIB, "nostdlib", LINKER_OPTION_FLAG) \
    OPTION(ORPHAN_HANDLING, "orphan-handling", LINKER_OPTION_VALUE | LINKER_OPTION_TWO_DASHES) \
    OPTION(OUTPUT, "output", LINKER_OPTION_VALUE | LINKER_OPTION_TWO_DASHES) \
    OPTION(PIC_EXECUTABLE, "pic-executable", LINKER_OPTION_FLAG) \
    OPTION(PIE, "pie", LINKER_OPTION_FLAG) \
    OPTION(PLUGIN, "plugin", LINKER_OPTION_VALUE) \
    OPTION(PLUGIN_OPT, "plugin-opt", LINKER_OPTION_VALUE) \
    OPTION(POP_STATE, "pop-state", LINKER_OPTION_FLAG) \
    OPTION(PRINT_GC_SECTIONS, "print-gc-sections", LINKER_OPTION_FLAG) \
    OPTION(PRINT_ICF_SECTIONS, "print-icf-sections", LINKER_OPTION_FLAG) \
    OPTION(PRINT_MAP, "print-map", LINKER_OPTION_FLAG) \
    OPTION(PUSH_STATE, "push-state", LINKER_OPTION_FLAG) \
    OPTION(REDUCE_MEMORY_OVERHEADS, "reduce-memory-overheads", LINKER_OPTION_FLAG) \
    OPTION(RELOCATABLE, "relocatable", LINKER_OPTION_FLAG) \
    OPTION(REQUIRE_DEFINED, "require-defined", LINKER_OPTION_VALUE) \
    OPTION(RPATH, "rpath", LINKER_OPTION_VALUE) \
    OPTION(RPATH_LINK, "rpath-link", LINKER_OPTION_VALUE) \
    OPTION(SCRIPT, "script", LINKER_OPTION_VALUE) \
    OPTION(SECTION_START, "section-start", LINKER_OPTION_VALUE) \
    OPTION(SHARED, "shared", LINKER_OPTION_FLAG) \
    OPTION(SONAME, "soname", LINKER_OPTION_VALUE) \
    OPTION(SORT_COMMON, "sort-common", LINKER_OPTION_OPTIONAL) \
    OPTION(START_GROUP, "start-group", LINKER_OPTION_FLAG) \
    OPTION(START_LIB, "start-lib", LINKER_OPTION_FLAG) \
    OPTION(STARTUP_APPLIES_IRELATIVE, "startup-applies-irelative", LINKER_OPTION_FLAG) \
    OPTION(STATIC, "static", LINKER_OPTION_FLAG) \
    OPTION(STATS, "stats", LINKER_OPTION_FLAG) \
    OPTION(STRIP_ALL, "strip-all", LINKER_OPTION_FLAG) \
    OPTION(STRIP_DEBUG, "strip-debug", LINKER_OPTION_FLAG) \
    OPTION(SYMBOL_ORDERING_FILE, "symbol-ordering-file", LINKER_OPTION_VALUE) \
    OPTION(SYSROOT, "sysroot", LINKER_OPTION_VALUE) \
    OPTION(THREADS, "threads", LINKER_OPTION_VALUE) \
    OPTION(TIME, "time", LINKER_OPTION_FLAG) \
    OPTION(TRACE, "trace", LINKER_OPTION_FLAG) \
    OPTION(TTEXT, "Ttext", LINKER_OPTION_VALUE) \
    OPTION(UNDEFINED, "undefined", LINKER_OPTION_VALUE) \
    OPTION(UNDEFINED_VERSION, "undefined-version", LINKER_OPTION_FLAG) \
    OPTION(VERBOSE, "verbose", LINKER_OPTION_OPTIONAL) \
    OPTION(VERSION, "version", LINKER_OPTION_FLAG) \
    OPTION(VERSION_SCRIPT, "version-script", LINKER_OPTION_VALUE) \
    OPTION(WARN_COMMON, "warn-common", LINKER_OPTION_FLAG) \
    OPTION(WARN_ONCE, "warn-once", LINKER_OPTION_FLAG) \
    OPTION(WARN_SYMBOL_ORDERING, "warn-symbol-ordering", LINKER_OPTION_FLAG) \
    OPTION(WHOLE_ARCHIVE, "whole-archive", LINKER_OPTION_FLAG) \
    OPTION(WRAP, "wrap", LINKER_OPTION_VALUE)

// Long options of GNU ld and lld that the linker doesn't take. They are known, so that one with one dash is refused by its
// name, where -e, -T or -u would take the rest of the word: -unresolved-symbols=ignore-all as an undefined symbol.
#define BUSTER_LINKER_REFUSED_OPTIONS(OPTION) \
    OPTION(EMBEDDED_RELOCS, "embedded-relocs", LINKER_OPTION_OPTIONAL) \
    OPTION(ENABLE_LINKER_VERSION, "enable-linker-version", LINKER_OPTION_OPTIONAL) \
    OPTION(ENABLE_NON_CONTIGUOUS_REGIONS, "enable-non-contiguous-regions", LINKER_OPTION_OPTIONAL) \
    OPTION(ENABLE_NON_CONTIGUOUS_REGIONS_WARNINGS, "enable-non-contiguous-regions-warnings", LINKER_OPTION_OPTIONAL) \
    OPTION(ERROR_EXECSTACK, "error-execstack", LINKER_OPTION_OPTIONAL) \
    OPTION(ERROR_HANDLING_SCRIPT, "error-handling-script", LINKER_OPTION_OPTIONAL) \
    OPTION(ERROR_RWX_SEGMENTS, "error-rwx-segments", LINKER_OPTION_OPTIONAL) \
    OPTION(ERROR_UNRESOLVED_SYMBOLS, "error-unresolved-symbols", LINKER_OPTION_OPTIONAL) \
    OPTION(TBSS, "Tbss", LINKER_OPTION_OPTIONAL) \
    OPTION(TDATA, "Tdata", LINKER_OPTION_OPTIONAL) \
    OPTION(TLDATA_SEGMENT, "Tldata-segment", LINKER_OPTION_OPTIONAL) \
    OPTION(TRODATA_SEGMENT, "Trodata-segment", LINKER_OPTION_OPTIONAL) \
    OPTION(TTEXT_SEGMENT, "Ttext-segment", LINKER_OPTION_OPTIONAL) \
    OPTION(UNDEFINED_GLOB, "undefined-glob", LINKER_OPTION_OPTIONAL) \
    OPTION(UNIQUE, "unique", LINKER_OPTION_OPTIONAL) \
    OPTION(UNRESOLVED_SYMBOLS, "unresolved-symbols", LINKER_OPTION_OPTIONAL) \
    OPTION(USE_ANDROID_RELR_TAGS, "use-android-relr-tags", LINKER_OPTION_OPTIONAL)

typedef enum LinkerOptionName
{
    LINKER_OPTION_NONE,
    // A flag's name with a value, which no short option may take either.
    LINKER_OPTION_VALUED_FLAG,
#define BUSTER_LINKER_OPTION(id, name, kind) LINKER_OPTION_##id,
    BUSTER_LINKER_LONG_OPTIONS(BUSTER_LINKER_OPTION)
    BUSTER_LINKER_REFUSED_OPTIONS(BUSTER_LINKER_OPTION)
#undef BUSTER_LINKER_OPTION
    LINKER_OPTION_COUNT,
} LinkerOptionName;

// By LinkerOptionName, whose first two have no name.
static const char* const linker_options_long_names[] = {
    "",
    "",
#define BUSTER_LINKER_OPTION(id, name, kind) name,
    BUSTER_LINKER_LONG_OPTIONS(BUSTER_LINKER_OPTION)
    BUSTER_LINKER_REFUSED_OPTIONS(BUSTER_LINKER_OPTION)
#undef BUSTER_LINKER_OPTION
};

static const uint8_t linker_options_long_kinds[] = {
    LINKER_OPTION_FLAG,
    LINKER_OPTION_FLAG,
#define BUSTER_LINKER_OPTION(id, name, kind) kind,
    BUSTER_LINKER_LONG_OPTIONS(BUSTER_LINKER_OPTION)
    BUSTER_LINKER_REFUSED_OPTIONS(BUSTER_LINKER_OPTION)
#undef BUSTER_LINKER_OPTION
};

// Each name's length, a byte each, so that one compare for 64 names finds the few that a word can be. No name is empty,
// so that the first two and the room after the last are no word's.
static const _Alignas(64) uint8_t linker_options_long_lengths[(LINKER_OPTION_COUNT + 63) / 64 * 64] = {
    0,
    0,
#define BUSTER_LINKER_OPTION(id, name, kind) sizeof(name) - 1,
    BUSTER_LINKER_LONG_OPTIONS(BUSTER_LINKER_OPTION)
    BUSTER_LINKER_REFUSED_OPTIONS(BUSTER_LINKER_OPTION)
#undef BUSTER_LINKER_OPTION
};

// One argument as an option.
typedef struct LinkerOption LinkerOption;
struct LinkerOption
{
    // The word as given.
    const char* argument;
    // Its value, for a long option: after '=', or the next argument; null for none.
    const char* value;
    // LINKER_OPTION_NONE for a short option, an input, or an unknown word.
    LinkerOptionName name;
};

// The long option that `argument` spells, with what is after '=' as its value.
static LinkerOption linker_options_find(const char* argument)
{
    LinkerOption result = {
        .argument = argument,
    };
    const uint32_t dashes = argument[0] != '-' ? 0 : argument[1] != '-' ? 1 : 2;
    const char* const name = argument + dashes;
    const uint64_t length = dashes != 0 ? strcspn(name, "=") : 0;
    const bool valued = name[length] == '=';
    const uint32_t end = length != 0 && length <= UINT8_MAX ? LINKER_OPTION_COUNT : 0;
    for (uint32_t first = 0; result.name == LINKER_OPTION_NONE && first < end; first += 64)
    {
        const __m512i lengths = _mm512_load_si512(linker_options_long_lengths + first);
        uint64_t candidates = _mm512_cmpeq_epi8_mask(lengths, _mm512_set1_epi8((char)length));
        while (candidates != 0)
        {
            const uint32_t at = first + (uint32_t)_tzcnt_u64(candidates);
            const uint8_t kind = linker_options_long_kinds[at];
            candidates = _blsr_u64(candidates);
            if (memcmp(name, linker_options_long_names[at], length) == 0 && (dashes == 2 || (kind & LINKER_OPTION_TWO_DASHES) == 0))
            {
                const bool refused = valued && (kind & LINKER_OPTION_KIND) == LINKER_OPTION_FLAG;
                result.name = refused ? LINKER_OPTION_VALUED_FLAG : (LinkerOptionName)at;
                result.value = valued ? name + length + 1 : 0;
            }
        }
    }
    return result;
}

static bool linker_options_takes_value(LinkerOptionName name)
{
    return (linker_options_long_kinds[name] & LINKER_OPTION_KIND) == LINKER_OPTION_VALUE;
}

// Whether a long option has no value but needs one. An empty one is a value only for a list of paths or names.
static bool linker_options_lacks_value(const LinkerOption* option)
{
    const bool list = option->name == LINKER_OPTION_RPATH || option->name == LINKER_OPTION_RPATH_LINK || option->name == LINKER_OPTION_EXCLUDE_LIBS;
    return linker_options_takes_value(option->name) && (option->value == 0 || (option->value[0] == 0 && !list));
}

// The next argument, a value of the option at `*index`, which moves to it; null after the last.
static const char* linker_options_next(int count, char** arguments, int* index)
{
    const bool next = *index + 1 < count;
    *index += next ? 1 : 0;
    return next ? arguments[*index] : 0;
}

// The option at `*index`, which moves to its value where that is the next argument.
static LinkerOption linker_options_read(int count, char** arguments, int* index)
{
    LinkerOption result = linker_options_find(arguments[*index]);
    if (result.value == 0 && linker_options_takes_value(result.name))
    {
        result.value = linker_options_next(count, arguments, index);
    }
    return result;
}

// The value of the short option at `*index`, `length` bytes with its dash: the rest of the word, or the next argument.
static const char* linker_options_short_value(int count, char** arguments, int* index, uint32_t length)
{
    const char* const argument = arguments[*index];
    return argument[length] != 0 ? argument + length : linker_options_next(count, arguments, index);
}

// Appends `value` to a list that grows in the arena; false where that has no room.
static bool linker_options_append(String8** list, uint32_t* count, uint32_t* capacity, String8 value, Arena* arena)
{
    bool result = true;
    if (*count == *capacity)
    {
        const uint32_t grown_capacity = *capacity != 0 ? *capacity * 2 : 16;
        String8* const grown = BUSTER_ARENA_PUSH_ARRAY(arena, String8, grown_capacity);
        result = grown != 0;
        if (result)
        {
            if (*count != 0)
            {
                memcpy(grown, *list, (uint64_t)*count * sizeof(String8));
            }
            *list = grown;
            *capacity = grown_capacity;
        }
    }
    if (result)
    {
        (*list)[*count] = value;
        *count += 1;
    }
    return result;
}

// Whether the option prints to standard output. A daemon's response carries none, so its client runs such a line itself.
static BUSTER_MAYBE_UNUSED bool linker_options_prints(const char* argument)
{
    const LinkerOptionName name = linker_options_find(argument).name;
    return name == LINKER_OPTION_VERSION || name == LINKER_OPTION_TRACE || name == LINKER_OPTION_PRINT_MAP || name == LINKER_OPTION_PRINT_ICF_SECTIONS ||
           strcmp(argument, "-v") == 0 || strcmp(argument, "-V") == 0 || strcmp(argument, "-t") == 0;
}

// A -z size value: a plain or 0x number, K/M/G scaling it by 1024 at each step, nothing left over.
static bool linker_options_size(const char* text, uint64_t* size)
{
    char* end = NULL;
    const uint64_t value = strtoull(text, &end, 0);
    uint64_t scale = 1;
    if (end != NULL && (*end == 'K' || *end == 'M' || *end == 'G'))
    {
        scale = *end == 'K' ? 1024ull : *end == 'M' ? 1024ull * 1024 : 1024ull * 1024 * 1024;
        end += 1;
    }
    const bool valid = end != NULL && end != text && *end == 0 && value <= UINT64_MAX / scale;
    if (valid)
    {
        *size = value * scale;
    }
    return valid;
}

// Takes `option`, which doesn't lack a value (linker_options_lacks_value); false for one of the caller's. A short option's
// value may be the argument after `*index`, which then moves to it.
static bool linker_options_parse(LinkerOptions* options, const LinkerOption* option, int count, char** arguments, int* index, Arena* arena)
{
    const char* const argument = option->argument;
    const LinkerOptionName name = option->name;
    const bool short_option = name == LINKER_OPTION_NONE && argument[0] == '-';
    // lld's -R is --rpath. GNU ld's -R FILE is --just-symbols, and only a directory argument is --rpath. Detect the
    // existing-file form below instead of silently changing its meaning.
    const bool legacy_rpath = short_option && argument[1] == 'R';
    const bool path = name == LINKER_OPTION_RPATH || legacy_rpath;
    const bool linkpath = name == LINKER_OPTION_RPATH_LINK;
    const bool entry = name == LINKER_OPTION_ENTRY || (short_option && argument[1] == 'e');
    const bool keyword = short_option && argument[1] == 'z';
    bool handled = true;
    if (path || linkpath || entry || keyword)
    {
        // -R/path, -znow and -eSYM are the joined short forms. An equals sign inside their value is literal.
        const bool joined = short_option && argument[2] != 0;
        const char* const value = short_option ? linker_options_short_value(count, arguments, index, 2) : option->value;
        if (value == NULL || (!path && !linkpath && value[0] == 0))
        {
            options->error = argument;
            options->missing = true;
        }
        else if (path)
        {
            bool file_form = false;
            if (legacy_rpath)
            {
                struct stat info;
                file_form = os_stat(value, &info) == 0 && !S_ISDIR(info.st_mode);
            }
            if (file_form)
            {
                // GNU ld would read these symbols. Refuse rather than store the path as a runpath.
                options->error = argument;
                options->error_value = joined ? NULL : value;
            }
            else
            {
                const String8 directory = {
                    .pointer = (char*)value,
                    .length = strlen(value),
                };
                options->resource |= !linker_options_append(&options->paths, &options->path_count, &options->path_capacity, directory, arena);
            }
        }
        else if (linkpath)
        {
            const String8 directory = {
                .pointer = (char*)value,
                .length = strlen(value),
            };
            options->resource |= !linker_options_append(&options->link_paths, &options->link_path_count, &options->link_path_capacity, directory, arena);
        }
        else if (entry)
        {
            options->entry = (String8){
                .pointer = (char*)value,
                .length = strlen(value),
            };
        }
        else if (strncmp(value, "max-page-size=", 14) == 0)
        {
            // -z max-page-size=SIZE: a plain or 0x number, K/M/G scaling it by 1024 at each step.
            const char* const text = value + 14;
            char* end = NULL;
            uint64_t size = strtoull(text, &end, 0);
            uint64_t scale = 1;
            if (end != NULL && (*end == 'K' || *end == 'M' || *end == 'G'))
            {
                scale = *end == 'K' ? 1024ull : *end == 'M' ? 1024ull * 1024 : 1024ull * 1024 * 1024;
                end += 1;
            }
            if (end == text || end == NULL || *end != 0 || size > UINT64_MAX / scale || size * scale < 4096 ||
                (size * scale & (size * scale - 1)) != 0)
            {
                // Not a power of two of at least a page: refused, as GNU ld refuses it (#5045).
                options->error = argument;
                options->error_value = joined ? NULL : value;
            }
            else
            {
                options->max_page_size = size * scale;
            }
        }
        else if (strncmp(value, "common-page-size=", 17) == 0)
        {
            // -z common-page-size=SIZE: a power of two, as GNU ld refuses any other.
            uint64_t size = 0;
            if (linker_options_size(value + 17, &size) && size != 0 && (size & (size - 1)) == 0)
            {
                options->common_page_size = size;
            }
            else
            {
                options->error = argument;
                options->error_value = joined ? NULL : value;
            }
        }
        else if (strncmp(value, "stack-size=", 11) == 0)
        {
            uint64_t size = 0;
            if (linker_options_size(value + 11, &size))
            {
                options->stack_size = size;
            }
            else
            {
                options->error = argument;
                options->error_value = joined ? NULL : value;
            }
        }
        else if (strcmp(value, "separate-code") == 0)
        {
            options->separate_code = 1;
        }
        else if (strcmp(value, "noseparate-code") == 0)
        {
            options->separate_code = 2;
        }
        else if (strcmp(value, "muldefs") == 0)
        {
            options->allow_multiple = true;
        }
        else if (strcmp(value, "nocopyreloc") == 0)
        {
            options->nocopyreloc = true;
        }
        else if (strcmp(value, "relro") == 0)
        {
            // The reverse of -z norelro below (last of the two counts).
            options->no_relro = false;
        }
        else if (strcmp(value, "now") == 0)
        {
            // Emitted as DT_BIND_NOW with DF_BIND_NOW and (in a PIE) DF_1_NOW (#4908); the writer binds eagerly in
            // any case, so this names the policy to the loader.
            options->bind_now = true;
        }
        else if (strcmp(value, "lazy") == 0)
        {
            options->bind_now = false;
        }
        else if (strcmp(value, "nodelete") == 0 || strcmp(value, "nodlopen") == 0 || strcmp(value, "initfirst") == 0 ||
                 strcmp(value, "interpose") == 0 || strcmp(value, "origin") == 0)
        {
            // DT_FLAGS_1's bits (#5034), as elf.h numbers them.
            options->flags_1 |= strcmp(value, "nodelete") == 0 ? 0x8u : strcmp(value, "nodlopen") == 0 ? 0x40u : strcmp(value, "initfirst") == 0 ? 0x20u :
                                strcmp(value, "interpose") == 0 ? 0x400u : 0x80u;
            if (strcmp(value, "origin") == 0)
            {
                options->origin = true;
            }
        }
        else if (strcmp(value, "norelro") == 0)
        {
            options->no_relro = true;
        }
        else if (strcmp(value, "defs") == 0 || strcmp(value, "undefs") == 0)
        {
            // -z defs/-z undefs: GNU ld's --no-undefined and its undoing, the own-references check (#5043),
            // last of them. The needed-libraries check is --[no-]allow-shlib-undefined's alone.
            options->no_undefined = strcmp(value, "defs") == 0;
            options->no_undefined_given = true;
        }
        else if (strcmp(value, "pack-relative-relocs") == 0 || strcmp(value, "nopack-relative-relocs") == 0)
        {
            // RELATIVE relocations packed into DT_RELR instead of .rela.dyn entries (#5033), the last counts.
            options->pack_relative_relocs = strcmp(value, "pack-relative-relocs") == 0;
        }
        else if (strcmp(value, "notext") == 0 || strcmp(value, "text") == 0)
        {
            // -z notext: ABS64 fixups in sections that aren't written take dynamic relocations (DT_TEXTREL) instead
            // of a refusal (#5034); -z text restores the refusal, the default. The last counts.
            options->notext = strcmp(value, "notext") == 0;
        }
        else if (strcmp(value, "execstack") == 0 || strcmp(value, "noexecstack") == 0)
        {
            options->executable_stack = strcmp(value, "execstack") == 0 ? 1 : 2;
        }
        else if (strcmp(value, "combreloc") == 0)
        {
            // -z combreloc (#6365), the other linkers' default: the dynamic relocations stand in one section, which
            // they are here. -z nocombreloc asks for one per section and stays refused.
        }
        else if (strcmp(value, "mark-plt") == 0 || strcmp(value, "nomark-plt") == 0)
        {
            // -z mark-plt/-z nomark-plt: PLT entries are emitted for the fixups the writer keeps, so there is no
            // separate marking to record (as --sort-common above).
        }
        else if (strcmp(value, "relro") != 0 && strcmp(value, "text") != 0)
        {
            options->error = argument;
            options->error_value = joined ? NULL : value;
        }
    }
    else if (name == LINKER_OPTION_EMIT_RELOCS)
    {
        options->emit_relocs = true;
    }
    else if (name == LINKER_OPTION_ENABLE_NEW_DTAGS || name == LINKER_OPTION_DISABLE_NEW_DTAGS)
    {
        options->old_dtags = name == LINKER_OPTION_DISABLE_NEW_DTAGS;
    }
    else if (name == LINKER_OPTION_VERSION || strcmp(argument, "-v") == 0 || strcmp(argument, "-V") == 0)
    {
        // --version, the identification probes' (libtool, Autoconf, Meson, CMake): the callers print the version line
        // and exit before any link (#5033). After -v and -V they go on to the link, as GNU ld and lld do (#5844).
        options->version = options->version || name == LINKER_OPTION_VERSION;
        options->print_version = options->print_version || short_option;
        options->print_emulations = options->print_emulations || (short_option && argument[1] == 'V');
    }
    else if (short_option && argument[1] == 'O' && (argument[2] == 0 || (argument[2] >= '0' && argument[2] <= '9' && argument[3] == 0)))
    {
        // -O<level>: GNU ld's link-time optimization hint, which it may ignore. Rust passes -Wl,-O1 on every
        // optimized link (#5033).
    }
    else if ((name == LINKER_OPTION_SORT_COMMON && (option->value == NULL || strcmp(option->value, "ascending") == 0 || strcmp(option->value, "descending") == 0)) ||
             name == LINKER_OPTION_NO_SORT_COMMON)
    {
        // --sort-common: the commons' placement order (GNU ld's default sorts them). Layout only; the symbols
        // and their sizes are the same either way, so the hint is accepted as it stands (#5033).
    }
    else if (name == LINKER_OPTION_BSYMBOLIC_FUNCTIONS || name == LINKER_OPTION_BSYMBOLIC_NON_WEAK_FUNCTIONS || name == LINKER_OPTION_BSYMBOLIC)
    {
        // A shared library's own references to its definitions bind locally (#5033); the last spelling counts.
        options->symbolic = name == LINKER_OPTION_BSYMBOLIC           ? 3 :
                            name == LINKER_OPTION_BSYMBOLIC_FUNCTIONS ? 1 :
                                                                        2;
    }
    else if (name == LINKER_OPTION_BUILD_ID && option->value != NULL)
    {
        // --build-id=STYLE (#5044): sha1/md5/uuid by name, 0xHEX the exact bytes (a ':' or '-' between digit pairs
        // ignored, as GNU ld ignores them), none for no note (#5848), and lld's fast for the writer's own hash, as bare
        // --build-id (#6365). An unrecognized style (an odd or invalid 0x...
        // among them) warns and keeps the writer's own hash, as GNU ld warns and ignores it.
        const char* const style = option->value;
        options->build_id_given = strcmp(style, "none") != 0;
        if (!options->build_id_given)
        {
            options->build_id_style = BUSTER_EXECUTABLE_BUILD_ID_NONE;
            options->build_id_length = 0;
        }
        else if (strcmp(style, "sha1") == 0 || strcmp(style, "md5") == 0 || strcmp(style, "uuid") == 0)
        {
            options->build_id_style = strcmp(style, "sha1") == 0 ? 1 : strcmp(style, "md5") == 0 ? 2 : 3;
            options->build_id_length = 0;
        }
        else if (strcmp(style, "fast") == 0)
        {
            options->build_id_style = 0;
            options->build_id_length = 0;
        }
        else
        {
            uint32_t decoded = 0;
            bool valid = strncmp(style, "0x", 2) == 0;
            const char* hex = style + 2;
            uint32_t digit = 0;
            uint32_t value = 0;
            for (uint32_t i = 0; valid && hex[i] != 0; i += 1)
            {
                const char at = hex[i];
                const uint32_t nibble = at >= '0' && at <= '9' ? (uint32_t)(at - '0') :
                                        at >= 'a' && at <= 'f' ? (uint32_t)(at - 'a' + 10) :
                                        at >= 'A' && at <= 'F' ? (uint32_t)(at - 'A' + 10) : 16;
                valid = nibble < 16 || ((at == ':' || at == '-') && digit != 0);
                if (nibble < 16)
                {
                    value = (value << 4) | nibble;
                    digit += 1;
                    if (digit % 2 == 0)
                    {
                        options->build_id[decoded] = options->build_id_length < sizeof(options->build_id) ? (uint8_t)value : 0;
                        decoded += 1;
                    }
                }
            }
            valid = valid && digit != 0 && digit % 2 == 0 && decoded <= sizeof(options->build_id);
            options->build_id_style = valid ? 4 : 0;
            options->build_id_length = valid ? decoded : 0;
            options->build_id_warn = !valid;
        }
    }
    else if (name == LINKER_OPTION_BUILD_ID)
    {
        options->build_id_given = true;
        options->build_id_style = 0;
        options->build_id_length = 0;
    }
    else if (name == LINKER_OPTION_ORPHAN_HANDLING)
    {
        const char* const value = option->value;
        if (strcmp(value, "warn") == 0 || strcmp(value, "place") == 0)
        {
            options->orphan_handling = 1;
        }
        else if (strcmp(value, "error") == 0)
        {
            options->orphan_handling = 2;
        }
        else
        {
            options->error = argument;
        }
    }
    else if (name == LINKER_OPTION_COMPRESS_DEBUG_SECTIONS)
    {
        // --compress-debug-sections (#5034): =none is the output already (debug sections are written
        // uncompressed, decompressed inputs aside); a compressor this tree doesn't carry is refused by name.
        if (strcmp(option->value, "none") != 0)
        {
            options->error = argument;
        }
    }
    else if (name == LINKER_OPTION_HASH_STYLE)
    {
        if (strcmp(option->value, "gnu") == 0)
        {
            options->hash_style = 0;
        }
        else if (strcmp(option->value, "sysv") == 0)
        {
            options->hash_style = 1;
        }
        else if (strcmp(option->value, "both") == 0)
        {
            options->hash_style = 2;
        }
        else
        {
            options->error = argument;
        }
    }
    else if (name == LINKER_OPTION_NO_COLOR_DIAGNOSTICS ||
             (name == LINKER_OPTION_COLOR_DIAGNOSTICS && (option->value == NULL || strcmp(option->value, "auto") == 0 || strcmp(option->value, "always") == 0 ||
                                                          strcmp(option->value, "never") == 0)))
    {
        // lld's, which CMake and Ninja builds pass (#5848): whether its messages are colored. These messages have no
        // color, so there is none to turn on or off. Another value is refused by name, as lld refuses it.
    }
    else if (name == LINKER_OPTION_EH_FRAME_HDR || name == LINKER_OPTION_NO_EH_FRAME_HDR)
    {
        options->no_eh_frame_hdr = name == LINKER_OPTION_NO_EH_FRAME_HDR;
    }
    else if (name == LINKER_OPTION_FATAL_WARNINGS || name == LINKER_OPTION_NO_FATAL_WARNINGS)
    {
        options->fatal_warnings = name == LINKER_OPTION_FATAL_WARNINGS;
    }
    else if (name == LINKER_OPTION_UNDEFINED_VERSION || name == LINKER_OPTION_NO_UNDEFINED_VERSION)
    {
        // Accepted: undefined version references are already tolerated here, with or without the flag.
    }
    else if (name == LINKER_OPTION_ALLOW_MULTIPLE_DEFINITION)
    {
        options->allow_multiple = true;
    }
    else if (name == LINKER_OPTION_TTEXT || name == LINKER_OPTION_SECTION_START ||
             (short_option && strncmp(argument, "-Ttext", 6) == 0 && argument[6] >= '0' && argument[6] <= '9'))
    {
        // -Ttext=ADDR / --section-start=.text=ADDR (#5034): .text begins at ADDR (the driver gates the kinds
        // it suits). A section-start for any other section is refused by name here: the fixed layout packs its
        // segments and cannot move one section inside its segment.
        const bool section_start = name == LINKER_OPTION_SECTION_START;
        const char* const value = short_option ? argument + 6 : option->value;
        const char* const address_text = section_start ? strchr(value, '=') : NULL;
        // Where the address's digits begin: after --section-start's `.text=`, or -Ttext's whole value.
        const char* const digits = address_text != NULL ? address_text + 1 : !section_start ? value : NULL;
        char* end = NULL;
        const uint64_t address = digits != NULL ? strtoull(digits, &end, 0) : 0;
        const bool section_text = section_start && address_text != NULL && (size_t)(address_text - value) == 5 && memcmp(value, ".text", 5) == 0;
        if (value[0] == 0 || end == NULL || end == digits || *end != 0 || (section_start && !section_text))
        {
            options->error = argument;
        }
        else
        {
            options->text_base = address;
            options->has_text_base = true;
        }
    }
    else if (name == LINKER_OPTION_DISCARD_ALL || strcmp(argument, "-x") == 0)
    {
        options->discard_locals = 2;
    }
    else if (name == LINKER_OPTION_DISCARD_LOCALS || strcmp(argument, "-X") == 0)
    {
        // The default the selection already applies (only .L temporaries dropped); it undoes an earlier -x.
        options->discard_locals = 0;
    }
    else if (name == LINKER_OPTION_DISCARD_NONE)
    {
        options->discard_locals = 1;
    }
    else if (name == LINKER_OPTION_EXCLUDE_LIBS)
    {
        // Names split at each ',' and ':', as GNU ld and lld split them (#6640); an empty one names nothing.
        const char* at = option->value;
        while (!options->resource && at[0] != 0)
        {
            const uint64_t length = strcspn(at, ",:");
            const String8 library = {
                .pointer = (char*)at,
                .length = length,
            };
            options->resource |= length != 0 && !linker_options_append(&options->exclude_libs, &options->exclude_lib_count, &options->exclude_lib_capacity,
                                                                       library, arena);
            at += length + (at[length] != 0 ? 1 : 0);
        }
    }
    else if (name == LINKER_OPTION_NO_CALL_GRAPH_PROFILE_SORT || name == LINKER_OPTION_EL ||
             (name == LINKER_OPTION_CALL_GRAPH_PROFILE_SORT && option->value != NULL && strcmp(option->value, "none") == 0))
    {
        // The code isn't ordered by clang's call-graph profile, and the output is little-endian (#6365).
    }
    else if (name == LINKER_OPTION_NO_WARN_RWX_SEGMENTS || name == LINKER_OPTION_FORCE_GROUP_ALLOCATION)
    {
        // The writer always emits these. Its GOT is RELRO, its stack non-executable, and relocations into read-only
        // memory are refused: the -z keywords above (now recorded, for DT_BIND_NOW).
    }
    else if (name == LINKER_OPTION_VERBOSE || name == LINKER_OPTION_PRINT_GC_SECTIONS || name == LINKER_OPTION_NO_PRINT_GC_SECTIONS || name == LINKER_OPTION_STATS ||
             name == LINKER_OPTION_NO_STATS || name == LINKER_OPTION_DEMANGLE || name == LINKER_OPTION_NO_DEMANGLE ||
             name == LINKER_OPTION_REDUCE_MEMORY_OVERHEADS || name == LINKER_OPTION_HASH_SIZE || name == LINKER_OPTION_WARN_COMMON ||
             name == LINKER_OPTION_NO_WARN_COMMON || name == LINKER_OPTION_WARN_ONCE || name == LINKER_OPTION_NO_COPY_DT_NEEDED_ENTRIES)
    {
        // Diagnostics (#5034), GNU ld's verbose, statistics and warning spellings, and its own memory. There is no
        // demangler or warning machinery to drive, --no-copy-dt-needed-entries is already the loaded-libraries
        // behaviour, and the rest only ever printed reports. Accepted without effect until one is implemented.
    }
    else
    {
        handled = false;
    }
    if (options->error != NULL && option->value != NULL && strchr(argument, '=') == NULL)
    {
        options->error_value = option->value;
    }
    return handled;
}

// Joins retained paths with ':' into `joined` (empty for none): the runpath's and the rpath-link's one joining.
static bool linker_options_join(const String8* paths, uint32_t count, Arena* arena, String8* joined)
{
    uint64_t length = count != 0 ? count - 1 : 0;
    bool valid = true;
    for (uint32_t i = 0; valid && i < count; i += 1)
    {
        valid = paths[i].length <= UINT32_MAX && length < UINT32_MAX - paths[i].length;
        length += valid ? paths[i].length : 0;
    }
    if (valid && count != 0)
    {
        char* text = arena_push(arena, length + 1, 1);
        valid = text != NULL;
        uint64_t offset = 0;
        for (uint32_t i = 0; valid && i < count; i += 1)
        {
            if (i != 0)
            {
                text[offset++] = ':';
            }
            memcpy(text + offset, paths[i].pointer, paths[i].length);
            offset += paths[i].length;
        }
        if (valid)
        {
            text[length] = 0;
            *joined = (String8){
                .pointer = text,
                .length = length,
            };
        }
    }
    return valid;
}

static bool linker_options_finish(LinkerOptions* options, Arena* arena)
{
    bool valid = options->error == NULL && !options->resource;
    valid = valid && linker_options_join(options->paths, options->path_count, arena, &options->runpath);
    valid = valid && linker_options_join(options->link_paths, options->link_path_count, arena, &options->rpath_link);
    options->resource |= !valid && options->error == NULL;
    return valid;
}

static void linker_options_diagnose(const LinkerOptions* options, const char* prefix)
{
    if (options->resource)
    {
        fprintf(stderr, "%serror: linker arguments exceed available memory or ELF string limits\n", prefix);
    }
    else if (options->missing)
    {
        fprintf(stderr, "%serror: missing argument to linker option '%s'\n", prefix, options->error);
    }
    else
    {
        fprintf(stderr, "%serror: unsupported linker option '%s%s%s'\n", prefix, options->error,
                options->error_value != NULL ? " " : "", options->error_value != NULL ? options->error_value : "");
    }
}
