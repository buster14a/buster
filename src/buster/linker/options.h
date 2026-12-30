// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Options about the output.
#pragma once

#include <buster/base.h>
#include <buster/string.h>
#include <buster/arena.h>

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

const char* linker_options_single_dash(const char* argument, Arena* arena);

bool linker_options_prints(const char* argument);

bool linker_options_parse(LinkerOptions* options, int count, char** arguments, int* index, Arena* arena);

bool linker_options_finish(LinkerOptions* options, Arena* arena);

void linker_options_diagnose(const LinkerOptions* options, const char* prefix);
