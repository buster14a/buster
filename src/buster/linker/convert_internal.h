// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// What the files of `convert` share, and what its tests look at.
#pragma once

#include <buster/base.h>
#include <buster/string.h>
#include <buster/arena.h>
#include <buster/lane.h>
#include <buster/linker/link.h>
#include <buster/linker/import.h>
#include <buster/linker/runtime.h>
#include <buster/linker/script.h>
#include <buster/linker/resolve.h>
#include <buster/linker/converted.h>
#include <buster/linker/convert.h>
#include <elf.h>
#include <string.h>

ForeignLinkResult foreign_link_object_unwind(const ForeignLink* output, const Foreign* foreign, uint32_t id, bool prune_orphans, Arena* arena, ForeignLinkUnwind** list);

bool foreign_link_unwind_table(ForeignLink* output, const Foreign* foreign, Arena* arena);

ForeignLinkResult foreign_link_prepare_unwind(ForeignLink* output, const Foreign* foreign, bool prune_orphans, Arena* arena);

uint64_t foreign_link_unwind_bytes(const ForeignLinkUnwind* frame);

ForeignLinkUnwind* foreign_link_unwind_copy(const ForeignLinkUnwind* frame, Arena* arena);

ForeignLinkResult foreign_link_finish_unwind(ForeignLink* output, const Foreign* foreign, Arena* arena);

ImportResult foreign_link_unwind_references(const ForeignLink* output, const Foreign* foreign, uint32_t id, uint32_t section, String8 entries);

bool foreign_link_bounded(const ForeignLinkBounds* plan, uint32_t name);
bool foreign_link_deferred(const ForeignLinkBounds* plan, uint32_t name);

ForeignLinkResult foreign_link_build(ForeignLink* output, const Foreign* foreign, Arena* arena, Arena* name_arena);
ForeignLinkResult foreign_link_build_dynamic(ForeignLink* output, const Foreign* foreign, Arena* arena, Arena* name_arena, String8 interpreter);

bool foreign_link_capacity(const Foreign* foreign, uint64_t bound_groups, uint64_t extra_atoms, uint64_t extra_names, LinkCapacity* capacity,
                                  bool* has_shared_names);

bool foreign_link_reversed_section(const Foreign* foreign, uint32_t object_id, uint32_t section, uint64_t size);

uint64_t foreign_link_mirror_entry(uint64_t offset, uint64_t size);

ImportResult foreign_link_sections(ForeignLink* output, const Foreign* foreign, const ForeignObject* input, uint32_t id, Arena* arena);

bool foreign_link_object_vector(ForeignLink* output, const Foreign* foreign, const ForeignObject* input, uint32_t id, AtomId lane_atom_base,
                                                               bool skip_local_hashes);

bool foreign_link_linker_name(RuntimeKind kind, const uint8_t* bytes, uint32_t length);

bool foreign_link_relaxed_name(RuntimeKind kind, const uint8_t* bytes, uint32_t length);

bool foreign_link_tls_module_base_name(const uint8_t* bytes, uint32_t length);

uint8_t foreign_link_linker_visibility(const uint8_t* bytes, uint32_t length);

// What foreign_link_names does with a name: whether it gets a symbol (`kept`), and the symbol's atom, value, size,
// flags, source, version and object; for a common symbol, its new atom's class, alignment and size instead of an atom.
// Or the error that stops the conversion there.
typedef struct ForeignLinkName ForeignLinkName;
struct ForeignLinkName
{
    uint64_t value;
    uint64_t size;
    AtomId atom;
    uint32_t object;
    uint16_t version;
    uint8_t flags;
    uint8_t source;
    uint8_t common_class;
    uint8_t common_alignment;
    bool kept;
    ForeignLinkError error;
};
// One of these is written for each name of the link, so what only a report needs isn't kept here: a TLS mismatch's
// definition comes from the name again (foreign_link_name_failure).
_Static_assert(sizeof(ForeignLinkName) <= 40, "a name's decision is at most 40 bytes");

bool foreign_link_crt_object(const Foreign* foreign, const ForeignNames* names, uint32_t name);

uint32_t foreign_link_tls_referrer(const Foreign* foreign, uint32_t name, bool want_tls);

