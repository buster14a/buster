// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Raw built-in linker command. Driver options are removed without reordering foreign_arguments' inputs, archive
// controls or library-search controls. The caller supplies startup objects and libraries in their desired order;
// runtime discovery supplies only the default interpreter for a dynamic executable. The default is a static executable
// at _start; -pie makes a dynamic PIE, -no-pie a position-dependent dynamic executable (#1503: an ET_EXEC at a fixed
// address with the interpreter, as GNU ld writes a dynamically linked executable that isn't a PIE; the last of -pie and
// -no-pie counts), -static with -pie a static PIE (GCC's -static-pie line: -static -pie --no-dynamic-linker -z text),
// -static with -no-pie or alone a static executable, and -shared a shared library, whatever -no-pie says, without an
// entry point unless -e names one, with -soname's DT_SONAME. A
// static executable and a static PIE get the static runtime's handling (IFUNC stubs and IRELATIVE relocations, TLS
// relaxation, the names libc.a's startup looks for), which a static program without libc doesn't notice but for its
// IFUNCs: the conversion refuses those unless the entry is glibc's startup (the system's start file and libc.a, by
// file identity), which applies their IRELATIVE relocations, or --startup-applies-irelative says the program's own
// startup does (foreign_link_startup_applies).
//
// Conversion precedes optional section GC and literal merging, then the existing lane-parallel writer. The original
// Foreign and all arenas remain live through writing. Entry lookup uses Foreign's canonical names again after GC's
// remapping. No source/unwind offsets are consumed after literal merging; its offset map remains live until writing.
// Unsupported literal expressions retain the unchanged input. Other failures stop before the writer is invoked.
// Named semantic symbols are selected from the final Link, after all maps. Each lane counts and then compacts its
// ID range into one checked arena allocation; the ordered prefixes preserve IDs across lanes. The exact twin runs
// on lane zero. All name loads are logically bounded, and the descriptor lives through writing. -s skips selection.
// The lanes (#594, #905): the command's session has the most lanes it may take, --lanes N's or
// BUSTER_FOREIGN_DRIVER_LANES, at most one per CPU the process may run on, created once after its arguments and before
// any input is opened. With --lanes the link runs on them; without it, on as many as its objects' bytes pay for
// (foreign_driver_lanes), which the command line's first inputs decide: lane 0 opens them, as one lane's open phase
// would, until their objects come to the bytes that pay for the most lanes (foreign_open_first), and the lanes open the
// rest. A link of a few objects so runs on one lane, as fast as with --lanes 1; only --lanes 1 (or one CPU) creates no
// thread. The resolution, the conversion and the writer are rounds of the link's flow (a LaneFlow) on the session's lanes,
// which keep their scratch arenas from one to the next (#501) and stay parked when the link is done, for the process's
// exit to end. A session whose threads can't start runs the link on one lane, --lanes or not.
// --time reports each stage's wall time on standard error after the link, as wild's --time and mold's --perf do: the
// session's start, the first inputs' opening with their objects' bytes, the resolution's phases (the slowest lane's),
// the conversion, the optional passes and the writer's phases (lane 0's).

#include "linker_options.c"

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
    bool gc;
    // -r/--relocatable: partial link (foreign_relink.c writes the merged object; no entry or kinds).
    bool relink;
    // -m elf_i386: a 32-bit output (the inputs are widened at import; the scripted writer emits ELF32).
    bool elf32;
    bool merge_strings;
    // --no-merge-debug-strings: the debug sections' strings are concatenated, not merged (foreign_debug_strings.c).
    bool concatenate_debug_strings;
    bool dedup_unwind;
    bool strip_all;
    bool strip_debug;
    bool time;
    bool help;
    // -v/-V/--version (#5033): print the version line and exit, as GNU ld's probes expect.
    bool version;
    // Whether -e named the entry point: without it, a shared library takes the default _start only if defined.
    bool entry_given;
    // --startup-applies-irelative: the output's own startup applies a static link's IRELATIVE relocations, which
    // glibc's otherwise must (foreign_link_startup_applies).
    bool startup_irelative;
    // --no-undefined / --no-allow-shlib-undefined and -z defs / -z undefs, last of them across spellings: needed
    // libraries' strong references and version needs are checked (#4954), as the mixed source driver's links check them.
    // Defaulted on at parse (#4947), GNU ld's and lld's executable default.
    bool refuse_shlib_undefined;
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
    // --image-base's value (#5034): the writer's image base, page-aligned down in the layout.
    uint64_t image_base;
    bool has_image_base;
    // Pad plain TEXT/RODATA/DATA/BSS atoms with slack slots so incremental updates grow in place.
    bool incremental;
    // -Map/--Map's file (0 for none), --print-map (to stdout) and --cref (#5034): after a successful
    // write the driver emits GNU ld's map (memory configuration, output sections with their inputs,
    // discarded sections, and the cross-reference table with --cref).
    const char* map_path;
    bool print_map;
    bool cref;
};

typedef struct ForeignDriverWrite ForeignDriverWrite;
struct ForeignDriverWrite
{
    Link* link;
    Arena* arena;
    ExecutableOptions options;
    ExecutableSymbols symbols;
    SymbolId* selected;
    uint32_t counts[BUSTER_LANE_MAX_COUNT];
    uint32_t offsets[BUSTER_LANE_MAX_COUNT];
    ExecutableResult result;
    bool strip_all;
    // -x/-X/--discard-none's mode (LinkerOptions.discard_locals): which locals the symbol selection keeps.
    uint32_t discard_locals;
    bool symbols_ready;
    bool succeeded;
};

#if !defined(BUSTER_UNIT)
#define BUSTER_FOREIGN_DRIVER_STANDALONE 1
#elif BUSTER_IN_UNIT(BUSTER_UNIT_EXECUTABLE)
#define BUSTER_FOREIGN_DRIVER_STANDALONE 1
#else
#define BUSTER_FOREIGN_DRIVER_STANDALONE 0
#endif

// Skips blanks and /* */ comments in a dynamic list's bytes; false on a comment that never ends.
static bool foreign_driver_list_skip(const char* content, uint64_t length, uint64_t* at)
{
    bool result = true;
    bool more = true;
    while (result && more)
    {
        more = false;
        while (*at < length && (content[*at] == ' ' || content[*at] == '\t' || content[*at] == '\n' || content[*at] == '\r'))
        {
            *at += 1;
        }
        if (*at + 1 < length && content[*at] == '/' && content[*at + 1] == '*')
        {
            const char* const end = strstr(content + *at + 2, "*/");
            result = end != 0;
            *at = result ? (uint64_t)(end - content) + 2 : *at;
            more = result;
        }
    }
    return result;
}

// One --dynamic-list file's names appended to the driver's: GNU ld's grammar, groups of `{ name; ... };` (a name
// before any '{' is its syntax error, as a version node's name is). A name's `@version` suffix is dropped: the
// export carries no version. Names the link doesn't define are ignored at conversion, as GNU ld ignores them.
// A list file's bytes in the arena, NUL-truncated and terminated: false when it cannot be read whole.
static bool foreign_driver_read_list_file(const char* path, Arena* arena, char** content, uint64_t* length)
{
    bool read = false;
    FILE* file = fopen(path, "rb");
    *content = 0;
    *length = 0;
    if (file != 0)
    {
        const long size = fseek(file, 0, SEEK_END) == 0 ? ftell(file) : -1;
        if (size >= 0 && fseek(file, 0, SEEK_SET) == 0)
        {
            char* bytes = BUSTER_ARENA_PUSH_ARRAY(arena, char, (uint64_t)size + 1);
            uint64_t count = bytes != 0 && fread(bytes, 1, (size_t)size, file) == (size_t)size ? (uint64_t)size : 0;
            read = bytes != 0 && count == (uint64_t)size;
            if (read)
            {
                // A NUL ends the list, as GNU ld's lexer ends its input there.
                const char* const end = memchr(bytes, 0, count);
                count = end != 0 ? (uint64_t)(end - bytes) : count;
                bytes[count] = 0;
                *content = bytes;
                *length = count;
            }
        }
        fclose(file);
    }
    return read;
}

// Whether a pattern's bracket expressions close (#5038): '[' opens a class running to its ']' (a leading ']' literal).
static bool foreign_driver_pattern_valid(String8 pattern)
{
    bool result = true;
    for (uint32_t i = 0; result && i < pattern.length; i += 1)
    {
        if (pattern.pointer[i] != '[')
        {
            continue;
        }
        uint32_t j = i + 1;
        if (j < pattern.length && (pattern.pointer[j] == '!' || pattern.pointer[j] == '^'))
        {
            j += 1;
        }
        if (j < pattern.length && pattern.pointer[j] == ']')
        {
            j += 1;
        }
        while (j < pattern.length && pattern.pointer[j] != ']')
        {
            j += 1;
        }
        result = j < pattern.length;
        i = j;
    }
    return result;
}

// A quoted pattern's literal bytes escaped into pattern form (#5038): [*] for '*', [?] for '?', [[] for '['.
static bool foreign_driver_escape_pattern(String8 literal, Arena* arena, String8* out)
{
    char* const copy = BUSTER_ARENA_PUSH_ARRAY(arena, char, literal.length * 3 + 1);
    bool result = copy != 0;
    uint32_t at = 0;
    for (uint32_t i = 0; result && i < literal.length; i += 1)
    {
        const char at_c = literal.pointer[i];
        if (at_c == '*' || at_c == '?' || at_c == '[')
        {
            copy[at++] = '[';
            copy[at++] = at_c;
            copy[at++] = ']';
        }
        else
        {
            copy[at++] = at_c;
        }
    }
    if (result)
    {
        *out = (String8){ .pointer = copy, .length = at };
    }
    return result;
}

// Appends one name to the dynamic list's names (--dynamic-list's and --export-dynamic-symbol's alike, #5051).
static bool foreign_driver_add_dynamic_name(ForeignDriver* driver, String8 name, Arena* arena)
{
    bool result = true;
    if (driver->dynamic_list_count == driver->dynamic_list_capacity)
    {
        const uint32_t capacity = driver->dynamic_list_capacity != 0 ? driver->dynamic_list_capacity * 2 : 16;
        String8* grown = BUSTER_ARENA_PUSH_ARRAY(arena, String8, capacity);
        result = grown != 0;
        if (result)
        {
            if (driver->dynamic_list_count != 0)
            {
                memcpy(grown, driver->dynamic_list, (uint64_t)driver->dynamic_list_count * sizeof(String8));
            }
            driver->dynamic_list = grown;
            driver->dynamic_list_capacity = capacity;
        }
    }
    if (result)
    {
        driver->dynamic_list[driver->dynamic_list_count++] = name;
    }
    return result;
}

static bool foreign_driver_dynamic_list(ForeignDriver* driver, const char* path, Arena* arena)
{
    bool result = false;
    bool syntax = false;
    bool resource = false;
    char* content = 0;
    uint64_t length = 0;
    const bool read = foreign_driver_read_list_file(path, arena, &content, &length);
    bool unsupported = false;
    if (read)
    {
        uint64_t at = 0;
        uint32_t extern_depth = 0;
        result = foreign_driver_list_skip(content, length, &at);
        syntax = syntax || !result;
        while (result && at < length && !resource)
        {
            result = content[at] == '{';
            syntax = syntax || !result;
            at += result ? 1 : 0;
            bool closed = false;
            while (result && !closed && !resource)
            {
                result = foreign_driver_list_skip(content, length, &at);
                syntax = syntax || !result;
                if (result && at < length && content[at] == '}' && extern_depth != 0)
                {
                    at += 1;
                    extern_depth -= 1;
                }
                else if (result && at < length && content[at] == '}')
                {
                    at += 1;
                    closed = true;
                }
                else if (result && at < length && content[at] == ';')
                {
                    at += 1;
                }
                else if (result && at < length)
                {
                    const uint64_t begin = at;
                    bool quoted = false;
                    if (content[at] == '"')
                    {
                        quoted = true;
                        at += 1;
                        const uint64_t start = at;
                        while (at < length && content[at] != '"')
                        {
                            at += 1;
                        }
                        result = at < length;
                        syntax = syntax || !result;
                        at += result ? 1 : 0;
                        if (result && start == at - 1)
                        {
                            result = false;
                            syntax = true;
                        }
                        // The token's bytes are [start, at-1); begin is adjusted below.
                        const uint64_t saved = begin;
                        (void)saved;
                    }
                    else
                    {
                        while (at < length && content[at] != ' ' && content[at] != '\t' && content[at] != '\n' && content[at] != '\r' &&
                               content[at] != ';' && content[at] != '{' && content[at] != '}')
                        {
                            at += 1;
                        }
                    }
                    const String8 token = quoted ? (String8){ .pointer = content + (begin + 1), .length = at - begin - 2 } :
                                                   (String8){ .pointer = content + begin, .length = at - begin };
                    if (result && !quoted && token.length == 6 && memcmp(token.pointer, "extern", 6) == 0)
                    {
                        // extern "C" { ... } (#5038): names inside keep the list's meaning. "C++" refused by name.
                        result = foreign_driver_list_skip(content, length, &at) && at < length && content[at] == '"';
                        if (result)
                        {
                            at += 1;
                            const uint64_t language_begin = at;
                            while (at < length && content[at] != '"')
                            {
                                at += 1;
                            }
                            const String8 language = { .pointer = content + language_begin, .length = at - language_begin };
                            result = at < length;
                            at += result ? 1 : 0;
                            result = result && foreign_driver_list_skip(content, length, &at) && at < length && content[at] == '{';
                            if (result)
                            {
                                at += 1;
                                if (language.length == 1 && language.pointer[0] == 'C')
                                {
                                    extern_depth += 1;
                                }
                                else
                                {
                                    unsupported = true;
                                    result = false;
                                }
                            }
                        }
                        if (!result)
                        {
                            syntax = syntax || !unsupported;
                        }
                        continue;
                    }
                    uint64_t end;
                    if (!quoted)
                    {
                        const uint64_t token_end = begin + token.length;
                        end = begin;
                        while (end < token_end && content[end] != '@')
                        {
                            end += 1;
                        }
                    }
                    else
                    {
                        end = begin + 1 + token.length;
                    }
                    result = result && end > begin && foreign_driver_list_skip(content, length, &at);
                    syntax = syntax || !result;
                    result = result && at < length && content[at] == ';';
                    syntax = syntax || !result;
                    at += result ? 1 : 0;
                    String8 pattern = quoted ? token : (String8){ .pointer = content + begin, .length = end - begin };
                    if (result && quoted)
                    {
                        resource = !foreign_driver_escape_pattern(token, arena, &pattern);
                        result = !resource;
                    }
                    result = result && foreign_driver_pattern_valid(pattern);
                    syntax = syntax || !result;
                    result = result && foreign_driver_add_dynamic_name(driver, pattern, arena);
                    resource = resource || !result;
                }
                else
                {
                    result = false;
                    syntax = true;
                }
            }
            if (result)
            {
                result = foreign_driver_list_skip(content, length, &at);
                syntax = syntax || !result;
                if (result && at < length && content[at] == ';')
                {
                    at += 1;
                }
                result = result && foreign_driver_list_skip(content, length, &at);
                syntax = syntax || !result;
            }
        }
    }
    if (unsupported && read)
    {
        fprintf(stderr, "link-foreign: %s: extern \"C++\" blocks are not supported (no demangler)\n", path);
    }
    else if (syntax)
    {
        fprintf(stderr, "link-foreign: %s: syntax error in dynamic list\n", path);
    }
    else if (resource)
    {
        fprintf(stderr, "link-foreign: error: dynamic list '%s' exceeds available memory\n", path);
    }
    else if (!read)
    {
        fprintf(stderr, "link-foreign: cannot read dynamic list '%s'\n", path);
    }
    return result;
}

// Skips blanks, /* */ comments and #-to-end-of-line comments in a version script, then one token: false
// when a comment never ends or the input ends inside the token's readers' account. Tokens are runs excluding
// blanks and the punctuation ; { } (so patterns keep their * ? [ ] and global:/local: their colon).
static bool foreign_driver_version_skip(const char* content, uint64_t length, uint64_t* at)
{
    bool result = true;
    bool more = true;
    while (result && more)
    {
        more = false;
        while (*at < length && (content[*at] == ' ' || content[*at] == '\t' || content[*at] == '\n' || content[*at] == '\r'))
        {
            *at += 1;
        }
        if (*at + 1 < length && content[*at] == '/' && content[*at + 1] == '*')
        {
            const char* const end = strstr(content + *at + 2, "*/");
            result = end != 0;
            *at = result ? (uint64_t)(end - content) + 2 : *at;
            more = result;
        }
        else if (*at < length && content[*at] == '#')
        {
            while (*at < length && content[*at] != '\n')
            {
                *at += 1;
            }
            more = true;
        }
    }
    return result;
}

static bool foreign_driver_version_append(String8** patterns, uint32_t* count, uint32_t* capacity, String8 text, Arena* arena)
{
    bool result = true;
    if (*count == *capacity)
    {
        const uint32_t capacity_next = *capacity != 0 ? *capacity * 2 : 16;
        String8* grown = BUSTER_ARENA_PUSH_ARRAY(arena, String8, capacity_next);
        result = grown != 0;
        if (result && *count != 0)
        {
            memcpy(grown, *patterns, (uint64_t)*count * sizeof(String8));
        }
        *patterns = result ? grown : *patterns;
        *capacity = result ? capacity_next : *capacity;
    }
    if (result)
    {
        (*patterns)[(*count)++] = text;
    }
    return result;
}

// Appends one named version node (#5025) and returns its index, or -1 on memory failure.
static int64_t foreign_driver_version_node(ForeignDriver* driver, String8 name, Arena* arena)
{
    int64_t result = -1;
    if (driver->version_node_count == driver->version_node_capacity)
    {
        const uint32_t capacity = driver->version_node_capacity != 0 ? driver->version_node_capacity * 2 : 8;
        ForeignVersionNode* grown = BUSTER_ARENA_PUSH_ARRAY(arena, ForeignVersionNode, capacity);
        if (grown != 0)
        {
            if (driver->version_node_count != 0)
            {
                memcpy(grown, driver->version_nodes, (uint64_t)driver->version_node_count * sizeof(ForeignVersionNode));
            }
            driver->version_nodes = grown;
            driver->version_node_capacity = capacity;
        }
    }
    if (driver->version_node_count < driver->version_node_capacity)
    {
        result = driver->version_node_count;
        driver->version_nodes[driver->version_node_count++] = (ForeignVersionNode){ .name = name };
    }
    return result;
}

// One --version-script file's global:/local: patterns appended to the driver's (#4989): blocks of
// `[version] { (global:|local:) pattern; ... };` as GNU ld's grammar takes them, across every script given.
// A version name is accepted and dropped (its globals export unversioned here, as --dynamic-list's names do);
// a pattern with no keyword, a missing ';' or an unclosed block is a syntax error by path.
static bool foreign_driver_version_script(ForeignDriver* driver, const char* path, Arena* arena)
{
    bool result = false;
    bool syntax = false;
    bool resource = false;
    char* content = 0;
    uint64_t length = 0;
    const bool read = foreign_driver_read_list_file(path, arena, &content, &length);
    bool unsupported = false;
    if (read)
    {
        result = true;
        uint64_t at = 0;
        uint32_t mode = 0;
        uint32_t extern_depth = 0;
        bool blocked = false;
        bool named_seen = false;
        bool anonymous_seen = false;
        int64_t current_node = -1;
        int64_t pending_parent = -1;
        uint32_t node_globals_capacity = 0;
        uint32_t node_locals_capacity = 0;
        while (result && !resource)
        {
            result = foreign_driver_version_skip(content, length, &at);
            syntax = syntax || !result;
            if (!result || at >= length)
            {
                break;
            }
            const uint64_t begin = at;
            bool quoted = false;
            String8 token = { 0 };
            if (content[at] == '"')
            {
                quoted = true;
                at += 1;
                const uint64_t start = at;
                while (at < length && content[at] != '"')
                {
                    at += 1;
                }
                token = (String8){ .pointer = content + start, .length = at - start };
                result = at < length;
                syntax = syntax || !result;
                at += result ? 1 : 0;
            }
            else if (content[at] == ';' || content[at] == '{' || content[at] == '}')
            {
                at += 1;
                token = (String8){ .pointer = content + begin, .length = at - begin };
            }
            else
            {
                while (at < length && content[at] != ' ' && content[at] != '\t' && content[at] != '\n' && content[at] != '\r' &&
                       content[at] != ';' && content[at] != '{' && content[at] != '}')
                {
                    at += 1;
                }
                token = (String8){ .pointer = content + begin, .length = at - begin };
            }
            if (token.length == 1 && token.pointer[0] == '{')
            {
                result = !blocked;
                blocked = true;
                mode = 0;
                // GNU ld refuses an anonymous node combined with named ones.
                anonymous_seen = anonymous_seen || current_node < 0;
                result = result && !(anonymous_seen && named_seen);
            }
            else if (!quoted && token.length == 1 && token.pointer[0] == '}' && extern_depth != 0)
            {
                extern_depth -= 1;
            }
            else if (token.length == 1 && token.pointer[0] == '}')
            {
                result = blocked;
                blocked = false;
                mode = 0;
                pending_parent = current_node;
                current_node = -1;
                result = result && foreign_driver_version_skip(content, length, &at);
                if (result && at < length && content[at] == ';')
                {
                    at += 1;
                }
            }
            else if (token.length == 1 && token.pointer[0] == ';')
            {
                // An empty statement (e.g. an extern block's terminator, #5038).
            }
            else if (token.length == 7 && memcmp(token.pointer, "global:", 7) == 0)
            {
                result = blocked;
                mode = 1;
            }
            else if (token.length == 6 && memcmp(token.pointer, "local:", 6) == 0)
            {
                result = blocked;
                mode = 2;
            }
            else if (!quoted && blocked && token.length == 6 && memcmp(token.pointer, "extern", 6) == 0)
            {
                // extern "C" { ... } (#5038): its patterns keep the current mode. "C++" matches demangled names,
                // which needs a demangler link-foreign does not have: refused by name, never silently unmatched.
                result = foreign_driver_version_skip(content, length, &at) && at < length && content[at] == '"';
                if (result)
                {
                    at += 1;
                    const uint64_t language_begin = at;
                    while (at < length && content[at] != '"')
                    {
                        at += 1;
                    }
                    const String8 language = { .pointer = content + language_begin, .length = at - language_begin };
                    result = at < length;
                    at += result ? 1 : 0;
                    result = result && foreign_driver_version_skip(content, length, &at) && at < length && content[at] == '{';
                    if (result)
                    {
                        at += 1;
                        if (language.length == 1 && language.pointer[0] == 'C')
                        {
                            extern_depth += 1;
                        }
                        else
                        {
                            unsupported = true;
                            result = false;
                        }
                    }
                }
            }
            else if (blocked && mode != 0)
            {
                result = foreign_driver_version_skip(content, length, &at);
                result = result && at < length && content[at] == ';';
                if (result)
                {
                    at += 1;
                    String8 pattern = token;
                    if (quoted)
                    {
                        resource = !foreign_driver_escape_pattern(token, arena, &pattern);
                        result = !resource;
                    }
                    result = result && foreign_driver_pattern_valid(pattern);
                    syntax = syntax || !result;
                    String8** patterns = mode == 1 ? &driver->version_globals : &driver->version_locals;
                    uint32_t* count = mode == 1 ? &driver->version_global_count : &driver->version_local_count;
                    uint32_t* capacity = mode == 1 ? &driver->version_global_capacity : &driver->version_local_capacity;
                    resource = !foreign_driver_version_append(patterns, count, capacity, pattern, arena);
                    result = !resource;
                    if (result && current_node >= 0)
                    {
                        // The node's own lists too (#5025): its globals take its version.
                        String8** node_patterns = mode == 1 ? (String8**)&driver->version_nodes[current_node].globals
                                                            : (String8**)&driver->version_nodes[current_node].locals;
                        uint32_t* node_count = mode == 1 ? &driver->version_nodes[current_node].global_count : &driver->version_nodes[current_node].local_count;
                        uint32_t* node_capacity = mode == 1 ? &node_globals_capacity : &node_locals_capacity;
                        resource = !foreign_driver_version_append(node_patterns, node_count, node_capacity, token, arena);
                        result = !resource;
                    }
                }
            }
            else if (token.length == 1 && token.pointer[0] == ';')
            {
                mode = 0;
            }
            else if (!blocked && token.length != 0 && pending_parent >= 0)
            {
                // A parent name after a node's '}' is followed by ';'; a new node's name by '{' (#5025).
                uint64_t peek = at;
                const bool parent = foreign_driver_version_skip(content, length, &peek) && peek < length && content[peek] == ';';
                if (parent)
                {
                    driver->version_nodes[pending_parent].parent = token;
                }
                else
                {
                    current_node = foreign_driver_version_node(driver, token, arena);
                    resource = current_node < 0;
                    result = !resource && !anonymous_seen;
                    named_seen = named_seen || current_node >= 0;
                    node_globals_capacity = 0;
                    node_locals_capacity = 0;
                }
                pending_parent = -1;
                mode = 0;
            }
            else
            {
                // A version node's name before its '{' (the only word outside a block).
                result = !blocked && token.length != 0;
                mode = 0;
                if (result)
                {
                    current_node = foreign_driver_version_node(driver, token, arena);
                    resource = current_node < 0;
                    result = !resource && !anonymous_seen;
                    named_seen = named_seen || current_node >= 0;
                    node_globals_capacity = 0;
                    node_locals_capacity = 0;
                }
            }
            syntax = syntax || !result;
        }
        result = result && !blocked && extern_depth == 0 && !resource;
        syntax = syntax || blocked || extern_depth != 0;
    }
    if (unsupported && read)
    {
        fprintf(stderr, "link-foreign: %s: extern \"C++\" blocks are not supported (no demangler)\n", path);
    }
    else if (syntax)
    {
        fprintf(stderr, "link-foreign: %s: syntax error in version script\n", path);
    }
    else if (resource)
    {
        fprintf(stderr, "link-foreign: error: version script '%s' exceeds available memory\n", path);
    }
    else if (!read)
    {
        fprintf(stderr, "link-foreign: cannot read version script '%s'\n", path);
    }
    return result;
}

