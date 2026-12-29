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
    String8* paths;
    uint32_t path_count;
    uint32_t path_capacity;
    String8* link_paths;
    uint32_t link_path_count;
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
    // --exclude-libs' libraries, comma-split across every spelling given: archive members' definitions hidden
    // (made local) in a shared library.
    String8* exclude_libs;
    uint32_t exclude_lib_count;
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

// GNU ld's getopt_long_only (#5023): a long option may be spelled with one dash as with two (only multi-letter
// options starting with 'o' need two, -o being a short option). These are the long names whose double-dash form
// the drivers take; the single-dash spelling is rewritten into `buffer` (or the argument returned unchanged
// when it is no such spelling, or would not fit).
#define BUSTER_LINKER_LONG_NAMES(NAME) \
    NAME("allow-shlib-undefined") NAME("as-needed") NAME("build-id") NAME("color-diagnostics") NAME("dedup-unwind") \
    NAME("disable-new-dtags") NAME("discard-none") NAME("dynamic-linker") NAME("dynamic-list") NAME("eh-frame-hdr") \
    NAME("enable-new-dtags") NAME("end-group") NAME("end-lib") NAME("entry") NAME("export-dynamic") \
    NAME("export-dynamic-symbol") NAME("export-dynamic-symbol-list") NAME("fatal-warnings") NAME("gc-sections") \
    NAME("hash-style") NAME("help") NAME("icf") NAME("incremental") NAME("lanes") NAME("merge-debug-strings") NAME("merge-strings") \
    NAME("no-allow-shlib-undefined") NAME("no-as-needed") NAME("no-call-graph-profile-sort") NAME("no-color-diagnostics") \
    NAME("no-dedup-unwind") NAME("no-dynamic-linker") NAME("no-export-dynamic") NAME("no-gc-sections") NAME("no-incremental") \
    NAME("no-merge-debug-strings") \
    NAME("no-merge-strings") NAME("no-undefined") NAME("no-warn-rwx-segments") NAME("no-warn-symbol-ordering") \
    NAME("no-whole-archive") NAME("plugin") NAME("plugin-opt") NAME("pop-state") NAME("push-state") NAME("scalar") \
    NAME("script") NAME("soname") NAME("start-group") NAME("start-lib") NAME("startup-applies-irelative") NAME("strip-all") \
    NAME("strip-debug") NAME("symbol-ordering-file") NAME("sysroot") NAME("threads") NAME("time") NAME("undefined") \
    NAME("version-script") NAME("warn-symbol-ordering") NAME("whole-archive") NAME("print-icf-sections") NAME("no-print-icf-sections")

#define BUSTER_LINKER_LONG_NAME(name) name,
static const char* const linker_options_long_names[] = { BUSTER_LINKER_LONG_NAMES(BUSTER_LINKER_LONG_NAME) };
#undef BUSTER_LINKER_LONG_NAME

// Each name's length, a byte each, so that one compare finds the few names that a word can be.
#define BUSTER_LINKER_LONG_NAME(name) sizeof(name) - 1,
static const _Alignas(64) uint8_t linker_options_long_lengths[64] = { BUSTER_LINKER_LONG_NAMES(BUSTER_LINKER_LONG_NAME) };
#undef BUSTER_LINKER_LONG_NAME

_Static_assert(BUSTER_ARRAY_LENGTH(linker_options_long_names) <= sizeof(linker_options_long_lengths), "a mask has a bit for each long name");

static const char* linker_options_single_dash(const char* argument, Arena* arena)
{
    const char* result = argument;
    if (argument[0] == '-' && argument[1] != '-' && argument[1] != 0)
    {
        const uint64_t name_length = strcspn(argument + 1, "=");
        const __m512i lengths = _mm512_load_si512(linker_options_long_lengths);
        // No name is empty, so that the room after the last name is no candidate's.
        uint64_t candidates = name_length != 0 && name_length < 64 ? _mm512_cmpeq_epi8_mask(lengths, _mm512_set1_epi8((char)name_length)) : 0;
        while (candidates != 0)
        {
            const char* const name = linker_options_long_names[_tzcnt_u64(candidates)];
            candidates = _blsr_u64(candidates);
            if (memcmp(argument + 1, name, name_length) == 0)
            {
                char* const copy = arena_push(arena, strlen(argument) + 2, 1);
                if (copy != 0)
                {
                    copy[0] = '-';
                    copy[1] = '-';
                    strcpy(copy + 2, argument + 1);
                    result = copy;
                }
            }
        }
    }
    return result;
}

// The options that print the version: --version, -v and -V.
static bool linker_options_prints_version(const char* argument)
{
    return strcmp(argument, "--version") == 0 || strcmp(argument, "-v") == 0 || strcmp(argument, "-V") == 0;
}

