// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The types of a converted link, for `debug` and others that come before `convert`.
#pragma once

#include <buster/base.h>
#include <buster/string.h>
#include <buster/linker/link.h>
#include <buster/linker/import.h>
#include <buster/linker/script.h>
#include <buster/linker/write.h>
#include <buster/linker/resolve.h>
#include <buster/linker/unwind.h>

// Structures of later modules, of which this one only has pointers.
typedef struct ForeignLinkUnwind ForeignLinkUnwind;
typedef struct ForeignScript ForeignScript;

struct ForeignLinkUnwind
{
    ForeignLinkUnwind* next;
    uint32_t section;
    ForeignUnwind plan;
};

typedef enum ForeignLinkError
{
    FOREIGN_LINK_ERROR_NONE,
    FOREIGN_LINK_ERROR_INPUT,
    FOREIGN_LINK_ERROR_MEMORY,
    FOREIGN_LINK_ERROR_CAPACITY,
    FOREIGN_LINK_ERROR_DUPLICATE,
    FOREIGN_LINK_ERROR_UNDEFINED,
    FOREIGN_LINK_ERROR_UNSUPPORTED,
    FOREIGN_LINK_ERROR_IMPORT,
    FOREIGN_LINK_ERROR_LINK,
    FOREIGN_LINK_ERROR_IFUNC,
    // A compressed debug section that doesn't decompress: a compression other than zlib, or a malformed stream.
    FOREIGN_LINK_ERROR_COMPRESSION,
    // An SHF_LINK_ORDER section that can't be ordered: its sh_link section has no atom in the output, or sections
    // without the flag share its name with a __start_ or __stop_ reference (foreign_link_orders, foreign_link_bounds_plan).
    FOREIGN_LINK_ERROR_LINK_ORDER,
    // A copy relocation against a protected definition: GNU ld refuses it ("copy relocation against non-copyable
    // protected symbol"), since the copy would diverge from the library's own (foreign_link_copies_marked, #4905).
    FOREIGN_LINK_ERROR_COPY_PROTECTED,
    // A kept .preinit_array in a shared library: GNU ld refuses it ("DT_PREINIT_ARRAY in shared object"), since a
    // shared object's preinitializers have no defined order to run in (#5027).
    FOREIGN_LINK_ERROR_PREINIT,
    // A TLS definition referenced non-TLS-ly, or the reverse (#5037): the name, the referencing object and
    // the defining object and its section say which symbols mismatch.
    FOREIGN_LINK_ERROR_TLS_MISMATCH,
    // A retained relocation against a symbol in a discarded (COMDAT) section (#5037).
    FOREIGN_LINK_ERROR_DISCARDED_REFERENCE,
    // A selected input requests an executable stack (.note.GNU-stack with SHF_EXECINSTR) and -z execstack wasn't
    // given: refused by input and section, as lld refuses it (#5031).
    FOREIGN_LINK_ERROR_EXEC_STACK,
    // A --defsym whose symbol has no place it can take (#5848): the result's name is the one defined, its symbol_name the
    // symbol and its place_section why.
    FOREIGN_LINK_ERROR_DEFSYM,
    // An SHF_EXCLUDE section -r doesn't write (#5909): the result's object has it and its place_section names it.
    FOREIGN_LINK_ERROR_EXCLUDED,
} ForeignLinkError;

typedef struct ForeignLinkResult ForeignLinkResult;
struct ForeignLinkResult
{
    ForeignLinkError error;
    uint32_t object;
    // ForeignNames index plus one, or zero when the failure is not about a global name.
    uint32_t name;
    ImportResult import;
    // A TLS mismatch's defining object and section (#5037), for its report; tls_definition says which side is TLS.
    uint32_t definition;
    String8 definition_section;
    bool tls_definition;
    // A discarded-section reference's discarded section and the referencing place (#5037): the section
    // named and the relocation's r_offset within it, for the location the report prints.
    String8 discarded_section;
    // A discarded-reference symbol's own name when the conversion's table has none for it (a local) (#5037).
    String8 symbol_name;
    String8 place_section;
    uint64_t place_offset;
    bool has_place;
};