#if BUSTER_FOREIGN_DRIVER_STANDALONE
static void foreign_driver_usage(void)
{
    fprintf(stderr, "usage: link-foreign [-o OUTPUT] [-e ENTRY] [-static] [-pie|-no-pie] [-shared] [-soname NAME] [--dynamic-linker PATH]\n"
                    "                    [--no-dynamic-linker] [--gc-sections|--no-gc-sections] [--merge-strings|--no-merge-strings]\n"
                    "                    [--merge-debug-strings|--no-merge-debug-strings]\n"
                    "                    [--dedup-unwind|--no-dedup-unwind] [--startup-applies-irelative] [--incremental]\n"
                    "                    [-rpath PATH] [--rpath-link PATH] [--sysroot DIR] [--enable-new-dtags|--disable-new-dtags] [--no-undefined|--allow-shlib-undefined] [--dynamic-list FILE] [--version-script FILE] [--script FILE] [--image-base ADDR] [-E|--export-dynamic]\n"
                    "                    [-Map FILE] [--print-map] [--cref] [-s|--strip-all] [-S|--strip-debug] [--lanes N] [--time] INPUT... [-L DIR] [-l LIB] [-u NAME]\n"
                    "Defaults: static executable (a dynamic position-dependent one when the line names a dynamic linker or a\n"
                    "shared library, with neither -static nor -pie, #5050), a.out, entry _start, the lanes its objects' bytes pay for (--lanes N runs N, at most\n"
                    "one per CPU); GC, string merging and unwind deduplication off.\n"
                    "Supply startup objects and runtime libraries explicitly, in link order, as GCC's driver gives them to GNU ld.\n"
                    "-pie writes a dynamic PIE, -no-pie a position-dependent dynamic executable, -static -pie a static PIE and -shared\n"
                    "a shared library (its entry is _start's, when it defines one); the last of -pie and -no-pie counts.\n"
                    "Static output searches archives by default; dynamic and shared output prefer shared libraries.\n"
                    "A static link takes IFUNCs when its entry is glibc's startup, which applies their relocations: the system's crt1.o\n"
                    "or rcrt1.o, as GCC's driver finds them, calling libc.a's __libc_start_main. Other startup needs\n"
                    "--startup-applies-irelative to say it applies them (those between __rela_iplt_start and __rela_iplt_end, or a\n"
                    "static PIE's through _DYNAMIC).\n"
                    "Named regular symbols and the inputs' DWARF are emitted by default; -s/--strip-all omits both, preserving\n"
                    "dynamic symbols, and -S/--strip-debug the DWARF alone.\n"
                    "Archive groups, --whole-archive, --as-needed, -Bstatic and -Bdynamic retain input order.\n"
                    "-plugin PATH (GCC's liblto_plugin.so or LLVM's LLVMgold.so) and -plugin-opt=... are taken when no input needs\n"
                    "the plugin; a slim LTO object (one defining __gnu_lto_slim) or LLVM bitcode is refused by name, and a\n"
                    "fat object's ordinary sections link, its .gnu.lto_* or .llvm.lto sections dropped.\n"
                    "-z execstack gives PT_GNU_STACK PF_X (an input requesting an executable stack is otherwise refused by\n"
                    "name); -z noexecstack overrides such a request. The last of them counts.\n"
                    "--time reports each stage's time on standard error.\n");
}

static bool foreign_driver_count(const char* text, uint32_t* count)
{
    uint32_t value = 0;
    bool valid = text != 0 && text[0] != 0;
    for (uint64_t i = 0; valid && text[i] != 0; i += 1)
    {
        valid = text[i] >= '0' && text[i] <= '9' && value <= BUSTER_LANE_MAX_COUNT / 10;
        if (valid)
        {
            value = value * 10 + (uint32_t)(text[i] - '0');
            valid = value <= BUSTER_LANE_MAX_COUNT;
        }
    }
    valid = valid && value != 0;
    *count = valid ? value : 0;
    return valid;
}

// Whether `path` names an LTO plugin whose options GCC's or LLVM's driver passes to the linker: GCC's
// liblto_plugin.so (or a versioned liblto_plugin.so.N) or LLVM's LLVMgold.so. Any other plugin may transform ordinary
// inputs, which this command doesn't run, so it is refused rather than ignored.
static bool foreign_driver_lto_plugin(const char* path)
{
    static const char gcc[] = "liblto_plugin.so";
    const char* name = strrchr(path, '/');
    name = name != 0 ? name + 1 : path;
    bool gcc_plugin = strncmp(name, gcc, sizeof(gcc) - 1) == 0;
    if (gcc_plugin && name[sizeof(gcc) - 1] != 0)
    {
        gcc_plugin = name[sizeof(gcc) - 1] == '.' && name[sizeof(gcc)] != 0;
        for (uint64_t i = sizeof(gcc); gcc_plugin && name[i] != 0; i += 1)
        {
            gcc_plugin = (name[i] >= '0' && name[i] <= '9') || name[i] == '.';
        }
    }
    return gcc_plugin || strcmp(name, "LLVMgold.so") == 0;
}


// One --script file parsed (#4963): its bytes and tree in the arena. An unreadable file is refused by path, a
// syntax error by file and line, as GNU ld's are.
static bool foreign_driver_script(ForeignDriver* driver, const char* path, Arena* arena)
{
    bool result = false;
    bool read = false;
    FILE* file = fopen(path, "rb");
    char* content = 0;
    uint64_t length = 0;
    if (file != 0)
    {
        const long size = fseek(file, 0, SEEK_END) == 0 ? ftell(file) : -1;
        if (size >= 0 && fseek(file, 0, SEEK_SET) == 0)
        {
            content = BUSTER_ARENA_PUSH_ARRAY(arena, char, (uint64_t)size + 1);
            length = content != 0 && fread(content, 1, (size_t)size, file) == (size_t)size ? (uint64_t)size : 0;
            read = content != 0 && length == (uint64_t)size;
            if (content != 0)
            {
                content[length] = 0;
            }
        }
        fclose(file);
    }
    if (!read)
    {
        fprintf(stderr, "link-foreign: cannot read linker script '%s'\n", path);
    }
    else
    {
        uint64_t error_offset = 0;
        const LinkerScript* script = linker_script_parse((String8){ .pointer = content, .length = length }, arena, &error_offset);
        if (script == NULL)
        {
            uint64_t line = 1;
            for (uint64_t i = 0; i < error_offset && i < length; i += 1)
            {
                line += content[i] == '\n';
            }
            fprintf(stderr, "link-foreign: %s:%llu: syntax error in linker script\n", path, (unsigned long long)line);
        }
        else
        {
            driver->script = script;
            driver->elf32 = driver->elf32 || script->elf32;
            result = true;
        }
    }
    return result;
}

// Whether `path` names a shared library by suffix (.so, .so.NNN) (#5050).
static bool foreign_driver_shared_name(const char* path)
{
    const char* const so = strstr(path, ".so");
    bool result = so != 0 && so[3] == 0;
    if (so != 0 && so[3] == '.')
    {
        result = so[4] != 0;
        for (uint32_t i = 4; result && so[i] != 0; i += 1)
        {
            result = so[i] >= '0' && so[i] <= '9';
        }
    }
    return result;
}

// Whether any input names or resolves to a shared library (#5050): an explicit .so input, or a -lNAME whose
// libNAME.so is in a -L directory the line names. The default kind follows it, as GNU ld's dynamic default does
// for the gcc/clang -no-pie lines (which name -dynamic-linker, handled by the caller).
static bool foreign_driver_links_shared(char* const* inputs, uint32_t count)
{
    const char* directories[64];
    uint32_t directory_count = 0;
    bool result = false;
    bool after_dashes = false;
    for (uint32_t i = 1; i < count && !result; i += 1)
    {
        const char* const argument = inputs[i];
        if (!after_dashes && strcmp(argument, "--") == 0)
        {
            after_dashes = true;
        }
        else if (!after_dashes && strcmp(argument, "-L") == 0 && i + 1 < count)
        {
            if (directory_count < BUSTER_ARRAY_LENGTH(directories))
            {
                directories[directory_count++] = inputs[++i];
            }
        }
        else if (!after_dashes && foreign_starts_with(argument, "-L") && argument[2] != 0)
        {
            if (directory_count < BUSTER_ARRAY_LENGTH(directories))
            {
                directories[directory_count++] = argument + 2;
            }
        }
        else if (!after_dashes && (strcmp(argument, "-l") == 0 || (foreign_starts_with(argument, "-l") && argument[2] != 0)))
        {
            const char* const name = strcmp(argument, "-l") == 0 ? (i + 1 < count ? inputs[++i] : "") : argument + 2;
            const bool exact = name[0] == ':';
            const char* const file_name = exact ? name + 1 : name;
            char path[1024];
            for (uint32_t d = 0; d < directory_count && !result; d += 1)
            {
                if (exact)
                {
                    snprintf(path, sizeof(path), "%s/%s", directories[d], file_name);
                    struct stat status;
                    result = stat(path, &status) == 0 && foreign_driver_shared_name(file_name);
                }
                else
                {
                    snprintf(path, sizeof(path), "%s/lib%s.so", directories[d], file_name);
                    struct stat status;
                    result = stat(path, &status) == 0;
                }
            }
        }
        else if (argument[0] != '-')
        {
            result = foreign_driver_shared_name(argument);
        }
    }
    return result;
}

static bool foreign_driver_entry_is_number(const ForeignDriver* driver, uint64_t* address);

// A --defsym / section-expression evaluator (#5036): numbers, arithmetic and comparisons, parentheses,
// ABSOLUTE and ALIGN, earlier numeric --defsyms as names, and ADDR/SIZEOF/LOADADDR of a captured output
// section. One grammar for both its uses: folding a --defsym at parse time (no capture: a section call
// makes it deferred instead), and valuing a recorded section expression after layout (the capture's
// sections, no names). Anything else fails rather than folding to a placeholder.
typedef struct ForeignDriverExpr ForeignDriverExpr;
struct ForeignDriverExpr
{
    const char* text;
    uint32_t length;
    uint32_t position;
    uint32_t depth;
    bool failed;
    bool section_calls;
    // Section calls are taken (valued from the capture, or, with none, parsed as the deferred shape).
    bool allow_sections;
    const ForeignDefsym* defsyms;
    uint32_t defsym_count;
    const ExecutableCapture* capture;
};

static void foreign_driver_expr_skip(ForeignDriverExpr* expr)
{
    bool again = !expr->failed;
    while (again && expr->position < expr->length)
    {
        const char c = expr->text[expr->position];
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v')
        {
            expr->position += 1;
        }
        else if (c == '/' && expr->position + 1 < expr->length && expr->text[expr->position + 1] == '*')
        {
            uint32_t end = expr->position + 2;
            while (end + 1 < expr->length && !(expr->text[end] == '*' && expr->text[end + 1] == '/'))
            {
                end += 1;
            }
            if (end + 1 >= expr->length)
            {
                expr->failed = true;
                again = false;
            }
            else
            {
                expr->position = end + 2;
            }
        }
        else
        {
            again = false;
        }
    }
}

static char foreign_driver_expr_peek(ForeignDriverExpr* expr)
{
    foreign_driver_expr_skip(expr);
    return !expr->failed && expr->position < expr->length ? expr->text[expr->position] : 0;
}

static bool foreign_driver_expr_take(ForeignDriverExpr* expr, const char* token)
{
    const uint32_t length = (uint32_t)strlen(token);
    bool took = false;
    if (!expr->failed)
    {
        foreign_driver_expr_skip(expr);
        took = expr->position + length <= expr->length && memcmp(expr->text + expr->position, token, length) == 0;
        if (took)
        {
            expr->position += length;
        }
        else
        {
            expr->failed = true;
        }
    }
    return took;
}

// An identifier or a quoted word (the folder's word shape, bounded by the text's length).
static String8 foreign_driver_expr_word(ForeignDriverExpr* expr)
{
    String8 result = { 0 };
    foreign_driver_expr_skip(expr);
    if (!expr->failed && expr->position < expr->length)
    {
        if (expr->text[expr->position] == '"')
        {
            const uint32_t open = expr->position;
            uint32_t at = open + 1;
            while (at < expr->length && expr->text[at] != '"')
            {
                at += 1;
            }
            if (at < expr->length)
            {
                result = (String8){ .pointer = (char*)expr->text + open + 1, .length = at - open - 1 };
                expr->position = at + 1;
            }
            else
            {
                expr->failed = true;
            }
        }
        else
        {
            const uint32_t begin = expr->position;
            uint32_t at = begin;
            while (at < expr->length)
            {
                const char c = expr->text[at];
                if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '.' || c == '$'))
                {
                    break;
                }
                at += 1;
            }
            result = (String8){ .pointer = (char*)expr->text + begin, .length = at - begin };
            expr->position = at;
        }
    }
    return result;
}

// A section name in ADDR/SIZEOF/LOADADDR: a word up to whitespace or the delimiters (dashes allowed).
static String8 foreign_driver_expr_section_name(ForeignDriverExpr* expr)
{
    String8 result = { 0 };
    foreign_driver_expr_skip(expr);
    if (!expr->failed && expr->position < expr->length)
    {
        const uint32_t begin = expr->position;
        uint32_t at = begin;
        while (at < expr->length)
        {
            const char c = expr->text[at];
            if (c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '(' || c == ')' || c == ',' || c == ';')
            {
                break;
            }
            at += 1;
        }
        result = (String8){ .pointer = (char*)expr->text + begin, .length = at - begin };
        expr->position = at;
        if (result.length == 0)
        {
            expr->failed = true;
        }
    }
    else
    {
        expr->failed = true;
    }
    return result;
}

static bool foreign_driver_expr_is(const String8 word, const char* name)
{
    const uint32_t length = (uint32_t)strlen(name);
    return word.length == length && memcmp(word.pointer, name, length) == 0;
}

// A number as GNU ld's scanner takes them (decimal, 0x, a leading 0's octal, K/M suffixes), bounded.
static uint64_t foreign_driver_expr_number(ForeignDriverExpr* expr)
{
    uint64_t result = 0;
    const char* text = expr->text + expr->position;
    const uint32_t remaining = expr->length - expr->position;
    uint32_t at = 0;
    uint32_t base = 10;
    if (remaining > 2 && text[0] == '0' && (text[1] == 'x' || text[1] == 'X'))
    {
        base = 16;
        at = 2;
    }
    else if (remaining > 1 && text[0] == '0')
    {
        base = 8;
        at = 1;
    }
    bool any = false;
    while (at < remaining)
    {
        const char c = text[at];
        const uint32_t digit = (uint32_t)(c - '0');
        const uint32_t letter = (uint32_t)((c >= 'a' && c <= 'z' ? c - 'a' : c >= 'A' && c <= 'Z' ? c - 'A' : 26) + 10);
        const uint32_t value = c >= '0' && c <= '9' ? digit : letter;
        if (value >= base)
        {
            break;
        }
        result = result * base + value;
        at += 1;
        any = true;
    }
    if (!any && base == 8)
    {
        // A lone 0 before a non-octal digit: the 0 is the number, the digit stays unconsumed.
        at = 1;
        any = true;
    }
    expr->position += at;
    if (expr->position < expr->length && (expr->text[expr->position] == 'K' || expr->text[expr->position] == 'M'))
    {
        result *= expr->text[expr->position] == 'K' ? 1024 : 1024 * 1024;
        expr->position += 1;
    }
    if (!any)
    {
        expr->failed = true;
    }
    return result;
}

// The captured section `name`'s address (kind 0), size (1) or load address (2), or false.
static bool foreign_driver_expr_section(const ExecutableCapture* capture, String8 name, uint32_t kind, uint64_t* value)
{
    bool found = false;
    if (capture != 0 && capture->section_names != 0)
    {
        for (uint32_t i = 0; !found && i < capture->section_count; i += 1)
        {
            if (capture->section_names[i].length == name.length &&
                memcmp(capture->section_names[i].pointer, name.pointer, name.length) == 0)
            {
                const uint64_t* values = kind == 0 ? capture->section_addresses : kind == 1 ? capture->section_sizes : capture->section_load_addresses;
                if (values != 0)
                {
                    // The fixed layout's captured addresses are from the image base (its load addresses
                    // likewise); the scripted layout's are absolute and its image base is 0.
                    *value = values[i] + (kind == 1 ? 0 : capture->image_base);
                    found = true;
                }
            }
        }
    }
    return found;
}

static uint64_t foreign_driver_expr_binary(ForeignDriverExpr* expr, uint32_t level);

static uint64_t foreign_driver_expr_primary(ForeignDriverExpr* expr)
{
    uint64_t result = 0;
    const char c = foreign_driver_expr_peek(expr);
    if (!expr->failed && c == '(')
    {
        expr->position += 1;
        if (expr->depth >= 256)
        {
            expr->failed = true;
        }
        else
        {
            expr->depth += 1;
            result = foreign_driver_expr_binary(expr, 0);
            expr->depth -= 1;
        }
        (void)foreign_driver_expr_take(expr, ")");
    }
    else if (!expr->failed && c >= '0' && c <= '9')
    {
        result = foreign_driver_expr_number(expr);
    }
    else if (!expr->failed && ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == '.' || c == '$'))
    {
        const String8 word = foreign_driver_expr_word(expr);
        const bool absolute = foreign_driver_expr_is(word, "ABSOLUTE");
        const bool align = foreign_driver_expr_is(word, "ALIGN");
        const bool addr = foreign_driver_expr_is(word, "ADDR");
        const bool sizeof_ = foreign_driver_expr_is(word, "SIZEOF");
        const bool loadaddr = foreign_driver_expr_is(word, "LOADADDR");
        if (!expr->failed && absolute && foreign_driver_expr_peek(expr) == '(')
        {
            (void)foreign_driver_expr_take(expr, "(");
            if (expr->depth >= 256)
            {
                expr->failed = true;
            }
            else
            {
                expr->depth += 1;
                result = foreign_driver_expr_binary(expr, 0);
                expr->depth -= 1;
            }
            (void)foreign_driver_expr_take(expr, ")");
        }
        else if (!expr->failed && align && foreign_driver_expr_peek(expr) == '(')
        {
            (void)foreign_driver_expr_take(expr, "(");
            if (expr->depth >= 256)
            {
                expr->failed = true;
            }
            else
            {
                expr->depth += 1;
                const uint64_t value = foreign_driver_expr_binary(expr, 0);
                expr->depth -= 1;
                if (foreign_driver_expr_take(expr, ",") && !expr->failed)
                {
                    expr->depth += 1;
                    const uint64_t alignment = foreign_driver_expr_binary(expr, 0);
                    expr->depth -= 1;
                    result = alignment == 0 ? value : value + ((alignment - value % alignment) % alignment);
                }
                else
                {
                    // ALIGN of one argument needs a section's alignment: unsupported here.
                    expr->failed = true;
                }
            }
            (void)foreign_driver_expr_take(expr, ")");
        }
        else if (!expr->failed && (addr || sizeof_ || loadaddr) && foreign_driver_expr_peek(expr) == '(')
        {
            (void)foreign_driver_expr_take(expr, "(");
            const String8 section = foreign_driver_expr_section_name(expr);
            (void)foreign_driver_expr_take(expr, ")");
            expr->section_calls = true;
            if (!expr->allow_sections || expr->failed)
            {
                expr->failed = true;
            }
            else if (expr->capture != 0 && !foreign_driver_expr_section(expr->capture, section, addr ? 0 : sizeof_ ? 1 : 2, &result))
            {
                expr->failed = true;
            }
        }
        else if (!expr->failed && expr->defsyms != 0)
        {
            bool found = false;
            for (uint32_t d = expr->defsym_count; d != 0 && !found; d -= 1)
            {
                const ForeignDefsym* defsym = &expr->defsyms[d - 1];
                found = defsym->numeric && !defsym->section_expr && defsym->name.length == word.length &&
                        memcmp(defsym->name.pointer, word.pointer, word.length) == 0;
                if (found)
                {
                    result = defsym->value;
                }
            }
            if (!found)
            {
                expr->failed = true;
            }
        }
        else
        {
            expr->failed = true;
        }
    }
    else
    {
        expr->failed = true;
    }
    return result;
}