__attribute__((cold, noinline)) bool foreign_link_equal_absolutes(const Foreign* foreign, uint32_t name);

bool foreign_link_excluded(const Foreign* foreign, const ForeignLink* output, uint32_t object);

uint32_t foreign_link_referrer(const Foreign* foreign, uint32_t name);

ForeignScriptDecision foreign_link_script_match(const ForeignScript* script, uint32_t id, const uint8_t* name, uint32_t length, uint64_t hash);

// Each lane owns its names' script decisions. foreign_link_add_name acts on the returned symbol decision.
static inline __attribute__((always_inline)) ForeignLinkName foreign_link_decide_name(const ForeignLink* output, const Foreign* foreign, const uint8_t* required,
                                                                                  const ForeignLinkBounds* bounds, RuntimeKind kind, bool defer_undefined, uint32_t name)
{
    ForeignLinkName result = { 0 };
    const ForeignNames* names = &foreign->names;
    const uint8_t resolution = names->resolution[name];
    ForeignScriptDecision decision = { 0 };
    if (output->version_script != 0)
    {
        decision = foreign_link_script_match(output->version_script, name, names->bytes[name], names->length[name], names->hash[name]);
        output->version_script->decisions[name] = decision;
    }
    const bool defined = resolution == FOREIGN_RESOLUTION_STRONG || resolution == FOREIGN_RESOLUTION_WEAK || resolution == FOREIGN_RESOLUTION_COMMON;
    uint32_t object_id = 0;
    uint8_t flags = BUSTER_LINK_SYMBOL_GLOBAL;
    uint8_t source = BUSTER_LINK_SOURCE_NONE;
    AtomId atom = 0;
    uint64_t value = 0;
    uint64_t size = 0;
    uint16_t version = 0;
    bool discarded_shared = false;
    bool hide = false;
    bool linker = false;
    bool bounded = false;
    bool relaxed = false;
    const LinkerScript* script = output->script;
    const String8 name_text = { .pointer = (char*)names->bytes[name], .length = names->length[name] };
    // name@VERSION: only an object or a library defines it, not what defines the bare name for the link.
    const bool versioned = foreign_name_versioned(names, name);
    const bool script_plain = script != NULL && !versioned && resolution != FOREIGN_RESOLUTION_SHARED && linker_script_defines(script, name_text);
    const bool script_provide = script != NULL && !versioned && !script_plain && !defined && linker_script_provides(script, name_text);
    // An implicit script's numeric assignment (#5036), the last of its name: a plain (or HIDDEN) one
    // defines the name absolutely, a PROVIDE only where nothing defines it (a shared library's
    // definition counts as defined, so a PROVIDE never shadows the loader's own definition).
    const ImportScriptAssignment* script_assignment = 0;
    for (uint32_t a = 0; a < foreign->script_assignment_count; a += 1)
    {
        const ImportScriptAssignment* candidate = &foreign->script_assignments[a];
        if (!versioned && candidate->name.length == name_text.length && memcmp(candidate->name.pointer, name_text.pointer, name_text.length) == 0)
        {
            script_assignment = candidate;
        }
    }
    const bool script_assigns = script_assignment != 0 && resolution != FOREIGN_RESOLUTION_SHARED &&
                                (!script_assignment->provide || !defined);
    // --defsym's definition of this name, if any (the last given): absolute, winning over an object's own
    // definition and a script's, as GNU ld's does (#5034). One that names another symbol is absolute only until
    // foreign_link_defsyms gives it that symbol's place.
    uint64_t defsym_value = 0;
    bool defsym_found = false;
    for (uint32_t d = output->defsym_count; d != 0 && !defsym_found; d -= 1)
    {
        const ForeignDefsym* defsym = &output->defsyms[d - 1];
        defsym_found = !versioned && defsym->name.length == names->length[name] && memcmp(defsym->name.pointer, names->bytes[name], defsym->name.length) == 0;
        defsym_value = defsym_found ? defsym->value : defsym_value;
    }
    if (names->definitions[name] > 1 && !output->allow_multiple && !foreign_link_equal_absolutes(foreign, name))
    {
        result.error = FOREIGN_LINK_ERROR_DUPLICATE;
    }
    else if (defsym_found)
    {
        source = BUSTER_LINK_SOURCE_ABSOLUTE;
        value = defsym_value;
    }
    else if (script_assigns)
    {
        source = BUSTER_LINK_SOURCE_ABSOLUTE;
        value = script_assignment->value;
        if (defined)
        {
            const ForeignWinnerMeta winner = names->winner[name];
            const uint8_t type = ELF64_ST_TYPE(winner.info);
            flags = (uint8_t)(BUSTER_LINK_SYMBOL_GLOBAL | (type == STT_COMMON ? BUSTER_LINK_SYMBOL_OBJECT : type));
            size = winner.size;
            object_id = winner.object;
        }
    }
    else if (script_plain || script_provide)
    {
        // A script assignment (or a PROVIDE of an undefined name): absolute, its value the scripted layout
        // assigns; a name an object defines keeps its type and size.
        source = BUSTER_LINK_SOURCE_ABSOLUTE;
        if (defined)
        {
            const ForeignWinnerMeta winner = names->winner[name];
            const uint8_t type = ELF64_ST_TYPE(winner.info);
            flags = (uint8_t)(BUSTER_LINK_SYMBOL_GLOBAL | (type == STT_COMMON ? BUSTER_LINK_SYMBOL_OBJECT : type));
            size = winner.size;
            object_id = winner.object;
        }
    }
    else if (defined && names->winner[name].object - output->crt_first <= output->crt_last - output->crt_first &&
             !versioned && foreign_link_linker_name(kind, names->bytes[name], names->length[name]) && foreign_link_crt_object(foreign, names, name))
    {
        // __data_start/data_start from a crt object's own definition are the linker's (#4906): the .data
        // section's start, wherever that object's .data contribution landed. (A program's own definition
        // of either keeps its place, as GNU ld's PROVIDE does.) data_start stays weak, as it is there.
        source = BUSTER_LINK_SOURCE_LINKER;
        flags = ELF64_ST_BIND(names->winner[name].info) == STB_WEAK ? BUSTER_LINK_SYMBOL_WEAK : flags;
        linker = true;
    }
    else if (defined)
    {
        const ForeignWinnerMeta winner = names->winner[name];
        // A TLS mismatch (#5037): a TLS definition a regular object references non-TLS-ly, or a plain one
        // referenced TLS-ly (the name flag's bit). Reported here, where the winner is known, with both
        // objects and the defining section; link_check would catch it unnamed.
        const bool winner_tls = ELF64_ST_TYPE(winner.info) == STT_TLS;
        // The search reads every object's symbols, so only a name with a reference of the other kind makes it.
        const uint8_t other_kind = winner_tls ? BUSTER_FOREIGN_NAME_PLAIN_REFERENCED : BUSTER_FOREIGN_NAME_TLS_REFERENCED;
        if ((names->flags[name] & other_kind) != 0)
        {
            const uint32_t referrer = foreign_link_tls_referrer(foreign, name, !winner_tls);
            if (referrer != 0)
            {
                result.error = FOREIGN_LINK_ERROR_TLS_MISMATCH;
                object_id = referrer;
            }
        }
        object_id = result.error == FOREIGN_LINK_ERROR_TLS_MISMATCH ? object_id : winner.object;
        const uint32_t section = winner.section;
        Elf64_Sym symbol = {
            .st_info = winner.info,
            .st_other = winner.other,
        };
        // The resolver ranks GNU_UNIQUE with weak definitions; the executable keeps the winner's binding, as GNU ld,
        // lld and mold do.
        const bool unique = ELF64_ST_BIND(symbol.st_info) == STB_GNU_UNIQUE;
        if (unique)
        {
            symbol.st_info = ELF64_ST_INFO(STB_GLOBAL, ELF64_ST_TYPE(symbol.st_info));
        }
        if (ELF64_ST_TYPE(symbol.st_info) == STT_COMMON)
        {
            symbol.st_info = ELF64_ST_INFO(ELF64_ST_BIND(symbol.st_info), STT_OBJECT);
        }
        value = winner.value;
        size = winner.size;
        source = BUSTER_LINK_SOURCE_FOREIGN_OBJECT;
        const bool known = import_symbol_flags(&symbol, &flags);
        flags = unique ? (uint8_t)((flags & ~BUSTER_LINK_SYMBOL_BINDING) | BUSTER_LINK_SYMBOL_UNIQUE) : flags;
        // -Bsymbolic (#5033, #5171): the writer binds the library's own definitions locally from the mode;
        // their .dynsym visibility stays the winner's (GNU ld keeps DEFAULT, so copy relocations still link).
        // --exclude-libs: a shared library hides an excluded archive member's definition (its `hide` below),
        // so it is not exported, as GNU ld and lld hide it. A hidden binding, not GNU ld's local one: the link
        // check forbids another unit's reaching a local symbol, and the references stay.
        if (kind == RUNTIME_KIND_SHARED && foreign_link_excluded(foreign, output, object_id))
        {
            hide = true;
        }
        if (decision.matched && !decision.global)
        {
            // --version-script localizes the definition (#5147): not exported (foreign_link_shared_finish's `kept`),
            // so a PLT/GOT reference to it must bind locally, not through a .dynsym entry it has none of. In an
            // executable too, whose .symtab has the name as a local one then, as GNU ld, lld and mold write it.
            hide = true;
        }
        if (!known)
        {
            result.error = FOREIGN_LINK_ERROR_UNSUPPORTED;
        }
        else if (resolution == FOREIGN_RESOLUTION_COMMON)
        {
            size = names->common_size[name];
            value = 0;
            result.common_class = ELF64_ST_TYPE(symbol.st_info) == STT_TLS ? BUSTER_LINK_CLASS_TBSS : BUSTER_LINK_CLASS_BSS;
            result.common_alignment = names->common_alignment[name];
        }
        else if (section == BUSTER_FOREIGN_SECTION_ABS)
        {
            source = BUSTER_LINK_SOURCE_ABSOLUTE;
        }
        else if (section < output->objects[object_id].section_count)
        {
            atom = output->objects[object_id].section_atoms[section];
            if ((output->rare & BUSTER_FOREIGN_RARE_REVERSED) != 0 && atom != 0 && ELF64_ST_TYPE(symbol.st_info) != STT_SECTION && value < output->link.atoms.size[atom] &&
                foreign_link_reversed_section(foreign, object_id, section, output->link.atoms.size[atom]))
            {
                value = foreign_link_mirror_entry(value, output->link.atoms.size[atom]);
            }
        }
        if (result.error == FOREIGN_LINK_ERROR_NONE && source == BUSTER_LINK_SOURCE_FOREIGN_OBJECT && atom == 0 && result.common_class == 0)
        {
            result.error = FOREIGN_LINK_ERROR_UNSUPPORTED;
        }
    }
    else if (resolution == FOREIGN_RESOLUTION_SHARED)
    {
        const ForeignLibrary* library = &foreign->libraries[names->library[name]];
        const ImportExports* exports = &library->library.exports;
        const uint32_t index = names->symbol[name];
        // Only a regular object's (or the command line's) reference imports the name: one that only libraries
        // refer to is the loader's to bind among them.
        const bool regular = (names->flags[name] & (BUSTER_FOREIGN_NAME_REGULAR_REFERENCED | BUSTER_FOREIGN_NAME_REGULAR_WEAK_REFERENCED)) != 0;
        const bool strong = (names->flags[name] & BUSTER_FOREIGN_NAME_REGULAR_REFERENCED) != 0;
        discarded_shared = !regular || (strong && !library->needed && (required == 0 || required[name] == 0));
        flags = (uint8_t)((strong ? BUSTER_LINK_SYMBOL_GLOBAL : BUSTER_LINK_SYMBOL_WEAK) | (exports->flags[index] & BUSTER_LINK_SYMBOL_TYPE));
        size = exports->size[index];
        if (discarded_shared)
        {
            // The resolver saw the reference before COMDAT selection; no retained relocation imports it.
        }
        else if (runtime_kind_is_static(kind))
        {
            result.error = FOREIGN_LINK_ERROR_UNSUPPORTED;
        }
        else if (library->needed)
        {
            source = BUSTER_LINK_SOURCE_FOREIGN_SHARED;
            const uint16_t original = (uint16_t)(exports->version[index] & 0x7fff);
            version = original > VER_NDX_GLOBAL ? output->library_versions[names->library[name]][original] : 0;
            result.error = original > VER_NDX_GLOBAL && version == 0 ? FOREIGN_LINK_ERROR_UNSUPPORTED : FOREIGN_LINK_ERROR_NONE;
        }
        else if (strong)
        {
            result.error = defer_undefined ? FOREIGN_LINK_ERROR_NONE : FOREIGN_LINK_ERROR_UNDEFINED;
        }
        // A weak reference to an unneeded --as-needed DSO remains unversioned and undefined, retaining its type.
    }
    else if (!versioned && foreign_link_linker_name(kind, names->bytes[name], names->length[name]))
    {
        // With lld's visibility (foreign_link_linker_visibility). The gnu2 module base is a TLS symbol (#5579).
        source = BUSTER_LINK_SOURCE_LINKER;
        linker = true;
        if (foreign_link_tls_module_base_name(names->bytes[name], names->length[name]))
        {
            flags = (uint8_t)((flags & ~BUSTER_LINK_SYMBOL_TYPE) | BUSTER_LINK_SYMBOL_TLS);
        }
    }
    else if (foreign_link_bounded(bounds, name))
    {
        // Defined by foreign_link_bounds_merge, global and protected as GNU ld and lld define it.
        bounded = true;
    }
    else if (foreign_link_deferred(bounds, name))
    {
        // Defined by the writer at its run of the group's atoms (executable_linker_value), global and protected too.
        source = BUSTER_LINK_SOURCE_LINKER;
        bounded = true;
    }
    else if (resolution == FOREIGN_RESOLUTION_UNDEFINED && !versioned && foreign_link_relaxed_name(kind, names->bytes[name], names->length[name]))
    {
        // Undefined, for the writer's relaxation (ExecutableRuntime.tls_get_addr): kept whether or not the scan of the
        // retained relocations ran, since only its own calls refer to it.
        relaxed = true;
    }
    else if (resolution == FOREIGN_RESOLUTION_UNDEFINED && required != 0 && required[name] != 0 && (names->flags[name] & BUSTER_FOREIGN_NAME_REGULAR_REFERENCED) != 0)
    {
        // A shared library leaves a strong reference of default visibility to nothing for the loader to bind, as lld's
        // -shared does (its -z undefs), unless --no-undefined/-z defs refuses the link's own references (#5043);
        // one of another visibility can't bind outside the library, and lld refuses it. So do GNU ld and lld one to
        // name@VERSION: without the library that has the version the loader can't be asked for it.
        const bool loader = !versioned && kind == RUNTIME_KIND_SHARED && names->visibility[name] == STV_DEFAULT && !output->no_undefined;
        result.error = defer_undefined || loader ? FOREIGN_LINK_ERROR_NONE : FOREIGN_LINK_ERROR_UNDEFINED;
        if (result.error == FOREIGN_LINK_ERROR_UNDEFINED)
        {
            object_id = foreign_link_referrer(foreign, name);
        }
    }
    else
    {
        // A weak reference to name@VERSION that nothing answers is 0 in a static executable. Of the loader it can't be asked
        // for, as a strong one can't, and a plain name would bind to another version: GNU ld and lld refuse it too.
        const bool asked = versioned && !runtime_kind_is_static(kind) && required != 0 && required[name] != 0 && (names->flags[name] & BUSTER_FOREIGN_NAME_REGULAR_WEAK_REFERENCED) != 0;
        result.error = asked && !defer_undefined ? FOREIGN_LINK_ERROR_UNDEFINED : result.error;
        object_id = result.error == FOREIGN_LINK_ERROR_UNDEFINED ? foreign_link_referrer(foreign, name) : object_id;
        flags = BUSTER_LINK_SYMBOL_WEAK;
    }
    // A version script's local names include those that the linker places, as with GNU ld, lld and mold, and sections'
    // bounds, as with GNU ld and mold (lld exports those).
    hide = hide || ((linker || bounded) && decision.matched && !decision.global);
    const uint8_t visibility = hide                                                                 ? STV_HIDDEN :
                               linker                                         ? foreign_link_linker_visibility(names->bytes[name], names->length[name]) :
                               bounded && names->visibility[name] == STV_DEFAULT ? STV_PROTECTED :
                                                                                 names->visibility[name];
    flags = (uint8_t)((flags & ~BUSTER_LINK_SYMBOL_VISIBILITY) | visibility << BUSTER_LINK_SYMBOL_VISIBILITY_SHIFT);
    if (script_assigns && script_assignment->hidden)
    {
        flags = (uint8_t)((flags & ~BUSTER_LINK_SYMBOL_VISIBILITY) | (uint8_t)STV_HIDDEN << BUSTER_LINK_SYMBOL_VISIBILITY_SHIFT);
    }
    // Nor does a name nothing defines that only libraries refer to (libstdc++.so.6's weak _ITM_ references).
    const bool regular = (names->flags[name] & (BUSTER_FOREIGN_NAME_REGULAR_REFERENCED | BUSTER_FOREIGN_NAME_REGULAR_WEAK_REFERENCED)) != 0;
    const bool unreferenced = !defined && source == BUSTER_LINK_SOURCE_NONE && !regular;
    const bool discarded_only = !bounded && !relaxed &&
                                (discarded_shared || unreferenced || (resolution == FOREIGN_RESOLUTION_UNDEFINED && source == BUSTER_LINK_SOURCE_NONE && (required == 0 || required[name] == 0)));
    if (version == 0 && defined && !hide && output->version_node_count != 0 &&
        (kind == RUNTIME_KIND_SHARED || runtime_kind_is_dynamic_executable(kind)))
    {
        // A version script node's globals give the definition its version (#5025).
        version = decision.global && decision.node != UINT32_MAX ? (uint16_t)(decision.node + 2) : version;
    }
    result.value = value;
    result.size = size;
    result.atom = atom;
    result.object = object_id;
    result.version = version;
    result.flags = flags;
    result.source = source;
    result.kept = result.error == FOREIGN_LINK_ERROR_NONE && !discarded_only;
    return result;
}