// The conversion's phases, which link-foreign's --time reports, each from the end of the one before to its own on the
// thread that takes the steps (lane 0 on lanes, whose syncs end the passes after every lane's part): the libraries, the
// order and every object's sections and locals; the global names' symbols; the objects' maps of them; the COMDAT unwind
// plans' symbols and the __start_ and __stop_ sections; the relocations; the bounds' relocations, the copies, _DYNAMIC
// and the IFUNCs' refusal; link_check; and a PIE's exports.
typedef enum ForeignLinkPhase
{
    FOREIGN_LINK_PHASE_SECTIONS,
    FOREIGN_LINK_PHASE_NAMES,
    FOREIGN_LINK_PHASE_MAPS,
    FOREIGN_LINK_PHASE_UNWIND,
    FOREIGN_LINK_PHASE_RELOCATIONS,
    FOREIGN_LINK_PHASE_COPIES,
    FOREIGN_LINK_PHASE_CHECK,
    FOREIGN_LINK_PHASE_EXPORTS,
    FOREIGN_LINK_PHASE_DEBUG,
    FOREIGN_LINK_PHASES,
} ForeignLinkPhase;

typedef struct ForeignLink ForeignLink;
typedef struct ForeignVersionNode ForeignVersionNode;

struct ForeignLink
{
    Link link;
    // Canonical symbol by ForeignNames index, and input-index maps by ForeignObject index.
    SymbolId* names;
    ImportObject* objects;
    // Every regular object's ForeignObject.rare together, and the ids, first to last, that a crt object may have
    // (BUSTER_FOREIGN_RARE_CRT): what the names' decisions ask, without reading each name's object.
    uint8_t rare;
    uint32_t crt_first;
    uint32_t crt_last;
    ExecutableDynamic dynamic;
    // A static executable's and a static PIE's (foreign_link_static_finish).
    ExecutableRuntime runtime;
    // The merged .note.gnu.property (#5024): one NT_GNU_PROPERTY_TYPE_0 note in the output arena, or null.
    uint8_t* gnu_property;
    uint32_t gnu_property_bytes;
    // The caller's linker script (ForeignLinkOptions.script), or null: its defined names are absolute here,
    // valued by the writer's scripted layout.
    const LinkerScript* script;
    // -Bsymbolic's mode and -z pack-relative-relocs (ForeignLinkOptions'): foreign_link_decide_name and
    // foreign_link_libraries read them (#5033).
    uint32_t symbolic;
    bool pack_relative_relocs;
    // --defsym's definitions (ForeignLinkOptions.defsyms): foreign_link_decide_name reads them (#5034).
    const ForeignDefsym* defsyms;
    uint32_t defsym_count;
    // --version-script's named nodes (#5025), borrowed from the options: a definition matching a node's
    // globals exports at index node + 2, and the nodes are the output's version definitions after BASE.
    const ForeignVersionNode* version_nodes;
    uint32_t version_node_count;
    String8 version_base;
    // .symver alias symbols (#5025), in scan order: each alias's canonical symbol, and the distinct
    // symver-only version names appended after the script nodes' definitions.
    SymbolId* version_aliases;
    SymbolId* version_alias_for;
    uint32_t version_alias_count;
    // The symbols in version_alias_for, a bit each, or null.
    uint64_t* version_aliased;
    String8* symver_versions;
    uint32_t symver_version_count;
    bool version_aliases_created;
    // --allow-multiple-definition's and --exclude-libs' (ForeignLinkOptions'): foreign_link_decide_name reads them.
    bool allow_multiple;
    const String8* exclude_libs;
    uint32_t exclude_lib_count;
    // --no-undefined's (ForeignLinkOptions.no_undefined): foreign_link_decide_name reads it (#5043).
    bool no_undefined;
    // -z nocopyreloc and -z notext (ForeignLinkOptions', mirrored at build start).
    bool no_copy_reloc;
    bool notext;
    // Compiled once in the conversion's scratch. Visibility, versions and exports share each name's decision.
    ForeignScript* version_script;
    // The selected objects' debug sections, as parts of the inputs' bytes with their relocations (linker/debug.c).
    ExecutableDebugSections debug;
    // Original library version index -> output version index, one table per ForeignLibrary; null for dropped DSOs.
    uint16_t** library_versions;
    ForeignLinkUnwind** unwind;
    uint32_t* unwind_changed_symbol;
    bool unwind_has_changed;
    bool unwind_has_global_changed;
    // Whether the inputs have an R_X86_64_NONE, which makes no fixup but keeps what it refers to under section GC
    // (foreign_gc_link_holds).
    bool has_none;
    // Deferred copy relocations and canonical PLT exports under --gc-sections (#6627): skipped in
    // foreign_link_build_for_gc and resolved on surviving fixups inside foreign_gc_link_compact.
    bool defer_copies;
    bool has_shared_names;
    // The copy relocations' definitions (foreign_link_copies): every symbol defined at a copy, its aliases among them,
    // each exported at its version; and per copy the one symbol its R_X86_64_COPY names.
    SymbolId* copy_exports;
    uint32_t copy_export_count;
    SymbolId* copies;
    uint32_t copy_count;
    // Each phase's time, in nanoseconds, from foreign_link_build_mode.
    uint64_t phase_nanoseconds[FOREIGN_LINK_PHASES];
};