static uint64_t foreign_driver_expr_unary(ForeignDriverExpr* expr)
{
    const char c = foreign_driver_expr_peek(expr);
    uint64_t result = 0;
    if (!expr->failed && (c == '+' || c == '-' || c == '~' || c == '!'))
    {
        expr->position += 1;
        if (expr->depth >= 256)
        {
            expr->failed = true;
        }
        else
        {
            expr->depth += 1;
            const uint64_t operand = foreign_driver_expr_unary(expr);
            expr->depth -= 1;
            result = c == '-' ? (uint64_t)0 - operand : c == '~' ? ~operand : c == '!' ? (operand == 0) : operand;
        }
    }
    else
    {
        result = foreign_driver_expr_primary(expr);
    }
    return result;
}

static uint64_t foreign_driver_expr_binary(ForeignDriverExpr* expr, uint32_t level)
{
    // One precedence level per row, loosest first; level 9 is unary. As the import scanner's folder.
    static const char* const operators[][6] = {
        { "||" },
        { "&&" },
        { "|" },
        { "^" },
        { "&" },
        { "==", "!=", "<=", ">=", "<", ">" },
        { "<<", ">>" },
        { "+", "-" },
        { "*", "/", "%" },
    };
    uint64_t result = level >= 9 ? foreign_driver_expr_unary(expr) : foreign_driver_expr_binary(expr, level + 1);
    while (level < 9 && !expr->failed)
    {
        foreign_driver_expr_skip(expr);
        const char* op = 0;
        uint32_t oplen = 0;
        for (uint32_t o = 0; o < sizeof(operators[level]) / sizeof(operators[level][0]) && operators[level][o] != 0; o += 1)
        {
            const char* candidate = operators[level][o];
            const uint32_t length = (uint32_t)strlen(candidate);
            if (expr->position + length > expr->length || memcmp(expr->text + expr->position, candidate, length) != 0)
            {
                continue;
            }
            if (length == 1 && expr->position + 1 < expr->length && expr->text[expr->position + 1] == candidate[0] &&
                (candidate[0] == '|' || candidate[0] == '&' || candidate[0] == '<' || candidate[0] == '>'))
            {
                continue;
            }
            op = candidate;
            oplen = length;
            break;
        }
        if (op == 0)
        {
            break;
        }
        expr->position += oplen;
        const uint64_t right = level >= 9 ? foreign_driver_expr_unary(expr) : foreign_driver_expr_binary(expr, level + 1);
        if ((op[0] == '/' || op[0] == '%') && oplen == 1 && right == 0 && !expr->failed)
        {
            expr->failed = true;
            break;
        }
        result = strcmp(op, "||") == 0        ? (result != 0 || right != 0) :
                 strcmp(op, "&&") == 0        ? (result != 0 && right != 0) :
                 strcmp(op, "|") == 0         ? result | right :
                 strcmp(op, "^") == 0         ? result ^ right :
                 strcmp(op, "&") == 0         ? result & right :
                 strcmp(op, "==") == 0        ? result == right :
                 strcmp(op, "!=") == 0        ? result != right :
                 strcmp(op, "<=") == 0        ? result <= right :
                 strcmp(op, ">=") == 0        ? result >= right :
                 strcmp(op, "<") == 0         ? result < right :
                 strcmp(op, ">") == 0         ? result > right :
                 strcmp(op, "<<") == 0        ? result << right :
                 strcmp(op, ">>") == 0        ? result >> right :
                 strcmp(op, "+") == 0         ? result + right :
                 strcmp(op, "-") == 0         ? result - right :
                 strcmp(op, "*") == 0         ? result * right :
                 strcmp(op, "/") == 0         ? result / right :
                                                result % right;
    }
    return result;
}

// Evaluates `text` whole, or fails: trailing junk is a failure, not a folded prefix.
static bool foreign_driver_expr_run(ForeignDriverExpr* expr, String8 text, uint64_t* value)
{
    expr->text = text.pointer;
    expr->length = text.length;
    expr->position = 0;
    expr->depth = 0;
    expr->failed = false;
    expr->section_calls = false;
    const uint64_t result = foreign_driver_expr_binary(expr, 0);
    foreign_driver_expr_skip(expr);
    if (expr->position != expr->length)
    {
        expr->failed = true;
    }
    if (!expr->failed)
    {
        *value = result;
    }
    return !expr->failed;
}

static bool foreign_driver_expr_space(char c)
{
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v';
}

static bool foreign_driver_expr_ident(char c)
{
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '.' || c == '$';
}

// Whether the text names a section with ADDR/SIZEOF/LOADADDR (comments skipped).
static bool foreign_driver_expr_has_section_call(String8 text)
{
    bool found = false;
    uint32_t at = 0;
    while (!found && at < text.length)
    {
        const char c = text.pointer[at];
        if (c == '/' && at + 1 < text.length && text.pointer[at + 1] == '*')
        {
            uint32_t end = at + 2;
            while (end + 1 < text.length && !(text.pointer[end] == '*' && text.pointer[end + 1] == '/'))
            {
                end += 1;
            }
            at = end + 1 < text.length ? end + 2 : text.length;
        }
        else if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_')
        {
            const uint32_t begin = at;
            while (at < text.length && foreign_driver_expr_ident(text.pointer[at]))
            {
                at += 1;
            }
            const String8 word = { .pointer = text.pointer + begin, .length = at - begin };
            uint32_t rest = at;
            while (rest < text.length && foreign_driver_expr_space(text.pointer[rest]))
            {
                rest += 1;
            }
            found = (foreign_driver_expr_is(word, "ADDR") || foreign_driver_expr_is(word, "SIZEOF") ||
                     foreign_driver_expr_is(word, "LOADADDR")) &&
                    rest < text.length && text.pointer[rest] == '(';
        }
        else
        {
            at += 1;
        }
    }
    return found;
}

// One --defsym's right-hand side (#5036): a folded constant, a symbol with one signed constant, or a
// section expression recorded for after layout. Earlier numeric --defsyms fold as names; a shape this
// refuses is refused by name by the caller.
static bool foreign_driver_defsym_value(const ForeignDriver* driver, String8 rhs, ForeignDefsym* defsym)
{
    bool valid = false;
    if (foreign_driver_expr_has_section_call(rhs))
    {
        ForeignDriverExpr expr = { .allow_sections = true, .defsyms = driver->defsyms, .defsym_count = driver->defsym_count };
        uint64_t folded = 0;
        valid = foreign_driver_expr_run(&expr, rhs, &folded) && expr.section_calls;
        defsym->expr = rhs;
        defsym->numeric = true;
        defsym->section_expr = valid;
    }
    else
    {
        // The alias shape, on the ABSOLUTE-stripped slice when the wrap spans the whole expression.
        uint32_t lo = 0;
        uint32_t hi = rhs.length;
        while (lo < hi && foreign_driver_expr_space(rhs.pointer[lo]))
        {
            lo += 1;
        }
        while (hi > lo && foreign_driver_expr_space(rhs.pointer[hi - 1]))
        {
            hi -= 1;
        }
        uint32_t word_end = lo;
        while (word_end < hi && foreign_driver_expr_ident(rhs.pointer[word_end]))
        {
            word_end += 1;
        }
        if (foreign_driver_expr_is((String8){ .pointer = rhs.pointer + lo, .length = word_end - lo }, "ABSOLUTE"))
        {
            uint32_t open = word_end;
            while (open < hi && foreign_driver_expr_space(rhs.pointer[open]))
            {
                open += 1;
            }
            if (open < hi && rhs.pointer[open] == '(')
            {
                uint32_t depth = 0;
                uint32_t at = open;
                uint32_t close = hi;
                while (at < hi && close == hi)
                {
                    if (rhs.pointer[at] == '/' && at + 1 < hi && rhs.pointer[at + 1] == '*')
                    {
                        at += 2;
                        while (at + 1 < hi && !(rhs.pointer[at] == '*' && rhs.pointer[at + 1] == '/'))
                        {
                            at += 1;
                        }
                        at += 2;
                    }
                    else if (rhs.pointer[at] == '(')
                    {
                        depth += 1;
                        at += 1;
                    }
                    else if (rhs.pointer[at] == ')')
                    {
                        depth -= 1;
                        at += 1;
                        if (depth == 0)
                        {
                            close = at - 1;
                        }
                    }
                    else
                    {
                        at += 1;
                    }
                }
                if (close == hi - 1)
                {
                    lo = open + 1;
                    hi = close;
                    while (lo < hi && foreign_driver_expr_space(rhs.pointer[lo]))
                    {
                        lo += 1;
                    }
                    while (hi > lo && foreign_driver_expr_space(rhs.pointer[hi - 1]))
                    {
                        hi -= 1;
                    }
                }
            }
        }
        uint32_t name_end = lo;
        while (name_end < hi && foreign_driver_expr_ident(rhs.pointer[name_end]))
        {
            name_end += 1;
        }
        const char first = lo < name_end ? rhs.pointer[lo] : 0;
        const bool identifier = lo < name_end && ((first >= 'A' && first <= 'Z') || (first >= 'a' && first <= 'z') || first == '_' ||
                                                  first == '.' || first == '$') &&
                                !(name_end - lo == 1 && first == '.');
        uint32_t rest = name_end;
        while (rest < hi && foreign_driver_expr_space(rhs.pointer[rest]))
        {
            rest += 1;
        }
        if (identifier && rest >= hi)
        {
            defsym->expr = (String8){ .pointer = rhs.pointer + lo, .length = name_end - lo };
            defsym->numeric = false;
            valid = true;
        }
        else if (identifier && rest < hi && (rhs.pointer[rest] == '+' || rhs.pointer[rest] == '-'))
        {
            ForeignDriverExpr expr = { .defsyms = driver->defsyms, .defsym_count = driver->defsym_count };
            uint64_t operand = 0;
            if (foreign_driver_expr_run(&expr, (String8){ .pointer = rhs.pointer + rest + 1, .length = hi - rest - 1 }, &operand))
            {
                defsym->expr = (String8){ .pointer = rhs.pointer + lo, .length = name_end - lo };
                defsym->addend = rhs.pointer[rest] == '-' ? -(int64_t)operand : (int64_t)operand;
                defsym->numeric = false;
                valid = true;
            }
        }
        if (!valid)
        {
            ForeignDriverExpr expr = { .defsyms = driver->defsyms, .defsym_count = driver->defsym_count };
            uint64_t folded = 0;
            valid = foreign_driver_expr_run(&expr, rhs, &folded);
            defsym->value = folded;
            defsym->numeric = valid;
        }
    }
    return valid;
}

static bool foreign_driver_entry_is_number(const ForeignDriver* driver, uint64_t* address);