__attribute__((noinline, cold)) SymbolId foreign_link_add_name_slow(Link* link, ForeignLink* output, const Foreign* foreign, uint32_t name, const ForeignLinkName* decision);

void foreign_link_name_failure(ForeignLinkResult* result, const Foreign* foreign, uint32_t name, const ForeignLinkName* decision);

// Name `name`'s symbol, as foreign_link_decide_name decided it: a common symbol's atom first, then its borrowed name
// and its symbol, into output->names. Returns FOREIGN_LINK_ERROR_LINK if the link refuses one.
static inline __attribute__((always_inline)) ForeignLinkError foreign_link_add_name(Link* link, ForeignLink* output, const Foreign* foreign, uint32_t name, const ForeignLinkName* decision)
{
    const ForeignNames* names = &foreign->names;
    const uint8_t* bytes = names->bytes[name];
    const uint32_t length = names->length[name];
    const AtomId atom = decision->atom;
    SymbolId symbol = 0;
    if (BUSTER_LIKELY(decision->common_class == 0 && link->names.count < link->names.capacity && link->symbols.count < link->symbols.capacity &&
                         length != 0 && bytes != 0 && atom < link->atoms.count &&
                         link_symbol_flags_are_valid(decision->flags) && decision->source < BUSTER_LINK_SOURCE_COUNT &&
                         (atom == 0 || link_symbol_fits(link, atom, decision->value, decision->size, decision->flags)) &&
                         (decision->source != BUSTER_LINK_SOURCE_ABSOLUTE || link_absolute_fits(atom, decision->flags))))
    {
        const NameId named = link->names.count;
        link->names.count = named + 1;
        link->names.bytes[named] = bytes;
        link->names.length[named] = length;
        link->names.hash[named] = names->hash[name];
        symbol = link->symbols.count;
        link->symbols.count = symbol + 1;
        link->symbols.name[symbol] = named;
        link->symbols.atom[symbol] = atom;
        link->symbols.value[symbol] = decision->value;
        link->symbols.size[symbol] = decision->size;
        link->symbols.flags[symbol] = decision->flags;
        link->symbols.source[symbol] = decision->source;
        link->symbols.got_slot[symbol] = 0;
        link->symbols.dynamic_index[symbol] = 0;
        link->symbols.version[symbol] = decision->version;
        link->symbols.reference[symbol] = 0;
        output->names[name] = symbol;
    }
    else
    {
        symbol = foreign_link_add_name_slow(link, output, foreign, name, decision);
    }
    return symbol == 0 ? FOREIGN_LINK_ERROR_LINK : FOREIGN_LINK_ERROR_NONE;
}