// A daemon response carries no standard output. Its client handles these lines itself, including
// the single-dash ICF spelling the driver normalizes after expanding response files.
static BUSTER_MAYBE_UNUSED bool linker_options_prints(const char* argument)
{
    return linker_options_prints_version(argument) || strcmp(argument, "--trace") == 0 || strcmp(argument, "-t") == 0 ||
           strcmp(argument, "--print-map") == 0 || strcmp(argument, "--print-icf-sections") == 0 || strcmp(argument, "-print-icf-sections") == 0;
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

static bool linker_options_parse(LinkerOptions* options, int count, char** arguments, int* index, Arena* arena)
{
    const char* argument = linker_options_single_dash(arguments[*index], arena);
    // lld's -R is --rpath. GNU ld's -R FILE is --just-symbols, and only a directory argument is --rpath. Detect the
    // existing-file form below instead of silently changing its meaning.
    const bool legacy_rpath = argument[0] == '-' && argument[1] == 'R';
    const bool path = strcmp(argument, "-rpath") == 0 || strcmp(argument, "--rpath") == 0 ||
                      strncmp(argument, "-rpath=", 7) == 0 || strncmp(argument, "--rpath=", 8) == 0 || legacy_rpath;
    const bool linkpath = strcmp(argument, "-rpath-link") == 0 || strcmp(argument, "--rpath-link") == 0 ||
                          strncmp(argument, "-rpath-link=", 12) == 0 || strncmp(argument, "--rpath-link=", 13) == 0;
    const bool entry = strcmp(argument, "-e") == 0 || strcmp(argument, "--entry") == 0 || strncmp(argument, "--entry=", 8) == 0 ||
                       (argument[0] == '-' && argument[1] == 'e' && argument[2] != 0);
    const bool keyword = strncmp(argument, "-z", 2) == 0;
    bool handled = true;
    if (path || linkpath || entry || keyword)
    {
        // -R/path, -znow and -eSYM are the joined short forms. An equals sign inside their value is literal.
        const bool joined = (argument[1] == 'R' || keyword || (entry && argument[1] == 'e')) && argument[2] != 0;
        const char* equals = !joined ? strchr(argument, '=') : NULL;
        const char* value = joined ? argument + 2 : equals != NULL ? equals + 1 : NULL;
        if (value == NULL && *index + 1 < count)
        {
            *index += 1;
            value = arguments[*index];
        }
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
                if (options->paths == NULL && options->path_capacity != 0)
                {
                    options->paths = BUSTER_ARENA_PUSH_ARRAY(arena, String8, options->path_capacity);
                }
                if (options->paths != NULL && options->path_count < options->path_capacity)
                {
                    options->paths[options->path_count++] = (String8){
                        .pointer = (char*)value,
                        .length = strlen(value),
                    };
                }
                else
                {
                    options->resource = true;
                }
            }
        }
        else if (linkpath)
        {
            if (options->link_paths == NULL && options->path_capacity != 0)
            {
                options->link_paths = BUSTER_ARENA_PUSH_ARRAY(arena, String8, options->path_capacity);
            }
            if (options->link_paths != NULL && options->link_path_count < options->path_capacity)
            {
                options->link_paths[options->link_path_count++] = (String8){
                    .pointer = (char*)value,
                    .length = strlen(value),
                };
            }
            else
            {
                options->resource = true;
            }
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
    else if (strcmp(argument, "--emit-relocs") == 0)
    {
        options->emit_relocs = true;
    }
    else if (strcmp(argument, "--enable-new-dtags") == 0 || strcmp(argument, "--disable-new-dtags") == 0)
    {
        options->old_dtags = strcmp(argument, "--disable-new-dtags") == 0;
    }
    else if (linker_options_prints_version(argument))
    {
        // --version, the identification probes' (libtool, Autoconf, Meson, CMake): the callers print the version line
        // and exit before any link (#5033). After -v and -V they go on to the link, as GNU ld and lld do (#5844).
        options->version = options->version || argument[1] == '-';
        options->print_version = options->print_version || argument[1] != '-';
        options->print_emulations = options->print_emulations || argument[1] == 'V';
    }
    else if (argument[0] == '-' && argument[1] == 'O' && (argument[2] == 0 || (argument[2] >= '0' && argument[2] <= '9' && argument[3] == 0)))
    {
        // -O<level>: GNU ld's link-time optimization hint, which it may ignore. Rust passes -Wl,-O1 on every
        // optimized link (#5033).
    }
    else if (strcmp(argument, "--sort-common") == 0 || strcmp(argument, "--sort-common=ascending") == 0 ||
             strcmp(argument, "--sort-common=descending") == 0 || strcmp(argument, "--no-sort-common") == 0)
    {
        // --sort-common: the commons' placement order (GNU ld's default sorts them). Layout only; the symbols
        // and their sizes are the same either way, so the hint is accepted as it stands (#5033).
    }
    else if (strcmp(argument, "-Bsymbolic-functions") == 0 || strcmp(argument, "-Bsymbolic-non-weak-functions") == 0 ||
             strcmp(argument, "-Bsymbolic") == 0)
    {
        // A shared library's own references to its definitions bind locally (#5033); the last spelling counts.
        options->symbolic = strcmp(argument, "-Bsymbolic") == 0              ? 3 :
                            strcmp(argument, "-Bsymbolic-functions") == 0 ? 1 :
                                                                          2;
    }
    else if (strncmp(argument, "--build-id=", 11) == 0)
    {
        // --build-id=STYLE (#5044): sha1/md5/uuid by name, 0xHEX the exact bytes (a ':' or '-' between digit pairs
        // ignored, as GNU ld ignores them), none for no note (#5848), and lld's fast for the writer's own hash, as bare
        // --build-id (#6365). An unrecognized style (an odd or invalid 0x...
        // among them) warns and keeps the writer's own hash, as GNU ld warns and ignores it.
        const char* const style = argument + 11;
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
    else if (strcmp(argument, "--build-id") == 0)
    {
        options->build_id_given = true;
        options->build_id_style = 0;
        options->build_id_length = 0;
    }
    else if (strncmp(argument, "--orphan-handling=", 18) == 0)
    {
        const char* const value = argument + 18;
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
    else if (strncmp(argument, "--compress-debug-sections", 25) == 0)
    {
        // --compress-debug-sections (#5034): =none is the output already (debug sections are written
        // uncompressed, decompressed inputs aside); a compressor this tree doesn't carry is refused by name.
        const char* equals = strchr(argument, '=');
        if (equals == NULL || strcmp(equals + 1, "none") != 0)
        {
            options->error = argument;
        }
    }
    else if (strncmp(argument, "--hash-style=", 13) == 0)
    {
        if (strcmp(argument + 13, "gnu") == 0)
        {
            options->hash_style = 0;
        }
        else if (strcmp(argument + 13, "sysv") == 0)
        {
            options->hash_style = 1;
        }
        else if (strcmp(argument + 13, "both") == 0)
        {
            options->hash_style = 2;
        }
        else
        {
            options->error = argument;
        }
    }
    else if (strcmp(argument, "--color-diagnostics") == 0 || strcmp(argument, "--no-color-diagnostics") == 0 ||
             strcmp(argument, "--color-diagnostics=auto") == 0 || strcmp(argument, "--color-diagnostics=always") == 0 ||
             strcmp(argument, "--color-diagnostics=never") == 0)
    {
        // lld's, which CMake and Ninja builds pass (#5848): whether its messages are colored. These messages have no
        // color, so there is none to turn on or off. Another value is refused by name, as lld refuses it.
    }
    else if (strcmp(argument, "--eh-frame-hdr") == 0 || strcmp(argument, "--no-eh-frame-hdr") == 0)
    {
        options->no_eh_frame_hdr = strcmp(argument, "--no-eh-frame-hdr") == 0;
    }
    else if (strcmp(argument, "--fatal-warnings") == 0 || strcmp(argument, "--no-fatal-warnings") == 0)
    {
        options->fatal_warnings = strcmp(argument, "--fatal-warnings") == 0;
    }
    else if (strcmp(argument, "--undefined-version") == 0 || strcmp(argument, "--no-undefined-version") == 0)
    {
        // Accepted: undefined version references are already tolerated here, with or without the flag.
    }
    else if (strcmp(argument, "--allow-multiple-definition") == 0)
    {
        options->allow_multiple = true;
    }
    else if (strcmp(argument, "-Ttext") == 0 || strncmp(argument, "-Ttext=", 7) == 0 ||
             (strncmp(argument, "-Ttext", 6) == 0 && argument[6] >= '0' && argument[6] <= '9') ||
             strcmp(argument, "--section-start") == 0 || strncmp(argument, "--section-start=", 16) == 0)
    {
        // -Ttext=ADDR / --section-start=.text=ADDR (#5034): .text begins at ADDR (the driver gates the kinds
        // it suits). A section-start for any other section is refused by name here: the fixed layout packs its
        // segments and cannot move one section inside its segment.
        const bool section_start = argument[1] == '-';
        const char* value = section_start ? (argument[15] == '=' ? argument + 16 : NULL)
                                          : argument[6] == '=' ? argument + 7
                                          : argument[6] != 0 ? argument + 6
                                                             : NULL;
        if (value == NULL && *index + 1 < count)
        {
            *index += 1;
            value = arguments[*index];
        }
        const char* const address_text = section_start && value != NULL ? strchr(value, '=') : NULL;
        // Where the address's digits begin: after --section-start's `.text=`, or -Ttext's whole value.
        const char* const digits = address_text != NULL ? address_text + 1 : !section_start ? value : NULL;
        char* end = NULL;
        const uint64_t address = digits != NULL ? strtoull(digits, &end, 0) : 0;
        const bool section_text = section_start && address_text != NULL && (size_t)(address_text - value) == 5 && memcmp(value, ".text", 5) == 0;
        if (value == NULL || value[0] == 0 || end == NULL || end == digits || *end != 0 || (section_start && !section_text))
        {
            options->error = argument;
            options->error_value = section_start && argument[15] != '=' ? value : NULL;
        }
        else
        {
            options->text_base = address;
            options->has_text_base = true;
        }
    }
    else if (strcmp(argument, "-x") == 0 || strcmp(argument, "--discard-all") == 0)
    {
        options->discard_locals = 2;
    }
    else if (strcmp(argument, "-X") == 0 || strcmp(argument, "--discard-locals") == 0)
    {
        // The default the selection already applies (only .L temporaries dropped); it undoes an earlier -x.
        options->discard_locals = 0;
    }
    else if (strcmp(argument, "--discard-none") == 0)
    {
        options->discard_locals = 1;
    }
    else if (strcmp(argument, "--exclude-libs") == 0 || strncmp(argument, "--exclude-libs=", 15) == 0)
    {
        const char* value = argument[14] == '=' ? argument + 15 : *index + 1 < count ? arguments[++*index] : NULL;
        if (options->exclude_libs == NULL && options->path_capacity != 0)
        {
            options->exclude_libs = BUSTER_ARENA_PUSH_ARRAY(arena, String8, options->path_capacity);
        }
        const char* at = value;
        bool overflow = false;
        while (at != NULL && at[0] != 0)
        {
            const char* comma = strchr(at, ',');
            const char* end = comma != NULL ? comma : at + strlen(at);
            if (end != at)
            {
                if (options->exclude_libs != NULL && options->exclude_lib_count < options->path_capacity)
                {
                    options->exclude_libs[options->exclude_lib_count++] = (String8){ .pointer = (char*)at, .length = (uint32_t)(end - at) };
                }
                else
                {
                    overflow = true;
                }
            }
            at = comma != NULL ? comma + 1 : NULL;
        }
        if (value == NULL || value[0] == 0)
        {
            options->error = argument;
            options->error_value = argument[14] == '=' ? argument + 15 : NULL;
        }
        else if (overflow)
        {
            options->resource = true;
        }
    }
    else if (strcmp(argument, "--no-call-graph-profile-sort") == 0 || strcmp(argument, "--call-graph-profile-sort=none") == 0 || strcmp(argument, "-EL") == 0)
    {
        // The code isn't ordered by clang's call-graph profile, and the output is little-endian (#6365).
    }
    else if (strcmp(argument, "--build-id") == 0 || strcmp(argument, "--no-warn-rwx-segments") == 0 ||
             strcmp(argument, "--force-group-allocation") == 0)
    {
        // The writer always emits these. Its GOT is RELRO, its stack non-executable, and relocations into read-only
        // memory are refused: the -z keywords above (now recorded, for DT_BIND_NOW).
    }
    else if (strcmp(argument, "--verbose") == 0 || strncmp(argument, "--verbose=", 10) == 0 ||
             strcmp(argument, "--print-gc-sections") == 0 || strcmp(argument, "--no-print-gc-sections") == 0 ||
             strcmp(argument, "--stats") == 0 || strcmp(argument, "--no-stats") == 0 || strcmp(argument, "--demangle") == 0 ||
             strncmp(argument, "--demangle=", 11) == 0 || strcmp(argument, "--no-demangle") == 0 ||
             strcmp(argument, "--reduce-memory-overheads") == 0 || strcmp(argument, "--warn-common") == 0 ||
             strcmp(argument, "--no-warn-common") == 0 || strcmp(argument, "--warn-once") == 0 ||
             strcmp(argument, "--no-copy-dt-needed-entries") == 0)
    {
        // Diagnostics only (#5034): GNU ld's verbose, statistics and warning spellings. There is no
        // demangler or warning machinery to drive, --no-copy-dt-needed-entries is already the loaded-libraries
        // behaviour, and the rest only ever printed reports. Accepted without effect until one is implemented.
    }
    else
    {
        handled = false;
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