static bool foreign_driver_arguments(ForeignDriver* driver, int argc, char** argv, Arena* arena)
{
    *driver = (ForeignDriver){
        .output = foreign_string("a.out"),
        .entry = foreign_string("_start"),
        .kind = RUNTIME_KIND_STATIC,
        // GNU ld and lld refuse a needed library's unsatisfiable references for executables by default
        // (#4947); --allow-shlib-undefined and -z undefs turn the check off, as they turn it on explicitly.
        .refuse_shlib_undefined = true,
        .linker = { .path_capacity = (uint32_t)argc + 1 },
    };
    char** inputs = argc >= 0 ? BUSTER_ARENA_PUSH_ARRAY(arena, char*, (uint64_t)argc + 2) : 0;
    bool valid = inputs != 0;
    uint32_t count = 1;
    bool pie = false;
    bool no_pie = false;
    bool static_link = false;
    // Scoped -static is only an input-search control; foreign_arguments owns its saved flags and underflow check.
    uint32_t state_depth = 0;
    bool shared = false;
    bool no_interpreter = false;
    for (int i = 0; valid && i < argc; i += 1)
    {
        // GNU ld's getopt_long_only (#5023): -export-dynamic and friends reach here as their -- forms, with the
        // spelling as given kept for diagnostics.
        const char* const given = argv[i];
        const char* argument = linker_options_single_dash(given, arena);
        const bool foreign_value = strcmp(argument, "-L") == 0 || strcmp(argument, "-l") == 0 || strcmp(argument, "-u") == 0 || strcmp(argument, "--undefined") == 0;
        const bool output = strcmp(argument, "-o") == 0 || strcmp(argument, "--output") == 0 || foreign_starts_with(argument, "--output=") ||
                            (foreign_starts_with(argument, "-o") && argument[2] != 0);
        const bool interpreter = strcmp(argument, "-dynamic-linker") == 0 || strcmp(argument, "--dynamic-linker") == 0 || foreign_starts_with(argument, "--dynamic-linker=");
        const bool lanes = strcmp(argument, "--lanes") == 0 || foreign_starts_with(argument, "--lanes=");
        if (linker_options_parse(&driver->linker, argc, argv, &i, arena))
        {
            if (driver->linker.shlib_undefined_given)
            {
                driver->refuse_shlib_undefined = driver->linker.refuse_shlib_undefined;
            }
            driver->version |= driver->linker.version;
            if (driver->linker.build_id_warn)
            {
                driver->linker.build_id_warn = false;
                fprintf(stderr, "link-foreign: warning: unrecognized --build-id style ignored\n");
            }
            if (driver->linker.no_undefined_given)
            {
                driver->no_undefined = driver->linker.no_undefined;
            }
            valid = driver->linker.error == NULL && !driver->linker.resource;
            // As with the input array above, a failed initial path-array reservation returns the usage diagnostic.
            if (!valid && (!driver->linker.resource || driver->linker.paths != NULL))
            {
                linker_options_diagnose(&driver->linker, "link-foreign: ");
            }
        }
        else if (foreign_value)
        {
            inputs[count] = (char*)argument;
            count += 1;
            if (i + 1 < argc)
            {
                i += 1;
                inputs[count] = argv[i];
                count += 1;
            }
        }
        else if (output || interpreter || lanes)
        {
            const char* equals = strchr(argument, '=');
            const char* value = output && argument[0] == '-' && argument[1] == 'o' && argument[2] != 0 ? argument + 2 : equals != 0 ? equals + 1 : 0;
            if (value == 0 && i + 1 < argc)
            {
                i += 1;
                value = argv[i];
            }
            valid = value != 0 && value[0] != 0;
            if (valid && output)
            {
                driver->output = foreign_string(value);
            }
            else if (valid && interpreter)
            {
                driver->interpreter = foreign_string(value);
            }
            else if (valid)
            {
                valid = foreign_driver_count(value, &driver->lanes);
            }
            if (!valid)
            {
                fprintf(stderr, "link-foreign: invalid or missing value for %s\n", given);
            }
        }
        else if (strcmp(argument, "-r") == 0 || strcmp(argument, "--relocatable") == 0)
        {
            driver->relink = true;
        }
        else if (strcmp(argument, "-pie") == 0 || strcmp(argument, "--pie") == 0 || strcmp(argument, "-pic-executable") == 0)
        {
            pie = true;
            no_pie = false;
        }
        else if (strcmp(argument, "-no-pie") == 0 || strcmp(argument, "--no-pie") == 0 || strcmp(argument, "--no-pic-executable") == 0)
        {
            // GNU ld's and lld's: the last of -pie and -no-pie counts.
            pie = false;
            no_pie = true;
        }
        else if (strcmp(argument, "--push-state") == 0 || strcmp(argument, "--pop-state") == 0)
        {
            if (strcmp(argument, "--push-state") == 0)
            {
                state_depth += 1;
            }
            else if (state_depth != 0)
            {
                state_depth -= 1;
            }
            inputs[count] = (char*)argument;
            count += 1;
        }
        else if (strcmp(argument, "-static") == 0)
        {
            static_link = static_link || state_depth == 0;
            inputs[count] = (char*)argument;
            count += 1;
        }
        else if (strcmp(argument, "-shared") == 0 || strcmp(argument, "-Bshareable") == 0)
        {
            shared = true;
        }
        else if (strcmp(argument, "-soname") == 0 || strcmp(argument, "--soname") == 0 || strcmp(argument, "-h") == 0 ||
                 foreign_starts_with(argument, "-soname=") || foreign_starts_with(argument, "--soname=") ||
                 (argument[0] == '-' && argument[1] == 'h' && argument[2] != 0))
        {
            const char* equals = strchr(argument, '=');
            const char* value = argument[1] == 'h' && argument[2] != 0 ? argument + 2 : equals != 0 ? equals + 1 : i + 1 < argc ? argv[++i] : 0;
            valid = value != 0 && value[0] != 0;
            driver->soname = valid ? foreign_string(value) : driver->soname;
            if (!valid)
            {
                fprintf(stderr, "link-foreign: invalid or missing value for %s\n", given);
            }
        }
        else if (strcmp(argument, "--export-dynamic") == 0 || strcmp(argument, "-E") == 0)
        {
            driver->export_dynamic = true;
        }
        else if (strcmp(argument, "-nostdlib") == 0)
        {
            // No default directories here to skip (#5034): search only the line's -L dirs, as given.
        }
        else if (strcmp(argument, "--require-defined") == 0 || foreign_starts_with(argument, "--require-defined="))
        {
            const char* equals = strchr(argument, '=');
            const char* value = equals != 0 ? equals + 1 : i + 1 < argc ? argv[++i] : 0;
            valid = value != 0 && value[0] != 0;
            if (valid && driver->required_count == driver->required_capacity)
            {
                const uint32_t capacity = driver->required_capacity != 0 ? driver->required_capacity * 2 : 16;
                String8* grown = BUSTER_ARENA_PUSH_ARRAY(arena, String8, capacity);
                valid = grown != 0;
                if (valid)
                {
                    if (driver->required_count != 0)
                    {
                        memcpy(grown, driver->required, (uint64_t)driver->required_count * sizeof(String8));
                    }
                    driver->required = grown;
                    driver->required_capacity = capacity;
                }
            }
            if (valid)
            {
                driver->required[driver->required_count++] = foreign_string(value);
            }
            if (!valid)
            {
                fprintf(stderr, "link-foreign: invalid or missing value for %s\n", argument);
            }
        }
        else if (strcmp(argument, "--export-dynamic-symbol") == 0 || strcmp(argument, "-export-dynamic-symbol") == 0 ||
                 foreign_starts_with(argument, "--export-dynamic-symbol=") || foreign_starts_with(argument, "-export-dynamic-symbol="))
        {
            // One named symbol exported as --dynamic-list exports it (#5051; Go's cgo link passes three per link).
            const char* equals = strchr(argument, '=');
            const char* value = equals != 0 ? equals + 1 : i + 1 < argc ? argv[++i] : 0;
            valid = value != 0 && value[0] != 0;
            if (valid)
            {
                valid = foreign_driver_add_dynamic_name(driver, foreign_string(value), arena);
            }
            if (!valid)
            {
                fprintf(stderr, "link-foreign: invalid or missing value for %s\n", argument);
            }
        }
        else if (strcmp(argument, "--export-dynamic-symbol-list") == 0 || strcmp(argument, "-export-dynamic-symbol-list") == 0 ||
                 foreign_starts_with(argument, "--export-dynamic-symbol-list=") || foreign_starts_with(argument, "-export-dynamic-symbol-list="))
        {
            const char* equals = strchr(argument, '=');
            const char* value = equals != 0 ? equals + 1 : i + 1 < argc ? argv[++i] : 0;
            valid = value != 0 && value[0] != 0;
            if (valid)
            {
                valid = foreign_driver_dynamic_list(driver, value, arena);
            }
            if (!valid)
            {
                fprintf(stderr, "link-foreign: invalid or missing value for %s\n", argument);
            }
        }
        else if (strcmp(argument, "--sysroot") == 0 || foreign_starts_with(argument, "--sysroot="))
        {
            const char* equals = strchr(argument, '=');
            const char* value = equals != 0 ? equals + 1 : i + 1 < argc ? argv[++i] : 0;
            valid = value != 0 && value[0] != 0;
            if (valid)
            {
                driver->sysroot = foreign_string(value);
            }
            else
            {
                fprintf(stderr, "link-foreign: invalid or missing value for %s\n", given);
            }
        }
        else if (strcmp(argument, "--print-map") == 0)
        {
            driver->print_map = true;
        }
        else if (strcmp(argument, "--cref") == 0)
        {
            driver->cref = true;
        }
        else if (strcmp(argument, "-Map") == 0 || strcmp(argument, "--Map") == 0 || foreign_starts_with(argument, "-Map=") ||
                 foreign_starts_with(argument, "--Map=") || (argument[0] == '-' && argument[1] == 'M' && argument[2] == 'a' && argument[3] == 'p' &&
                                                            argument[4] != 0))
        {
            const char* equals = strchr(argument, '=');
            const char* value = equals != 0                                    ? equals + 1 :
                                strcmp(argument, "-Map") == 0 || strcmp(argument, "--Map") == 0 ? (i + 1 < argc ? argv[++i] : 0) :
                                                                                                 argument + 4;
            valid = value != 0 && value[0] != 0;
            if (valid)
            {
                driver->map_path = value;
            }
            else
            {
                fprintf(stderr, "link-foreign: invalid or missing value for %s\n", argument);
            }
        }
        else if (strcmp(argument, "--version-script") == 0 || foreign_starts_with(argument, "--version-script="))
        {
            const char* equals = strchr(argument, '=');
            const char* value = equals != 0 ? equals + 1 : i + 1 < argc ? argv[++i] : 0;
            valid = value != 0 && value[0] != 0;
            if (valid)
            {
                valid = foreign_driver_version_script(driver, value, arena);
            }
            else
            {
                fprintf(stderr, "link-foreign: invalid or missing value for %s\n", given);
            }
        }
        else if (strcmp(argument, "--defsym") == 0 || foreign_starts_with(argument, "--defsym="))
        {
            // --defsym=SYMBOL=EXPR (#5034, #5036): a constant expression, a symbol name (with one signed
            // constant) the definition aliases, or a section expression valued after layout.
            const char* equals = strchr(argument, '=');
            const char* text = equals != 0 ? equals + 1 : i + 1 < argc ? argv[++i] : 0;
            const char* split = text != 0 ? strchr(text, '=') : 0;
            ForeignDefsym parsed = { .name = { .pointer = (char*)text, .length = split != NULL ? (uint32_t)(split - text) : 0 } };
            valid = split != NULL && split != text &&
                    foreign_driver_defsym_value(driver, (String8){ .pointer = (char*)split + 1, .length = (uint32_t)strlen(split + 1) }, &parsed);
            if (valid && driver->defsym_count == driver->defsym_capacity)
            {
                const uint32_t capacity = driver->defsym_capacity != 0 ? driver->defsym_capacity * 2 : 8;
                ForeignDefsym* grown = BUSTER_ARENA_PUSH_ARRAY(arena, ForeignDefsym, capacity);
                valid = grown != 0;
                if (valid)
                {
                    if (driver->defsym_count != 0)
                    {
                        memcpy(grown, driver->defsyms, (uint64_t)driver->defsym_count * sizeof(ForeignDefsym));
                    }
                    driver->defsyms = grown;
                    driver->defsym_capacity = capacity;
                }
            }
            if (valid)
            {
                driver->defsyms[driver->defsym_count++] = parsed;
            }
            else
            {
                fprintf(stderr, "link-foreign: unsupported --defsym '%s': SYMBOL=number, SYMBOL=symbol or SYMBOL=expression is taken\n",
                        text != NULL ? text : "");
            }
        }
        else if (strcmp(argument, "--wrap") == 0 || foreign_starts_with(argument, "--wrap="))
        {
            // --wrap=SYM (#5034): collected here, handed to the command once its arguments are read (the
            // resolver renames undefined references to it, foreign_wrap_name).
            const char* equals = strchr(argument, '=');
            const char* value = equals != 0 ? equals + 1 : i + 1 < argc ? argv[++i] : 0;
            valid = value != 0 && value[0] != 0;
            if (valid && driver->wrap_count == driver->wrap_capacity)
            {
                const uint32_t capacity = driver->wrap_capacity != 0 ? driver->wrap_capacity * 2 : 8;
                String8* grown = BUSTER_ARENA_PUSH_ARRAY(arena, String8, capacity);
                valid = grown != 0;
                if (valid)
                {
                    if (driver->wrap_count != 0)
                    {
                        memcpy(grown, driver->wrap, (uint64_t)driver->wrap_count * sizeof(String8));
                    }
                    driver->wrap = grown;
                    driver->wrap_capacity = capacity;
                }
            }
            if (valid)
            {
                driver->wrap[driver->wrap_count++] = (String8){ .pointer = (char*)value, .length = strlen(value) };
            }
            else
            {
                fprintf(stderr, "link-foreign: invalid or missing value for %s\n", argument);
            }
        }
        else if (strcmp(argument, "--require-defined") == 0 || foreign_starts_with(argument, "--require-defined="))
        {
            const char* equals = strchr(argument, '=');
            const char* value = equals != 0 ? equals + 1 : i + 1 < argc ? argv[++i] : 0;
            valid = value != 0 && value[0] != 0;
            if (valid && driver->require_defined_count == driver->require_defined_capacity)
            {
                const uint32_t capacity = driver->require_defined_capacity != 0 ? driver->require_defined_capacity * 2 : 8;
                String8* grown = BUSTER_ARENA_PUSH_ARRAY(arena, String8, capacity);
                valid = grown != 0;
                if (valid)
                {
                    if (driver->require_defined_count != 0)
                    {
                        memcpy(grown, driver->require_defined, (uint64_t)driver->require_defined_count * sizeof(String8));
                    }
                    driver->require_defined = grown;
                    driver->require_defined_capacity = capacity;
                }
            }
            if (valid)
            {
                driver->require_defined[driver->require_defined_count++] = foreign_string(value);
            }
            else
            {
                fprintf(stderr, "link-foreign: invalid or missing value for %s\n", argument);
            }
        }
        else if (strcmp(argument, "--undefined-version") == 0)
        {
            // Accepted without effect (#5034): GNU ld takes it for lld compatibility; undefined version
            // references are already left to the loader here unless --no-undefined-version asked otherwise.
        }
        else if (strcmp(argument, "--ld-generated-unwind-info") == 0 || strcmp(argument, "--no-ld-generated-unwind-info") == 0)
        {
            // Accepted without effect: the kernel's compressed-vmlinux link spells it, and this linker
            // generates no unwind info of its own for the flag to suppress or keep.
        }
        else if (strcmp(argument, "--no-undefined-version") == 0)
        {
            // Undefined version needs are refused, with the needed libraries' references (#5034).
            driver->refuse_shlib_undefined = true;
        }
        else if (strcmp(argument, "--dynamic-list") == 0 || foreign_starts_with(argument, "--dynamic-list="))
        {
            const char* equals = strchr(argument, '=');
            const char* value = equals != 0 ? equals + 1 : i + 1 < argc ? argv[++i] : 0;
            valid = value != 0 && value[0] != 0;
            if (valid)
            {
                valid = foreign_driver_dynamic_list(driver, value, arena);
            }
            else
            {
                fprintf(stderr, "link-foreign: invalid or missing value for %s\n", given);
            }
        }
        else if (strcmp(argument, "--image-base") == 0 || foreign_starts_with(argument, "--image-base="))
        {
            const char* equals = strchr(argument, '=');
            const char* value = equals != 0 ? equals + 1 : i + 1 < argc ? argv[++i] : 0;
            char* end = 0;
            const uint64_t parsed = value != 0 ? strtoull(value, &end, 0) : 0;
            valid = value != 0 && end != value && *end == 0;
            if (valid)
            {
                driver->image_base = parsed;
                driver->has_image_base = true;
            }
            else
            {
                fprintf(stderr, "link-foreign: invalid or missing value for %s\n", argument);
            }
        }
        else if (foreign_starts_with(argument, "-Ttext") || foreign_starts_with(argument, "-Tdata") || foreign_starts_with(argument, "-Tbss"))
        {
            // -Tdata/-Tbss/-Ttext-segment: the fixed layout packs its segments; a named section's address is a
            // linker script's to give (these spellings refuse by name rather than as an invalid input option,
            // #5034). Plain -Ttext is taken above by linker_options_parse.
            fprintf(stderr, "link-foreign: %s sets a section address, which the fixed layout cannot honour: use --image-base=ADDR to move the image, or --script for named sections\n", argument);
            valid = false;
        }
        else if (strcmp(argument, "--script") == 0 || strcmp(argument, "-T") == 0 || foreign_starts_with(argument, "--script=") ||
                 (argument[0] == '-' && argument[1] == 'T' && argument[2] != 0 && strncmp(argument + 2, "text", 4) != 0 &&
                  strncmp(argument + 2, "data", 4) != 0 && strncmp(argument + 2, "bss", 3) != 0))
        {
            const char* value = NULL;
            const char* equals = strchr(argument, '=');
            if (equals != 0)
            {
                value = equals + 1;
            }
            else if (argument[1] == 'T' && argument[2] != 0)
            {
                value = argument + 2;
            }
            else if (i + 1 < argc)
            {
                value = argv[++i];
            }
            valid = value != 0 && value[0] != 0;
            if (valid)
            {
                valid = foreign_driver_script(driver, value, arena);
            }
            else
            {
                fprintf(stderr, "link-foreign: invalid or missing value for %s\n", given);
            }
        }
        else if (strcmp(argument, "--no-undefined") == 0)
        {
            // The own-references check (#5043), not the needed-libraries one below.
            driver->no_undefined = true;
        }
        else if (strcmp(argument, "--no-allow-shlib-undefined") == 0)
        {
            driver->refuse_shlib_undefined = true;
        }
        else if (strcmp(argument, "--allow-shlib-undefined") == 0)
        {
            driver->refuse_shlib_undefined = false;
        }
        else if (strcmp(argument, "--no-dynamic-linker") == 0)
        {
            // A static PIE's, which has no interpreter whatever this says.
            no_interpreter = true;
        }
        else if (strcmp(argument, "--startup-applies-irelative") == 0)
        {
            driver->startup_irelative = true;
        }
        else if (strcmp(argument, "--gc-sections") == 0 || strcmp(argument, "--no-gc-sections") == 0)
        {
            driver->gc = strcmp(argument, "--gc-sections") == 0;
        }
        else if (strcmp(argument, "--merge-strings") == 0 || strcmp(argument, "--no-merge-strings") == 0)
        {
            driver->merge_strings = strcmp(argument, "--merge-strings") == 0;
        }
        else if (strcmp(argument, "--merge-debug-strings") == 0 || strcmp(argument, "--no-merge-debug-strings") == 0)
        {
            driver->concatenate_debug_strings = strcmp(argument, "--no-merge-debug-strings") == 0;
        }
        else if (strcmp(argument, "--dedup-unwind") == 0 || strcmp(argument, "--no-dedup-unwind") == 0)
        {
            driver->dedup_unwind = strcmp(argument, "--dedup-unwind") == 0;
        }
        else if (strcmp(argument, "--incremental") == 0 || strcmp(argument, "--no-incremental") == 0)
        {
            driver->incremental = strcmp(argument, "--incremental") == 0;
        }
        else if (strcmp(argument, "-melf_x86_64") == 0 || strcmp(argument, "-melf_i386") == 0)
        {
            // The supported emulations, also spelled -m <emulation>; the last counts.
            driver->elf32 = strcmp(argument, "-melf_i386") == 0;
        }
        else if (strcmp(argument, "-m") == 0 && i + 1 < argc)
        {
            i += 1;
            const char* keyword = argv[i];
            valid = strcmp(keyword, "elf_x86_64") == 0 || strcmp(keyword, "elf_i386") == 0;
            if (!valid)
            {
                fprintf(stderr, "link-foreign: unsupported option: %s %s\n", argument, keyword);
            }
            else
            {
                driver->elf32 = strcmp(keyword, "elf_i386") == 0;
            }
        }
        else if (strcmp(argument, "-s") == 0 || strcmp(argument, "--strip-all") == 0)
        {
            driver->strip_all = true;
        }
        else if (strcmp(argument, "-S") == 0 || strcmp(argument, "--strip-debug") == 0)
        {
            driver->strip_debug = true;
        }
        else if (strcmp(argument, "--time") == 0)
        {
            driver->time = true;
        }
        else if (strcmp(argument, "-plugin-opt") == 0 || strcmp(argument, "--plugin-opt") == 0 ||
                 foreign_starts_with(argument, "-plugin-opt=") || foreign_starts_with(argument, "--plugin-opt="))
        {
            // GCC's collect2 passes the LTO wrapper's and the linker's options through it. Without an input that needs
            // the plugin they change nothing, and an input that needs it is refused by name.
            const char* equals = strchr(argument, '=');
            const char* value = equals != 0 ? equals + 1 : i + 1 < argc ? argv[++i] : 0;
            valid = value != 0 && value[0] != 0;
            if (!valid)
            {
                fprintf(stderr, "link-foreign: invalid or missing value for %s\n", given);
            }
        }
        else if (strcmp(argument, "-plugin") == 0 || strcmp(argument, "--plugin") == 0 ||
                 foreign_starts_with(argument, "-plugin=") || foreign_starts_with(argument, "--plugin="))
        {
            const char* equals = strchr(argument, '=');
            const char* value = equals != 0 ? equals + 1 : i + 1 < argc ? argv[++i] : 0;
            valid = value != 0 && value[0] != 0;
            if (valid && !foreign_driver_lto_plugin(value))
            {
                valid = false;
                fprintf(stderr, "link-foreign: unsupported plugin: %s (only GCC's liblto_plugin.so or LLVM's LLVMgold.so is taken, "
                                "and its LTO transformations aren't run)\n",
                        value);
            }
            else if (!valid)
            {
                fprintf(stderr, "link-foreign: invalid or missing value for %s\n", given);
            }
        }
        else if (strcmp(argument, "--help") == 0)
        {
            driver->help = true;
        }
        else
        {
            inputs[count] = (char*)argument;
            count += 1;
        }
    }
    if (valid)
    {
        valid = linker_options_finish(&driver->linker, arena);
        if (!valid)
        {
            linker_options_diagnose(&driver->linker, "link-foreign: ");
        }
    }
    if (driver->linker.entry.pointer != NULL)
    {
        driver->entry = driver->linker.entry;
        driver->entry_given = true;
    }
    // With neither -static nor -pie, a line naming a dynamic linker or linking a shared library is a dynamic
    // position-dependent executable, as GNU ld's default makes the gcc/clang -no-pie lines (#5050).
    driver->kind = shared                    ? RUNTIME_KIND_SHARED
                   : pie && (static_link || no_interpreter) ? RUNTIME_KIND_STATIC_PIE
                   : pie                     ? RUNTIME_KIND_DYNAMIC
                   : no_pie && !static_link  ? RUNTIME_KIND_NO_PIE
                   : !static_link && !no_interpreter && (driver->interpreter.length != 0 || foreign_driver_links_shared(inputs, count))
                                             ? RUNTIME_KIND_NO_PIE
                                             : RUNTIME_KIND_STATIC;
    if (driver->kind == RUNTIME_KIND_DYNAMIC && driver->has_image_base)
    {
        // A PIE given a nonzero image base is an executable at that base, as GNU ld writes it ET_EXEC (#5034).
        const uint64_t alignment = driver->linker.max_page_size != 0 ? driver->linker.max_page_size : 0x1000;
        if ((driver->image_base & ~(alignment - 1)) != 0)
        {
            driver->kind = RUNTIME_KIND_NO_PIE;
        }
    }
    if (valid && driver->linker.has_text_base)
    {
        // -Ttext (#5034): the layout derives the image base so .text begins at text_base. A shared library's
        // and a static PIE's images load at base 0/anywhere by relocation, and a scripted layout places its own
        // sections, so those refuse it by name; a PIE at a nonzero text address is an executable there, as
        // --image-base above makes it. The address must be page-aligned (the segment starts on a page).
        const uint64_t alignment = driver->linker.max_page_size != 0 ? driver->linker.max_page_size : 0x1000;
        if (driver->kind == RUNTIME_KIND_SHARED || driver->kind == RUNTIME_KIND_STATIC_PIE || driver->script != NULL)
        {
            fprintf(stderr, "link-foreign: -Ttext is taken only for a position-dependent executable, not with a shared library, a static PIE or a linker script\n");
            valid = false;
        }
        else if ((driver->linker.text_base & (alignment - 1)) != 0)
        {
            fprintf(stderr, "link-foreign: -Ttext address %#lx is not page aligned\n", (unsigned long)driver->linker.text_base);
            valid = false;
        }
        else if (driver->kind == RUNTIME_KIND_DYNAMIC && driver->linker.text_base == 0)
        {
            fprintf(stderr, "link-foreign: -Ttext=0 is taken only for a position-dependent executable, not a PIE\n");
            valid = false;
        }
        else if (driver->kind == RUNTIME_KIND_DYNAMIC)
        {
            driver->kind = RUNTIME_KIND_NO_PIE;
        }
    }
    if (valid && runtime_kind_is_static(driver->kind) && driver->linker.runpath.pointer != NULL)
    {
        fprintf(stderr, "link-foreign: runtime search paths require dynamic output\n");
        valid = false;
    }
    // A script lays out a static image: a static executable's, or a static PIE's (the kernel's compressed
    // vmlinux is -pie --no-dynamic-linker with a script and no dynamic segment).
    if (valid && driver->script != NULL && driver->kind != RUNTIME_KIND_STATIC && driver->kind != RUNTIME_KIND_STATIC_PIE && driver->kind != RUNTIME_KIND_SHARED)
    {
        fprintf(stderr, "link-foreign: a linker script is taken only for a static executable\n");
        valid = false;
    }
    // The kind is the relink's own (SHARED at build): -r with -pie/-shared/-dynamic-linker spelling is still -r.
    if (valid && driver->relink && driver->elf32)
    {
        fprintf(stderr, "link-foreign: -r is not taken with -m elf_i386 (the relink writer is ELF64)\n");
        valid = false;
    }
    if (valid && driver->relink &&
        (driver->gc || driver->dedup_unwind || driver->merge_strings || driver->incremental || driver->strip_all || driver->strip_debug))
    {
        fprintf(stderr, "link-foreign: -r is not taken with --gc-sections, --dedup-unwind, --merge-strings, stripping or an incremental link\n");
        valid = false;
    }
    if (valid && driver->script != NULL && driver->gc)
    {
        fprintf(stderr, "link-foreign: a linker script is not taken with --gc-sections\n");
        valid = false;
    }
    if (valid && driver->script != NULL && !driver->entry_given && driver->script->entry.length != 0)
    {
        driver->entry = driver->script->entry;
    }
    // GNU ld takes -shared with -static as a library that links no shared library; lld and this command refuse it, and
    // --no-dynamic-linker without -static, a dynamic executable without an interpreter.
    if (valid && ((shared && (static_link || pie)) || (no_interpreter && driver->kind != RUNTIME_KIND_STATIC_PIE)))
    {
        fprintf(stderr, "link-foreign: unsupported combination of -shared, -static, -pie, -no-pie and --no-dynamic-linker\n");
        valid = false;
    }
    if (valid && !driver->help)
    {
        inputs[0] = runtime_kind_is_static(driver->kind) ? (char*)"-Bstatic" : (char*)"-Bdynamic";
        const ForeignFailure failure = foreign_arguments(&driver->command, (int)count, inputs, arena);
        driver->command.sysroot = driver->sysroot;
        driver->command.defsyms = driver->defsyms;
        driver->command.defsym_count = driver->defsym_count;
        driver->command.wrap = driver->wrap;
        driver->command.wrap_count = driver->wrap_count;
        valid = failure.error == FOREIGN_ERROR_NONE && driver->command.argument_count != 0 && driver->entry.length <= UINT32_MAX;
        driver->command.elf32 = driver->elf32;
        if (valid && driver->refuse_shlib_undefined)
        {
            driver->command.library_versions = true;
            driver->command.output_shared = driver->kind == RUNTIME_KIND_SHARED;
            driver->command.refuse_shlib_undefined = true;
            driver->command.runpath = driver->linker.runpath;
            driver->command.rpath_link = driver->linker.rpath_link;
        }
        if (failure.error == FOREIGN_ERROR_ARGUMENTS)
        {
            fprintf(stderr, "link-foreign: invalid input option: %s\n", inputs[failure.argument]);
        }
        // A shared library without -e keeps the default entry name: foreign_driver_entry reads it only when a
        // kept definition gives _start an atom, as GNU ld's default ENTRY does (the loader's own image needs it).
        if (valid && (driver->require_defined_count != 0 || driver->defsym_count != 0))
        {
            // --require-defined's names are command references (they pull archive members, as -u's do), and
            // so are --defsym's (#5034): an unreferenced defsym still defines its absolute symbol in every
            // output kind, as GNU ld's does. foreign_arguments reserved only the entry's slot, so the array
            // grows by the names here.
            String8* grown = BUSTER_ARENA_PUSH_ARRAY(arena, String8, driver->command.undefined_count + driver->require_defined_count + driver->defsym_count + 1);
            valid = grown != 0;
            if (valid)
            {
                if (driver->command.undefined_count != 0)
                {
                    memcpy(grown, driver->command.undefined, (uint64_t)driver->command.undefined_count * sizeof(String8));
                }
                if (driver->require_defined_count != 0)
                {
                    memcpy(grown + driver->command.undefined_count, driver->require_defined, (uint64_t)driver->require_defined_count * sizeof(String8));
                }
                for (uint32_t d = 0; d < driver->defsym_count; d += 1)
                {
                    grown[driver->command.undefined_count + driver->require_defined_count + d] = driver->defsyms[d].name;
                }
                driver->command.undefined = grown;
                driver->command.undefined_count += driver->require_defined_count + driver->defsym_count;
            }
        }
        // The shared default entry is no forced reference: under -z defs an undefined _start there is no error,
        // and a defined one (the loader's own) is a regular definition already.
        if (valid && driver->entry.length != 0 && (driver->entry_given || driver->kind != RUNTIME_KIND_SHARED) &&
            !foreign_driver_entry_is_number(driver, NULL))
        {
            // foreign_arguments reserves count + 1 entries, leaving room for the entry's forced reference.
            driver->command.undefined[driver->command.undefined_count] = driver->entry;
            driver->command.undefined_count += 1;
        }
    }
    return valid;
}
#endif

// Whether the -e text is a numeric entry address rather than a symbol name (#5034).
static bool foreign_driver_entry_is_number(const ForeignDriver* driver, uint64_t* address)
{
    bool result = false;
    if (driver->entry_given && driver->entry.length != 0)
    {
        char* end = NULL;
        const uint64_t value = strtoull(driver->entry.pointer, &end, 0);
        result = end != driver->entry.pointer && end != NULL && (uint64_t)(end - driver->entry.pointer) == driver->entry.length;
        if (result && address != NULL)
        {
            *address = value;
        }
    }
    return result;
}

// The link symbol named `bytes` (by content), or 0: link_add_name_hashed never deduplicates, so callers
// that intern a name the conversion may already have placed must look it up by content first.
static SymbolId foreign_driver_find_symbol(const Link* link, const uint8_t* bytes, uint32_t length)
{
    SymbolId result = 0;
    const uint64_t hash = link_hash(bytes, length);
    for (SymbolId symbol = 1; result == 0 && symbol < link->symbols.count; symbol += 1)
    {
        const NameId named = link->symbols.name[symbol];
        if (named != 0 && link->names.hash[named] == hash && link->names.length[named] == length &&
            memcmp(link->names.bytes[named], bytes, length) == 0)
        {
            result = symbol;
        }
    }
    return result;
}

// One definition to value after layout (#5036), appended in materialization order.
static bool foreign_driver_deferred_add(ForeignLink* converted, Arena* arena, SymbolId symbol, String8 name, String8 expr)
{
    bool ok = true;
    if (symbol != 0 && expr.length != 0)
    {
        if (converted->deferred_count == converted->deferred_capacity)
        {
            const uint32_t capacity = converted->deferred_capacity != 0 ? converted->deferred_capacity * 2 : 8;
            ForeignDeferredAssignment* grown = BUSTER_ARENA_PUSH_ARRAY(arena, ForeignDeferredAssignment, capacity);
            ok = grown != 0;
            if (ok)
            {
                if (converted->deferred_count != 0)
                {
                    memcpy(grown, converted->deferred, (uint64_t)converted->deferred_count * sizeof(ForeignDeferredAssignment));
                }
                converted->deferred = grown;
                converted->deferred_capacity = capacity;
            }
        }
        if (ok)
        {
            converted->deferred[converted->deferred_count++] = (ForeignDeferredAssignment){ .symbol = symbol, .name = name, .expr = expr };
        }
    }
    return ok;
}