typedef struct ForeignUntypedUndefs ForeignUntypedUndefs;
struct ForeignUntypedUndefs
{
    uint32_t count;
    SymbolId min_sym;
    SymbolId max_sym;
    SymbolId syms[8];
};

static inline __attribute__((always_inline)) void foreign_link_record_untyped(ForeignUntypedUndefs* untyped, SymbolId symbol)
{
    if (untyped->count < 8)
    {
        untyped->syms[untyped->count] = symbol;
    }
    untyped->count += 1;
    if (symbol < untyped->min_sym)
    {
        untyped->min_sym = symbol;
    }
    if (symbol > untyped->max_sym)
    {
        untyped->max_sym = symbol;
    }
}

void foreign_link_describe_relocation_failure(ForeignLinkResult* result, const ForeignLink* output, const Foreign* foreign, uint32_t id);

ImportResult foreign_link_relocations_range_checked(ForeignLink* output, const Foreign* foreign, uint32_t id, uint32_t reloc_begin, uint32_t reloc_end,
                                                            const ImportFixupCheck* check, bool* out_all_checked, Arena* arena);

const uint8_t* foreign_link_word_classes(const ForeignLink* output, RuntimeKind kind, const uint32_t* copied);

void foreign_link_mark_word_copies(const Link* link, uint32_t* copied, AtomId begin, AtomId end, bool atomic_set);

