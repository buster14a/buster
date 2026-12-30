// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Makes a link of the resolved inputs.
#pragma once

#include <buster/base.h>
#include <buster/string.h>
#include <buster/arena.h>
#include <buster/linker/link.h>
#include <buster/linker/import.h>
#include <buster/linker/runtime.h>
#include <buster/linker/script.h>
#include <buster/linker/resolve.h>
#include <buster/linker/converted.h>
#include <elf.h>

ForeignLinkUnwind* foreign_link_unwind(const ForeignLink* output, uint32_t object, uint32_t section);

String8 foreign_link_relocation_bytes(const ForeignLink* output, const ForeignObject* input, uint32_t id, const Elf64_Shdr* header);

typedef struct ForeignScript ForeignScript;

// The most aliases (a library's other names at a copy's address that the link has no symbol of) a copy may add: glibc's
// have at most three names (environ, _environ and __environ).
#define BUSTER_FOREIGN_LINK_COPY_ALIASES 4

typedef struct ForeignLinkOptions ForeignLinkOptions;
struct ForeignLinkOptions
{
    String8 entry;
    // The caller's linker script, or null: a static executable's alone (the driver refuses it for other kinds).
    const LinkerScript* script;
    // --dynamic-list's and --export-dynamic-symbol(-list)'s names: exported where the link defines them visibly
    // (a dynamic executable's and a static PIE's .dynsym); in a shared library (#6639), `has_dynamic_list` binds
    // all unlisted definitions locally and keeps listed definitions preemptible.
    String8* dynamic_list;
    uint32_t dynamic_list_count;
    bool has_dynamic_list;
    // -E/--export-dynamic: every global a regular object defines is exported (a dynamic executable's extension
    // points, as PostgreSQL's backend needs, #4973); a shared library exports them already.
    bool export_dynamic;
    // Anonymous patterns (#4989), consulted only for names that no version node matches.
    const String8* version_globals;
    uint32_t version_global_count;
    const String8* version_locals;
    uint32_t version_local_count;
    // --version-script's named nodes (#5025), in script order, and the BASE definition's name (the soname,
    // else the output's name): a definition matching a node's globals exports at that node's index.
    const ForeignVersionNode* version_nodes;
    uint32_t version_node_count;
    String8 version_base;
    bool applies_irelative;
    bool strip_debug;
    bool concatenate_debug_strings;
    bool skip_local_hashes;
    // --emit-relocs: the link keeps each fixup's ELF type (LinkFixups.elf_type), as a relinkable output's does.
    bool emit_relocs;
    // -Bsymbolic-functions / -Bsymbolic-non-weak-functions / -Bsymbolic (#5033): 0 none, 1 functions,
    // 2 non-weak functions, 3 every symbol: a shared library's own definitions of the matching kind are
    // marked protected here, so the writer binds the library's references to them locally while they stay
    // exported, as GNU ld binds them with -Bsymbolic (which also sets DF_SYMBOLIC, mode 3's).
    uint32_t symbolic;
    // -z pack-relative-relocs (#5033): RELATIVE relocations packed into DT_RELR where a needed library
    // defines GLIBC_ABI_DT_RELR for the loader to take them.
    bool pack_relative_relocs;
    // --defsym's definitions (#5034), borrowed: an absolute symbol of this value, winning over an object's
    // own definition of the name, as GNU ld's does.
    const ForeignDefsym* defsyms;
    uint32_t defsym_count;
    // -z execstack / -z noexecstack, last of them: 0 unset (a selected input's executable-stack request is
    // refused), 1 the stack is executable, 2 it is not (the option overrides the request) (#5031).
    uint32_t executable_stack;
    // --allow-multiple-definition / -z muldefs: the resolver's earliest strong definition wins where two meet.
    bool allow_multiple;
    // --exclude-libs' libraries, borrowed: a definition from a matching archive member is hidden in a
    // shared library, so it is not exported.
    const String8* exclude_libs;
    uint32_t exclude_lib_count;
    // --no-undefined / -z defs (#5043): a shared library's own strong references to nothing are refused
    // here instead of left to the loader.
    bool no_undefined;
    // -r: a partial link's conversion (undefined references deferred, IFUNCs and dynamic symbols carried, no
    // entry required); the caller writes the merged object itself (linker/relink.c).
    bool relink;
    // -z nocopyreloc: a reference needing a copy relocation is refused instead of satisfied by one.
    bool no_copy_reloc;
    // -z notext: the loader relocates the words of sections that aren't written too, so that none needs a copy.
    bool notext;
};