// --defsym definitions no input referenced still stand as symbols (GNU ld emits them): numeric ones absolute,
// alias ones at their target's place. Referenced ones were decided during conversion. Section expressions
// (referenced or not) stand absolute at 0 here and are valued after layout by the writer's capture (#5036).
static bool foreign_driver_defsyms_materialize(const ForeignDriver* driver, const Foreign* foreign, ForeignLink* converted, Arena* arena)
{
    Link* link = &converted->link;
    // The conversion's section expressions, by their link symbols (#5036); the loops below add the
    // unreferenced ones the same way.
    if (converted->deferred_exprs != 0)
    {
        for (uint32_t n = 0; n < foreign->names.count; n += 1)
        {
            const String8 expr = converted->deferred_exprs[n];
            const SymbolId symbol = expr.length != 0 ? converted->names[n] : 0;
            if (symbol != 0 && symbol < link->symbols.count)
            {
                const NameId named = link->symbols.name[symbol];
                const String8 text = named != 0 && named < link->names.count
                    ? (String8){ .pointer = (char*)link->names.bytes[named], .length = link->names.length[named] }
                    : (String8){ 0 };
                if (!foreign_driver_deferred_add(converted, arena, symbol, text, expr))
                {
                    return false;
                }
            }
        }
    }
    for (uint32_t d = 0; d < driver->defsym_count; d += 1)
    {
        const ForeignDefsym* defsym = &driver->defsyms[d];
        bool exists = foreign_driver_find_symbol(link, (const uint8_t*)defsym->name.pointer, defsym->name.length) != 0;
        const NameId named =
            exists ? 0 : link_add_name_hashed(link, (const uint8_t*)defsym->name.pointer, defsym->name.length,
                                              link_hash((const uint8_t*)defsym->name.pointer, defsym->name.length));
        if (exists || named == 0)
        {
            continue;
        }
        uint64_t value = defsym->value;
        AtomId atom = 0;
        uint64_t size = 0;
        uint8_t source = BUSTER_LINK_SOURCE_ABSOLUTE;
        bool usable = defsym->numeric;
        if (!usable)
        {
            const ForeignDefsym* at = defsym;
            String8 target_text = at->expr;
            uint32_t hops = 0;
            while (!at->numeric && hops <= driver->defsym_count)
            {
                const ForeignDefsym* next = NULL;
                for (uint32_t q = driver->defsym_count; q != 0 && next == NULL; q -= 1)
                {
                    if (driver->defsyms[q - 1].name.length == target_text.length &&
                        memcmp(driver->defsyms[q - 1].name.pointer, target_text.pointer, target_text.length) == 0)
                    {
                        next = &driver->defsyms[q - 1];
                    }
                }
                if (next == NULL)
                {
                    break;
                }
                at = next;
                target_text = at->expr;
                hops += 1;
            }
            if (at->numeric && hops <= driver->defsym_count)
            {
                value = at->value + (uint64_t)defsym->addend;
                usable = true;
            }
            else if (hops <= driver->defsym_count)
            {
                const uint32_t target_named = foreign_find_name(foreign, (const uint8_t*)target_text.pointer, target_text.length,
                                                                link_hash((const uint8_t*)target_text.pointer, target_text.length));
                const SymbolId target = target_named != 0 ? converted->names[target_named - 1] : 0;
                if (target != 0 && target < link->symbols.count)
                {
                    value = link->symbols.value[target] + (uint64_t)defsym->addend;
                    size = link->symbols.size[target];
                    atom = link->symbols.atom[target];
                    source = link->symbols.source[target] == BUSTER_LINK_SOURCE_ABSOLUTE ? BUSTER_LINK_SOURCE_ABSOLUTE
                                                                                         : BUSTER_LINK_SOURCE_FOREIGN_OBJECT;
                    usable = true;
                }
            }
        }
        if (usable)
        {
            const SymbolId added = link_add_symbol(link, named, atom, value, size, BUSTER_LINK_SYMBOL_GLOBAL | BUSTER_LINK_SYMBOL_NOTYPE, source);
            if (defsym->section_expr && !foreign_driver_deferred_add(converted, arena, added, defsym->name, defsym->expr))
            {
                return false;
            }
        }
        else
        {
            // GNU ld refuses an alias whose target the link does not define, referenced or not.
            const ForeignDefsym* at = defsym;
            String8 target_text = at->expr;
            uint32_t hops = 0;
            while (!at->numeric && hops <= driver->defsym_count)
            {
                const ForeignDefsym* next = NULL;
                for (uint32_t q = driver->defsym_count; q != 0 && next == NULL; q -= 1)
                {
                    if (driver->defsyms[q - 1].name.length == target_text.length &&
                        memcmp(driver->defsyms[q - 1].name.pointer, target_text.pointer, target_text.length) == 0)
                    {
                        next = &driver->defsyms[q - 1];
                    }
                }
                if (next == NULL)
                {
                    break;
                }
                at = next;
                target_text = at->expr;
                hops += 1;
            }
            fprintf(stderr, "link-foreign: --defsym: %s: undefined symbol `%.*s' referenced in expression\n",
                    hops > driver->defsym_count ? "cyclic" : "unsupported", (int)target_text.length, target_text.pointer);
            return false;
        }
    }
    // Unreferenced plain (or HIDDEN) implicit-script assignments stand as symbols too, as GNU ld emits them
    // (a PROVIDE's does not, unreferenced); an INCLUDEd script's assignments arrive here merged (#5036).
    for (uint32_t a = 0; a < foreign->script_assignment_count; a += 1)
    {
        const ImportScriptAssignment* assignment = &foreign->script_assignments[a];
        if (assignment->provide || assignment->name.length == 0 ||
            foreign_driver_find_symbol(link, (const uint8_t*)assignment->name.pointer, assignment->name.length) != 0)
        {
            continue;
        }
        uint64_t value = assignment->value;
        AtomId atom = 0;
        uint64_t size = 0;
        uint8_t source = BUSTER_LINK_SOURCE_ABSOLUTE;
        bool usable = assignment->expr.length == 0 || assignment->section_expr;
        if (!usable)
        {
            const uint32_t target_named = foreign_find_name(foreign, (const uint8_t*)assignment->expr.pointer, assignment->expr.length,
                                                            link_hash((const uint8_t*)assignment->expr.pointer, assignment->expr.length));
            const SymbolId target = target_named != 0 ? converted->names[target_named - 1] : 0;
            if (target != 0 && target < link->symbols.count)
            {
                value = link->symbols.value[target] + (uint64_t)assignment->addend;
                size = link->symbols.size[target];
                atom = link->symbols.atom[target];
                source = link->symbols.source[target] == BUSTER_LINK_SOURCE_ABSOLUTE ? BUSTER_LINK_SOURCE_ABSOLUTE
                                                                                     : BUSTER_LINK_SOURCE_FOREIGN_OBJECT;
                usable = true;
            }
        }
        if (usable)
        {
            const NameId named = link_add_name_hashed(link, (const uint8_t*)assignment->name.pointer, assignment->name.length,
                                                      link_hash((const uint8_t*)assignment->name.pointer, assignment->name.length));
            if (named != 0)
            {
                const uint16_t flags = (uint16_t)((assignment->hidden ? BUSTER_LINK_SYMBOL_LOCAL : BUSTER_LINK_SYMBOL_GLOBAL) |
                                                  BUSTER_LINK_SYMBOL_NOTYPE);
                const SymbolId added = link_add_symbol(link, named, atom, value, size, flags, source);
                if (assignment->section_expr && !foreign_driver_deferred_add(converted, arena, added, assignment->name, assignment->expr))
                {
                    return false;
                }
            }
        }
    }
    return true;
}

static SymbolId foreign_driver_entry(const ForeignDriver* driver, const Foreign* foreign, const ForeignLink* converted)
{
    const uint64_t hash = link_hash((const uint8_t*)driver->entry.pointer, driver->entry.length);
    const uint32_t name = driver->entry.length != 0 ? foreign_find_name(foreign, (const uint8_t*)driver->entry.pointer, (uint32_t)driver->entry.length, hash) : 0;
    SymbolId symbol = name != 0 ? converted->names[name - 1] : 0;
    if (symbol == 0 && driver->entry_given && driver->entry.length != 0)
    {
        // -e ADDRESS (#5034): a numeric entry point is an absolute symbol at that address, created here.
        char* end = NULL;
        const uint64_t address = strtoull(driver->entry.pointer, &end, 0);
        if (end != driver->entry.pointer && end != NULL && (uint64_t)(end - driver->entry.pointer) == driver->entry.length)
        {
            Link* link = (Link*)&converted->link;
            symbol = foreign_driver_find_symbol(link, (const uint8_t*)driver->entry.pointer, (uint32_t)driver->entry.length);
            if (symbol == 0)
            {
                const NameId named = link_add_name_hashed(link, (const uint8_t*)driver->entry.pointer, (uint32_t)driver->entry.length, hash);
                if (named != 0)
                {
                    symbol = link_add_symbol(link, named, 0, address, 0, BUSTER_LINK_SYMBOL_GLOBAL | BUSTER_LINK_SYMBOL_NOTYPE,
                                             BUSTER_LINK_SOURCE_ABSOLUTE);
                }
            }
        }
    }
    // A shared library without -e takes the default entry only where a kept definition gives it an atom; an
    // undefined _start there is no entry point, as it was when the name was cleared outright.
    const bool shared_default = driver->kind == RUNTIME_KIND_SHARED && !driver->entry_given;
    return shared_default && (symbol == 0 || symbol >= converted->link.symbols.count || converted->link.symbols.atom[symbol] == 0) ? 0 : symbol;
}

// A shared library's reference or version that the resolution refuses (#1590, #2910), worded as the deleted C driver
// worded it: a needed library's unresolved reference, with its version if any, as GNU ld
// words it, and a version a loaded library needs of another that that one doesn't define, as glibc's loader words it;
// each library by its path, one that GNU ld's DT_NEEDED search loads off the line (Foreign.searched, #4325) by the path
// it was found at.
static void foreign_driver_version_error(const Foreign* foreign)
{
    const ForeignFailure* failure = &foreign->failure;
    const bool searched = failure->library >= foreign->library_count;
    const ForeignLibrary* library = searched ? &foreign->searched[failure->library - foreign->library_count] : &foreign->libraries[failure->library];
    const String8 path = searched ? foreign->searched_paths[failure->library - foreign->library_count] : foreign->inputs[library->input].path;
    if (failure->error == FOREIGN_ERROR_LIBRARY_UNDEFINED)
    {
        const ImportReferences* references = &library->library.references;
        const String8 version = library->versions.reference_versions[failure->reference];
        fprintf(stderr, "link-foreign: %.*s: undefined reference to '%.*s", (int)path.length, path.pointer, (int)references->length[failure->reference],
                (const char*)references->name[failure->reference]);
        if (version.length != 0)
        {
            fprintf(stderr, "@%.*s", (int)version.length, version.pointer);
        }
        fprintf(stderr, "'\n");
    }
    else
    {
        const RuntimeVersionNeeds* needs = &library->versions.needs;
        const String8 provider = foreign->inputs[foreign->libraries[failure->provider].input].path;
        const String8 version = needs->name[failure->reference];
        fprintf(stderr, "link-foreign: %.*s: version '%.*s' not found (required by %.*s)\n", (int)provider.length, provider.pointer, (int)version.length, version.pointer,
                (int)path.length, path.pointer);
    }
}

// Whether every --require-defined name is defined by the converted link (#5034), naming each that is not.
static bool foreign_driver_require_defined(const ForeignDriver* driver, const ForeignLink* converted)
{
    bool result = true;
    const Link* const link = &converted->link;
    for (uint32_t i = 0; i < driver->required_count; i += 1)
    {
        const String8 wanted = driver->required[i];
        bool defined = false;
        for (uint32_t d = 0; converted->script != 0 && d < converted->script->defined_count && !defined; d += 1)
        {
            defined = converted->script->defined[d].length == wanted.length &&
                      memcmp(converted->script->defined[d].pointer, wanted.pointer, wanted.length) == 0;
        }
        for (SymbolId s = 1; s < link->symbols.count && !defined; s += 1)
        {
            const NameId named = link->symbols.name[s];
            defined = named != 0 && link->names.length[named] == wanted.length && memcmp(link->names.bytes[named], wanted.pointer, wanted.length) == 0 &&
                      (link->symbols.atom[s] != 0 || link->symbols.source[s] == BUSTER_LINK_SOURCE_ABSOLUTE);
        }
        if (!defined)
        {
            fprintf(stderr, "link-foreign: required symbol `%.*s' not defined\n", (int)wanted.length, wanted.pointer);
            result = false;
        }
    }
    return result;
}

static void foreign_driver_conversion_error(const Foreign* foreign, ForeignLinkResult result, RuntimeKind kind)
{
    bool reported = false;
    // GNU ld's refusal of a .preinit_array in a shared object (#5027), naming the input (and member).
    if (result.error == FOREIGN_LINK_ERROR_PREINIT && result.object != 0 && result.object < foreign->object_count)
    {
        const ForeignObject* object = &foreign->objects[result.object];
        const String8 path = object->input < foreign->input_count ? foreign->inputs[object->input].path : (String8){ 0 };
        fprintf(stderr, "link-foreign: %.*s", (int)path.length, path.pointer);
        if (object->member != 0 && foreign->inputs[object->input].kind == FOREIGN_KIND_ARCHIVE && foreign->inputs[object->input].item < foreign->archive_count)
        {
            const ForeignArchive* archive = &foreign->archives[foreign->inputs[object->input].item];
            if (object->member - 1 < archive->member_count)
            {
                const String8 member = archive->members[object->member - 1].name;
                fprintf(stderr, "(%.*s)", (int)member.length, member.pointer);
            }
        }
        fprintf(stderr, ": DT_PREINIT_ARRAY in shared object\n");
        reported = true;
    }
    // A TLS mismatch (#5037), naming the symbol, the referencing input, and the defining input and section.
    else if (result.error == FOREIGN_LINK_ERROR_TLS_MISMATCH && result.name != 0 && result.name <= foreign->names.count)
    {
        const uint32_t name = result.name - 1;
        const String8 reference = result.object != 0 && result.object < foreign->object_count ?
                                      foreign->inputs[foreign->objects[result.object].input].path :
                                      (String8){ 0 };
        const String8 definition = result.definition != 0 && result.definition < foreign->object_count ?
                                       foreign->inputs[foreign->objects[result.definition].input].path :
                                       (String8){ 0 };
        if (result.tls_definition)
        {
            fprintf(stderr, "link-foreign: %.*s: TLS definition in %.*s section %.*s mismatches non-TLS reference in %.*s\n",
                    (int)foreign->names.length[name], foreign->names.bytes[name], (int)definition.length, definition.pointer,
                    (int)result.definition_section.length, result.definition_section.pointer, (int)reference.length, reference.pointer);
        }
        else
        {
            fprintf(stderr, "link-foreign: %.*s: TLS reference in %.*s mismatches non-TLS definition in %.*s section %.*s\n",
                    (int)foreign->names.length[name], foreign->names.bytes[name], (int)reference.length, reference.pointer,
                    (int)definition.length, definition.pointer, (int)result.definition_section.length, result.definition_section.pointer);
        }
        reported = true;
    }
    // A reference into a discarded section (#5037), naming the symbol, the referencing place, and the
    // discarded section (the COMDAT group the section belongs to, whose name it carries).
    else if (result.error == FOREIGN_LINK_ERROR_DISCARDED_REFERENCE)
    {
        const String8 reference = result.object != 0 && result.object < foreign->object_count ?
                                      foreign->inputs[foreign->objects[result.object].input].path :
                                      (String8){ 0 };
        const String8 definition = result.definition != 0 && result.definition < foreign->object_count ?
                                       foreign->inputs[foreign->objects[result.definition].input].path :
                                       (String8){ 0 };
        fprintf(stderr, "link-foreign: ");
        if (result.name != 0 && result.name <= foreign->names.count)
        {
            const uint32_t name = result.name - 1;
            fprintf(stderr, "%.*s: ", (int)foreign->names.length[name], foreign->names.bytes[name]);
        }
        else if (result.symbol_name.length != 0)
        {
            fprintf(stderr, "%.*s: ", (int)result.symbol_name.length, result.symbol_name.pointer);
        }
        fprintf(stderr, "relocation refers to a symbol in discarded section %.*s of %.*s, referenced in section %.*s of %.*s\n",
                (int)result.discarded_section.length, result.discarded_section.pointer, (int)definition.length, definition.pointer,
                (int)result.place_section.length, result.place_section.pointer, (int)reference.length, reference.pointer);
        reported = true;
    }
    // lld's refusal of an executable-stack input without -z execstack (#5031), naming the input (and member).
    else if (result.error == FOREIGN_LINK_ERROR_EXEC_STACK && result.object != 0 && result.object < foreign->object_count)
    {
        const ForeignObject* object = &foreign->objects[result.object];
        const String8 path = object->input < foreign->input_count ? foreign->inputs[object->input].path : (String8){ 0 };
        fprintf(stderr, "link-foreign: %.*s", (int)path.length, path.pointer);
        if (object->member != 0 && foreign->inputs[object->input].kind == FOREIGN_KIND_ARCHIVE && foreign->inputs[object->input].item < foreign->archive_count)
        {
            const ForeignArchive* archive = &foreign->archives[foreign->inputs[object->input].item];
            if (object->member - 1 < archive->member_count)
            {
                const String8 member = archive->members[object->member - 1].name;
                fprintf(stderr, "(%.*s)", (int)member.length, member.pointer);
            }
        }
        fprintf(stderr, ": requires an executable stack, but -z execstack is not specified\n");
        reported = true;
    }
    // GNU ld's refusal of a copy relocation against a protected definition (#4905), naming its library.
    else if (result.error == FOREIGN_LINK_ERROR_COPY_PROTECTED && result.name != 0 && result.name <= foreign->names.count)
    {
        const uint32_t name = result.name - 1;
        const uint32_t library = foreign->names.library[name];
        const String8 path = library < foreign->library_count ? foreign->inputs[foreign->libraries[library].input].path : (String8){ 0 };
        fprintf(stderr, "link-foreign: copy relocation against non-copyable protected symbol `%.*s' in `%.*s'\n",
                (int)foreign->names.length[name], foreign->names.bytes[name], (int)path.length, path.pointer);
        reported = true;
    }
    // A writable+executable input section ("awx", #5022) is refused by name: the input and its section.
    else if (result.import.error == IMPORT_ERROR_UNSUPPORTED && result.object != 0 && result.object < foreign->object_count && result.import.section != 0)
    {
        const ForeignObject* object = &foreign->objects[result.object];
        if (result.import.section < object->elf.section_count)
        {
            const Elf64_Shdr header = import_section_header(&object->elf, result.import.section);
            String8 section_name = { 0 };
            if ((header.sh_flags & (SHF_ALLOC | SHF_WRITE | SHF_EXECINSTR)) == (SHF_ALLOC | SHF_WRITE | SHF_EXECINSTR) &&
                import_section_name(&object->elf, &header, &section_name))
            {
                const String8 path = foreign->inputs[object->input].path;
                fprintf(stderr, "link-foreign: unsupported input: section %.*s in %.*s is writable and executable (\"awx\"), which link-foreign refuses rather than dropping a permission\n",
                        (int)section_name.length, section_name.pointer, (int)path.length, path.pointer);
                reported = true;
            }
        }
    }
    if (!reported)
    {
        String8 shared_library = { 0 };
        if (runtime_kind_is_static(kind) && result.error == FOREIGN_LINK_ERROR_UNSUPPORTED)
        {
            for (uint32_t library = 0; library < foreign->library_count && shared_library.pointer == 0; library += 1)
            {
                if (foreign->libraries[library].needed)
                {
                    const uint32_t input = foreign->libraries[library].input;
                    shared_library = foreign->inputs[input].path;
                }
            }
        }
        if (shared_library.pointer != 0)
        {
            fprintf(stderr, "link-foreign: static output cannot use shared library %.*s; use -pie or -no-pie, or select an archive with -Bstatic\n",
                    (int)shared_library.length, shared_library.pointer);
        }
        else
        {
            static const char* const messages[] = {
                "none",
                "invalid input",
                "out of memory",
                "input exceeds linker capacity",
                "multiple definitions",
                "undefined symbol",
                "unsupported input",
                "unsupported or malformed relocation",
                "invalid link representation",
                "an IFUNC that the loader can't bind as a dynamic symbol, which a shared library doesn't take yet",
                "a compressed debug section whose stream doesn't decompress to its size",
                "an SHF_LINK_ORDER section that can't be ordered: its sh_link section isn't in the output, or sections without the flag share its "
                "__start_/__stop_ name",
                "a copy relocation against a protected symbol (which GNU ld refuses as non-copyable)",
                "DT_PREINIT_ARRAY in shared object",
                "a TLS mismatch",
                "a relocation against a symbol in a discarded section",
                "an input that requires an executable stack, but -z execstack is not specified",
            };
            // An IFUNC's refusal says why for the kind (foreign_link_refuse_ifuncs).
            const char* ifunc = runtime_kind_is_static(kind) ? "an IFUNC whose IRELATIVE relocation nothing applies: the entry isn't glibc's startup (the system's "
                                                               "crt1.o or rcrt1.o, calling libc.a's __libc_start_main), and no --startup-applies-irelative says the "
                                                               "output's own applies it" :
                                                               messages[FOREIGN_LINK_ERROR_IFUNC];
            // A compressed debug section's refusal says which way it doesn't decompress (foreign_debug_build).
            const char* compression = result.import.error == IMPORT_ERROR_UNSUPPORTED ?
                                          "a debug section compressed otherwise than with zlib or zstd, which link-foreign doesn't decompress: compile with -gz=zlib, -gz=zstd or -gz=none" :
                                          messages[FOREIGN_LINK_ERROR_COMPRESSION];
            const char* message = result.error == FOREIGN_LINK_ERROR_IFUNC                      ? ifunc :
                                  result.error == FOREIGN_LINK_ERROR_COMPRESSION                ? compression :
                                  (uint32_t)result.error < BUSTER_ARRAY_LENGTH(messages) ? messages[result.error] :
                                                                                           "conversion failed";
            fprintf(stderr, "link-foreign: %s", message);
            if (result.name != 0 && result.name <= foreign->names.count)
            {
                const uint32_t name = result.name - 1;
                fprintf(stderr, ": %.*s", (int)foreign->names.length[name], foreign->names.bytes[name]);
            }
            if (result.object != 0 && result.object < foreign->object_count)
            {
                const uint32_t input = foreign->objects[result.object].input;
                if (input < foreign->input_count)
                {
                    fprintf(stderr, " in %.*s", (int)foreign->inputs[input].path.length, foreign->inputs[input].path.pointer);
                }
            }
            // The relocation's place, where the failure has one (#5037): its section by name and the offset
            // within it, never the file offset of its entry; errors without a place print none.
            if (result.has_place)
            {
                fprintf(stderr, ": %.*s+0x%llx\n", (int)result.place_section.length, result.place_section.pointer,
                        (unsigned long long)result.place_offset);
            }
            else
            {
                fprintf(stderr, "\n");
            }
        }
    }
}

// A .gnu.warning.SYMBOL section of a loaded object and its text, or a plain .gnu.warning (symbol length 0).
typedef struct ForeignDriverWarning ForeignDriverWarning;
struct ForeignDriverWarning
{
    const uint8_t* symbol;
    uint32_t symbol_length;
    String8 text;
    uint32_t object;
    bool printed;
};