void foreign_link_mark_copies_range(const Link* link, uint32_t* copied, uint64_t fixup_begin, uint64_t fixup_end, bool atomic_set);

uint64_t foreign_link_mark_copies_count(const Link* link, const uint32_t* copied);

uint64_t foreign_link_mark_copies(const Link* link, uint32_t* copied, bool words);

typedef struct ForeignLinkCopyAlias ForeignLinkCopyAlias;
struct ForeignLinkCopyAlias
{
    ForeignLinkCopyAlias* next;
    uint32_t export;
};

// The first reference to (library, value) chooses the representative and the position in the output.
typedef struct ForeignLinkCopy ForeignLinkCopy;
struct ForeignLinkCopy
{
    uint64_t value;
    uint64_t alias_size;
    ForeignLinkCopyAlias* aliases;
    uint32_t library;
    SymbolId symbol;
    uint16_t section;
};

typedef struct ForeignLinkCopyRange ForeignLinkCopyRange;
struct ForeignLinkCopyRange
{
    uint64_t min;
    uint64_t max;
};

uint32_t* foreign_link_copy_slot(uint32_t* slots, uint64_t mask, const ForeignLinkCopy* copies, uint32_t library, uint64_t value);

bool foreign_link_copy_aliases(const ImportExports* exports, uint32_t library, ForeignLinkCopyRange range, ForeignLinkCopy* copies, uint32_t* slots,
                                     uint64_t mask, Arena* arena, uint64_t* capacity);