// `interpreter` is a dynamic PIE's alone. A shared library's soname is its caller's to set in the result's
// ExecutableDynamic (empty for none).
ForeignLinkResult foreign_link_build_kind(ForeignLink* output, const Foreign* foreign, Arena* arena, Arena* name_arena, RuntimeKind kind,
                                                                         String8 interpreter, ForeignLinkOptions options);
ForeignLinkResult foreign_link_build_for_gc(ForeignLink* output, const Foreign* foreign, Arena* arena, Arena* name_arena, RuntimeKind kind, String8 interpreter,
                                                                           ForeignLinkOptions options);

// The resolver has already validated these tables. Count only local symbol records here: globals are represented
// once per resolved name, so sizing by every input's full symbol table would reserve that handoff a second time.
// One .symver definition in a regular object (#5025): base name, version (without the @s), hidden?
typedef struct ForeignSymver ForeignSymver;
struct ForeignSymver
{
    String8 base;
    String8 version;
    bool hidden;
    uint32_t name; // foreign name index + 1 of the base
    uint32_t object;
    uint32_t symbol; // the defining symbol's index in its object
    bool strong;
    uint32_t second; // the object of the next strong definition of the same, or 0
};

bool foreign_link_same_text(const String8* a, const String8* b);

uint32_t foreign_link_symver_scan(const Foreign* foreign, ForeignSymver* records);

bool foreign_link_text_is_name(const ForeignNames* names, uint32_t name, const char* text);

// --version-script (#6372). Compile the lists once, before the name lanes start.
// Each lane reads the same tables and owns the decision slots of the names it converts. Exports read them
// after the lanes have joined. The tables and the decisions live only until the conversion ends.

typedef struct ForeignScriptDecision ForeignScriptDecision;
struct ForeignScriptDecision
{
    uint32_t node;
    uint8_t rank;
    bool global;
    bool matched;
};

typedef struct ForeignScriptRule ForeignScriptRule;
struct ForeignScriptRule
{
    const ForeignScriptRule* next;
    String8 text;
    ForeignScriptDecision decision;
    bool literal;
};

struct ForeignScript
{
    ForeignScriptDecision* decisions;
    ForeignScriptDecision fallback;
    ForeignScriptDecision strongest;
    const ForeignScriptRule* prefix[64];
    const ForeignScriptRule* suffix[64];
    const ForeignScriptRule* contains[64];
    const ForeignScriptRule* other;
    // The exact names, for name@VERSION's entries: those have the bare name's text and the top bits of its hash, but not its id.
    const ForeignScriptRule* exact[64];
    // Each bit represents a group of required literal runs. Collisions only admit extra candidates.
    uint8_t filter[3][64];
    uint64_t runs;
};

ForeignLinkResult foreign_link_copies(ForeignLink* output, const Foreign* foreign, Arena* arena, bool has_shared_names, RuntimeKind kind);

// SHF_LINK_ORDER
//
// An allocated section with SHF_LINK_ORDER (patchable function entries' __patchable_function_entries, an address-sorted
// metadata table) depends on its sh_link section: the gABI orders such sections of an output section as their linked
// sections are ordered, and GNU ld and lld keep one exactly when its linked section is kept. The pairs of atoms,
// (dependent, linked), come from the selected objects' section maps: only an object whose header pass found such a
// section (ForeignObject.link_order_section) is read again, eight headers a time from that one, and each batch's
// atoms are gathered and its pairs compressed. A dependent whose linked section has no atom (excluded, unallocated, or
// a discarded COMDAT copy's, which foreign_discard_link_orders discards with it) can't be ordered: refused, by object
// and section. The pairs feed section GC's edges (linker/gc_link.c) and the writer's column (foreign_link_publish_orders).

typedef struct ForeignLinkOrders ForeignLinkOrders;
struct ForeignLinkOrders
{
    AtomId* dependent;
    AtomId* linked;
    uint32_t count;
};

ForeignLinkResult foreign_link_orders(const Foreign* foreign, const ImportObject* objects, Arena* arena, ForeignLinkOrders* orders);

ForeignLinkResult foreign_link_publish_orders(ForeignLink* output, const Foreign* foreign, Arena* arena);

void foreign_link_version_mark_weak(ForeignLink* output);

uint32_t foreign_link_name_id(const Foreign* foreign, String8 name);

void foreign_link_lane(void* argument);