// Prints each .gnu.warning text once (#5035), as GNU ld does: a tied warning at its first reference from a kept
// section (naming the referencing input, function and place), a plain one when its input was loaded. Returns how
// many printed (the caller fails the link on any when --fatal-warnings was given). References are the converted
// link's fixups, so a reference a discarded section held does not warn.
static uint32_t foreign_driver_warnings(const Foreign* foreign, const ForeignLink* converted, Arena* arena)
{
    uint32_t total = 0;
    for (uint32_t id = 1; id < foreign->object_count; id += 1)
    {
        if (foreign->objects[id].library == 0)
        {
            for (uint32_t section = 1; section < foreign->objects[id].elf.section_count; section += 1)
            {
                const Elf64_Shdr header = import_section_header(&foreign->objects[id].elf, section);
                String8 name = { 0 };
                if (header.sh_type != SHT_NOBITS && header.sh_size != 0 && import_section_name(&foreign->objects[id].elf, &header, &name) &&
                    ((name.length == 12 && memcmp(name.pointer, ".gnu.warning", 12) == 0) ||
                     (name.length > 13 && memcmp(name.pointer, ".gnu.warning.", 13) == 0)))
                {
                    total += 1;
                }
            }
        }
    }
    uint32_t warned = 0;
    if (total != 0)
    {
        ForeignDriverWarning* const warnings = BUSTER_ARENA_PUSH_ARRAY(arena, ForeignDriverWarning, total);
        const Link* link = &converted->link;
        uint32_t at = 0;
        for (uint32_t id = 1; id < foreign->object_count && warnings != 0; id += 1)
        {
            if (foreign->objects[id].library != 0)
            {
                continue;
            }
            for (uint32_t section = 1; section < foreign->objects[id].elf.section_count; section += 1)
            {
                const Elf64_Shdr header = import_section_header(&foreign->objects[id].elf, section);
                String8 name = { 0 };
                const bool plain = import_section_name(&foreign->objects[id].elf, &header, &name) && name.length == 12 && memcmp(name.pointer, ".gnu.warning", 12) == 0;
                const bool tied = !plain && import_section_name(&foreign->objects[id].elf, &header, &name) && name.length > 13 &&
                                  memcmp(name.pointer, ".gnu.warning.", 13) == 0;
                if (header.sh_type != SHT_NOBITS && header.sh_size != 0 && (plain || tied))
                {
                    const String8 bytes = import_section_bytes(&foreign->objects[id].elf, &header);
                    uint64_t length = 0;
                    while (length < bytes.length && bytes.pointer[length] != 0)
                    {
                        length += 1;
                    }
                    warnings[at++] = (ForeignDriverWarning){
                        .symbol = tied ? (const uint8_t*)name.pointer + 13 : 0,
                        .symbol_length = tied ? (uint32_t)(name.length - 13) : 0,
                        .text = { .pointer = bytes.pointer, .length = length },
                        .object = id,
                    };
                }
            }
        }
        AtomId atom_cursor = 1;
        for (FixupId fixup = 0; fixup < link->fixups.count; fixup += 1)
        {
            const SymbolId target = link->fixups.target[fixup];
            const NameId name_id = target != 0 ? link->symbols.name[target] : 0;
            if (name_id == 0)
            {
                continue;
            }
            for (uint32_t w = 0; w < at; w += 1)
            {
                ForeignDriverWarning* const warning = &warnings[w];
                if (warning->printed || warning->symbol_length == 0 || warning->symbol_length != link->names.length[name_id] ||
                    memcmp(warning->symbol, link->names.bytes[name_id], warning->symbol_length) != 0)
                {
                    continue;
                }
                while (atom_cursor < link->atoms.count &&
                       fixup >= link->atoms.fixup_begin[atom_cursor] + link->atoms.fixup_count[atom_cursor])
                {
                    atom_cursor += 1;
                }
                const AtomId atom = atom_cursor;
                uint32_t ref_object = 0;
                uint32_t ref_section = 0;
                for (uint32_t id = 1; id < foreign->object_count && ref_object == 0; id += 1)
                {
                    const ImportObject* const imported = &converted->objects[id];
                    if (imported->section_atoms == 0)
                    {
                        continue;
                    }
                    for (uint32_t section = 1; section < imported->section_count; section += 1)
                    {
                        if (imported->section_atoms[section] == atom)
                        {
                            ref_object = id;
                            ref_section = section;
                        }
                    }
                }
                const ForeignObject* const ref = ref_object != 0 ? &foreign->objects[ref_object] : 0;
                const String8 path = ref != 0 && ref->input < foreign->input_count ? foreign->inputs[ref->input].path : (String8){ 0 };
                String8 section_name = { 0 };
                if (ref != 0)
                {
                    const Elf64_Shdr header = import_section_header(&ref->elf, ref_section);
                    import_section_name(&ref->elf, &header, &section_name);
                }
                const uint64_t place = link->fixups.offset[fixup];
                const uint8_t* function = 0;
                uint32_t function_length = 0;
                uint64_t function_at = 0;
                bool func_found = false;
                for (SymbolId symbol = 1; symbol < link->symbols.count; symbol += 1)
                {
                    if (link->symbols.atom[symbol] == atom && link->symbols.value[symbol] <= place &&
                        (!func_found || link->symbols.value[symbol] >= function_at))
                    {
                        const NameId fn = link->symbols.name[symbol];
                        if (fn != 0 && link->names.length[fn] != 0)
                        {
                            function = link->names.bytes[fn];
                            function_length = link->names.length[fn];
                            function_at = link->symbols.value[symbol];
                            func_found = true;
                        }
                    }
                }
                String8 file = path;
                if (ref != 0)
                {
                    for (uint32_t index = 0; index < ref->symbols.count; index += 1)
                    {
                        const Elf64_Sym symbol = import_symbol(&ref->symbols, index);
                        String8 file_name = { 0 };
                        if (ELF64_ST_TYPE(symbol.st_info) == STT_FILE && import_string(ref->symbols.names, symbol.st_name, &file_name) && file_name.length != 0)
                        {
                            file = file_name;
                        }
                    }
                }
                warning->printed = true;
                warned += 1;
                if (func_found)
                {
                    fprintf(stderr, "link-foreign: %.*s: in function `%.*s':\n", (int)path.length, path.pointer, (int)function_length, function);
                    fprintf(stderr, "%.*s:(%.*s+0x%llx): warning: %.*s\n", (int)file.length, file.pointer, (int)section_name.length, section_name.pointer,
                            (unsigned long long)place, (int)warning->text.length, warning->text.pointer);
                }
                else
                {
                    fprintf(stderr, "link-foreign: %.*s:(%.*s+0x%llx): warning: %.*s\n", (int)path.length, path.pointer, (int)section_name.length,
                            section_name.pointer, (unsigned long long)place, (int)warning->text.length, warning->text.pointer);
                }
            }
        }
        for (uint32_t w = 0; w < at; w += 1)
        {
            ForeignDriverWarning* const warning = &warnings[w];
            if (warning->symbol_length == 0 && !warning->printed)
            {
                const ForeignObject* const object = &foreign->objects[warning->object];
                const String8 path = object->input < foreign->input_count ? foreign->inputs[object->input].path : (String8){ 0 };
                warning->printed = true;
                warned += 1;
                fprintf(stderr, "link-foreign: %.*s: warning: %.*s\n", (int)path.length, path.pointer, (int)warning->text.length, warning->text.pointer);
            }
        }
    }
    return warned;
}

// A conversion's refusal, as link-foreign words it.
static void foreign_driver_link_error(const ForeignDriver* driver, const Foreign* foreign, ForeignLinkResult result)
{
    foreign_driver_conversion_error(foreign, result, driver->kind);
}

// Conversion has already checked the Link. Nonzero NameIds denote nonempty names; original STT_FILE rows and
// unnamed STT_SECTION bookkeeping are not present in this selection. A local named .L... is a temporary label, which
// the assembler keeps only for relocations into SHF_MERGE sections (GCC's .LC0 strings): GNU ld and lld leave those
// out of .symtab, and so does the selection. Count/fill read the final name and flags columns, and a local's name.
// Of eight named locals (their name ids in `named`, the lanes in `lanes`, each name two bytes or more), those named
// .L...: each name's first two bytes from the aligned eight bytes that hold its first, and for a name that starts in
// a block's last byte, the next block's, which its second byte is in: a gather never reads outside a block the name
// has a byte in.
static __mmask8 foreign_driver_temporaries(const Link* link, __m256i named, __mmask8 lanes)
{
    const __m512i pointers = _mm512_mask_i32gather_epi64(_mm512_setzero_si512(), lanes, named, (const void*)link->names.bytes, 8);
    const __m512i shift = _mm512_slli_epi64(_mm512_and_si512(pointers, _mm512_set1_epi64(7)), 3);
    const __m512i aligned = _mm512_andnot_si512(_mm512_set1_epi64(7), pointers);
    const __m512i low = _mm512_mask_i64gather_epi64(_mm512_setzero_si512(), lanes, aligned, (const void*)0, 1);
    const __mmask8 crossing = lanes & _mm512_cmpeq_epi64_mask(shift, _mm512_set1_epi64(56));
    const __m512i high = _mm512_mask_i64gather_epi64(_mm512_setzero_si512(), crossing, _mm512_add_epi64(aligned, _mm512_set1_epi64(8)), (const void*)0, 1);
    const __m512i bytes = _mm512_or_si512(_mm512_srlv_epi64(low, shift), _mm512_sllv_epi64(high, _mm512_sub_epi64(_mm512_set1_epi64(64), shift)));
    return lanes & _mm512_cmpeq_epi64_mask(_mm512_and_si512(bytes, _mm512_set1_epi64(0xffff)), _mm512_set1_epi64('.' | 'L' << 8));
}

static uint32_t foreign_driver_symbols_vector(const Link* link, Range64 range, SymbolId* ids, uint32_t discard_locals)
{
    const NameId* names = link->symbols.name;
    uint32_t count = 0;
    const __m512i sequence = _mm512_setr_epi32(0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15);
    for (uint64_t first = range.begin; first < range.end; first += 16)
    {
        const uint32_t length = range.end - first < 16 ? (uint32_t)(range.end - first) : 16;
        const __mmask16 active = (__mmask16)((1u << length) - 1);
        const __m512i named = _mm512_maskz_loadu_epi32(active, names + first);
        __mmask16 selected = _mm512_cmpneq_epi32_mask(named, _mm512_setzero_si512());
        // The named locals of two bytes or more, whose names the temporaries' test reads.
        const __m512i binding = _mm512_and_si512(_mm512_cvtepu8_epi32(_mm_maskz_loadu_epi8(active, link->symbols.flags + first)), _mm512_set1_epi32(BUSTER_LINK_SYMBOL_BINDING));
        const __mmask16 locals = selected & _mm512_cmpeq_epi32_mask(binding, _mm512_set1_epi32(BUSTER_LINK_SYMBOL_LOCAL));
        if (discard_locals == 2)
        {
            selected &= (__mmask16)~locals;
        }
        else if (discard_locals == 0 && locals != 0)
        {
            const __m512i lengths = _mm512_mask_i32gather_epi32(_mm512_setzero_si512(), locals, named, (const void*)link->names.length, 4);
            const __mmask16 candidates = _mm512_mask_cmpge_epu32_mask(locals, lengths, _mm512_set1_epi32(2));
            const __mmask8 low = candidates != 0 ? foreign_driver_temporaries(link, _mm512_castsi512_si256(named), (__mmask8)candidates) : 0;
            const __mmask8 high = (candidates >> 8) != 0 ? foreign_driver_temporaries(link, _mm512_extracti64x4_epi64(named, 1), (__mmask8)(candidates >> 8)) : 0;
            selected &= (__mmask16) ~((uint32_t)low | (uint32_t)high << 8);
        }
        const uint32_t added = (uint32_t)__builtin_popcount((uint32_t)selected);
        if (ids != 0)
        {
            const __m512i values = _mm512_add_epi32(sequence, _mm512_set1_epi32((int)first));
            const __m512i packed = _mm512_maskz_compress_epi32(selected, values);
            _mm512_mask_storeu_epi32(ids + count, (__mmask16)((1u << added) - 1), packed);
        }
        count += added;
    }
    return count;
}

static void foreign_driver_symbols(ForeignDriverWrite* write)
{
    const uint32_t lane = lane_index();
    // A converted, checked Link always includes symbol zero, even when no named symbol survives.
    const uint32_t count = write->link->symbols.count - 1;
    const Range64 part = lane_range(count);
    const Range64 range = { .begin = part.begin + 1, .end = part.end + 1 };
    const Link* link = write->link;
    write->counts[lane] = foreign_driver_symbols_vector(link, range, 0, write->discard_locals);
    lane_sync();
    if (lane == 0)
    {
        uint64_t total = 0;
        for (uint32_t i = 0; i < lane_count(); i += 1)
        {
            write->offsets[i] = (uint32_t)total;
            total += write->counts[i];
        }
        // Every selected ID belongs to one disjoint subrange of the checked 32-bit symbol column.
        const bool bounded = total <= count;
        write->selected = bounded && total != 0 ? BUSTER_ARENA_PUSH_ARRAY(write->arena, SymbolId, total) : 0;
        write->symbols_ready = bounded && (total == 0 || write->selected != 0);
        write->symbols = (ExecutableSymbols){ .ids = write->selected, .count = (uint32_t)total };
        write->options.symbols = &write->symbols;
        write->result.error = write->symbols_ready ? EXECUTABLE_ERROR_NONE : EXECUTABLE_ERROR_MEMORY;
    }
    lane_sync();
    if (write->symbols_ready && write->counts[lane] != 0)
    {
        SymbolId* ids = write->selected + write->offsets[lane];
        foreign_driver_symbols_vector(link, range, ids, write->discard_locals);
    }
    lane_sync();
}

static void foreign_driver_write_lane(void* argument)
{
    ForeignDriverWrite* write = argument;
    if (!write->strip_all)
    {
        foreign_driver_symbols(write);
    }
    const bool succeeded = write->symbols_ready && executable_write(write->link, &write->options, &write->result);
    if (lane_index() == 0)
    {
        write->succeeded = succeeded;
    }
}

// The stages --time reports, each the time from the stage before's end to its own.
typedef enum ForeignDriverStage
{
    FOREIGN_DRIVER_STAGE_ARGUMENTS,
    FOREIGN_DRIVER_STAGE_LANES,
    FOREIGN_DRIVER_STAGE_INTERPRETER,
    FOREIGN_DRIVER_STAGE_OPEN,
    FOREIGN_DRIVER_STAGE_RESOLVE,
    FOREIGN_DRIVER_STAGE_CONVERT,
    FOREIGN_DRIVER_STAGE_DEDUP_UNWIND,
    FOREIGN_DRIVER_STAGE_MERGE_STRINGS,
    FOREIGN_DRIVER_STAGE_WRITE,
    FOREIGN_DRIVER_STAGE_RELEASE,
    FOREIGN_DRIVER_STAGES,
} ForeignDriverStage;

// The objects' bytes that pay for a lane past the first (foreign_driver_lanes), from the 9700X's sweep of
// benchmark-link's programs on 1 to 8 lanes (docs/foreign-driver.md, "The default lanes").
#define BUSTER_FOREIGN_DRIVER_LANE_BYTES (3ull << 20)
// The most lanes a link takes without --lanes: on the 9700X, the whole link of synth's shape is fastest on 7 or 8 lanes,
// one per core, and slower on the cores' SMT siblings (docs/linker-scaling.md, "Complete foreign links").
#define BUSTER_FOREIGN_DRIVER_LANES 8

// The lanes a link takes without --lanes, from its objects' bytes (foreign_open_first's): one, and one more per
// BUSTER_FOREIGN_DRIVER_LANE_BYTES, at most `most`. A lane costs its thread's start and stop, its stack's and arenas'
// first pages and the waits of every sync, which its share of the link must pay for (#594).
static uint32_t foreign_driver_lanes(uint64_t bytes, uint32_t most)
{
    const uint64_t paid = 1 + bytes / BUSTER_FOREIGN_DRIVER_LANE_BYTES;
    return paid < most ? (uint32_t)paid : most;
}

// The CPUs this process may run on, at least 1. Lanes past them share CPUs, and each of their syncs waits for a lane the
// scheduler has set aside: on the 9700X, eight lanes on one CPU took a hello world's link from 0.6 ms to 342 ms, each
// pass of the conversion about 28 ms of it (#87). The command runs at most a lane per CPU, and without --lanes one per
// core (BUSTER_LANE_SESSION_PER_CORE).
#if BUSTER_FOREIGN_DRIVER_STANDALONE
static uint32_t foreign_driver_cpus(void)
{
    uint64_t mask[16] = { 0 };
    const bool known = syscall(SYS_sched_getaffinity, 0, sizeof(mask), mask) > 0;
    uint32_t count = 0;
    for (uint32_t i = 0; known && i < BUSTER_ARRAY_LENGTH(mask); i += 1)
    {
        count += (uint32_t)__builtin_popcountll(mask[i]);
    }
    return count != 0 ? count : 1;
}
#endif

static uint64_t foreign_driver_now(void)
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (uint64_t)now.tv_sec * 1000000000ull + (uint64_t)now.tv_nsec;
}

// Each resolution phase's time on the slowest lane, into `slowest`.
static void foreign_driver_resolve_phases(const Foreign* foreign, uint64_t* slowest)
{
    for (uint32_t phase = 0; phase < FOREIGN_PHASES; phase += 1)
    {
        slowest[phase] = 0;
        for (uint32_t lane = 0; foreign->lane_states != 0 && lane < foreign->lanes; lane += 1)
        {
            const uint64_t taken = foreign->lane_states[lane].nanoseconds[phase];
            slowest[phase] = taken > slowest[phase] ? taken : slowest[phase];
        }
    }
}

// The report: the whole and its lanes, each stage, the session's lanes (`session`, fewer than the `asked` after a failed
// start, #905), the first inputs' objects' `bytes`, which with `chosen` chose the lanes, the resolution's phases
// (`resolve`, the slowest lane's time in each), the conversion's (`convert`, foreign_link_build_mode's) and the
// writer's, from lane 0's timestamps; the writer's first part is the lanes' dispatch and the symbol selection, up to
// executable_write's own start. `ends` holds each stage's end, `begin` the start; a stage that didn't run ends where the
// one before did.
static void foreign_driver_report(uint32_t lanes, uint32_t session, uint32_t asked, bool chosen, uint64_t bytes, const uint64_t* resolve, const uint64_t* convert,
                                  uint64_t begin, const uint64_t* ends, uint64_t write_begin, const ExecutableResult* written)
{
    static const char* const stages[FOREIGN_DRIVER_STAGES] = {
        "arguments",
        "lanes",
        "interpreter",
        "open",
        "resolve",
        "convert",
        "dedup-unwind",
        "merge-strings",
        "write",
        "release",
    };
    static const char* const resolve_phases[FOREIGN_PHASES] = {
        "open",
        "indices",
        "headers",
        "symbols",
        "exchange",
        "resolve",
        "load",
        "groups",
        "winners",
    };
    static const char* const convert_phases[FOREIGN_LINK_PHASES] = {
        "sections",
        "names",
        "maps",
        "unwind",
        "relocations",
        "copies",
        "check",
        "exports",
        "debug",
    };
    static const char* const write_phases[EXECUTABLE_PHASES] = {
        "count",
        "layout",
        "symbols",
        "dynamic",
        "open",
        "chunks",
        "finish",
    };
    fprintf(stderr, "link-foreign: %.3f ms on %u lane%s\n", (double)(ends[FOREIGN_DRIVER_STAGES - 1] - begin) / 1e6, lanes, lanes == 1 ? "" : "s");
    uint64_t previous = begin;
    for (uint32_t stage = 0; stage < FOREIGN_DRIVER_STAGES; stage += 1)
    {
        fprintf(stderr, "  %-13s %9.3f ms", stages[stage], (double)(ends[stage] - previous) / 1e6);
        if (stage == FOREIGN_DRIVER_STAGE_LANES)
        {
            fprintf(stderr, " session %u of %u", session, asked);
        }
        if (stage == FOREIGN_DRIVER_STAGE_OPEN && chosen)
        {
            fprintf(stderr, " objects %llu bytes", (unsigned long long)bytes);
        }
        for (uint32_t phase = 0; stage == FOREIGN_DRIVER_STAGE_RESOLVE && phase < FOREIGN_PHASES; phase += 1)
        {
            fprintf(stderr, " %s %.3f", resolve_phases[phase], (double)resolve[phase] / 1e6);
        }
        for (uint32_t phase = 0; stage == FOREIGN_DRIVER_STAGE_CONVERT && phase < FOREIGN_LINK_PHASES; phase += 1)
        {
            fprintf(stderr, " %s %.3f", convert_phases[phase], (double)convert[phase] / 1e6);
        }
        if (stage == FOREIGN_DRIVER_STAGE_WRITE && written->start_time >= write_begin)
        {
            fprintf(stderr, " lanes+symbols %.3f", (double)(written->start_time - write_begin) / 1e6);
            uint64_t phase_begin = written->start_time;
            for (uint32_t phase = 0; phase < EXECUTABLE_PHASES; phase += 1)
            {
                const uint64_t end = written->phase_times[phase] >= phase_begin ? written->phase_times[phase] : phase_begin;
                fprintf(stderr, " %s %.3f", write_phases[phase], (double)(end - phase_begin) / 1e6);
                phase_begin = end;
            }
        }
        fprintf(stderr, "\n");
        previous = ends[stage];
    }
}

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
};

// The link, on lane 0 of its session, whose other lanes serve the stages' lane_run regions.
// The executable writer's error and cause as names, for link-foreign's diagnostic (this command has no source-level
// names for the atoms or symbols of foreign objects).
static const char* foreign_driver_executable_error_name(ExecutableError error)
{
    static const char* const names[] = {
        "none", "scratch memory exhausted", "unsupported layout", "undefined symbol", "unsupported symbol", "invalid entry point", "unrelocatable fixup",
        "fixup value does not fit", "output file error", "unwind table error",
    };
    return (uint32_t)error < BUSTER_ARRAY_LENGTH(names) ? names[error] : "unknown error";
}

static const char* foreign_driver_executable_cause_name(ExecutableCause cause)
{
    static const char* const names[] = {
        "none", "shared state allocation", "count allocation", "layout allocation", "dynamic-section allocation", "open allocation", "chunk allocation",
        "atom too large", "atom alignment", "array entry", "unsupported atom class", "ordered atom placement", "far atom", "atom sizes overflow", "far symbol", "far GOT target without a slot",
        "image too large", "TLS block too large", "section names too large", "unwind atom too large", "unwind atom malformed", "unwind range",
        "entry undefined", "entry not code", "unsupported version", "debug information", "debug symbol", "symbol table", "TLS call", "TLS section",
        "string table", "bound section", "emit-relocs relocation", "text relocation", "absolute 32-bit relocation", "dynamic relocation", "relocation to address 0", "absolute relocation", "shared-library relocation",
        "absolute 8/16-bit relocation",
    };
    return (uint32_t)cause < BUSTER_ARRAY_LENGTH(names) ? names[cause] : "unknown cause";
}

#if BUSTER_FOREIGN_DRIVER_STANDALONE
static void foreign_driver_thp_begin(uint32_t lanes, bool* changed, int* previous)
{
    *changed = false;
    *previous = 0;
    if (lanes >= 2 && getenv("BUSTER_HUGE_PAGES") == 0)
    {
        const int prev = prctl(PR_GET_THP_DISABLE, 0, 0, 0, 0);
        if (prev == 0 && prctl(PR_SET_THP_DISABLE, 1, 0, 0, 0) == 0)
        {
            *changed = true;
            *previous = prev;
        }
    }
}

static void foreign_driver_thp_end(bool changed, int previous)
{
    if (changed)
    {
        prctl(PR_SET_THP_DISABLE, previous, 0, 0, 0);
    }
}
#endif

// One input object's display path on a map line (#5034): its path or name, with "(member)" for an
// archive member's object.
static void foreign_driver_map_object(FILE* out, const Foreign* foreign, uint32_t id)
{
    const ForeignObject* object = &foreign->objects[id];
    const ForeignInput* input = &foreign->inputs[object->input];
    const String8 path = input->path.length != 0 ? input->path : input->name;
    fprintf(out, "%.*s", (int)path.length, path.pointer);
    if (input->kind == FOREIGN_KIND_ARCHIVE && input->item < foreign->archive_count)
    {
        const ForeignArchive* archive = &foreign->archives[input->item];
        if (object->member < archive->member_count)
        {
            const String8 member = archive->members[object->member].name;
            fprintf(out, "(%.*s)", (int)member.length, member.pointer);
        }
    }
    else if (input->kind == FOREIGN_KIND_LIBRARY)
    {
        fprintf(out, " (shared library)");
    }
}