ForeignLinkResult foreign_link_copies_marked(ForeignLink* output, const Foreign* foreign, Arena* arena, Arena* scratch_arena, const uint32_t* copied, uint64_t marked, bool position_dependent);

typedef struct ForeignLinkBoundCopy ForeignLinkBoundCopy;
struct ForeignLinkBoundCopy
{
    uint8_t* dest;
    const uint8_t* src;
    uint64_t size;
};

ForeignLinkResult foreign_link_bounds_merge_prepare(ForeignLink* output, const Foreign* foreign, const ForeignLinkBounds* plan, Arena* arena, Arena* scratch_arena,
                                                           AtomId** out_merged, uint64_t** out_bases, uint32_t* out_min_old, uint32_t* out_max_old,
                                                           ForeignLinkBoundCopy** out_copies, uint32_t* out_copy_count, uint64_t* out_copy_bytes);

void foreign_link_bounds_copy_range(const ForeignLinkBoundCopy* copies, uint32_t copy_count, uint64_t begin, uint64_t end);

void foreign_link_bounds_remap_symbols_range(Link* link, const AtomId* merged, const uint64_t* bases, uint32_t min_old, uint32_t max_old, uint64_t begin, uint64_t end);

ForeignLinkResult foreign_link_bounds_merge_names(ForeignLink* output, const ForeignLinkBounds* plan);