// The __start_ and __stop_ names a link defines, and their sections (foreign_link_bounds_plan).
typedef struct ForeignLinkBounds ForeignLinkBounds;

// What the caller asks of a conversion: for a static link, the entry's name and the caller's word that the output's own
// startup applies its IRELATIVE relocations (link-foreign's --startup-applies-irelative), which the conversion asks
// only when glibc's startup doesn't (foreign_link_startup_applies); whether the output leaves the inputs' DWARF out
// (link-foreign's -S and -s), which then isn't built (foreign_debug_build); and whether its sections of strings are
// concatenated, a copy of each string an object, rather than merged (link-foreign's --no-merge-debug-strings).
// One --version-script version node (#5025): its name, its parent node's name (empty for none), and the
// patterns declared in its block. The BASE definition (the soname) is the writer's implied first entry.
typedef struct ForeignVersionNode ForeignVersionNode;
struct ForeignVersionNode
{
    String8 name;
    String8 parent;
    const String8* globals;
    uint32_t global_count;
    const String8* locals;
    uint32_t local_count;
};

// ---------------------------------------------------------------------------------------------------------------------
// __start_ and __stop_
//
// As GNU ld and lld define them: when something refers to __start_NAME or __stop_NAME and input sections are named
// NAME, a C identifier, the output's section of that name starts and ends there, and both linkers define the two names
// global and protected, of no size. The input sections of the name, in input order, become one atom of their class (of
// the shared unit, BUSTER_LINK_UNIT_SHARED, since they come from several inputs), each at its alignment after the one
// before, with their symbols and fixups moved into it and the old atoms left empty. Only an undefined name with one of
// the prefixes asks for this, so that a link without one reads no section's name; an index maps each spelling to its group, and
// the symbols' move is tested 16 at a time against a map of the merged atoms.
//
// A name whose sections are all SHF_LINK_ORDER ones isn't merged (ForeignLinkBounds.deferred, #4305): the writer
// orders them by their linked sections' addresses, which the conversion doesn't know, and bounds them as one run.

typedef struct ForeignLinkBound ForeignLinkBound;
struct ForeignLinkBound
{
    uint32_t object;
    uint32_t section;
    uint32_t relocation_section;
    // Its place in its group's merged atom.
    uint64_t base;
};

struct ForeignLinkBounds
{
    // The names that ask (ForeignNames ids), each one's group (a section name) and whether it is __stop_'s.
    uint32_t* names;
    uint32_t* name_groups;
    uint8_t* stops;
    uint32_t name_count;
    uint64_t* defined;
    // The names of the groups whose every section is an SHF_LINK_ORDER one (a bitset by ForeignNames id): their sections
    // stay atoms of their own, which the writer orders by their linked sections' addresses and bounds as one run
    // (executable_bound_sections), so their names are the writer's to define (foreign_link_decide_name).
    uint64_t* deferred;
    uint32_t* group_begin;
    AtomId* group_atoms;
    uint64_t* group_sizes;
    uint32_t group_count;
    // One contiguous range per group, in input order within each range.
    ForeignLinkBound* sections;
};