// The output file's section headers (names borrowed from `arena`), or 0 with *count 0 on any failure.
static const Elf64_Shdr* foreign_driver_map_sections(const char* path, Arena* arena, String8* names, uint32_t* count)
{
    *names = (String8){ 0 };
    *count = 0;
    const Elf64_Shdr* result = 0;
    FILE* file = fopen(path, "rb");
    if (file != 0)
    {
        Elf64_Ehdr header;
        bool ok = fread(&header, sizeof(header), 1, file) == 1 && memcmp(header.e_ident, ELFMAG, SELFMAG) == 0 && header.e_shentsize == sizeof(Elf64_Shdr) &&
                  header.e_shoff != 0 && header.e_shnum != 0;
        Elf64_Shdr* sections = 0;
        if (ok)
        {
            sections = BUSTER_ARENA_PUSH_ARRAY(arena, Elf64_Shdr, header.e_shnum);
            ok = sections != 0 && fseek(file, (long)header.e_shoff, SEEK_SET) == 0 &&
                 fread(sections, sizeof(Elf64_Shdr), header.e_shnum, file) == header.e_shnum;
        }
        if (ok)
        {
            const Elf64_Shdr* strings = &sections[header.e_shstrndx < header.e_shnum ? header.e_shstrndx : 0];
            uint8_t* bytes = BUSTER_ARENA_PUSH_ARRAY(arena, uint8_t, strings->sh_size != 0 ? strings->sh_size : 1);
            ok = bytes != 0 && fseek(file, (long)strings->sh_offset, SEEK_SET) == 0 && fread(bytes, 1, strings->sh_size, file) == strings->sh_size;
            if (ok)
            {
                *names = (String8){ .pointer = (char*)bytes, .length = strings->sh_size };
                result = sections;
                *count = header.e_shnum;
            }
        }
        fclose(file);
    }
    return result;
}

// The GNU ld map of a successful link (#5034), written to `out`: the memory configuration, each output
// section with the input sections' atoms in it (by the capture's atom addresses), the discarded input
// sections, and with `cref` the cross-reference table (each name's defining object and its referrers).
// Diagnostics only: a failure to read the output back leaves the head of the map.
static void foreign_driver_write_map(FILE* out, const Foreign* foreign, const ForeignLink* converted, const ExecutableCapture* capture, const char* output_path,
                                     bool cref, Arena* arena)
{
    fprintf(out, "Memory Configuration\n\n");
    fprintf(out, "Name             Origin             Length             Attributes\n");
    fprintf(out, "*default*        0x0000000000000000 0xffffffffffffffff\n\n");
    fprintf(out, "Linker script and memory map\n\n");
    String8 names = { 0 };
    uint32_t section_count = 0;
    const Elf64_Shdr* sections = foreign_driver_map_sections(output_path, arena, &names, &section_count);
    const Link* link = &converted->link;
    for (uint32_t s = 1; sections != 0 && s < section_count; s += 1)
    {
        const Elf64_Shdr* section = &sections[s];
        if (section->sh_size == 0)
        {
            continue;
        }
        String8 name = { 0 };
        if (section->sh_name < names.length)
        {
            name = (String8){ .pointer = names.pointer + section->sh_name, .length = strlen(names.pointer + section->sh_name) };
        }
        fprintf(out, "%-16s 0x%016llx %8llx\n", name.pointer != 0 ? name.pointer : "", (unsigned long long)section->sh_addr,
                (unsigned long long)section->sh_size);
        if (capture != 0 && capture->atom_addresses != 0)
        {
            for (AtomId atom = 1; atom < link->atoms.count; atom += 1)
            {
                const uint32_t unit = link->atoms.unit[atom];
                if (unit == 0 || unit >= foreign->object_count)
                {
                    continue;
                }
                const uint64_t address = capture->atom_addresses[atom] + capture->image_base;
                if (address < section->sh_addr || address >= section->sh_addr + section->sh_size)
                {
                    continue;
                }
                String8 input_name = link->atoms.section[atom];
                if (input_name.length == 0)
                {
                    // The atom's input section, by the object's section map (the name the import kept is not always set).
                    const ForeignObject* source = &foreign->objects[unit];
                    for (uint32_t s = 1; s < source->elf.section_count; s += 1)
                    {
                        if (converted->objects[unit].section_atoms[s] == atom)
                        {
                            const Elf64_Shdr header = import_section_header(&source->elf, s);
                            import_section_name(&source->elf, &header, &input_name);
                            break;
                        }
                    }
                }
                fprintf(out, " ");
                foreign_driver_map_object(out, foreign, unit);
                fprintf(out, "(%.*s) 0x%016llx %8llx\n", (int)input_name.length, input_name.pointer != 0 ? input_name.pointer : "",
                        (unsigned long long)address, (unsigned long long)link->atoms.size[atom]);
            }
        }
    }
    bool discarded_any = false;
    for (uint32_t id = 1; id < foreign->object_count; id += 1)
    {
        const ForeignObject* object = &foreign->objects[id];
        if (object->library != 0 || object->discarded == 0)
        {
            continue;
        }
        for (uint32_t s = 1; s < object->elf.section_count; s += 1)
        {
            if (object->discarded[s] == 0)
            {
                continue;
            }
            const Elf64_Shdr header = import_section_header(&object->elf, s);
            String8 name = { 0 };
            import_section_name(&object->elf, &header, &name);
            if (!discarded_any)
            {
                fprintf(out, "\nDiscarded input sections\n\n");
                discarded_any = true;
            }
            fprintf(out, " ");
            foreign_driver_map_object(out, foreign, id);
            fprintf(out, "(%.*s) %8llx\n", (int)name.length, name.pointer != 0 ? name.pointer : "", (unsigned long long)header.sh_size);
        }
    }
    if (cref)
    {
        fprintf(out, "\nCross Reference Table\n\n");
        fprintf(out, "Symbol                                  File\n");
        for (uint32_t name = 0; name < foreign->names.count; name += 1)
        {
            const uint32_t definer = foreign->names.winner[name].object;
            fprintf(out, "%-40.*s", (int)foreign->names.length[name], foreign->names.bytes[name]);
            if (definer != 0 && definer < foreign->object_count)
            {
                foreign_driver_map_object(out, foreign, definer);
            }
            fprintf(out, "\n");
            for (uint32_t id = 1; id < foreign->object_count; id += 1)
            {
                const ForeignObject* object = &foreign->objects[id];
                bool refers = false;
                for (uint32_t sym = object->first_global; !refers && sym < object->symbols.count; sym += 1)
                {
                    const Elf64_Sym symbol = import_symbol(&object->symbols, sym);
                    String8 sym_name = { 0 };
                    refers = symbol.st_shndx == SHN_UNDEF && import_string(object->symbols.names, symbol.st_name, &sym_name) &&
                             foreign_find_name(foreign, (const uint8_t*)sym_name.pointer, (uint32_t)sym_name.length,
                                               link_hash((const uint8_t*)sym_name.pointer, sym_name.length)) == name + 1;
                }
                if (refers)
                {
                    fprintf(out, "%-40s", "");
                    foreign_driver_map_object(out, foreign, id);
                    fprintf(out, "\n");
                }
            }
        }
    }
}