uint64_t foreign_link_bound_relocation_entries(const ForeignLink* output, const Foreign* foreign, const ForeignLinkBounds* bounds);

bool foreign_link_check_bound_fixups(const Link* link, const ForeignLinkBounds* bounds, FixupId pre_bounds_fixups, uint32_t* copied, bool words);

void foreign_link_dynamic_mark_library(const Foreign* foreign, const ForeignLibrary* library, uint8_t* marked, bool atomic_set, uint64_t* out_marked_count,
                                              Range64 definition_range, Range64 reference_range, Range64 name_range);

void foreign_link_dynamic_unmark_copies(const ForeignLink* output, const Foreign* foreign, uint8_t* marked);

uint32_t foreign_link_dynamic_collect_range(const ForeignLink* output, const Foreign* foreign, const uint8_t* marked,
                                                   uint64_t begin, uint64_t end, SymbolId* out_exports, const uint64_t* canonical);

void foreign_link_dynamic_apply(ForeignLink* output, const Foreign* foreign, SymbolId* exports, uint16_t* versions, uint32_t count);

bool foreign_link_pattern_match(const uint8_t* name, uint32_t length, const String8* pattern);

ForeignScript* foreign_link_script_compile(const Foreign* foreign, const ForeignLinkOptions* options, Arena* arena);

// The conversion's state, through its steps: the exact path takes them on the calling thread, and the lane path
// (linker/convert_lanes.c) takes them on lane 0 between its passes on lanes.
typedef struct ForeignLinkBuild ForeignLinkBuild;
struct ForeignLinkBuild
{
    bool has_shared_names;
    ForeignLink* output;
    const Foreign* foreign;
    Arena* arena;
    Arena* name_arena;
    RuntimeKind kind;
    String8 interpreter;
    bool defer_undefined;
    bool defer_copies;
    ForeignLinkOptions options;
    // The calling thread's scratch, from foreign_link_build_begin to foreign_link_build_finish: the input order, the
    // __start_ and __stop_ plan and the names the link requires live there.
    Scratch scratch;
    uint32_t* order;
    uint8_t* required;
    ForeignLinkBounds bounds;
    ForeignLinkResult result;
    // Whether the frames that hold an orphan are pruned; and whether a conversion that doesn't prune them found one,
    // which stops it (foreign_link_find_orphans).
    bool prune_orphans;
    bool found_orphans;
    // When the conversion started, and when each phase ended.
    uint64_t start;
    uint64_t ends[FOREIGN_LINK_PHASES];
};

bool foreign_link_find_orphans(ForeignLinkBuild* build);

void foreign_link_build_start(ForeignLinkBuild* build);

void foreign_link_build_objects(ForeignLinkBuild* build);

void foreign_link_build_required(ForeignLinkBuild* build);

void foreign_link_gnu_property_merge(ForeignLinkBuild* build);

void foreign_link_map_object(ForeignLink* output, const Foreign* foreign, uint32_t id, uint32_t* first_typed, const ForeignUntypedUndefs* untyped);

ForeignLinkResult foreign_link_defsyms(ForeignLink* output, const Foreign* foreign);

void foreign_link_build_end_before_copies(ForeignLinkBuild* build);

void foreign_link_build_end_after_copies(ForeignLinkBuild* build);

void foreign_link_version_aliases(ForeignLinkBuild* build);

void foreign_link_build_finish(ForeignLinkBuild* build);

void foreign_link_build_lanes(ForeignLinkBuild* build, uint32_t lanes);