static int foreign_driver_link(ForeignDriverRun* run)
{
    const uint64_t begin = run->begin;
    uint64_t ends[FOREIGN_DRIVER_STAGES] = { 0 };
    uint64_t write_begin = 0;
    ExecutableResult written = { 0 };
    Arena arena = run->arena;
    Arena names = run->names;
    ForeignDriver driver = run->driver;
    bool succeeded = run->succeeded;
    Foreign foreign = run->preopened ? run->foreign : (Foreign){ 0 };
    Runtime runtime = { 0 };
    ForeignLink converted = { 0 };
    ForeignUnwindDedupLink deduplicated = { 0 };
    uint64_t convert[FOREIGN_LINK_PHASES] = { 0 };
    LaneFlow* const active_flow = run->flow_override != 0 ? run->flow_override : &run->flow;
    // The most lanes the link takes, which its session has (one if its threads couldn't start): --lanes's, or without it
    // BUSTER_FOREIGN_DRIVER_LANES, of which its objects' bytes then decide how many pay; at most one per CPU.
    const uint32_t most = run->most < run->session_lanes ? run->most : run->session_lanes;
    uint32_t lanes = most;
    uint64_t object_bytes = run->preopened ? run->object_bytes : 0;
    if (succeeded && !driver.help && runtime_kind_is_dynamic_executable(driver.kind) && driver.interpreter.length == 0)
    {
        if (run->cached_interpreter.length != 0)
        {
            driver.interpreter = run->cached_interpreter;
        }
        else
        {
            succeeded = runtime_discover_interpreter(&runtime) == RUNTIME_ERROR_NONE && runtime.loader_path.length != 0;
            driver.interpreter = runtime.loader_path;
            if (succeeded && run->capture_state)
            {
                char* interp_copy = arena_push(&arena, driver.interpreter.length + 1, 1);
                if (interp_copy != 0)
                {
                    memcpy(interp_copy, driver.interpreter.pointer, driver.interpreter.length);
                    interp_copy[driver.interpreter.length] = 0;
                    driver.interpreter = (String8){ .pointer = interp_copy, .length = driver.interpreter.length };
                }
                else
                {
                    succeeded = false;
                }
            }
            if (!succeeded)
            {
                fprintf(stderr, "link-foreign: no system interpreter found; pass --dynamic-linker PATH\n");
            }
        }
    }
    const uint64_t interp_end = foreign_driver_now();
    // Without --lanes, resume opening past the 3 MB probe up to what pays for the most lanes (#4273).
    if (succeeded && !driver.help)
    {
        if (!run->preopened)
        {
            foreign_begin(&foreign, &driver.command, most);
        }
        foreign.cache = run->cache;
        if (driver.lanes == 0)
        {
            if (!run->preopened || object_bytes >= BUSTER_FOREIGN_DRIVER_LANE_BYTES)
            {
                object_bytes = foreign_open_first(&foreign, (uint64_t)(most - 1) * BUSTER_FOREIGN_DRIVER_LANE_BYTES);
            }
            lanes = foreign_driver_lanes(object_bytes, most);
        }
    }
    const uint64_t open_post_end = foreign_driver_now();
    ends[FOREIGN_DRIVER_STAGE_ARGUMENTS] = run->arguments_end;
    const uint64_t open_pre_ns = run->open_pre_end >= run->arguments_end ? run->open_pre_end - run->arguments_end : 0;
    const uint64_t lanes_ns = run->lanes_end >= run->open_pre_end ? run->lanes_end - run->open_pre_end : 0;
    const uint64_t interp_ns = interp_end >= run->lanes_end ? interp_end - run->lanes_end : 0;
    const uint64_t open_post_ns = open_post_end >= interp_end ? open_post_end - interp_end : 0;
    ends[FOREIGN_DRIVER_STAGE_LANES] = run->arguments_end + lanes_ns;
    ends[FOREIGN_DRIVER_STAGE_INTERPRETER] = ends[FOREIGN_DRIVER_STAGE_LANES] + interp_ns;
    ends[FOREIGN_DRIVER_STAGE_OPEN] = ends[FOREIGN_DRIVER_STAGE_INTERPRETER] + open_pre_ns + open_post_ns;
    // The session's lanes, which lane 1 has been starting meanwhile (#905): lane 0 learns how they started
    // (lane_flow_lanes), and the resolution, the conversion and the write are rounds of the link's flow on them.
    const uint32_t flow_lanes = lane_flow_lanes(active_flow);
    lanes = lanes < flow_lanes ? lanes : flow_lanes;
    foreign.flow = active_flow;
    if (succeeded && !driver.help)
    {
        foreign_run_lanes(&foreign, lanes, 0);
        succeeded = foreign.failure.error == FOREIGN_ERROR_NONE;
        bool require_failed = false;
        if (succeeded && driver.require_defined_count != 0)
        {
            // --require-defined (#5034): each name must stand defined after the resolution, as GNU ld words it.
            for (uint32_t r = 0; succeeded && r < driver.require_defined_count; r += 1)
            {
                const String8 required = driver.require_defined[r];
                const uint32_t named = foreign_find_name(&foreign, (const uint8_t*)required.pointer, (uint32_t)required.length,
                                                         link_hash((const uint8_t*)required.pointer, required.length));
                const bool defined = named != 0 && foreign.names.resolution[named - 1] != FOREIGN_RESOLUTION_UNDEFINED;
                if (!defined)
                {
                    fprintf(stderr, "link-foreign: required symbol `%.*s' not defined\n", (int)required.length, required.pointer);
                    succeeded = false;
                    require_failed = true;
                }
            }
        }
        const bool versions = foreign.failure.error == FOREIGN_ERROR_LIBRARY_UNDEFINED || foreign.failure.error == FOREIGN_ERROR_LIBRARY_VERSION;
        if (versions)
        {
            foreign_driver_version_error(&foreign);
        }
        else if (!succeeded && !require_failed)
        {
            static const char* const messages[] = {
                "none",
                "invalid input argument",
                "cannot read input",
                "library or script input not found",
                "unrecognized input format",
                "malformed input",
                "unsupported input",
                "input needs an LTO plugin",
                "out of memory",
                "cannot start linker workers",
                "a library's reference undefined at its version",
                "a version a library needs undefined",
                "attempted static link of dynamic object",
            };
            const uint32_t error = (uint32_t)foreign.failure.error;
            const bool script_refusal = foreign.failure.import.error == IMPORT_ERROR_UNSUPPORTED_SCRIPT ||
                                        foreign.failure.import.error == IMPORT_ERROR_ASSERTION;
            fprintf(stderr, "link-foreign: %s", script_refusal ? "unsupported linker script"
                                                               : error < BUSTER_ARRAY_LENGTH(messages) ? messages[error] : "input resolution failed");
            if (foreign.failure.error == FOREIGN_ERROR_PLUGIN && foreign.failure.detail_length != 0)
            {
                fprintf(stderr, ": %.*s", (int)foreign.failure.detail_length, foreign.failure.detail);
            }
            if (foreign.failure.input < foreign.input_count)
            {
                const ForeignInput* input = &foreign.inputs[foreign.failure.input];
                const String8 path = input->path.length != 0 ? input->path : input->name;
                const bool searched = input->path.length == 0 && (input->flags & BUSTER_FOREIGN_INPUT_LIBRARY) != 0;
                // GNU ld's and lld's words: "attempted static link of dynamic object PATH".
                const char* const place = foreign.failure.error == FOREIGN_ERROR_STATIC ? " " : " in ";
                fprintf(stderr, "%s%s%.*s", place, searched ? "-l" : "", (int)path.length, path.pointer);
                if (foreign.failure.member != 0 && input->kind == FOREIGN_KIND_ARCHIVE && input->item < foreign.archive_count)
                {
                    const ForeignArchive* archive = &foreign.archives[input->item];
                    if (foreign.failure.member - 1 < archive->member_count)
                    {
                        const String8 member = archive->members[foreign.failure.member - 1].name;
                        fprintf(stderr, " (%.*s)", (int)member.length, member.pointer);
                    }
                }
            }
            if (foreign.failure.system_error != 0)
            {
                fprintf(stderr, ": %s", strerror(foreign.failure.system_error));
            }
            // An implicit script's ASSERT (#5036) says its message, quoted at the failure's offset in the
            // script's mapped bytes; an unsupported command names the command word there.
            if ((foreign.failure.import.error == IMPORT_ERROR_ASSERTION || foreign.failure.import.error == IMPORT_ERROR_UNSUPPORTED_SCRIPT) &&
                foreign.failure.input < foreign.input_count)
            {
                const String8 bytes = foreign.inputs[foreign.failure.input].bytes;
                const uint64_t at = foreign.failure.import.offset;
                if (foreign.failure.import.error == IMPORT_ERROR_ASSERTION && at < bytes.length && bytes.pointer[at] == '"')
                {
                    uint64_t end = at + 1;
                    while (end < bytes.length && bytes.pointer[end] != '"')
                    {
                        end += 1;
                    }
                    fprintf(stderr, ": assertion failed: %.*s", (int)(end - at - 1), bytes.pointer + at + 1);
                }
                else if (foreign.failure.import.error == IMPORT_ERROR_UNSUPPORTED_SCRIPT && at < bytes.length)
                {
                    uint64_t end = at;
                    while (end < bytes.length)
                    {
                        const char c = bytes.pointer[end];
                        if (c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '(' || c == ';' || c == '{' || c == '}')
                        {
                            break;
                        }
                        end += 1;
                    }
                    fprintf(stderr, ": unsupported linker script command '%.*s'", (int)(end - at), bytes.pointer + at);
                }
            }
            fprintf(stderr, "\n");
        }
    }
    ends[FOREIGN_DRIVER_STAGE_RESOLVE] = foreign_driver_now();
    // The BASE version definition's name (#5025): the soname, else the output's file name. The version patterns
    // are --version-script's, a script's VERSION patterns joined below (#5036); the link reads all of them.
    String8 version_base = driver.soname;
    String8* version_globals = driver.version_globals;
    String8* version_locals = driver.version_locals;
    uint32_t version_global_count = driver.version_global_count;
    uint32_t version_local_count = driver.version_local_count;
    if (succeeded && !driver.help)
    {
        // A script's VERSION patterns join --version-script's (#5036), and its ENTRY is the entry where
        // -e gave none: the default entry's forced reference (named at argument time, before any script
        // was read) then stops being a regular reference, so an undefined default entry is the loader's
        // discarded name, not an error, as GNU ld leaves a script ENTRY's link.
        if (!driver.entry_given && foreign.script_entry.length != 0 && driver.entry.length != 0 &&
            (driver.entry.length != foreign.script_entry.length || memcmp(driver.entry.pointer, foreign.script_entry.pointer, driver.entry.length) != 0))
        {
            const uint32_t named = foreign_find_name(&foreign, (const uint8_t*)driver.entry.pointer, (uint32_t)driver.entry.length,
                                                     link_hash((const uint8_t*)driver.entry.pointer, driver.entry.length));
            if (named != 0)
            {
                foreign.names.flags[named - 1] &= (uint8_t)~(BUSTER_FOREIGN_NAME_REGULAR_REFERENCED | BUSTER_FOREIGN_NAME_REGULAR_WEAK_REFERENCED);
            }
            driver.entry = foreign.script_entry;
        }
        if (foreign.script_version_global_count != 0)
        {
            version_globals = BUSTER_ARENA_PUSH_ARRAY(&arena, String8, version_global_count + foreign.script_version_global_count);
            if (version_globals != 0)
            {
                if (version_global_count != 0)
                {
                    memcpy(version_globals, driver.version_globals, (uint64_t)version_global_count * sizeof(String8));
                }
                memcpy(version_globals + version_global_count, foreign.script_version_globals,
                       (uint64_t)foreign.script_version_global_count * sizeof(String8));
                version_global_count += foreign.script_version_global_count;
            }
        }
        if (foreign.script_version_local_count != 0)
        {
            version_locals = BUSTER_ARENA_PUSH_ARRAY(&arena, String8, version_local_count + foreign.script_version_local_count);
            if (version_locals != 0)
            {
                if (version_local_count != 0)
                {
                    memcpy(version_locals, driver.version_locals, (uint64_t)version_local_count * sizeof(String8));
                }
                memcpy(version_locals + version_local_count, foreign.script_version_locals,
                       (uint64_t)foreign.script_version_local_count * sizeof(String8));
                version_local_count += foreign.script_version_local_count;
            }
        }
        if (version_base.length == 0)
        {
            const char* base = driver.output.pointer + driver.output.length;
            while (base > driver.output.pointer && base[-1] != '/')
            {
                base -= 1;
            }
            version_base = (String8){ .pointer = (char*)base, .length = (uint64_t)(driver.output.pointer + driver.output.length - base) };
        }
        // A -T script's VERSION command defines the version nodes a --version-script file's would; a file's own
        // (already read) takes precedence when both are given.
        if (driver.version_node_count == 0 && driver.script != NULL && driver.script->version_count != 0)
        {
            ForeignVersionNode* nodes = BUSTER_ARENA_PUSH_ARRAY(&arena, ForeignVersionNode, driver.script->version_count);
            if (nodes == 0)
            {
                succeeded = false;
            }
            if (nodes != 0)
            {
                for (uint32_t n = 0; n < driver.script->version_count; n += 1)
                {
                    const LinkerScriptVersionNode* node = &driver.script->version_nodes[n];
                    nodes[n] = (ForeignVersionNode){
                        .name = node->name,
                        .parent = node->parent,
                        .globals = node->globals,
                        .global_count = node->global_count,
                        .locals = node->locals,
                        .local_count = node->local_count,
                    };
                }
                driver.version_nodes = nodes;
                driver.version_node_count = driver.script->version_count;
            }
        }
    }
    if (succeeded && !driver.help)
    {
        const ForeignLinkOptions options = {
            .entry = driver.relink || foreign_driver_entry_is_number(&driver, NULL) ? (String8){ 0 } : driver.entry,
            .relink = driver.relink,
            .allow_multiple = driver.linker.allow_multiple,
            .no_copy_reloc = driver.linker.nocopyreloc,
            .script = driver.script,
            .dynamic_list = driver.dynamic_list,
            .dynamic_list_count = driver.dynamic_list_count,
            .version_globals = version_globals,
            .version_global_count = version_global_count,
            .version_locals = version_locals,
            .version_local_count = version_local_count,
            .version_nodes = driver.version_nodes,
            .version_node_count = driver.version_node_count,
            .version_base = version_base,
            .export_dynamic = driver.export_dynamic,
            .applies_irelative = driver.startup_irelative,
            .strip_debug = driver.strip_all || driver.strip_debug,
            .concatenate_debug_strings = driver.concatenate_debug_strings,
            .skip_local_hashes = !driver.gc && !driver.dedup_unwind,
            .symbolic = driver.linker.symbolic,
            .pack_relative_relocs = driver.linker.pack_relative_relocs,
            .defsyms = driver.command.defsyms,
            .defsym_count = driver.command.defsym_count,
            .executable_stack = driver.linker.executable_stack,
            .exclude_libs = driver.linker.exclude_libs,
            .exclude_lib_count = driver.linker.exclude_lib_count,
            .no_undefined = driver.no_undefined,
        };
        const RuntimeKind build_kind = driver.relink ? RUNTIME_KIND_SHARED : driver.kind;
        ForeignLinkResult result = driver.gc ? foreign_link_build_for_gc(&converted, &foreign, &arena, &names, build_kind, driver.interpreter, options) :
                                               foreign_link_build_kind(&converted, &foreign, &arena, &names, build_kind, driver.interpreter, options);
        // The conversion's phases, before section GC replaces the link.
        memcpy(convert, converted.phase_nanoseconds, sizeof(convert));
        if (result.error == FOREIGN_LINK_ERROR_NONE && driver.gc)
        {
            const ForeignGcRoots roots = { .entry = foreign_driver_entry(&driver, &foreign, &converted) };
            ForeignLink compacted = { 0 };
            result = foreign_gc_link(&compacted, &foreign, &converted, &roots, &arena, &names);
            if (result.error == FOREIGN_LINK_ERROR_NONE)
            {
                converted = compacted;
            }
        }
        succeeded = result.error == FOREIGN_LINK_ERROR_NONE;
        if (!succeeded)
        {
            foreign_driver_link_error(&driver, &foreign, result);
        }
    }
    ends[FOREIGN_DRIVER_STAGE_CONVERT] = foreign_driver_now();
    if (succeeded && !driver.help)
    {
        for (uint32_t id = 1; succeeded && id < foreign.object_count; id += 1)
        {
            const ForeignObject* object = &foreign.objects[id];
            if (object->elf.section_count != 0 && object->elf.is32 != driver.elf32)
            {
                const String8 path = foreign.inputs[object->input].path;
                fprintf(stderr, "link-foreign: %.*s is ELF%d, the output is ELF%d\n", (int)path.length, path.pointer, object->elf.is32 ? 32 : 64,
                        driver.elf32 ? 32 : 64);
                succeeded = false;
            }
        }
    }
    if (succeeded && !driver.help && driver.relink)
    {
        // A relocatable link has no layout to value a section expression from (#5036), and materialization
        // (which records them) does not run for one: refuse by name from every source that carries one.
        String8 bad_name = { 0 };
        String8 bad_expr = { 0 };
        if (converted.deferred_exprs != 0)
        {
            for (uint32_t n = 0; bad_expr.length == 0 && n < foreign.names.count; n += 1)
            {
                if (converted.deferred_exprs[n].length != 0)
                {
                    bad_name = (String8){ .pointer = (char*)foreign.names.bytes[n], .length = foreign.names.length[n] };
                    bad_expr = converted.deferred_exprs[n];
                }
            }
        }
        for (uint32_t d = 0; bad_expr.length == 0 && d < driver.defsym_count; d += 1)
        {
            if (driver.defsyms[d].section_expr)
            {
                bad_name = driver.defsyms[d].name;
                bad_expr = driver.defsyms[d].expr;
            }
        }
        for (uint32_t a = 0; bad_expr.length == 0 && a < foreign.script_assignment_count; a += 1)
        {
            if (foreign.script_assignments[a].section_expr)
            {
                bad_name = foreign.script_assignments[a].name;
                bad_expr = foreign.script_assignments[a].expr;
            }
        }
        if (bad_expr.length != 0)
        {
            fprintf(stderr, "link-foreign: %.*s: unsupported section expression '%.*s' in a relocatable link\n",
                    (int)bad_name.length, bad_name.pointer, (int)bad_expr.length, bad_expr.pointer);
            succeeded = false;
        }
        else
        {
            const ForeignLinkResult result = foreign_relink_write(&converted, &foreign, driver.output, &arena);
            succeeded = result.error == FOREIGN_LINK_ERROR_NONE;
            if (!succeeded)
            {
                foreign_driver_link_error(&driver, &foreign, result);
            }
        }
    }
    ends[FOREIGN_DRIVER_STAGE_DEDUP_UNWIND] = foreign_driver_now();
    if (succeeded && !driver.help && !driver.relink && driver.dedup_unwind)
    {
        const ForeignGcRoots roots = { .entry = foreign_driver_entry(&driver, &foreign, &converted) };
        const ForeignLinkResult result = foreign_unwind_dedup_link(&deduplicated, &foreign, &converted, &roots, &arena, &names);
        succeeded = result.error == FOREIGN_LINK_ERROR_NONE || result.error == FOREIGN_LINK_ERROR_UNSUPPORTED;
        if (result.error == FOREIGN_LINK_ERROR_NONE)
        {
            converted = deduplicated.converted;
        }
        else if (!succeeded)
        {
            fprintf(stderr, "link-foreign: unwind deduplication failed (%u, object %u, section %u, offset %llu)\n",
                    (unsigned)result.error, result.object, result.import.section, (unsigned long long)result.import.offset);
        }
    }
    ends[FOREIGN_DRIVER_STAGE_DEDUP_UNWIND] = foreign_driver_now();
    if (succeeded && !driver.help && driver.merge_strings)
    {
        ForeignStringsMerge merged = { 0 };
        const ForeignStringsError error = foreign_strings_merge(&converted, &foreign, &arena, &merged);
        succeeded = error == FOREIGN_STRINGS_ERROR_NONE || error == FOREIGN_STRINGS_ERROR_UNSUPPORTED;
        if (!succeeded)
        {
            fprintf(stderr, "link-foreign: string merging failed (%u)\n", (unsigned)error);
        }
    }
    // The SHF_LINK_ORDER sections' links, by the atoms that will be written (foreign_link_publish_orders).
    if (succeeded && !driver.help && !driver.relink)
    {
        const ForeignLinkResult result = foreign_link_publish_orders(&converted, &foreign, &arena);
        succeeded = result.error == FOREIGN_LINK_ERROR_NONE;
        if (!succeeded)
        {
            foreign_driver_link_error(&driver, &foreign, result);
        }
    }
    ends[FOREIGN_DRIVER_STAGE_MERGE_STRINGS] = foreign_driver_now();
    write_begin = ends[FOREIGN_DRIVER_STAGE_MERGE_STRINGS];
    uint64_t* slot_sizes = 0;
    SymbolId entry_symbol = 0;
    if (succeeded && !driver.help && !driver.relink)
    {
        converted.dynamic.soname = driver.kind == RUNTIME_KIND_SHARED ? driver.soname : (String8){ 0 };
        converted.dynamic.runpath = driver.linker.runpath;
        converted.dynamic.old_dtags = driver.linker.old_dtags;
        converted.dynamic.bind_now = driver.linker.bind_now;
        converted.dynamic.flags_1 = driver.linker.flags_1;
        converted.dynamic.origin = driver.linker.origin;
        succeeded = foreign_driver_defsyms_materialize(&driver, &foreign, &converted, &arena) && succeeded;
        entry_symbol = foreign_driver_entry(&driver, &foreign, &converted);
        if (driver.incremental && converted.link.atoms.count > 1)
        {
            slot_sizes = BUSTER_ARENA_PUSH_ARRAY(&arena, uint64_t, converted.link.atoms.count);
            succeeded = slot_sizes != 0;
            if (succeeded)
            {
                slot_sizes[0] = 0;
                for (uint32_t a = 1; a < converted.link.atoms.count; a += 1)
                {
                    const uint8_t cls = converted.link.atoms.class[a];
                    const uint64_t sz = converted.link.atoms.size[a];
                    const String8 sec = converted.link.atoms.section[a];
                    const bool plain_sec = sec.length == 0 || (sec.pointer[0] == '.' && !(sec.length >= 5 && memcmp(sec.pointer, ".note", 5) == 0));
                    const bool paddable = plain_sec && sz > 0 && sz <= (1ull << 28) &&
                                          (cls == BUSTER_LINK_CLASS_TEXT || cls == BUSTER_LINK_CLASS_RODATA ||
                                           cls == BUSTER_LINK_CLASS_DATA || cls == BUSTER_LINK_CLASS_BSS);
                    if (paddable)
                    {
                        const uint64_t min_slack = cls == BUSTER_LINK_CLASS_TEXT ? 256ull : 64ull;
                        const uint64_t raw_slack = sz / 4;
                        const uint64_t slack = raw_slack < min_slack ? min_slack : raw_slack > 65536ull ? 65536ull : raw_slack;
                        slot_sizes[a] = sz + slack;
                    }
                    else
                    {
                        slot_sizes[a] = 0;
                    }
                }
            }
            else
            {
                fprintf(stderr, "link-foreign: out of memory\n");
            }
        }
    }
    if (succeeded && !driver.help && foreign_driver_warnings(&foreign, &converted, &arena) != 0 && driver.linker.fatal_warnings)
    {
        // --fatal-warnings (#5035): the warnings above were printed; the link fails without writing, as GNU ld's does.
        succeeded = false;
    }
    if (succeeded && !driver.help && !foreign_driver_require_defined(&driver, &converted))
    {
        succeeded = false;
    }
    if (succeeded && !driver.help && !driver.relink)
    {
        // The inputs' DWARF, unless -s or -S strips it, as GNU ld strips it.
        bool debug = !driver.strip_all && !driver.strip_debug;
        uint64_t debug_bytes = 0;
        for (uint32_t kind = 0; debug && kind < BUSTER_EXECUTABLE_DEBUG_KINDS; kind += 1)
        {
            debug_bytes += converted.debug.sizes[kind];
        }
        debug = debug && debug_bytes != 0;
        bool names_nul_free = driver.entry.length == 0 || memchr(driver.entry.pointer, 0, driver.entry.length) == 0;
        const ForeignCommand* cmd = foreign.command != 0 ? foreign.command : &driver.command;
        for (uint32_t u = 0; names_nul_free && u < cmd->undefined_count; u += 1)
        {
            const String8 undef = cmd->undefined[u];
            names_nul_free = undef.length == 0 || memchr(undef.pointer, 0, undef.length) == 0;
        }
        // The map (#5034) reads the capture's atom addresses: the run's own, or a local one for this write.
        // A link carrying section expressions (#5036) needs one too, to value them after the first write.
        ExecutableCapture map_capture = { 0 };
        ExecutableCapture* capture = run->capture;
        if (capture == 0 && (driver.map_path != 0 || driver.print_map))
        {
            map_capture.arena = &arena;
            capture = &map_capture;
        }
        ExecutableCapture deferred_capture = { 0 };
        if (capture == 0 && converted.deferred_count != 0)
        {
            deferred_capture.arena = &arena;
            capture = &deferred_capture;
        }
        ForeignDriverWrite write = {
            .link = &converted.link,
            .arena = &arena,
            .options = {
                .path = driver.output,
                .entry = entry_symbol,
                .dynamic = driver.kind != RUNTIME_KIND_STATIC ? &converted.dynamic : 0,
                .runtime = runtime_kind_is_static(driver.kind) ? &converted.runtime : 0,
                .debug_sections = debug ? &converted.debug : 0,
                .script = driver.script,
                .gnu_property = { .pointer = (char*)converted.gnu_property, .length = converted.gnu_property_bytes },
                .max_page_size = driver.linker.max_page_size,
                // A foreign link's input sections keep link order (#5049).
                .link_order = true,
                .no_relro = driver.linker.no_relro,
                .image_base = driver.image_base,
                .has_image_base = driver.has_image_base,
                .text_base = driver.linker.text_base,
                .has_text_base = driver.linker.has_text_base,
                .notext = driver.linker.notext,
                .no_eh_frame_hdr = driver.linker.no_eh_frame_hdr,
                .executable_stack = driver.linker.executable_stack == 1,
                .build_id_style = driver.linker.build_id_style,
                .build_id = driver.linker.build_id,
                .build_id_length = driver.linker.build_id_length,
                .common_page_size = driver.linker.common_page_size,
                .stack_size = driver.linker.stack_size,
                .noseparate_code = driver.linker.separate_code == 2,
                .orphan_handling = driver.linker.orphan_handling,
                .emit_relocs = driver.linker.emit_relocs,
                .hash_style = driver.linker.hash_style,
                .elf32 = driver.elf32,

                // The atoms' bytes are the inputs' private mappings: staged, a chunk is patched in a lane's buffer
                // rather than in pages that each write would copy.
                .stage = true,
                .slot_sizes = slot_sizes,
                .capture = capture,
                .names_nul_free = names_nul_free,
            },
            .strip_all = driver.strip_all,
            .discard_locals = driver.linker.discard_locals,
            .symbols_ready = true,
        };
        lane_flow_round_begin(active_flow, FOREIGN_FLOW_WRITE, &write, lanes);
        foreign_driver_write_lane(&write);
        lane_flow_round_end(active_flow);
        succeeded = write.succeeded;
        written = write.result;
        if (succeeded && converted.deferred_count != 0)
        {
            // Value the section expressions from the first write's captured layout, then write again with
            // them (#5036): the values do not move the layout, so the second write lays out identically.
            bool valued = capture != 0 && capture->captured && capture->section_names != 0;
            uint32_t at = 0;
            while (valued && at < converted.deferred_count)
            {
                const ForeignDeferredAssignment* deferred = &converted.deferred[at];
                ForeignDriverExpr expr = { .allow_sections = true, .capture = capture };
                uint64_t value = 0;
                if (foreign_driver_expr_run(&expr, deferred->expr, &value) && deferred->symbol < converted.link.symbols.count)
                {
                    converted.link.symbols.value[deferred->symbol] = value;
                }
                else
                {
                    fprintf(stderr, "link-foreign: %.*s: unsupported section expression '%.*s'\n",
                            (int)deferred->name.length, deferred->name.pointer, (int)deferred->expr.length, deferred->expr.pointer);
                    valued = false;
                }
                at += 1;
            }
            if (!valued)
            {
                if (capture == 0 || !capture->captured || capture->section_names == 0)
                {
                    const ForeignDeferredAssignment* deferred = &converted.deferred[0];
                    fprintf(stderr, "link-foreign: %.*s: cannot value section expression '%.*s' after layout\n",
                            (int)deferred->name.length, deferred->name.pointer, (int)deferred->expr.length, deferred->expr.pointer);
                }
                // The first write's output carries placeholder values: it must not stand.
                char* path = BUSTER_ARENA_PUSH_ARRAY(&arena, char, driver.output.length + 1);
                if (path != 0)
                {
                    memcpy(path, driver.output.pointer, driver.output.length);
                    path[driver.output.length] = 0;
                    (void)remove(path);
                }
                succeeded = false;
            }
            else
            {
                lane_flow_round_begin(active_flow, FOREIGN_FLOW_WRITE, &write, lanes);
                foreign_driver_write_lane(&write);
                lane_flow_round_end(active_flow);
                succeeded = write.succeeded;
                written = write.result;
            }
        }
        if (succeeded && capture != 0 && capture->captured && (driver.map_path != 0 || driver.print_map))
        {
            FILE* map_out = driver.print_map ? stdout : fopen(driver.map_path, "w");
            if (map_out != 0)
            {
                foreign_driver_write_map(map_out, &foreign, &converted, capture, driver.output.pointer, driver.cref, &arena);
                if (map_out != stdout)
                {
                    fclose(map_out);
                }
            }
            else
            {
                fprintf(stderr, "link-foreign: cannot write map file %s\n", driver.map_path);
            }
        }
        if (!succeeded)
        {
            const ExecutableResult* failure = &write.result;
            fprintf(stderr, "link-foreign: executable writing failed: %s", foreign_driver_executable_error_name(failure->error));
            if (failure->cause != EXECUTABLE_CAUSE_NONE)
            {
                fprintf(stderr, " (%s)", foreign_driver_executable_cause_name(failure->cause));
            }
            // The symbol's name, where it has one: a __start_ or __stop_ name whose SHF_LINK_ORDER sections section GC
            // dropped is one, as lld finds such a name undefined.
            const Link* written_link = &converted.link;
            const NameId failed_name = failure->symbol != 0 && failure->symbol < written_link->symbols.count ? written_link->symbols.name[failure->symbol] : 0;
            if (failed_name != 0 && failed_name < written_link->names.count)
            {
                fprintf(stderr, ": %.*s", (int)written_link->names.length[failed_name], (const char*)written_link->names.bytes[failed_name]);
            }
            fprintf(stderr, " (atom %u, symbol %u, fixup %u", failure->atom, failure->symbol, failure->fixup);
            if (failure->cause != EXECUTABLE_CAUSE_NONE)
            {
                fprintf(stderr, ", value %llu, limit %llu", (unsigned long long)failure->value, (unsigned long long)failure->limit);
            }
            fprintf(stderr, ")");
            if (failure->system_error != 0)
            {
                fprintf(stderr, ": %s", strerror(failure->system_error));
            }
            fprintf(stderr, "\n");
        }
    }
    ends[FOREIGN_DRIVER_STAGE_WRITE] = foreign_driver_now();
    const bool time = driver.time && succeeded;
    // The resolution's lane states, which foreign_release frees, give their phases' times first.
    uint64_t resolve[FOREIGN_PHASES];
    foreign_driver_resolve_phases(&foreign, resolve);
    if (run->capture_state && succeeded && !driver.help)
    {
        runtime_release(&runtime);
        run->out_foreign = foreign;
        run->out_converted = converted;
        run->out_driver = driver;
        run->out_arena = arena;
        run->out_names = names;
        run->out_written = written;
        run->out_slot_sizes = slot_sizes;
        run->out_slot_count = slot_sizes != 0 ? converted.link.atoms.count : 0;
        run->out_entry_symbol = entry_symbol;
        run->out_captured = true;
    }
    else if (!run->terminal || BUSTER_SANITIZER_RESOURCES)
    {
        foreign_release(&foreign);
        runtime_release(&runtime);
        arena_release(&names);
        arena_release(&arena);
    }
    ends[FOREIGN_DRIVER_STAGE_RELEASE] = foreign_driver_now();
    if (time)
    {
        // The session's lanes, which lane 0 knows since it began serving them, and those it asked for: on 1-lane small
        // links no LaneSession was created, so use run->asked_lanes (1).
        const uint32_t asked = lane_session_current() != NULL ? lane_session_asked() : run->asked_lanes;
        foreign_driver_report(lanes, lane_session_settle(), asked < run->asked_lanes ? asked : run->asked_lanes, driver.lanes == 0, object_bytes, resolve, convert, begin, ends,
                              write_begin, &written);
    }
    return succeeded ? 0 : 1;
}

// The link's flow, which every lane of its session runs (#905), a LaneFlow: lane 0 links alone, and each of its stages'
// wide parts is a round, which lane 0 runs its part of itself and the other lanes follow by its kind (ForeignFlowRound).
static void foreign_driver_flow(void* argument)
{
    ForeignDriverRun* run = argument;
    if (lane_index() == 0)
    {
        // The lanes asked for, which lane 1 starts while lane 0 opens the first inputs: lane 0 learns how they started
        // before the resolution (foreign_driver_link).
        run->session_lanes = lane_count();
        run->lanes_end = foreign_driver_now();
        lane_flow_begin(&run->flow);
        run->result = foreign_driver_link(run);
        lane_flow_end(&run->flow);
    }
    else
    {
        void* operation = 0;
        for (uint32_t round = lane_flow_next(&run->flow, &operation); round != FOREIGN_FLOW_END; round = lane_flow_next(&run->flow, &operation))
        {
            if (operation != 0)
            {
                switch ((ForeignFlowRound)round)
                {
                    case FOREIGN_FLOW_RESOLVE: foreign_lane_main(operation); break;
                    case FOREIGN_FLOW_CONVERT: foreign_link_lane(operation); break;
                    case FOREIGN_FLOW_WRITE: foreign_driver_write_lane(operation); break;
                    case FOREIGN_FLOW_END: break;
                }
            }
            lane_widen();
        }
    }
}

// The command's arguments, then (without --lanes) its interpreter and first inputs (#4273) before any thread starts,
// so links whose objects pay for one lane run with zero worker threads; otherwise its session (#905), of as many lanes
// as it will take (at most one per core of its CPUs without --lanes), which stay parked for the process's exit. A
// session whose threads can't start runs the link on one lane, --lanes or not; --time reports the lanes it ran on.
#if BUSTER_FOREIGN_DRIVER_STANDALONE
static int run_foreign_link(int argc, char** argv)
{
    ForeignDriverRun run = { .begin = foreign_driver_now(), .terminal = true, .result = 1 };
    run.arena = arena_reserve(1ull << 36);
    run.names = arena_reserve(1ull << 34);
    run.succeeded = run.arena.base != 0 && run.names.base != 0 && foreign_driver_arguments(&run.driver, argc, argv, &run.arena);
    if (run.driver.version)
    {
        // -v/-V/--version (#5033): the identification probes' line, and exit, as GNU ld's do.
        printf("buster link-foreign (GNU ld-compatible, development build)\n");
        run.result = 0;
    }
    else
    {
        // A refused reservation or commit isn't a command line's fault: its report ends the run (arena_failure).
        if ((!run.succeeded && arena_failure.error == 0) || run.driver.help)
        {
            foreign_driver_usage();
        }
        const uint32_t cpus = foreign_driver_cpus();
        const uint32_t asked = run.driver.lanes != 0 ? run.driver.lanes : BUSTER_FOREIGN_DRIVER_LANES;
        run.most = asked < cpus ? asked : cpus;
        run.arguments_end = foreign_driver_now();
        uint32_t session_ask = run.succeeded && !run.driver.help ? run.most : 1;
        if (run.succeeded && !run.driver.help && run.driver.lanes == 0 && run.most > 1)
        {
            foreign_begin(&run.foreign, &run.driver.command, run.most);
            run.object_bytes = foreign_open_first(&run.foreign, BUSTER_FOREIGN_DRIVER_LANE_BYTES);
            run.preopened = true;
            run.open_pre_end = foreign_driver_now();
            const bool all_opened = run.foreign.input_count == 0 ||
                                    run.foreign.inputs[run.foreign.input_count - 1].kind != FOREIGN_KIND_NONE ||
                                    run.foreign.inputs[run.foreign.input_count - 1].path.length != 0;
            session_ask = run.object_bytes < BUSTER_FOREIGN_DRIVER_LANE_BYTES ? 1 :
                          all_opened ? foreign_driver_lanes(run.object_bytes, run.most) : run.most;
        }
        else
        {
            run.open_pre_end = run.arguments_end;
        }
        run.asked_lanes = session_ask;
        // Start a LaneSession only when more than one lane is requested; 1-lane links run directly without threads.
        bool ran_session = false;
        if (session_ask > 1)
        {
            Arena memory = arena_reserve(sizeof(LaneSession) + _Alignof(LaneSession));
            LaneSession* session = BUSTER_ARENA_PUSH_ARRAY(&memory, LaneSession, 1);
            const uint32_t per_core = run.driver.lanes == 0 ? BUSTER_LANE_SESSION_PER_CORE : 0;
            const uint32_t flags = BUSTER_LANE_SESSION_LAZY | BUSTER_LANE_SESSION_PARK_AT_END | per_core;
            bool thp_changed = false;
            int thp_previous = 0;
            foreign_driver_thp_begin(session_ask, &thp_changed, &thp_previous);
            ran_session = session != NULL && lane_session_run(session, session_ask, NULL, foreign_driver_flow, &run, flags) != 0;
            foreign_driver_thp_end(thp_changed, thp_previous);
            if (!ran_session)
            {
                // The link runs on one lane instead: a session's refused memory is no failure of the link's.
                arena_failure = (ArenaFailure){ 0 };
            }
        }
        if (!ran_session)
        {
            run.session_lanes = 1;
            run.lanes_end = foreign_driver_now();
            const Lane group = lane_alone();
            lane_flow_begin(&run.flow);
            run.result = foreign_driver_link(&run);
            lane_flow_end(&run.flow);
            lane_restore(group);
        }
        // A failure whose cause was a refused reservation or commit (arena_failure, which the arena sets only when even its
        // compact shape was refused) names it, after whatever the link printed, as lane.c words it (#5164):
        // tests/arena/resources.c runs the command under such refusals.
        if (run.result != 0 && arena_failure.error != 0)
        {
            arena_report_failure(stderr, "the link", 0);
        }
    }
    return run.result;
}
#endif
