// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The handoff from foreign_run's resolved inputs to executable_write: selected sections become atoms, each global
// name gets one canonical symbol, and every input symbol index maps to that symbol or to its own local. Relocations
// use import.c's vector decoder and exact fallback. No names are resolved a second time, and no unselected archive
// member is imported. Sections follow input position (not the round which loaded an archive member), preserving the
// order of .init/.fini fragments and equally prioritized arrays. COMDAT sections are removed before symbols/fixups.
//
// foreign_link_build borrows contents from Foreign's private mappings. ForeignArgument.bytes supplied by a caller
// must likewise be writable while executable_write patches them. Keep Foreign and both output arenas alive until
// the executable has been written; rebuild Foreign before writing a second variant. The caller owns the arenas,
// including partial output on failure. foreign_link_build_kind takes the output's kind (RuntimeKind): a static
// executable (foreign_link_build) and a static PIE get the static runtime's ExecutableRuntime (the start file's ABI note
// and the link's __tls_get_addr, which the writer's TLS relaxation consumes), and a static PIE the ExecutableDynamic
// without libraries that dynamic_static_pie_inputs gives the direct path's; a dynamic PIE (foreign_link_build_dynamic)
// and a shared library also get the resolver's selected shared libraries and globally numbered versions, a dynamic
// PIE the definitions its libraries need exported and a shared library every visible definition.
//
// Layout: API; checked capacities/order; section and local-symbol import; canonical globals; relocation handoff;
// foreign_link_build. main.c includes this after linker/resolve.c and linker/write.c.
#include <buster/base.h>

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
typedef struct ForeignScript ForeignScript;
typedef struct ForeignLinkUnwind ForeignLinkUnwind;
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

// The most aliases (a library's other names at a copy's address that the link has no symbol of) a copy may add: glibc's
// have at most three names (environ, _environ and __environ).
#define BUSTER_FOREIGN_LINK_COPY_ALIASES 4

// The __start_ and __stop_ names a link defines, and their sections (foreign_link_bounds_plan).
typedef struct ForeignLinkBounds ForeignLinkBounds;
static bool foreign_link_bounded(const ForeignLinkBounds* plan, uint32_t name);
static bool foreign_link_deferred(const ForeignLinkBounds* plan, uint32_t name);

static const uint8_t* foreign_link_discarded_with_abi(const Foreign* foreign, const ForeignObject* input, Arena* arena);
static BUSTER_MAYBE_UNUSED ForeignLinkResult foreign_link_build(ForeignLink* output, const Foreign* foreign, Arena* arena, Arena* name_arena);
static BUSTER_MAYBE_UNUSED ForeignLinkResult foreign_link_build_dynamic(ForeignLink* output, const Foreign* foreign, Arena* arena, Arena* name_arena, String8 interpreter);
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
static BUSTER_MAYBE_UNUSED ForeignLinkResult foreign_link_build_kind(ForeignLink* output, const Foreign* foreign, Arena* arena, Arena* name_arena, RuntimeKind kind,
                                                                         String8 interpreter, ForeignLinkOptions options);
static BUSTER_MAYBE_UNUSED ForeignLinkResult foreign_link_build_for_gc(ForeignLink* output, const Foreign* foreign, Arena* arena, Arena* name_arena, RuntimeKind kind, String8 interpreter,
                                                                           ForeignLinkOptions options);

static bool foreign_link_add_capacity(LinkCapacity* total, LinkCapacity added)
{
    const bool fits = added.names < UINT32_MAX - total->names && added.atoms < UINT32_MAX - total->atoms &&
                      added.symbols < UINT32_MAX - total->symbols && added.fixups < UINT32_MAX - total->fixups &&
                      added.wide_addends < UINT32_MAX - total->wide_addends && added.priorities < UINT32_MAX - total->priorities;
    if (fits)
    {
        total->names += added.names;
        total->atoms += added.atoms;
        total->symbols += added.symbols;
        total->fixups += added.fixups;
        total->wide_addends += added.wide_addends;
        total->priorities += added.priorities;
    }
    return fits;
}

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

static bool foreign_link_same_text(const String8* a, const String8* b)
{
    return a->length == b->length && memcmp(a->pointer, b->pointer, a->length) == 0;
}

// A symbol's section identity in the resolver's space (resolve.c): real sections keep their 32-bit index
// (SHN_XINDEX resolved via .symtab_shndx), while reserved special indices (SHN_ABS, SHN_COMMON, ...) carry
// BUSTER_FOREIGN_SECTION_RESERVED so real section 65521 (0xfff1) never aliases SHN_ABS.
static bool foreign_link_symbol_section(const ImportSymbols* symbols, uint32_t index, const Elf64_Sym* symbol, uint32_t* out_section)
{
    uint32_t section = 0;
    const bool ok = import_symbol_section(symbols, index, symbol, &section);
    if (ok)
    {
        const bool reserved = section >= SHN_LORESERVE && symbol->st_shndx != SHN_XINDEX;
        *out_section = reserved ? (BUSTER_FOREIGN_SECTION_RESERVED | section) : section;
    }
    return ok;
}

// Scans the regular objects' defined global symbols for name@VER / name@@VER definitions, in object and
// symbol order, deduplicated by (base, version, hidden): the first strong one counts, or the first. One in a section that a
// COMDAT group's other copy replaced isn't there. With `records` null, only counts them, duplicates too.
static uint32_t foreign_link_symver_scan(const Foreign* foreign, ForeignSymver* records)
{
    uint32_t count = 0;
    for (uint32_t id = 1; id < foreign->object_count; id += 1)
    {
        const ForeignObject* object = &foreign->objects[id];
        if (object->library != 0 || (object->rare & BUSTER_FOREIGN_RARE_VERSIONED) == 0)
        {
            continue;
        }
        for (uint32_t sym = object->first_global; sym < object->symbols.count; sym += 1)
        {
            const Elf64_Sym symbol = import_symbol(&object->symbols, sym);
            String8 name = { 0 };
            if (symbol.st_shndx == SHN_UNDEF || !import_string(object->symbols.names, symbol.st_name, &name))
            {
                continue;
            }
            const char* at = memchr(name.pointer, '@', name.length);
            uint32_t sym_section = 0;
            const bool sym_indexed = import_symbol_section(&object->symbols, sym, &symbol, &sym_section) &&
                                     (sym_section < SHN_LORESERVE || symbol.st_shndx == SHN_XINDEX);
            const bool discarded = sym_indexed && object->discarded != 0 && sym_section < object->elf.section_count && object->discarded[sym_section] != 0;
            if (at == 0 || at == name.pointer || at + 1 >= name.pointer + name.length || discarded)
            {
                continue;
            }
            const bool hidden = at[1] != '@';
            const String8 version = { .pointer = (char*)at + 1 + (hidden ? 0 : 1), .length = (uint64_t)(name.pointer + name.length - (at + 1 + (hidden ? 0 : 1))) };
            if (version.length == 0)
            {
                continue;
            }
            const String8 base = { .pointer = name.pointer, .length = (uint64_t)(at - name.pointer) };
            // A hidden version is a name of its own, and the default one the bare name's definition.
            const uint8_t* text = (const uint8_t*)name.pointer;
            const uint32_t base_length = (uint32_t)base.length;
            const uint32_t named = hidden ? foreign_find_name(foreign, text, (uint32_t)name.length, foreign_versioned_hash(text, base_length, (uint32_t)name.length)) :
                                            foreign_find_name(foreign, text, base_length, link_hash(text, base_length));
            if (named == 0)
            {
                continue;
            }
            const bool strong = ELF64_ST_BIND(symbol.st_info) == STB_GLOBAL;
            uint32_t same = 0;
            while (records != 0 && same < count && !(records[same].name == named && records[same].hidden == hidden && foreign_link_same_text(&records[same].version, &version)))
            {
                same += 1;
            }
            const bool duplicate = records != 0 && same < count;
            if (duplicate && strong && records[same].strong)
            {
                records[same].second = records[same].second == 0 ? id : records[same].second;
            }
            else if (records != 0 && (!duplicate || strong))
            {
                records[same] = (ForeignSymver){ .base = base, .version = version, .hidden = hidden, .name = named, .object = id, .symbol = sym, .strong = strong };
            }
            count += duplicate ? 0 : 1;
        }
    }
    return count;
}

// Whether an object has a strong definition of a name without a version.
static bool foreign_link_defines_plain(const ForeignObject* object, const String8* name)
{
    bool result = false;
    for (uint32_t sym = object->first_global; !result && sym < object->symbols.count; sym += 1)
    {
        const Elf64_Sym symbol = import_symbol(&object->symbols, sym);
        String8 own = { 0 };
        result = symbol.st_shndx != SHN_UNDEF && ELF64_ST_BIND(symbol.st_info) == STB_GLOBAL && import_string(object->symbols.names, symbol.st_name, &own) &&
                 foreign_link_same_text(&own, name);
    }
    return result;
}

// In a shared library name@VERSION is name@@VERSION where both are defined (foreign_bind_defaults), and the default version is
// what is exported: at the place of the strong one of the two.
static void foreign_link_symver_join(ForeignSymver* records, uint32_t count)
{
    for (uint32_t r = 0; r < count; r += 1)
    {
        for (uint32_t e = 0; records[r].hidden && records[r].strong && e < count; e += 1)
        {
            ForeignSymver* other = &records[e];
            if (!other->hidden && !other->strong && foreign_link_same_text(&other->base, &records[r].base) && foreign_link_same_text(&other->version, &records[r].version))
            {
                other->object = records[r].object;
                other->symbol = records[r].symbol;
                other->strong = true;
            }
        }
    }
}

// Two strong definitions of one name that the resolution let pass, as each has a version (foreign_win_versioned): of the
// same version, name@VER or name@@VER, or both the bare name's, which a name@@VER is as well as a plain definition of
// another object, and in a shared library a name@VER that has a name@@VER beside it. GNU ld, lld and mold refuse them too, and
// GNU ld also a plain one of the same object. The failure has the name and the later object, or the versioned definition's
// beside a plain one. `shared` is false for a partial link, which keeps the two names apart, as with lld.
static ForeignLinkResult foreign_link_version_conflicts(const Foreign* foreign, bool shared, Arena* arena)
{
    ForeignLinkResult result = { 0 };
    const uint32_t total = foreign_link_symver_scan(foreign, 0);
    const uint64_t mark = arena->length;
    ForeignSymver* records = total != 0 ? BUSTER_ARENA_PUSH_ARRAY(arena, ForeignSymver, total) : 0;
    result.error = total != 0 && records == 0 ? FOREIGN_LINK_ERROR_MEMORY : FOREIGN_LINK_ERROR_NONE;
    const uint32_t count = records != 0 ? foreign_link_symver_scan(foreign, records) : 0;
    if (shared)
    {
        // A strong name@VERSION is a weak name@@VERSION's strong definition, and so the bare name's.
        foreign_link_symver_join(records, count);
    }
    for (uint32_t r = 0; result.error == FOREIGN_LINK_ERROR_NONE && r < count; r += 1)
    {
        const ForeignSymver* record = &records[r];
        const uint32_t name = record->name - 1;
        // The names' count is of the plain definitions.
        const bool plain = foreign->names.definitions[name] != 0;
        const bool beside = record->strong && !record->hidden && plain && !foreign_link_defines_plain(&foreign->objects[record->object], &record->base);
        uint32_t object = record->second != 0 ? record->second : beside ? record->object : 0;
        for (uint32_t e = 0; object == 0 && record->strong && e < r; e += 1)
        {
            const bool same = records[e].object == record->object && records[e].symbol == record->symbol;
            const bool both = records[e].strong && !same && foreign_link_same_text(&records[e].base, &record->base);
            object = both && ((!records[e].hidden && !record->hidden) || foreign_link_same_text(&records[e].version, &record->version)) ? record->object : 0;
        }
        if (object != 0)
        {
            result.error = FOREIGN_LINK_ERROR_DUPLICATE;
            result.name = record->name;
            result.object = object;
        }
    }
    arena_pop_to(arena, mark);
    return result;
}

static bool foreign_link_nonalloc_needed(const ForeignObject* input, uint32_t section, const Elf64_Shdr* header, String8 name);

static bool foreign_link_capacity(const Foreign* foreign, uint64_t bound_groups, uint64_t extra_atoms, uint64_t extra_names, LinkCapacity* capacity,
                                  bool* has_shared_names)
{
    *capacity = (LinkCapacity){ 0 };
    capacity->names = foreign->names.count;
    capacity->symbols = foreign->names.count;
    // A copy relocation (foreign_link_copies) takes an atom of a library's name, and may define up to
    // BUSTER_FOREIGN_LINK_COPY_ALIASES of that library's names the link has no symbol of.
    uint64_t shared = 0;
    for (uint32_t first = 0; first < foreign->names.count; first += 64)
    {
        const uint32_t count = foreign->names.count - first < 64 ? foreign->names.count - first : 64;
        const __mmask64 mask = _bzhi_u64(~0ull, count);
        const __m512i resolutions = _mm512_maskz_loadu_epi8(mask, foreign->names.resolution + first);
        capacity->atoms += (uint32_t)__builtin_popcountll(_mm512_mask_cmpeq_epi8_mask(mask, resolutions, _mm512_set1_epi8(FOREIGN_RESOLUTION_COMMON)));
        shared += (uint32_t)__builtin_popcountll(_mm512_mask_cmpeq_epi8_mask(mask, resolutions, _mm512_set1_epi8(FOREIGN_RESOLUTION_SHARED)));
    }
    *has_shared_names = shared != 0;
    // And _DYNAMIC (foreign_link_dynamic_symbol).
    const uint64_t aliases = shared * BUSTER_FOREIGN_LINK_COPY_ALIASES + 1;
    // A merged atom for each __start_ and __stop_ group. Its relocations are already counted in the input tables below.
    capacity->atoms = capacity->atoms + shared + bound_groups < UINT32_MAX ? capacity->atoms + (uint32_t)(shared + bound_groups) : UINT32_MAX;
    capacity->names = capacity->names + aliases < UINT32_MAX ? capacity->names + (uint32_t)aliases : UINT32_MAX;
    capacity->symbols = capacity->symbols + aliases < UINT32_MAX ? capacity->symbols + (uint32_t)aliases : UINT32_MAX;
    // A scripted link's script-only names (the naming pass in foreign_link_build_mode adds their symbols).
    capacity->names = capacity->names + extra_names < UINT32_MAX ? capacity->names + (uint32_t)extra_names : UINT32_MAX;
    capacity->symbols = capacity->symbols + extra_names < UINT32_MAX ? capacity->symbols + (uint32_t)extra_names : UINT32_MAX;
    // One alias symbol per .symver definition (#5025).
    {
        const uint32_t symvers = foreign_link_symver_scan(foreign, 0);
        capacity->symbols = capacity->symbols + symvers < UINT32_MAX ? capacity->symbols + symvers : UINT32_MAX;
    }
    bool result = capacity->names < UINT32_MAX && capacity->symbols < UINT32_MAX && capacity->atoms < UINT32_MAX;
    for (uint32_t id = 1; result && id < foreign->object_count; id += 1)
    {
        const ForeignObject* input = &foreign->objects[id];
        if (input->library == 0)
        {
            const uint32_t kept_alloc = input->alloc_section_count >= input->discarded_alloc_count ? input->alloc_section_count - input->discarded_alloc_count : 0;
            uint32_t kept_nonalloc = 0;
            const uint32_t nonalloc_end = (input->rare & BUSTER_FOREIGN_RARE_UNALLOCATED) != 0 ? input->elf.section_count : 0;
            for (uint32_t section = 1; section < nonalloc_end; section += 1)
            {
                if (input->discarded != 0 && input->discarded[section] != 0)
                {
                    continue;
                }
                const Elf64_Shdr header = import_section_header(&input->elf, section);
                String8 section_name = { 0 };
                kept_nonalloc += import_section_name(&input->elf, &header, &section_name) &&
                                         foreign_link_nonalloc_needed(input, section, &header, section_name)
                                     ? 1
                                     : 0;
            }
            LinkCapacity part = {
                .names = input->first_global,
                .atoms = kept_alloc + kept_nonalloc,
                .symbols = input->first_global,
                .priorities = input->priority_section_count,
            };
            result = foreign_link_add_capacity(capacity, part);
            // Its relocation sections' entries, from their sizes' sum, which the header pass kept.
            const uint64_t count = input->relocation_bytes / sizeof(Elf64_Rela);
            result = result && count < UINT32_MAX;
            if (result)
            {
                const LinkCapacity relocations = {
                    .fixups = (uint32_t)count,
                    .wide_addends = (uint32_t)count,
                };
                result = foreign_link_add_capacity(capacity, relocations);
            }
        }
    }
    if (result)
    {
        // Reserve one sentinel priority slot per lane room so link_add_priority can read at.priorities - 1 safely.
        result = foreign_link_add_capacity(capacity, (LinkCapacity){ .priorities = BUSTER_LANE_MAX_COUNT });
    }
    if (result && extra_atoms != 0)
    {
        // A scripted link's recovered note and .comment atoms (foreign_link_build_mode's naming pass).
        capacity->atoms = capacity->atoms + extra_atoms < UINT32_MAX ? capacity->atoms + (uint32_t)extra_atoms : UINT32_MAX;
        result = capacity->atoms < UINT32_MAX;
    }
    return result;
}

// Stable bottom-up merge of input ids by the positions the resolver already chose. IDs include the command pseudo
// object and library references; those carry no sections and are skipped by the producer passes.
static uint32_t* foreign_link_order(const Foreign* foreign, Arena* arena)
{
    const uint32_t count = foreign->object_count;
    uint32_t* order = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, (uint64_t)count * 2);
    uint32_t* from = order;
    uint32_t* to = order != 0 ? order + count : 0;
    for (uint32_t i = 0; order != 0 && i < count; i += 1)
    {
        order[i] = i;
    }
    for (uint64_t width = 1; order != 0 && width < count; width *= 2)
    {
        for (uint64_t begin = 0; begin < count; begin += width * 2)
        {
            const uint64_t middle = begin + width < count ? begin + width : count;
            const uint64_t end = middle + width < count ? middle + width : count;
            uint64_t left = begin;
            uint64_t right = middle;
            for (uint64_t at = begin; at < end; at += 1)
            {
                const bool take_left = left < middle && (right == end || foreign->objects[from[left]].position <= foreign->objects[from[right]].position);
                to[at] = take_left ? from[left] : from[right];
                left += take_left ? 1 : 0;
                right += take_left ? 0 : 1;
            }
        }
        uint32_t* swap = from;
        from = to;
        to = swap;
    }
    return from;
}

// Whether `path`'s basename is a crtbegin/crtend object file (GNU ld's EXCLUDE_FILE set for the plain .ctors group):
// crtbegin.o, crtbegin?.o, crtend.o or crtend?.o as a suffix.
static bool foreign_link_crt_file(String8 path)
{
    uint64_t base = 0;
    for (uint64_t i = 0; i < path.length; i += 1)
    {
        base = path.pointer[i] == '/' ? i + 1 : base;
    }
    const String8 file = { .pointer = path.pointer + base, .length = path.length - base };
    const bool plain = (file.length >= 10 && memcmp(file.pointer + file.length - 10, "crtbegin.o", 10) == 0) ||
                       (file.length >= 8 && memcmp(file.pointer + file.length - 8, "crtend.o", 8) == 0);
    const bool suffixed = (file.length >= 11 && file.pointer[file.length - 2] == '.' && file.pointer[file.length - 1] == 'o' &&
                           memcmp(file.pointer + file.length - 11, "crtbegin", 8) == 0) ||
                          (file.length >= 9 && file.pointer[file.length - 2] == '.' && file.pointer[file.length - 1] == 'o' &&
                           memcmp(file.pointer + file.length - 9, "crtend", 6) == 0);
    return plain || suffixed;
}

// Whether `object_id`'s `section` (of `size` bytes) is a legacy .ctors/.dtors whose entries GNU ld reverses into
// .init_array/.fini_array (#5028): a plain one from a crtbegin/crtend file is excluded from the reversal.
static bool foreign_link_reversed_section(const Foreign* foreign, uint32_t object_id, uint32_t section, uint64_t size)
{
    const ForeignObject* object = &foreign->objects[object_id];
    bool result = (object->rare & BUSTER_FOREIGN_RARE_REVERSED) != 0 && size != 0 && size % 8 == 0;
    const Elf64_Shdr header = result ? import_section_header(&object->elf, section) : (Elf64_Shdr){ 0 };
    String8 name = { 0 };
    result = result && import_section_name(&object->elf, &header, &name) &&
                  (import_section_family(name, import_section_patterns[IMPORT_PATTERN_CTORS]) ||
                   import_section_family(name, import_section_patterns[IMPORT_PATTERN_DTORS]));
    if (result && (import_equal(name, import_section_patterns[IMPORT_PATTERN_CTORS]) || import_equal(name, import_section_patterns[IMPORT_PATTERN_DTORS])))
    {
        result = !foreign_link_crt_file(object->input < foreign->input_count ? foreign->inputs[object->input].path : (String8){ 0 });
    }
    return result;
}

// The offset `offset` (in an 8-byte entry) lands at when the section's entries are reversed.
static uint64_t foreign_link_mirror_entry(uint64_t offset, uint64_t size)
{
    return size - 8 - (offset / 8) * 8 + offset % 8;
}

// Reverses the entries of `object`'s kept .ctors/.dtors sections in their atoms (#5028), as GNU ld places them
// into .init_array/.fini_array: the bytes copied and reversed, each fixup's offset mirrored and the atom's fixups
// back in offset order, and this object's local symbols' values mirrored (a section symbol stays at the start).
static ImportResult foreign_link_reverse_ctors(ForeignLink* output, const Foreign* foreign, const ForeignObject* input, uint32_t id, Arena* arena)
{
    ImportResult result = { 0 };
    Link* link = &output->link;
    ImportObject* object = &output->objects[id];
    for (uint32_t section = 1; result.error == IMPORT_ERROR_NONE && section < input->elf.section_count; section += 1)
    {
        const AtomId atom = object->section_atoms[section];
        const uint64_t size = atom != 0 ? link->atoms.size[atom] : 0;
        if (atom == 0 || !foreign_link_reversed_section(foreign, id, section, size))
        {
            continue;
        }
        uint8_t* const copy = arena_push(arena, size, 8);
        if (copy == 0)
        {
            result = import_fail(IMPORT_ERROR_MEMORY, 0);
            break;
        }
        for (uint64_t at = 0; at < size; at += 8)
        {
            memcpy(copy + at, link->atoms.bytes[atom] + size - 8 - at, 8);
        }
        link->atoms.bytes[atom] = copy;
        const FixupId begin = link->atoms.fixup_begin[atom];
        const uint32_t count = link->atoms.fixup_count[atom];
        for (uint32_t j = 0; j < count; j += 1)
        {
            link->fixups.offset[begin + j] = (uint32_t)foreign_link_mirror_entry(link->fixups.offset[begin + j], size);
        }
        for (uint32_t j = 0; j < count / 2; j += 1)
        {
            const FixupId a = begin + j;
            const FixupId b = begin + count - 1 - j;
            const uint32_t offset = link->fixups.offset[a];
            const SymbolId target = link->fixups.target[a];
            const int32_t addend = link->fixups.addend[a];
            const uint8_t kind = link->fixups.kind[a];
            link->fixups.offset[a] = link->fixups.offset[b];
            link->fixups.target[a] = link->fixups.target[b];
            link->fixups.addend[a] = link->fixups.addend[b];
            link->fixups.kind[a] = link->fixups.kind[b];
            link->fixups.offset[b] = offset;
            link->fixups.target[b] = target;
            link->fixups.addend[b] = addend;
            link->fixups.kind[b] = kind;
        }
        for (uint32_t index = 0; index < input->first_global; index += 1)
        {
            const SymbolId symbol = object->symbols[index];
            if (symbol != 0 && link->symbols.atom[symbol] == atom && (link->symbols.flags[symbol] & BUSTER_LINK_SYMBOL_TYPE) != STT_SECTION &&
                link->symbols.value[symbol] < size)
            {
                link->symbols.value[symbol] = foreign_link_mirror_entry(link->symbols.value[symbol], size);
            }
        }
    }
    return result;
}

// An object's sections: an atom for each one with a class that the resolution kept. A section it discarded, a COMDAT
// group's copy that lost, is checked as the others are and makes no atom, name or priority, so the atoms are dense in
// section order with nothing to compact; a C++ link discards nearly every copy of an inline function's section.
// Whether a non-alloc section must still make an atom (#5069): a PROGBITS section no debug pass owns
// (not .debug/.zdebug) that a defined global or weak symbol names, as __llvm_covfun/__llvm_covmap do.
// Its atom is read-only data by class; the output section keeps the name (and flags where the writer
// takes them from the atom).
static bool foreign_link_nonalloc_needed(const ForeignObject* input, uint32_t section, const Elf64_Shdr* header, String8 name)
{
    const bool candidate = header->sh_type == SHT_PROGBITS && (header->sh_flags & SHF_ALLOC) == 0;
    const bool debug = (name.length >= 6 && memcmp(name.pointer, ".debug", 6) == 0) || (name.length >= 7 && memcmp(name.pointer, ".zdebug", 7) == 0);
    // An identifier-named section (__llvm_covmap and kin) is kept whole whether or not a symbol defines
    // in it: the tools that read it look it up by name (#5069).
    const bool identifier = name.length != 0 && name.pointer[0] != '.';
    bool result = candidate && !debug && identifier;
    for (uint32_t sym = 0; candidate && !debug && !result && sym < input->symbols.count; sym += 1)
    {
        const Elf64_Sym symbol = import_symbol(&input->symbols, sym);
        const uint8_t binding = ELF64_ST_BIND(symbol.st_info);
        uint32_t sym_section = 0;
        const bool sym_indexed = import_symbol_section(&input->symbols, sym, &symbol, &sym_section) &&
                                 (sym_section < SHN_LORESERVE || symbol.st_shndx == SHN_XINDEX);
        result = sym_indexed && sym_section == section && (binding == STB_GLOBAL || binding == STB_WEAK || binding == STB_GNU_UNIQUE);
    }
    return result;
}

// Gives each needed non-alloc section of `input` its atom, named for the bound-section emission (#5069).
static ImportResult foreign_link_recover_nonalloc(ForeignLink* output, const ForeignObject* input, uint32_t id, const uint8_t* discarded)
{
    ImportResult result = { 0 };
    ImportObject* object = &output->objects[id];
    Link* link = &output->link;
    const uint32_t section_end = (input->rare & BUSTER_FOREIGN_RARE_UNALLOCATED) != 0 ? input->elf.section_count : 0;
    for (uint32_t section = 1; result.error == IMPORT_ERROR_NONE && section < section_end; section += 1)
    {
        if (object->section_atoms[section] != 0 || (discarded != 0 && discarded[section] != 0))
        {
            continue;
        }
        const Elf64_Shdr header = import_section_header(&input->elf, section);
        String8 name = { 0 };
        if (!import_section_name(&input->elf, &header, &name) || !foreign_link_nonalloc_needed(input, section, &header, name))
        {
            continue;
        }
        const uint64_t alignment = header.sh_addralign != 0 ? header.sh_addralign : 1;
        const uint32_t alignment_log2 = (uint32_t)__builtin_ctzll(alignment);
        const String8 contents = import_section_bytes(&input->elf, &header);
        const AtomId atom = link_add_atom(link, BUSTER_LINK_CLASS_RODATA, (uint8_t)alignment_log2, header.sh_size,
                                          header.sh_size != 0 ? (uint8_t*)contents.pointer : 0, id);
        if (atom == 0)
        {
            result = import_fail(IMPORT_ERROR_MEMORY, input->elf.section_offset + (uint64_t)section * sizeof(Elf64_Shdr));
            result.section = section;
            break;
        }
        object->section_atoms[section] = atom;
        link->atoms.type[atom] = header.sh_type;
        link->atoms.entsize[atom] = header.sh_entsize;
        link->atoms.flags[atom] = header.sh_flags;
        (void)link_set_atom_section(link, atom, name);
    }
    return result;
}

static ImportResult foreign_link_sections(ForeignLink* output, const Foreign* foreign, const ForeignObject* input, uint32_t id, Arena* arena)
{
    ImportObject* object = &output->objects[id];
    Link* link = &output->link;
    ImportResult result = { 0 };
    object->section_count = input->elf.section_count;
    object->symbol_count = input->symbols.count;
    object->executable_stack_section = 0;
    // The maps, unless the lanes' pass placed them already (foreign_link_objects_lanes).
    if (object->section_atoms == 0 || object->symbols == 0)
    {
        object->section_atoms = BUSTER_ARENA_PUSH_ARRAY(arena, AtomId, object->section_count);
        object->symbols = BUSTER_ARENA_PUSH_ARRAY(arena, SymbolId, object->symbol_count);
    }
    if (object->section_atoms == 0 || object->symbols == 0)
    {
        result.error = IMPORT_ERROR_MEMORY;
    }
    else
    {
        memset(object->section_atoms, 0, (uint64_t)object->section_count * sizeof(AtomId));
        memset(object->symbols, 0, (uint64_t)object->symbol_count * sizeof(SymbolId));
        const uint32_t first_atom = link->atoms.count;
        const uint32_t first_priority = link->priorities.count;
        const uint8_t* const discarded = foreign_link_discarded_with_abi(foreign, input, arena);
        bool vector = false;
        // What the vector pass says of what it refuses, which the scalar pass says again.
        ImportResult refusal = { 0 };
        vector = import_vector_sections(link, &input->elf, id, discarded, input->name_matches, input->classed_bits, input->sections_validated, object, 0, &refusal);
        if (!vector)
        {
            link->atoms.count = first_atom;
            link->priorities.count = first_priority;
            object->executable_stack_section = 0;
            memset(object->section_atoms, 0, (uint64_t)object->section_count * sizeof(AtomId));
        }
        if (!vector)
        {
            result = import_sections(link, &input->elf, id, discarded, object);
        }
        if (result.error == IMPORT_ERROR_NONE)
        {
            result = foreign_link_recover_nonalloc(output, input, id, discarded);
        }
    }
    return result;
}

// Returns the link's tables and the arenas to `mark`: what the vector pass added, before the exact one reads the object
// again.
static void foreign_link_restore(Link* link, Arena* arena, ImportMark mark)
{
    link->names.count = mark.names;
    link->atoms.count = mark.atoms;
    link->symbols.count = mark.symbols;
    link->fixups.count = mark.fixups;
    link->fixups.wide_count = mark.wide_addends;
    link->priorities.count = mark.priorities;
    if (link->name_arena != 0)
    {
        arena_pop_to(link->name_arena, mark.name_bytes);
    }
    arena_pop_to(arena, mark.arena);
}

static ImportResult foreign_link_locals(ForeignLink* output, const ForeignObject* input, uint32_t id, bool skip_local_hashes, Arena* arena)
{
    ImportSymbols symbols = input->symbols;
    symbols.count = input->first_global;
    Link* link = &output->link;
    ImportObject* object = &output->objects[id];
    ImportResult result = { 0 };
    bool vector = false;
    // What the vector pass says of what it refuses, which the scalar pass says again.
    ImportResult refusal = { 0 };
    const ImportMark mark = import_mark(link, arena);
    Scratch scratch = scratch_begin(arena);
    vector = import_vector_symbols_mode(link, &input->elf, &symbols, id, BUSTER_LINK_SOURCE_FOREIGN_OBJECT, true, object, scratch.arena, &refusal, false,
                                        skip_local_hashes);
    scratch_end(scratch);
    if (!vector)
    {
        foreign_link_restore(link, arena, mark);
        memset(object->symbols, 0, (uint64_t)symbols.count * sizeof(SymbolId));
    }
    if (!vector)
    {
        result = import_object_symbols(link, &input->elf, &symbols, id, BUSTER_LINK_SOURCE_FOREIGN_OBJECT, object);
    }
    return result;
}

// An object's sections and locals by the vector passes alone, for a lane (foreign_link_objects_lanes): into `output`,
// the lane's view of the link, whose tables' counts and capacities are the lane's room, and the object's maps, which
// lane 0 placed. False where foreign_link_sections and foreign_link_locals would take the exact path or refuse the
// object (an executable stack's request among them): the exact path pushes names from the link's one arena, which
// lanes can't share, so the calling thread then takes every object in order, as it does without lanes.
static BUSTER_MAYBE_UNUSED bool foreign_link_object_vector(ForeignLink* output, const Foreign* foreign, const ForeignObject* input, uint32_t id, AtomId lane_atom_base,
                                                               bool skip_local_hashes)
{
    ImportObject* object = &output->objects[id];
    Link* link = &output->link;
    ImportSymbols symbols = input->symbols;
    symbols.count = input->first_global;
    object->section_count = input->elf.section_count;
    object->symbol_count = input->symbols.count;
    object->executable_stack_section = 0;
    memset(object->section_atoms, 0, (uint64_t)object->section_count * sizeof(AtomId));
    memset(object->symbols, 0, (uint64_t)input->first_global * sizeof(SymbolId));
    Scratch scratch = scratch_begin(0);
    // What a pass says of what it refuses: the calling thread's read says it again.
    ImportResult refusal = { 0 };
    bool result = import_vector_sections_mode(link, &input->elf, id, foreign_link_discarded_with_abi(foreign, input, scratch.arena), input->name_matches, input->classed_bits, input->sections_validated,
                                              object, 0, &refusal, true, lane_atom_base);
    result = result && object->executable_stack_section == 0;
    result = result && import_vector_symbols_mode(link, &input->elf, &symbols, id, BUSTER_LINK_SOURCE_FOREIGN_OBJECT, true, object, scratch.arena, &refusal, true,
                                                  skip_local_hashes);
    if (result)
    {
        // The needed non-alloc sections' atoms (#5069), in the object's place as the serial path puts them.
        result = foreign_link_recover_nonalloc(output, input, id, foreign_link_discarded_with_abi(foreign, input, scratch.arena)).error == IMPORT_ERROR_NONE;
    }
    scratch_end(scratch);
    return result && link->error == LINK_ERROR_NONE;
}

#include <buster/linker/convert_unwind.c>

// The names the linker defines in a foreign output of `kind`: lld's for any output, which in a dynamic executable and a
// shared library are the static PIE runtime's set (the image's and the sections' bounds, _DYNAMIC) with the dynamic
// runtime's.
static bool foreign_link_linker_name(RuntimeKind kind, const uint8_t* bytes, uint32_t length)
{
    const bool dynamic = runtime_kind_is_dynamic_executable(kind) || kind == RUNTIME_KIND_SHARED;
    const bool known = runtime_linker_name(kind, bytes, length) || (dynamic && runtime_linker_name(RUNTIME_KIND_STATIC_PIE, bytes, length));
    // The program's data begins at __data_start, which its startup object defines: a library's reference is to that one, not
    // to the library's own data.
    const bool data_start = known && ((length == 12 && memcmp(bytes, "__data_start", 12) == 0) || (length == 10 && memcmp(bytes, "data_start", 10) == 0));
    return known && !(data_start && kind == RUNTIME_KIND_SHARED);
}

// The name the static kinds leave undefined for the writer: __tls_get_addr, which libc.a doesn't define, and whose
// general- and local-dynamic accesses' calls the writer's TLS relaxation consumes (ExecutableRuntime.tls_get_addr), as
// GNU ld and lld relax them in a static link.
static bool foreign_link_relaxed_name(RuntimeKind kind, const uint8_t* bytes, uint32_t length)
{
    return runtime_kind_is_static(kind) && length == 14 && memcmp(bytes, "__tls_get_addr", 14) == 0;
}

// Whether a linker-defined name is the gnu2 TLS module base symbol (#5579).
static BUSTER_MAYBE_UNUSED bool foreign_link_tls_module_base_name(const uint8_t* bytes, uint32_t length)
{
    static const char name[] = "_TLS_MODULE_BASE_";
    return length == sizeof(name) - 1 && memcmp(bytes, name, sizeof(name) - 1) == 0;
}

// A linker-defined name's visibility, as lld defines it: the end, text and data bounds of the traditional names
// (end, _end, etext, _etext, edata, _edata and __bss_start) with default visibility, and the others (the ELF header's,
// the arrays' bounds, _GLOBAL_OFFSET_TABLE_, _DYNAMIC) hidden, which a regular symbol table then has local.
static uint8_t foreign_link_linker_visibility(const uint8_t* bytes, uint32_t length)
{
    static const char* const visible[] = { "end", "_end", "etext", "_etext", "__etext", "edata", "_edata", "__bss_start", "__data_start", "data_start" };
    uint8_t result = STV_HIDDEN;
    for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(visible); i += 1)
    {
        result = strlen(visible[i]) == length && memcmp(visible[i], bytes, length) == 0 ? STV_DEFAULT : result;
    }
    return result;
}

// A symbol table alone cannot tell whether an undefined reference survived COMDAT selection. Only the surviving
// sections' relocations require a definition, together with explicit -u roots. The extra scan is needed only when
// resolution left an ordinary strong name undefined or assigned it to an unneeded DSO; ordinary resolved links
// avoid it entirely. A shared library's own references require nothing of the output: the loader binds them among the
// libraries, and a name only they refer to gets no symbol (lld's --allow-shlib-undefined, which is its default for an
// executable whose libraries' dependencies it doesn't see).
static bool foreign_link_undefined(const ForeignLink* output, const Foreign* foreign, RuntimeKind kind, Arena* arena, uint8_t** out_required)
{
    bool all_libraries_needed = true;
    for (uint32_t l = 0; all_libraries_needed && l < foreign->library_count; l += 1)
    {
        all_libraries_needed = foreign->libraries[l].needed;
    }
    const ForeignNames* names = &foreign->names;
    const __m512i regular_bit = _mm512_set1_epi8(BUSTER_FOREIGN_NAME_REGULAR_REFERENCED);
    const __m512i undef_val = _mm512_set1_epi8(FOREIGN_RESOLUTION_UNDEFINED);
    const __m512i shared_val = _mm512_set1_epi8(FOREIGN_RESOLUTION_SHARED);
    bool unresolved = false;
    for (uint32_t first = 0; !unresolved && first < names->count; first += 64)
    {
        const uint32_t left = names->count - first;
        const __mmask64 live = _bzhi_u64(UINT64_MAX, left < 64 ? left : 64);
        const __m512i flags = _mm512_maskz_loadu_epi8(live, names->flags + first);
        const __mmask64 regular = _mm512_mask_test_epi8_mask(live, flags, regular_bit);
        if (regular != 0)
        {
            const __m512i resolution = _mm512_maskz_loadu_epi8(regular, names->resolution + first);
            for (uint64_t hits = _mm512_mask_cmpeq_epi8_mask(regular, resolution, undef_val); !unresolved && hits != 0; hits &= hits - 1)
            {
                const uint32_t name = first + (uint32_t)__builtin_ctzll(hits);
                // The linker defines its names without a version alone.
                unresolved = foreign_name_versioned(names, name) || (!foreign_link_linker_name(kind, names->bytes[name], names->length[name]) &&
                                                                    !foreign_link_relaxed_name(kind, names->bytes[name], names->length[name]));
            }
            if (!unresolved && !all_libraries_needed)
            {
                for (uint64_t hits = _mm512_mask_cmpeq_epi8_mask(regular, resolution, shared_val); !unresolved && hits != 0; hits &= hits - 1)
                {
                    const uint32_t name = first + (uint32_t)__builtin_ctzll(hits);
                    unresolved = !foreign->libraries[names->library[name]].needed;
                }
            }
        }
    }
    // And a weak reference to name@VERSION that nothing answers, which few links have (foreign_link_decide_name).
    for (uint32_t name = 0; !unresolved && foreign->version_references && name < names->count; name += 1)
    {
        unresolved = names->resolution[name] == FOREIGN_RESOLUTION_WEAK_UNDEFINED && (names->flags[name] & BUSTER_FOREIGN_NAME_REGULAR_WEAK_REFERENCED) != 0 && foreign_name_versioned(names, name);
    }
    uint8_t* required = unresolved ? BUSTER_ARENA_PUSH_ARRAY(arena, uint8_t, names->count) : 0;
    const bool ok = !unresolved || required != 0;
    if (required != 0)
    {
        memset(required, 0, names->count);
    }
    for (uint32_t id = 0; required != 0 && id < foreign->object_count; id += 1)
    {
        const ForeignObject* input = &foreign->objects[id];
        const ForeignRound* round = input->global_count != 0 ? foreign_symbol_round(foreign, input->global_begin) : 0;
        if (id == 0)
        {
            for (uint32_t i = 0; i < input->global_count; i += 1)
            {
                const uint32_t at = input->global_begin - round->first_symbol + i;
                required[round->symbols.name_id[at]] = 1;
            }
        }
        else if (input->library == 0)
        {
            for (uint32_t r = 0; r < input->relocation_count; r += 1)
            {
                const uint32_t target = input->reloc_targets != 0 ? input->reloc_targets[r] : import_section_header(&input->elf, input->relocations[r]).sh_info;
                if (target < input->elf.section_count && output->objects[id].section_atoms[target] != 0)
                {
                    const Elf64_Shdr header = import_section_header(&input->elf, input->relocations[r]);
                    const String8 bytes = foreign_link_relocation_bytes(output, input, id, &header);
                    const uint64_t count = bytes.length / sizeof(Elf64_Rela);
                    for (uint64_t first = 0; first < count; first += BUSTER_IMPORT_BATCH)
                    {
                        const uint32_t n = (uint32_t)(count - first < BUSTER_IMPORT_BATCH ? count - first : BUSTER_IMPORT_BATCH);
                        uint64_t infos[BUSTER_IMPORT_BATCH];
                        {
                            __m512i words[3];
                            import_load_records3(bytes.pointer + first * sizeof(Elf64_Rela), n, words);
                            import_store64(infos, words[1], n);
                        }
                        for (uint32_t lane = 0; lane < n; lane += 1)
                        {
                            const uint64_t symbol = ELF64_R_SYM(infos[lane]);
                            if (ELF64_R_TYPE(infos[lane]) != R_X86_64_NONE && symbol >= input->first_global && symbol < input->symbols.count)
                            {
                                const uint32_t at = input->global_begin - round->first_symbol + (uint32_t)symbol - input->first_global;
                                required[round->symbols.name_id[at]] = 1;
                            }
                        }
                    }
                }
            }
        }
    }
    *out_required = required;
    return ok;
}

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

// Whether the object defining `name` is a crt startup object (its input's basename names one: Scrt1.o, crt1.o,
// rcrt1.o), whose own __data_start/data_start definitions the linker supersedes (#4906).
static bool foreign_link_crt_object(const Foreign* foreign, const ForeignNames* names, uint32_t name)
{
    const uint32_t object = names->winner[name].object;
    bool result = false;
    if (object != 0 && object <= foreign->object_count)
    {
        const String8 path = foreign->inputs[foreign->objects[object].input].path;
        const char* base = path.pointer;
        for (uint32_t i = 0; i < path.length; i += 1)
        {
            base = path.pointer[i] == '/' ? path.pointer + i + 1 : base;
        }
        const uint32_t length = (uint32_t)(path.pointer + path.length - base);
        for (uint32_t i = 0; !result && i + 4 <= length; i += 1)
        {
            result = memcmp(base + i, "crt1", 4) == 0;
        }
    }
    return result;
}

// Object `object`'s section `section`'s name, or empty: a refusal's report names sections, not indices.
static String8 foreign_link_section_name(const Foreign* foreign, uint32_t object, uint32_t section)
{
    String8 result = { 0 };
    const ForeignObject* holder = &foreign->objects[object];
    if (object != 0 && section < holder->elf.section_count)
    {
        const Elf64_Shdr header = import_section_header(&holder->elf, section);
        import_section_name(&holder->elf, &header, &result);
    }
    return result;
}

// Whether a reference in an object, by its text there, is to `name`: the text's, or its default version's.
static bool foreign_link_text_is_name(const ForeignNames* names, uint32_t name, const char* text)
{
    const String8 wanted = foreign_name_text(names, name);
    const uint32_t base = names->length[name];
    const bool same = strncmp(text, wanted.pointer, wanted.length) == 0 && (text[wanted.length] == 0 || (wanted.length == base && text[base] == '@' && text[base + 1] == '@'));
    return same || (wanted.length != base && strncmp(text, wanted.pointer, base + 1) == 0 && text[base + 1] == '@' && strcmp(text + base + 2, wanted.pointer + base + 1) == 0);
}

// The first regular object with an undefined reference to `name` of the asked TLS-ness, or 0 (#5037's
// mismatch report, cold like the undefined referrer scan): want_tls for a TLS reference, else a non-TLS one.
static uint32_t foreign_link_tls_referrer(const Foreign* foreign, uint32_t name, bool want_tls)
{
    const ForeignNames* names = &foreign->names;
    uint32_t result = 0;
    for (uint32_t o = 1; result == 0 && o < foreign->object_count; o += 1)
    {
        const ForeignObject* holder = &foreign->objects[o];
        if (holder->library == 0)
        {
            for (uint32_t s = holder->first_global; result == 0 && s < holder->first_global + holder->global_count; s += 1)
            {
                const Elf64_Sym symbol = import_symbol(&holder->symbols, s);
                if (symbol.st_shndx == SHN_UNDEF && symbol.st_name < holder->symbols.names.length &&
                    (ELF64_ST_TYPE(symbol.st_info) == STT_TLS) == want_tls)
                {
                    const char* const text = holder->symbols.names.pointer + symbol.st_name;
                    if (foreign_link_text_is_name(names, name, text))
                    {
                        result = o;
                    }
                }
            }
        }
    }
    return result;
}

// Whether every non-discarded plain strong definition of `name` across the selected regular objects is an
// absolute symbol (SHN_ABS) with the winner's exact value (#6682): GNU ld and lld accept equal absolute
// definitions and refuse differing values or a mix of absolute and section-defined symbols. Cold: called
// only when resolution already counted more than one strong definition.
static __attribute__((cold, noinline)) bool foreign_link_equal_absolutes(const Foreign* foreign, uint32_t name)
{
    const ForeignNames* names = &foreign->names;
    const ForeignWinnerMeta winner = names->winner[name];
    bool equal = winner.section == BUSTER_FOREIGN_SECTION_ABS;
    uint32_t count = 0;
    const uint32_t len = names->length[name];
    for (uint32_t o = 1; equal && o < foreign->object_count; o += 1)
    {
        const ForeignObject* holder = &foreign->objects[o];
        if (holder->library != 0)
        {
            continue;
        }
        for (uint32_t s = holder->first_global; equal && s < holder->first_global + holder->global_count; s += 1)
        {
            const Elf64_Sym symbol = import_symbol(&holder->symbols, s);
            if (ELF64_ST_BIND(symbol.st_info) != STB_GLOBAL || symbol.st_shndx == SHN_UNDEF || symbol.st_shndx == SHN_COMMON ||
                symbol.st_name + len >= holder->symbols.names.length)
            {
                continue;
            }
            const char* const text = holder->symbols.names.pointer + symbol.st_name;
            if (text[len] != 0 || (len != 0 && memcmp(text, names->bytes[name], len) != 0))
            {
                continue;
            }
            if (symbol.st_shndx == SHN_ABS)
            {
                equal = symbol.st_value == winner.value;
                count += 1;
            }
            else
            {
                uint32_t section = SHN_UNDEF;
                const bool indexed = import_symbol_section(&holder->symbols, s, &symbol, &section);
                const bool discarded = indexed && holder->discarded != 0 && section < holder->elf.section_count && holder->discarded[section] != 0;
                if (!discarded)
                {
                    equal = false;
                }
            }
        }
    }
    return equal && count >= 2;
}

// --exclude-libs: whether `object` is a member of an archive the caller excluded (by ALL, by the archive's
// path or name as given, or by its file name), whose definitions a shared library then hides.
static bool foreign_link_excluded(const Foreign* foreign, const ForeignLink* output, uint32_t object)
{
    bool excluded = false;
    const uint32_t input = foreign->objects[object].input;
    const ForeignInput* archive = input < foreign->input_count ? &foreign->inputs[input] : NULL;
    if (archive != NULL && archive->kind == FOREIGN_KIND_ARCHIVE && !archive->lone)
    {
        const char* slash = archive->path.pointer != NULL ? strrchr(archive->path.pointer, '/') : NULL;
        const String8 base = slash != NULL ? (String8){ .pointer = (char*)(slash + 1), .length = archive->path.length - (uint32_t)(slash + 1 - archive->path.pointer) } :
                                             archive->path;
        for (uint32_t i = 0; !excluded && i < output->exclude_lib_count; i += 1)
        {
            const String8 lib = output->exclude_libs[i];
            const bool same = (lib.length == archive->name.length && memcmp(lib.pointer, archive->name.pointer, lib.length) == 0) ||
                              (lib.length == archive->path.length && memcmp(lib.pointer, archive->path.pointer, lib.length) == 0) ||
                              (lib.length == base.length && memcmp(lib.pointer, base.pointer, lib.length) == 0);
            excluded = same || (lib.length == 3 && memcmp(lib.pointer, "ALL", 3) == 0);
        }
    }
    return excluded;
}

// The first regular object with a strong undefined reference to `name`, or any to name@VERSION, or 0: an undefined refusal names the
// referencing input, as GNU ld's does (#5043). Cold (an error path only), so it scans the objects' globals.
static uint32_t foreign_link_referrer(const Foreign* foreign, uint32_t name)
{
    const ForeignNames* names = &foreign->names;
    uint32_t result = 0;
    for (uint32_t o = 1; result == 0 && o < foreign->object_count; o += 1)
    {
        const ForeignObject* holder = &foreign->objects[o];
        if (holder->library == 0)
        {
            for (uint32_t s = holder->first_global; result == 0 && s < holder->first_global + holder->global_count; s += 1)
            {
                const Elf64_Sym symbol = import_symbol(&holder->symbols, s);
                if (symbol.st_shndx == SHN_UNDEF && (ELF64_ST_BIND(symbol.st_info) != STB_WEAK || foreign_name_versioned(names, name)) && symbol.st_name < holder->symbols.names.length)
                {
                    const char* const text = holder->symbols.names.pointer + symbol.st_name;
                    if (foreign_link_text_is_name(names, name, text))
                    {
                        result = o;
                    }
                }
            }
        }
    }
    return result;
}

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

static ForeignScriptDecision foreign_link_script_match(const ForeignScript* script, uint32_t id, const uint8_t* name, uint32_t length, uint64_t hash);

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

static __attribute__((noinline, cold)) SymbolId foreign_link_add_name_slow(Link* link, ForeignLink* output, const Foreign* foreign, uint32_t name, const ForeignLinkName* decision)
{
    const ForeignNames* names = &foreign->names;
    const uint8_t* bytes = names->bytes[name];
    const uint32_t length = names->length[name];
    const AtomId atom = decision->atom;
    const AtomId target_atom = decision->common_class != 0 ? link_add_atom(link, decision->common_class, decision->common_alignment, decision->size, 0, decision->object) :
                                                             atom;
    const NameId named = decision->common_class == 0 || target_atom != 0 ?
                             link_add_name_borrowed_hashed(link, bytes, length, names->hash[name]) :
                             0;
    const SymbolId symbol = named != 0 ? link_add_symbol(link, named, target_atom, decision->value, decision->size, decision->flags, decision->source) : 0;
    output->names[name] = symbol;
    if (symbol != 0)
    {
        link->symbols.version[symbol] = decision->version;
    }
    return symbol;
}

// Says in `result`, whose error is set, which name's decision failed and the object to blame; and of a TLS mismatch
// (#5037), the winning definition's object and section and which side is TLS.
static void foreign_link_name_failure(ForeignLinkResult* result, const Foreign* foreign, uint32_t name, const ForeignLinkName* decision)
{
    result->name = name + 1;
    result->object = decision->object;
    if (result->error == FOREIGN_LINK_ERROR_TLS_MISMATCH)
    {
        const ForeignWinnerMeta winner = foreign->names.winner[name];
        result->definition = winner.object;
        result->definition_section = foreign_link_section_name(foreign, winner.object, winner.section);
        result->tls_definition = ELF64_ST_TYPE(winner.info) == STT_TLS;
    }
}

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

static ForeignLinkResult foreign_link_names(ForeignLink* output, const Foreign* foreign, const uint8_t* required, const ForeignLinkBounds* bounds, RuntimeKind kind,
                                            bool defer_undefined, ForeignUntypedUndefs* untyped)
{
    ForeignLinkResult result = { 0 };
    ForeignUntypedUndefs found_untyped = { .min_sym = UINT32_MAX };
    const ForeignNames* names = &foreign->names;
    for (uint32_t at = 0; result.error == FOREIGN_LINK_ERROR_NONE && at < names->count; at += 1)
    {
        if (at + 16 < names->count)
        {
            const uint32_t pf = (uint32_t)names->order[at + 16];
            __builtin_prefetch(&names->resolution[pf], 0, 3);
            __builtin_prefetch(&names->winner[pf], 0, 3);
            __builtin_prefetch(&names->visibility[pf], 0, 3);
            __builtin_prefetch(&names->flags[pf], 0, 3);
            __builtin_prefetch(&names->definitions[pf], 0, 3);
            __builtin_prefetch(&names->bytes[pf], 0, 3);
            __builtin_prefetch(&names->length[pf], 0, 3);
            __builtin_prefetch(&names->hash[pf], 0, 3);
            __builtin_prefetch(&output->names[pf], 1, 3);
        }
        const uint32_t name = (uint32_t)names->order[at];
        const ForeignLinkName decision = foreign_link_decide_name(output, foreign, required, bounds, kind, defer_undefined, name);
        result.error = decision.error;
        if (result.error == FOREIGN_LINK_ERROR_NONE && decision.kept)
        {
            result.error = foreign_link_add_name(&output->link, output, foreign, name, &decision);
            if (result.error == FOREIGN_LINK_ERROR_NONE && decision.source == BUSTER_LINK_SOURCE_NONE &&
                (decision.flags & BUSTER_LINK_SYMBOL_TYPE) == BUSTER_LINK_SYMBOL_NOTYPE)
            {
                foreign_link_record_untyped(&found_untyped, output->names[name]);
            }
        }
        if (result.error != FOREIGN_LINK_ERROR_NONE)
        {
            foreign_link_name_failure(&result, foreign, name, &decision);
        }
    }
    if (untyped != 0)
    {
        *untyped = found_untyped;
    }
    return result;
}

// Fills a relocations failure's report (#5037): the referencing place (its section named, the relocation's
// r_offset within it) always, and the discarded-section refusal when the failing symbol's section was
// discarded (its section named, the symbol's name where it has one)..
// The conversion's objects: `id` is the referencing object.
static void foreign_link_describe_relocation_failure(ForeignLinkResult* result, const ForeignLink* output, const Foreign* foreign, uint32_t id)
{
    const ForeignObject* holder = &foreign->objects[id];
    const ImportResult* import = &result->import;
    result->object = id;
    // The failure's section is a relocation section: the referenced place is its target (sh_info).
    uint32_t place = import->section;
    if (place < holder->elf.section_count)
    {
        const Elf64_Shdr header = import_section_header(&holder->elf, place);
        if (header.sh_type == SHT_RELA || header.sh_type == SHT_REL)
        {
            place = header.sh_info;
        }
    }
    result->place_section = foreign_link_section_name(foreign, id, place);
    result->has_place = result->place_section.length != 0;
    int64_t rela_addend = 0;
    if (import->offset + sizeof(Elf64_Rela) <= holder->elf.bytes.length)
    {
        Elf64_Rela rela;
        memcpy(&rela, holder->elf.bytes.pointer + import->offset, sizeof(rela));
        result->place_offset = rela.r_offset;
        rela_addend = rela.r_addend;
    }
    const Elf64_Sym symbol = import->symbol < holder->symbols.count ? import_symbol(&holder->symbols, import->symbol) : (Elf64_Sym){ 0 };
    uint32_t sym_section = 0;
    const bool sym_indexed = import->symbol < holder->symbols.count &&
                             import_symbol_section(&holder->symbols, import->symbol, &symbol, &sym_section) &&
                             (sym_section < SHN_LORESERVE || symbol.st_shndx == SHN_XINDEX);
    if (sym_indexed && sym_section != SHN_UNDEF && sym_section < holder->elf.section_count && holder->discarded != 0 &&
        holder->discarded[sym_section] != 0)
    {
        result->error = FOREIGN_LINK_ERROR_DISCARDED_REFERENCE;
        result->definition = id;
        result->discarded_section = foreign_link_section_name(foreign, id, sym_section);
        const SymbolId link_symbol = import->symbol < output->objects[id].symbol_count ? output->objects[id].symbols[import->symbol] : 0;
        result->name = link_symbol != 0 && output->link.symbols.name[link_symbol] != 0 ? output->link.symbols.name[link_symbol] + 1 : 0;
        if (result->name == 0 && symbol.st_name != 0 && symbol.st_name < holder->symbols.names.length)
        {
            // A discarded section's locals were never imported: carry the symbol's own name text.
            const char* const text = holder->symbols.names.pointer + symbol.st_name;
            result->symbol_name = (String8){ .pointer = (char*)text, .length = strcspn(text, "@") };
        }
        else if (result->name == 0 && result->symbol_name.length == 0 && ELF64_ST_TYPE(symbol.st_info) == STT_SECTION)
        {
            // A section-symbol reference (a local helper, as gas writes it): the named symbol at the
            // addend's place in the discarded section (PC32's -4 included among the candidates).
            for (uint32_t s = 0; result->symbol_name.length == 0 && s < holder->symbols.count; s += 1)
            {
                const Elf64_Sym candidate = import_symbol(&holder->symbols, s);
                uint32_t cand_section = 0;
                const bool cand_indexed = import_symbol_section(&holder->symbols, s, &candidate, &cand_section) &&
                                          (cand_section < SHN_LORESERVE || candidate.st_shndx == SHN_XINDEX);
                if (cand_indexed && cand_section == sym_section && candidate.st_name != 0 && candidate.st_name < holder->symbols.names.length &&
                    (candidate.st_value == (uint64_t)rela_addend || candidate.st_value == (uint64_t)rela_addend + 4))
                {
                    const char* const text = holder->symbols.names.pointer + candidate.st_name;
                    result->symbol_name = (String8){ .pointer = (char*)text, .length = strcspn(text, "@") };
                }
            }
        }
    }
}

static __attribute__((noinline)) bool foreign_link_relocations_unwind_entries(ImportFixupPass* pass, Link* link, const ImportSymbols* symbols,
                                                                               const ImportObject* object, AtomId atom, String8 entries,
                                                                               __m512i kinds, Arena* scratch, ImportResult* refusal)
{
    return import_fixup_pass_entries(pass, link, symbols, object, atom, entries, kinds, scratch, refusal);
}

static ImportResult foreign_link_relocations_range_checked(ForeignLink* output, const Foreign* foreign, uint32_t id, uint32_t reloc_begin, uint32_t reloc_end,
                                                            const ImportFixupCheck* check, bool* out_all_checked, Arena* arena)
{
    const ForeignObject* input = &foreign->objects[id];
    Link* link = &output->link;
    ImportObject* object = &output->objects[id];
    ImportResult result = { 0 };
    // What the vector pass says of what it refuses, which the scalar pass says again.
    ImportResult refusal = { 0 };
    const __m512i kinds = import_kind_table();
    ImportFixupCheck obj_check = { 0 };
    if (check != 0 && !check->obj_special_scanned)
    {
        import_fixup_check_for_object(check, object->symbols, input->first_global, input->symbols.count, &obj_check);
    }
    const ImportFixupCheck* active_check = check != 0 ? (check->obj_special_scanned ? check : &obj_check) : 0;
    // The vector pass's state, from one section to the next.
    ImportFixupPass pass = import_fixup_pass_begin(link, &input->elf, &input->symbols, object);
    pass.unit = id;
    pass.check = active_check;
    pass.all_checked = active_check != 0;
    const bool has_unwind = output->unwind != 0;
    const bool need_unwind_refs = has_unwind && output->unwind_has_changed;
    Scratch scratch = scratch_begin(arena);
    for (uint32_t i = reloc_begin; result.error == IMPORT_ERROR_NONE && i < reloc_end; i += 1)
    {
        const uint32_t section = input->relocations[i];
        const uint32_t target = input->reloc_targets != 0 ? input->reloc_targets[i] : import_section_header(&input->elf, section).sh_info;
        // A bound section's go into its merged atom, after the others (foreign_link_bounds_relocations).
        const AtomId atom = target < input->elf.section_count ? object->section_atoms[target] : 0;
        if (atom == 0 || link->atoms.unit[atom] == BUSTER_LINK_UNIT_SHARED)
        {
            continue;
        }
        // An unwind section's entries are the copy the unwind pass rewrote; any other section's are the file's.
        const bool unwind = has_unwind && foreign_link_unwind(output, id, target) != 0;
        String8 entries = { 0 };
        if (unwind || need_unwind_refs)
        {
            const Elf64_Shdr header = import_section_header(&input->elf, section);
            entries = foreign_link_relocation_bytes(output, input, id, &header);
            if (need_unwind_refs)
            {
                result = foreign_link_unwind_references(output, foreign, id, section, entries);
            }
        }
        const bool plain = result.error == IMPORT_ERROR_NONE && !unwind;
        if (result.error == IMPORT_ERROR_NONE)
        {
            bool taken = false;
            if (unwind)
            {
                taken = foreign_link_relocations_unwind_entries(&pass, link, &input->symbols, object, atom, entries, kinds, scratch.arena, &refusal);
            }
            else if (plain)
            {
                taken = import_fixup_pass_relocations(&pass, link, &input->elf, &input->symbols, section, object, kinds, scratch.arena, &refusal);
            }
            if (!taken)
            {
                // The link's table has the pass's counts before the scalar pass adds to them, and the pass has the table's after.
                import_fixup_pass_end(&pass);
                pass.all_checked = false;
                if (unwind)
                {
                    result = import_relocation_entries(link, &input->symbols, object, atom, entries, 0, scratch.arena);
                    result.section = result.error != IMPORT_ERROR_NONE ? section : 0;
                }
                else
                {
                    result = import_relocations(link, &input->elf, &input->symbols, section, object, scratch.arena);
                }
                import_fixup_pass_resume(&pass);
                arena_pop_to(scratch.arena, scratch.length);
            }
        }
    }
    import_fixup_pass_end(&pass);
    scratch_end(scratch);
    if (out_all_checked != 0)
    {
        *out_all_checked = result.error == IMPORT_ERROR_NONE && pass.all_checked;
    }
    return result;
}

static BUSTER_MAYBE_UNUSED ImportResult foreign_link_relocations_checked(ForeignLink* output, const Foreign* foreign, uint32_t id,
                                                                             const ImportFixupCheck* check, bool* out_all_checked, Arena* arena)
{
    return foreign_link_relocations_range_checked(output, foreign, id, 0, foreign->objects[id].relocation_count, check, out_all_checked, arena);
}

// Preserve the resolver's needed-library choices, including an unversioned as-needed DSO. Original ELF version
// indices are local to each library; the writer needs one global index space and version rows grouped by library. A
// needed library's DT_NEEDED name is foreign_library_name's (linker/resolve.c), and the resolver needs at most one
// library of a name (a library given twice, as g++'s driver gives -lgcc_s, or another file by its soname, is one
// library to it, as
// to GNU ld, lld and mold: "Libraries' names" in linker/resolve.c), so each needed library is listed once, with no
// search for an earlier one of its name (#4211).

static ForeignLinkError foreign_link_libraries(ForeignLink* output, const Foreign* foreign, Arena* arena, String8 interpreter)
{
    ForeignLinkError early = FOREIGN_LINK_ERROR_NONE;
    // The symver-only version names (#5025), in scan order, after the script nodes' definitions.
    {
        const uint32_t total = foreign_link_symver_scan(foreign, 0);
        if (total != 0)
        {
            ForeignSymver* records = BUSTER_ARENA_PUSH_ARRAY(arena, ForeignSymver, total);
            String8* names = BUSTER_ARENA_PUSH_ARRAY(arena, String8, total);
            if (records == 0 || names == 0)
            {
                early = FOREIGN_LINK_ERROR_MEMORY;
            }
            else
            {
                const uint32_t count = foreign_link_symver_scan(foreign, records);
                uint32_t kept = 0;
                for (uint32_t r = 0; r < count; r += 1)
                {
                    bool known = false;
                    for (uint32_t node = 0; !known && node < output->version_node_count; node += 1)
                    {
                        known = output->version_nodes[node].name.length == records[r].version.length &&
                                memcmp(output->version_nodes[node].name.pointer, records[r].version.pointer, records[r].version.length) == 0;
                    }
                    for (uint32_t k = 0; !known && k < kept; k += 1)
                    {
                        known = names[k].length == records[r].version.length && memcmp(names[k].pointer, records[r].version.pointer, records[r].version.length) == 0;
                    }
                    if (!known)
                    {
                        names[kept++] = records[r].version;
                    }
                }
                output->symver_versions = names;
                output->symver_version_count = kept;
            }
        }
    }
    ForeignLinkError result = early;
    if (result == FOREIGN_LINK_ERROR_NONE)
    {
        const uint32_t version_offset = output->version_node_count + output->symver_version_count;
        uint64_t version_count = 0;
        uint32_t library_count = 0;
        for (uint32_t l = 0; l < foreign->library_count; l += 1)
        {
            const ForeignLibrary* library = &foreign->libraries[l];
            const bool listed = library->needed;
            library_count += listed ? 1 : 0;
            for (uint32_t v = 0; listed && v < library->library.version_count; v += 1)
            {
                version_count += !library->library.versions[v].base && library->library.versions[v].index > VER_NDX_GLOBAL ? 1 : 0;
            }
        }
        result = version_count > 0x7ffe ? FOREIGN_LINK_ERROR_CAPACITY : FOREIGN_LINK_ERROR_NONE;
        ExecutableLibrary* libraries = BUSTER_ARENA_PUSH_ARRAY(arena, ExecutableLibrary, library_count);
        ExecutableVersion* versions = BUSTER_ARENA_PUSH_ARRAY(arena, ExecutableVersion, version_count);
        output->library_versions = BUSTER_ARENA_PUSH_ARRAY(arena, uint16_t*, foreign->library_count);
        if (result == FOREIGN_LINK_ERROR_NONE && (libraries == 0 || versions == 0 || output->library_versions == 0))
        {
            result = FOREIGN_LINK_ERROR_MEMORY;
        }
        uint32_t next_library = 0;
        // The libraries' versions are numbered after this output's own version definitions (#5025): BASE is
        // index 1 and the script's nodes 2..count, in the one versym index space.
        uint32_t next_version = version_offset;
        // A needed library's GLIBC_ABI_DT_RELR definition (#5033): with -z pack-relative-relocs, the output needs
        // that version and its RELATIVE relocations are DT_RELR's, as the direct path's (dynamic.c) are.
        uint16_t relr_version = 0;
        for (uint32_t l = 0; result == FOREIGN_LINK_ERROR_NONE && l < foreign->library_count; l += 1)
        {
            const ForeignLibrary* library = &foreign->libraries[l];
            output->library_versions[l] = 0;
            if (library->needed)
            {
                const String8 name = foreign_library_name(foreign, library);
                libraries[next_library] = (ExecutableLibrary){
                    .name = name,
                    .required = true,
                };
                uint32_t limit = VER_NDX_GLOBAL + 1;
                for (uint32_t v = 0; v < library->library.version_count; v += 1)
                {
                    const uint32_t index = library->library.versions[v].index;
                    limit = index + 1 > limit ? index + 1 : limit;
                }
                uint16_t* map = BUSTER_ARENA_PUSH_ARRAY(arena, uint16_t, limit);
                output->library_versions[l] = map;
                result = map == 0 ? FOREIGN_LINK_ERROR_MEMORY : FOREIGN_LINK_ERROR_NONE;
                if (map != 0)
                {
                    memset(map, 0, (uint64_t)limit * sizeof(uint16_t));
                    for (uint32_t v = 0; v < library->library.version_count; v += 1)
                    {
                        const ImportVersion* version = &library->library.versions[v];
                        if (!version->base && version->index > VER_NDX_GLOBAL)
                        {
                            const uint16_t index = (uint16_t)(next_version + 2);
                            versions[next_version - version_offset] = (ExecutableVersion){
                                .name = version->name,
                                .hash = version->hash,
                                .index = index,
                                .library = next_library,
                            };
                            map[version->index] = index;
                            if (version->name.length == 17 && memcmp(version->name.pointer, "GLIBC_ABI_DT_RELR", 17) == 0)
                            {
                                relr_version = index;
                            }
                            next_version += 1;
                        }
                    }
                }
                next_library += 1;
            }
        }
        if (result == FOREIGN_LINK_ERROR_NONE)
        {
            output->dynamic = (ExecutableDynamic){
                .interpreter = interpreter,
                .libraries = libraries,
                .library_count = library_count,
                .versions = versions,
                .version_count = next_version - version_offset,
                .relr_version = relr_version,
                .relr = output->pack_relative_relocs && relr_version != 0,
                .symbolic = output->symbolic,
            };
            if (version_offset != 0)
            {
                ExecutableVersionDef* defs = BUSTER_ARENA_PUSH_ARRAY(arena, ExecutableVersionDef, version_offset + 1);
                if (defs == 0)
                {
                    result = FOREIGN_LINK_ERROR_MEMORY;
                }
                else
                {
                    defs[0] = (ExecutableVersionDef){ .name = output->version_base, .flags = VER_FLG_BASE };
                    for (uint32_t node = 0; node < output->version_node_count; node += 1)
                    {
                        defs[node + 1] = (ExecutableVersionDef){
                            .name = output->version_nodes[node].name,
                            .parent = output->version_nodes[node].parent,
                            .flags = 0,
                        };
                    }
                    for (uint32_t s = 0; s < output->symver_version_count; s += 1)
                    {
                        defs[output->version_node_count + 1 + s] = (ExecutableVersionDef){ .name = output->symver_versions[s] };
                    }
                    output->dynamic.version_defs = defs;
                    output->dynamic.version_def_count = version_offset + 1;
                }
            }
        }
    }
    return result;
}

// ---------------------------------------------------------------------------------------------------------------------
// Copy relocations
//
// As GNU ld and lld make them in an executable: a library's data that a retained fixup reaches other than through the
// GOT or by an address the loader relocates (GCC's -fPIE code reads stdout and environ by PC32, as if the executable
// defined them) gets a copy of its own in .bss, where the loader copies the library's initial bytes (R_X86_64_COPY),
// and the executable exports it, so that the library's own references bind to the copy. The library's other names at
// the same address (environ's _environ and __environ) are defined at the copy too and exported, as lld defines them
// (its getSymbolsAt), so that a reference to any of them finds the one object. The copy is aligned as lld aligns it, by
// the largest power of two that divides the definition's address, at most its section's alignment, and it is as large
// as the largest of its names. A function reached that way would need a canonical PLT entry instead: in a
// position-dependent executable the writer makes one (#4950), elsewhere the function is refused, naming the
// symbol, as is a definition of no size, which can't be copied.
//
// An address in a word (ABS64) is the loader's to fill in where the program's data is written, and needs no copy. In a
// section that isn't, such as the .rodata where clang's -fno-pie C++ keeps its type information, a position-dependent
// executable's words are link-time constants: they ask for a copy as well (#6147), unless -z notext lets the loader
// write there. The writer refuses such a word (executable_is_refused) in every other kind of output, with
// -z nocopyreloc, and where the variable can't be copied.

// The atoms' classes, by which a check marks the read-only words' copies (ImportFixupCheck.word_classes): 0 in a link
// that has none. `copied` is the link's marks, or 0 if nothing can be copied.
static const uint8_t* foreign_link_word_classes(const ForeignLink* output, RuntimeKind kind, const uint32_t* copied)
{
    return copied != 0 && kind == RUNTIME_KIND_NO_PIE && !output->notext && !output->no_copy_reloc ? output->link.atoms.class : 0;
}

// Marks the libraries' variables that the words of the atoms from `begin` to `end` that nothing writes hold the
// addresses of, where the import of the relocations didn't (import_fixup_mark_words).
static void foreign_link_mark_word_copies(const Link* link, uint32_t* copied, AtomId begin, AtomId end, bool atomic_set)
{
    for (AtomId atom = begin; atom < end; atom += 1)
    {
        if (link->atoms.fixup_count[atom] != 0 && !link_class_is_written(link->atoms.class[atom]))
        {
            const FixupId first = link->atoms.fixup_begin[atom];
            import_mark_word_copies(link->fixups.kind + first, link->fixups.target + first, link->atoms.fixup_count[atom], link->symbols.source, link->symbols.flags, copied, atomic_set);
        }
    }
}

// Classify 64 relocation kinds at a time, including the final partial block. A call
// to an imported function uses its PLT entry. Other direct uses of imports need copies.
// The returned count is the population of the output bitmap, which is used only when nonzero.
static void foreign_link_mark_copies_range(const Link* link, uint32_t* copied, uint64_t fixup_begin, uint64_t fixup_end, bool atomic_set)
{
    if (fixup_end > fixup_begin)
    {
        const LinkFixups* fixups = &link->fixups;
        const uintptr_t base = (uintptr_t)fixups->kind;
        const uintptr_t start = base + fixup_begin;
        const uintptr_t end = base + fixup_end;
        static const uint8_t direct[16] = {
            [BUSTER_LINK_FIXUP_CALL] = 0x80, [BUSTER_LINK_FIXUP_PC32] = 0x80, [BUSTER_LINK_FIXUP_PC64] = 0x80,
            [BUSTER_LINK_FIXUP_ABS32] = 0x80, [BUSTER_LINK_FIXUP_ABS32S] = 0x80,
        };
        const __m512i lookup = _mm512_broadcast_i32x4(_mm_loadu_si128((const __m128i*)direct));
        const uint8_t* sources = link->symbols.source;
        const uint8_t* sym_flags = link->symbols.flags;
        for (uintptr_t addr = start & ~(uintptr_t)63; addr < end; addr += 64)
        {
            const uintptr_t left = end - addr;
            const __mmask64 high = _bzhi_u64(UINT64_MAX, left < 64 ? (unsigned)left : 64);
            const __mmask64 live = addr < start ? high & (UINT64_MAX << (start - addr)) : high;
            const __m512i raw = _mm512_maskz_loadu_epi8(live, (const void*)addr);
            const __m512i kind = _mm512_and_si512(raw, _mm512_set1_epi8(BUSTER_LINK_FIXUP_KIND));
            const __mmask64 known = _mm512_cmplt_epu8_mask(kind, _mm512_set1_epi8(16));
            uint64_t hits = known & _mm512_movepi8_mask(_mm512_shuffle_epi8(lookup, kind));
            const bool no_calls = hits != 0 && _mm512_mask_cmpeq_epi8_mask(hits, kind, _mm512_set1_epi8(BUSTER_LINK_FIXUP_CALL)) == 0;
            for (; hits != 0; hits &= hits - 1)
            {
                const FixupId i = (FixupId)(addr + (unsigned)__builtin_ctzll(hits) - base);
                const SymbolId target = fixups->target[i];
                if (sources[target] == BUSTER_LINK_SOURCE_FOREIGN_SHARED)
                {
                    const bool need_copy = no_calls || (fixups->kind[i] & BUSTER_LINK_FIXUP_KIND) != BUSTER_LINK_FIXUP_CALL ||
                                           (sym_flags[target] & BUSTER_LINK_SYMBOL_TYPE) != BUSTER_LINK_SYMBOL_FUNCTION;
                    if (need_copy)
                    {
                        import_mark_copy(copied, target, atomic_set);
                    }
                }
            }
        }
    }
}

static uint64_t foreign_link_mark_copies_count(const Link* link, const uint32_t* copied)
{
    const uint64_t qwords = ((uint64_t)link->symbols.count + 63) / 64;
    uint64_t total = 0;
    for (uint64_t q = 0; q < qwords; q += 1)
    {
        uint64_t bits;
        memcpy(&bits, copied + q * 2, sizeof(bits));
        total += (uint64_t)__builtin_popcountll(bits);
    }
    return total;
}

// The marks of a whole link, the read-only words' among them with `words`, and how many.
static uint64_t foreign_link_mark_copies(const Link* link, uint32_t* copied, bool words)
{
    uint64_t total = 0;
    if (link->fixups.count > 1)
    {
        memset(copied, 0, 2 * (((uint64_t)link->symbols.count + 63) / 64) * sizeof(*copied));
        foreign_link_mark_copies_range(link, copied, 1, link->fixups.count, false);
        if (words)
        {
            foreign_link_mark_word_copies(link, copied, 1, link->atoms.count, false);
        }
        total = foreign_link_mark_copies_count(link, copied);
    }
    return total;
}

// A copy's alignment (log2), as lld takes it: the largest power of two that divides the definition's address, at most
// its section's sh_addralign when the library's section table has that section.
static uint8_t foreign_link_copy_alignment(const Foreign* foreign, const ForeignLibrary* library, uint64_t value, uint16_t section)
{
    const String8 bytes = foreign->inputs[library->input].bytes;
    uint8_t result = value != 0 ? (uint8_t)__builtin_ctzll(value) : BUSTER_LINK_MAX_ALIGNMENT_LOG2;
    Elf64_Ehdr header = { 0 };
    if (bytes.length >= sizeof(header))
    {
        memcpy(&header, bytes.pointer, sizeof(header));
    }
    const uint64_t at = header.e_shoff + (uint64_t)section * sizeof(Elf64_Shdr);
    if (section != SHN_UNDEF && section < SHN_LORESERVE && section < header.e_shnum && header.e_shentsize == sizeof(Elf64_Shdr) &&
        import_within(bytes.length, at, sizeof(Elf64_Shdr)))
    {
        Elf64_Shdr found;
        memcpy(&found, bytes.pointer + at, sizeof(found));
        const uint8_t log2 = found.sh_addralign > 1 ? (uint8_t)(63 - __builtin_clzll(found.sh_addralign)) : 0;
        result = log2 < result ? log2 : result;
    }
    return result < BUSTER_LINK_MAX_ALIGNMENT_LOG2 ? result : BUSTER_LINK_MAX_ALIGNMENT_LOG2;
}

// Whether a copy's source section in its library is read-only (#5040): not writable, or inside the
// library's PT_GNU_RELRO. Such copies go to the RELRO class, covered by the output's PT_GNU_RELRO once
// the copy relocation has run, as GNU ld's .data.rel.ro and lld's .bss.rel.ro copies are.
static bool foreign_link_copy_readonly(const Foreign* foreign, const ForeignLibrary* library, uint16_t section)
{
    const String8 bytes = foreign->inputs[library->input].bytes;
    bool result = false;
    Elf64_Ehdr header = { 0 };
    if (bytes.length >= sizeof(header))
    {
        memcpy(&header, bytes.pointer, sizeof(header));
    }
    const uint64_t at = header.e_shoff + (uint64_t)section * sizeof(Elf64_Shdr);
    if (section != SHN_UNDEF && section < SHN_LORESERVE && section < header.e_shnum && header.e_shentsize == sizeof(Elf64_Shdr) &&
        header.e_phentsize == sizeof(Elf64_Phdr) && import_within(bytes.length, at, sizeof(Elf64_Shdr)))
    {
        Elf64_Shdr found;
        memcpy(&found, bytes.pointer + at, sizeof(found));
        result = (found.sh_flags & SHF_WRITE) == 0;
        if (!result && (found.sh_flags & SHF_ALLOC) != 0)
        {
            for (uint32_t p = 0; p < header.e_phnum; p += 1)
            {
                const uint64_t pat = header.e_phoff + (uint64_t)p * sizeof(Elf64_Phdr);
                if (import_within(bytes.length, pat, sizeof(Elf64_Phdr)))
                {
                    Elf64_Phdr program;
                    memcpy(&program, bytes.pointer + pat, sizeof(program));
                    result = result || (program.p_type == PT_GNU_RELRO && found.sh_offset >= program.p_offset &&
                                        found.sh_offset + found.sh_size >= found.sh_offset &&
                                        found.sh_offset + found.sh_size <= program.p_offset + program.p_filesz);
                }
            }
        }
    }
    return result;
}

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

// Zero is an empty slot. The table holds one-based indices into the canonical copy order.
static uint32_t* foreign_link_copy_slot(uint32_t* slots, uint64_t mask, const ForeignLinkCopy* copies, uint32_t library, uint64_t value)
{
    uint64_t slot = link_hash_finish(value ^ ((uint64_t)library << 32)) & mask;
    while (slots[slot] != 0 && (copies[slots[slot] - 1].library != library || copies[slots[slot] - 1].value != value))
    {
        slot = (slot + 1) & mask;
    }
    return slots + slot;
}

// Scan a participating DSO once, skipping eight addresses at a time outside its copied range. Prepending
// matches in reverse export order preserves the library's order for symbol creation and diagnostics.
static bool foreign_link_copy_aliases(const ImportExports* exports, uint32_t library, ForeignLinkCopyRange range, ForeignLinkCopy* copies, uint32_t* slots,
                                     uint64_t mask, Arena* arena, uint64_t* capacity)
{
    const __m512i min = _mm512_set1_epi64((long long)range.min);
    const __m512i span = _mm512_set1_epi64((long long)(range.max - range.min));
    bool fits = true;
    for (uint32_t end = exports->count; fits && end != 0;)
    {
        const uint32_t first = (end - 1) & ~7u;
        const __mmask8 live = (__mmask8)_bzhi_u32(0xff, end - first);
        const __m512i values = _mm512_maskz_loadu_epi64(live, exports->value + first);
        uint32_t hits = _mm512_mask_cmple_epu64_mask(live, _mm512_sub_epi64(values, min), span);
        while (fits && hits != 0)
        {
            const uint32_t lane = 31 - (uint32_t)__builtin_clz(hits);
            hits ^= 1u << lane;
            const uint32_t e = first + lane;
            const uint16_t section = exports->section[e];
            if (section == SHN_UNDEF || section == SHN_ABS || (exports->flags[e] & BUSTER_LINK_SYMBOL_TYPE) == BUSTER_LINK_SYMBOL_TLS)
            {
                continue;
            }
            const uint32_t id = *foreign_link_copy_slot(slots, mask, copies, library, exports->value[e]);
            if (id != 0)
            {
                ForeignLinkCopy* copy = &copies[id - 1];
                ForeignLinkCopyAlias* alias = BUSTER_ARENA_PUSH_ARRAY(arena, ForeignLinkCopyAlias, 1);
                fits = alias != NULL;
                if (fits)
                {
                    *alias = (ForeignLinkCopyAlias){ .next = copy->aliases, .export = e };
                    copy->aliases = alias;
                    copy->alias_size = exports->size[e] > copy->alias_size ? exports->size[e] : copy->alias_size;
                    *capacity += 1;
                }
            }
        }
        end = first;
    }
    return fits;
}

// The link's name, plus 1, that import `export` of a library answers, or 0: the bare name, unless another export answers
// that and an object refers to the name at this one's version (foreign_bind_shared leaves two names only then).
static uint32_t foreign_link_export_name(const Foreign* foreign, uint32_t library, uint32_t export)
{
    const ForeignNames* names = &foreign->names;
    const ImportLibrary* imported = &foreign->libraries[library].library;
    const ImportExports* exports = &imported->exports;
    const uint32_t length = exports->length[export];
    uint32_t result = foreign_find_name(foreign, exports->name[export], length, exports->hash[export]);
    const bool answered = result != 0 && names->resolution[result - 1] == FOREIGN_RESOLUTION_SHARED && names->library[result - 1] == library && names->symbol[result - 1] == export;
    const String8 version = foreign->version_references && !answered ? runtime_library_version_name(imported, (uint16_t)(exports->version[export] & 0x7fff)) : (String8){ 0 };
    if (version.length != 0)
    {
        Scratch scratch = scratch_begin(0);
        const uint32_t whole = length + 1 + (uint32_t)version.length;
        uint8_t* text = arena_push(scratch.arena, (uint64_t)whole + 1, 1);
        if (text != 0)
        {
            memcpy(text, exports->name[export], length);
            text[length] = '@';
            memcpy(text + length + 1, version.pointer, version.length);
            text[whole] = 0;
            const uint32_t versioned = foreign_find_name(foreign, text, whole, foreign_versioned_hash(text, length, whole));
            result = versioned != 0 ? versioned : result;
        }
        scratch_end(scratch);
    }
    return result;
}

// Defines `symbol` (an import of the copy's library, or a new alias) at the copy's atom: a definition of the link's
// from now on, exported at its version (the import's, mapped to the executable's numbering).
static bool foreign_link_define_copy(Link* link, SymbolId symbol, AtomId atom, uint64_t size, uint16_t version)
{
    const bool result = link_define_symbol(link, symbol, atom, 0, size);
    if (result)
    {
        link->symbols.source[symbol] = BUSTER_LINK_SOURCE_FOREIGN_OBJECT;
        link->symbols.version[symbol] = version;
    }
    return result;
}

// Whether something but a read-only word refers to a marked symbol directly (foreign_link_mark_copies_range), by
// `direct`, those marks alone, which the first call makes. False with `failed` if the arena has no room for them.
static bool foreign_link_marked_directly(const Link* link, SymbolId symbol, uint32_t** direct, Arena* arena, bool* failed)
{
    if (*direct == 0)
    {
        const uint64_t words = 2 * (((uint64_t)link->symbols.count + 63) / 64);
        *direct = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, words);
        if (*direct != 0)
        {
            memset(*direct, 0, words * sizeof(**direct));
            foreign_link_mark_copies_range(link, *direct, 1, link->fixups.count, false);
        }
    }
    *failed = *direct == 0;
    return *direct != 0 && ((*direct)[symbol / 32] >> (symbol % 32) & 1) != 0;
}

static ForeignLinkResult foreign_link_copies_marked(ForeignLink* output, const Foreign* foreign, Arena* arena, Arena* scratch_arena, const uint32_t* copied, uint64_t marked, bool position_dependent)
{
    ForeignLinkResult result = { 0 };
    if (output->no_copy_reloc && marked != 0)
    {
        // -z nocopyreloc: the first marked symbol is refused by name instead of satisfied by a copy. A function that takes
        // a canonical PLT entry (below) needs none.
        for (SymbolId symbol = 1; result.error == FOREIGN_LINK_ERROR_NONE && symbol < output->link.symbols.count; symbol += 1)
        {
            const bool canonical = position_dependent && (output->link.symbols.flags[symbol] & BUSTER_LINK_SYMBOL_TYPE) == BUSTER_LINK_SYMBOL_FUNCTION;
            if ((copied[symbol / 32] >> (symbol % 32) & 1) != 0 && !canonical)
            {
                result.error = FOREIGN_LINK_ERROR_UNSUPPORTED;
                const uint32_t copy_name = output->link.symbols.name[symbol];
                result.name = foreign_find_named(foreign, output->link.names.bytes[copy_name], output->link.names.length[copy_name], output->link.names.hash[copy_name]);
                for (AtomId atom = 1; result.object == 0 && atom < output->link.atoms.count; atom += 1)
                {
                    const uint32_t begin = output->link.atoms.fixup_begin[atom];
                    for (uint32_t at = 0; at < output->link.atoms.fixup_count[atom]; at += 1)
                    {
                        if (output->link.fixups.target[begin + at] == symbol)
                        {
                            result.object = output->link.atoms.unit[atom];
                            break;
                        }
                    }
                }
            }
        }
    }
    Link* link = &output->link;
    ForeignLinkCopy* copies = marked != 0 ? BUSTER_ARENA_PUSH_ARRAY(scratch_arena, ForeignLinkCopy, marked) : 0;
    output->copies = marked != 0 ? BUSTER_ARENA_PUSH_ARRAY(arena, SymbolId, marked) : 0;
    uint64_t slot_count = 2;
    while (slot_count < 2 * marked)
    {
        slot_count *= 2;
    }
    uint32_t* slots = marked != 0 ? BUSTER_ARENA_PUSH_ARRAY(scratch_arena, uint32_t, slot_count) : NULL;
    ForeignLinkCopyRange* ranges = marked != 0 ? BUSTER_ARENA_PUSH_ARRAY(scratch_arena, ForeignLinkCopyRange, foreign->library_count) : NULL;
    if (marked != 0)
    {
        if (copies == NULL || output->copies == NULL || slots == NULL || ranges == NULL)
        {
            result.error = FOREIGN_LINK_ERROR_MEMORY;
        }
        else
        {
            memset(slots, 0, slot_count * sizeof(*slots));
            for (uint32_t l = 0; l < foreign->library_count; l += 1)
            {
                ranges[l] = (ForeignLinkCopyRange){ .min = UINT64_MAX };
            }
        }
    }
    uint32_t copy_count = 0;
    uint32_t* direct = 0;
    // The copied imports in canonical input order, 16 names' symbols at a time against the bitset: each one's copy,
    // by library and address. Their first occurrence sets both the copy atom order and its representative symbol.
    const ForeignNames* names = &foreign->names;
    for (uint64_t first = 0; result.error == FOREIGN_LINK_ERROR_NONE && marked != 0 && first < names->count; first += 16)
    {
        const uint32_t count = names->count - first < 16 ? names->count - first : 16;
        const __mmask16 lanes = (__mmask16)_bzhi_u32(0xffff, count);
        const __m512i ordered = foreign_order_digits(names->order + first, count, 0);
        const __m512i symbols = foreign_order_values(names->order + first, count, output->names);
        const __m512i bits = _mm512_srlv_epi32(_mm512_mask_i32gather_epi32(_mm512_setzero_si512(), lanes, _mm512_srli_epi32(symbols, 5), copied, 4),
                                               _mm512_and_si512(symbols, _mm512_set1_epi32(31)));
        uint32_t name_ids[16];
        _mm512_storeu_si512(name_ids, ordered);
        for (uint32_t hits = _mm512_mask_test_epi32_mask(lanes, bits, _mm512_set1_epi32(1)); result.error == FOREIGN_LINK_ERROR_NONE && hits != 0; hits &= hits - 1)
        {
            const uint32_t name = name_ids[(uint32_t)__builtin_ctz(hits)];
            const SymbolId symbol = output->names[name];
            const uint32_t library = names->library[name];
            const ImportExports* exports = &foreign->libraries[library].library.exports;
            const uint32_t e = names->symbol[name];
            const bool protected_copy = names->resolution[name] == FOREIGN_RESOLUTION_SHARED && exports->value != 0 && exports->size[e] != 0 &&
                                        (exports->flags[e] & BUSTER_LINK_SYMBOL_TYPE) != BUSTER_LINK_SYMBOL_FUNCTION &&
                                        (exports->flags[e] & BUSTER_LINK_SYMBOL_VISIBILITY) == BUSTER_LINK_SYMBOL_PROTECTED;
            const bool copyable = names->resolution[name] == FOREIGN_RESOLUTION_SHARED && exports->value != 0 && exports->size[e] != 0 &&
                                  (exports->flags[e] & BUSTER_LINK_SYMBOL_TYPE) != BUSTER_LINK_SYMBOL_FUNCTION && !protected_copy;
            // A function a position-dependent executable reaches by its address takes a canonical PLT entry
            // instead of a copy (#4950): the writer makes it, as it makes a call's stub.
            const bool canonical = position_dependent && names->resolution[name] == FOREIGN_RESOLUTION_SHARED &&
                                   (exports->flags[e] & BUSTER_LINK_SYMBOL_TYPE) == BUSTER_LINK_SYMBOL_FUNCTION;
            if (!copyable && !canonical)
            {
                // One that only read-only words name stays an import: the writer refuses such a word (a text relocation) if
                // it is still there, which section GC decides after this.
                bool failed = false;
                if (foreign_link_marked_directly(link, symbol, &direct, scratch_arena, &failed))
                {
                    result.error = protected_copy ? FOREIGN_LINK_ERROR_COPY_PROTECTED : FOREIGN_LINK_ERROR_UNSUPPORTED;
                    result.name = name + 1;
                }
                result.error = failed ? FOREIGN_LINK_ERROR_MEMORY : result.error;
                continue;
            }
            if (canonical)
            {
                continue;
            }
            const uint64_t value = exports->value[e];
            uint32_t* slot = foreign_link_copy_slot(slots, slot_count - 1, copies, library, value);
            if (*slot == 0)
            {
                copies[copy_count] = (ForeignLinkCopy){
                    .value = value,
                    .library = library,
                    .symbol = symbol,
                    .section = exports->section[e],
                };
                copy_count += 1;
                *slot = copy_count;
                ranges[library].min = value < ranges[library].min ? value : ranges[library].min;
                ranges[library].max = value > ranges[library].max ? value : ranges[library].max;
            }
        }
    }
    // Keep room for the original import even if the DSO's default version has no alias at the bound address.
    uint64_t export_capacity = copy_count;
    for (uint32_t l = 0; result.error == FOREIGN_LINK_ERROR_NONE && copy_count != 0 && l < foreign->library_count; l += 1)
    {
        if (ranges[l].min <= ranges[l].max)
        {
            const bool fits = foreign_link_copy_aliases(&foreign->libraries[l].library.exports, l, ranges[l], copies, slots, slot_count - 1, scratch_arena, &export_capacity);
            result.error = fits ? FOREIGN_LINK_ERROR_NONE : FOREIGN_LINK_ERROR_MEMORY;
        }
    }
    output->copy_exports = result.error == FOREIGN_LINK_ERROR_NONE && export_capacity != 0 ? BUSTER_ARENA_PUSH_ARRAY(arena, SymbolId, export_capacity) : 0;
    result.error = result.error == FOREIGN_LINK_ERROR_NONE && export_capacity != 0 && output->copy_exports == 0 ? FOREIGN_LINK_ERROR_MEMORY : result.error;
    // Each copy's atom, as large as its largest name, then its names defined there: the library's exports at its address,
    // the link's imports of them and new symbols for the others.
    for (uint32_t c = 0; result.error == FOREIGN_LINK_ERROR_NONE && c < copy_count; c += 1)
    {
        const ForeignLinkCopy* copy = &copies[c];
        const ForeignLibrary* library = &foreign->libraries[copy->library];
        const ImportExports* exports = &library->library.exports;
        const uint64_t size = copy->alias_size > link->symbols.size[copy->symbol] ? copy->alias_size : link->symbols.size[copy->symbol];
        const uint8_t copy_class = foreign_link_copy_readonly(foreign, library, copy->section) ? BUSTER_LINK_CLASS_DATA_RELRO : BUSTER_LINK_CLASS_BSS;
        // A RELRO copy is a PROGBITS atom: it needs its (zero) bytes where .bss needs none.
        uint8_t* copy_bytes = copy_class == BUSTER_LINK_CLASS_BSS || size == 0 ? 0 : BUSTER_ARENA_PUSH_ARRAY(arena, uint8_t, size);
        if (copy_bytes != 0)
        {
            memset(copy_bytes, 0, size);
        }
        result.error = copy_bytes == 0 && copy_class != BUSTER_LINK_CLASS_BSS && size != 0 ? FOREIGN_LINK_ERROR_MEMORY : result.error;
        const AtomId atom = result.error == FOREIGN_LINK_ERROR_NONE ? link_add_atom(link, copy_class,
                                                                                      foreign_link_copy_alignment(foreign, library, copy->value, copy->section), size, copy_bytes, 0) :
                                                                      0;
        result.error = atom != 0 ? FOREIGN_LINK_ERROR_NONE : FOREIGN_LINK_ERROR_LINK;
        uint32_t added = 0;
        for (const ForeignLinkCopyAlias* alias = copy->aliases; result.error == FOREIGN_LINK_ERROR_NONE && alias != NULL; alias = alias->next)
        {
            const uint32_t e = alias->export;
            const uint32_t name = foreign_link_export_name(foreign, copy->library, e);
            const SymbolId existing = name != 0 ? output->names[name - 1] : 0;
            const uint16_t original = (uint16_t)(exports->version[e] & 0x7fff);
            const uint16_t version = original > VER_NDX_GLOBAL ? output->library_versions[copy->library][original] : 0;
            SymbolId symbol = 0;
            if (existing != 0 && link->symbols.source[existing] == BUSTER_LINK_SOURCE_FOREIGN_SHARED && names->library[name - 1] == copy->library)
            {
                symbol = foreign_link_define_copy(link, existing, atom, exports->size[e], version) ? existing : 0;
                result.error = symbol != 0 ? FOREIGN_LINK_ERROR_NONE : FOREIGN_LINK_ERROR_LINK;
            }
            else if (existing == 0 && added < BUSTER_FOREIGN_LINK_COPY_ALIASES)
            {
                // A name of the library's that nothing in the link refers to: its own symbol, with the library's binding.
                const NameId named = link_add_name_hashed(link, exports->name[e], exports->length[e], exports->hash[e]);
                const uint8_t flags = exports->flags[e] & (BUSTER_LINK_SYMBOL_TYPE | BUSTER_LINK_SYMBOL_BINDING);
                symbol = named != 0 ? link_add_symbol(link, named, atom, 0, exports->size[e], flags, BUSTER_LINK_SOURCE_FOREIGN_OBJECT) : 0;
                result.error = symbol != 0 ? FOREIGN_LINK_ERROR_NONE : FOREIGN_LINK_ERROR_LINK;
                link->symbols.version[symbol] = version;
                added += 1;
            }
            else if (existing == 0)
            {
                result.error = FOREIGN_LINK_ERROR_CAPACITY;
            }
            // Room for every name and the import itself was counted above; one past it would be a bug, refused.
            const bool room = output->copy_export_count < export_capacity;
            if (symbol != 0 && room)
            {
                output->copy_exports[output->copy_export_count] = symbol;
                output->copy_export_count += 1;
            }
            result.error = symbol != 0 && !room ? FOREIGN_LINK_ERROR_CAPACITY : result.error;
        }
        // The copied import itself, if its library's export table didn't list it at its address (its default version
        // is another than the one it binds to).
        if (result.error == FOREIGN_LINK_ERROR_NONE && link->symbols.source[copy->symbol] == BUSTER_LINK_SOURCE_FOREIGN_SHARED)
        {
            const bool defined = foreign_link_define_copy(link, copy->symbol, atom, link->symbols.size[copy->symbol], link->symbols.version[copy->symbol]);
            result.error = !defined ? FOREIGN_LINK_ERROR_LINK : output->copy_export_count < export_capacity ? FOREIGN_LINK_ERROR_NONE : FOREIGN_LINK_ERROR_CAPACITY;
            if (result.error == FOREIGN_LINK_ERROR_NONE)
            {
                output->copy_exports[output->copy_export_count] = copy->symbol;
                output->copy_export_count += 1;
            }
        }
        output->copies[c] = copy->symbol;
    }
    output->copy_count = result.error == FOREIGN_LINK_ERROR_NONE ? copy_count : 0;
    return result;
}

static ForeignLinkResult foreign_link_copies(ForeignLink* output, const Foreign* foreign, Arena* arena, bool has_shared_names, RuntimeKind kind)
{
    ForeignLinkResult result = { 0 };
    Link* link = &output->link;
    Scratch scratch = scratch_begin(arena);
    uint32_t* copied = NULL;
    uint64_t marked = 0;
    if (has_shared_names)
    {
        const uint64_t words = 2 * (((uint64_t)link->symbols.count + 63) / 64);
        copied = BUSTER_ARENA_PUSH_ARRAY(scratch.arena, uint32_t, words);
        result.error = copied != NULL ? FOREIGN_LINK_ERROR_NONE : FOREIGN_LINK_ERROR_MEMORY;
        if (result.error == FOREIGN_LINK_ERROR_NONE)
        {
            marked = foreign_link_mark_copies(link, copied, foreign_link_word_classes(output, kind, copied) != 0);
        }
    }
    if (result.error == FOREIGN_LINK_ERROR_NONE)
    {
        result = foreign_link_copies_marked(output, foreign, arena, scratch.arena, copied, marked, kind == RUNTIME_KIND_NO_PIE);
    }
    scratch_end(scratch);
    return result;
}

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

// The suffix of a __start_ or __stop_ name, and whether it is __stop_'s; length 0 for another name. One with a version of its own is
// another name: a section's bounds have none, as with GNU ld, lld and mold.
static String8 foreign_link_bound_suffix(const ForeignNames* names, uint32_t name, bool* stop)
{
    const String8 suffix = link_bound_suffix_bytes(names->bytes[name], names->length[name], stop);
    return suffix.length != 0 && foreign_name_versioned(names, name) ? (String8){ 0 } : suffix;
}

// Count undefined candidates 64 resolutions at a time without allocating. Only when candidates exist, gather their
// groups in canonical input order: those groups later allocate atoms, so hash IDs must not choose their positions.
static uint32_t foreign_link_bound_count(const ForeignNames* names)
{
    uint32_t result = 0;
    for (uint64_t first = 0; first < names->count; first += 64)
    {
        const uint32_t count = names->count - first < 64 ? names->count - first : 64;
        const __mmask64 lanes = _bzhi_u64(~0ull, count);
        const __m512i resolutions = _mm512_maskz_loadu_epi8(lanes, names->resolution + first);
        uint64_t undefined = _mm512_mask_cmpeq_epi8_mask(lanes, resolutions, _mm512_set1_epi8(FOREIGN_RESOLUTION_UNDEFINED)) |
                             _mm512_mask_cmpeq_epi8_mask(lanes, resolutions, _mm512_set1_epi8(FOREIGN_RESOLUTION_WEAK_UNDEFINED));
        for (; undefined != 0; undefined &= undefined - 1)
        {
            const uint32_t name = first + (uint32_t)__builtin_ctzll(undefined);
            bool stop = false;
            const String8 suffix = foreign_link_bound_suffix(names, name, &stop);
            result += suffix.length != 0 ? 1 : 0;
        }
    }
    return result;
}

static void foreign_link_bound_names(const ForeignNames* names, ForeignLinkBounds* plan, String8* spellings, const LinkSectionIndex* index)
{
    for (uint32_t at = 0; at < names->count; at += 1)
    {
        const uint32_t name = (uint32_t)names->order[at];
        const uint8_t resolution = names->resolution[name];
        const bool undefined = resolution == FOREIGN_RESOLUTION_UNDEFINED || resolution == FOREIGN_RESOLUTION_WEAK_UNDEFINED;
        bool stop = false;
        const String8 suffix = undefined ? foreign_link_bound_suffix(names, name, &stop) : (String8){ 0 };
        if (suffix.length != 0)
        {
            uint32_t* slot = link_section_slot(index, suffix);
            if (*slot == 0)
            {
                spellings[plan->group_count] = suffix;
                plan->group_count += 1;
                *slot = plan->group_count;
            }
            plan->names[plan->name_count] = name;
            plan->name_groups[plan->name_count] = *slot - 1;
            plan->stops[plan->name_count] = stop ? 1 : 0;
            plan->name_count += 1;
        }
    }
}

// foreign_check_tables validated sh_info and the unique RELA table per target. Index one object's tables by target
// while recording its bound sections. The section list keeps its input order even if the RELA headers are permuted.
static uint32_t* foreign_link_index_bound_relocations(const ForeignObject* input, Arena* arena)
{
    const uint32_t sections = input->elf.section_count;
    const uint32_t relocations = input->relocation_count;
    uint32_t* by_target = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, sections);
    if (by_target != 0)
    {
        memset(by_target, 0, (uint64_t)sections * sizeof(*by_target));
        for (uint32_t r = 0; r < relocations; r += 1)
        {
            const uint32_t section = input->relocations[r];
            const Elf64_Shdr header = import_section_header(&input->elf, section);
            by_target[header.sh_info] = section;
        }
    }
    return by_target;
}

// The plan, from those names and the selected objects' sections in input order.
static ForeignLinkError foreign_link_bounds_plan(const Foreign* foreign, const uint32_t* order, ForeignLinkBounds* plan, Arena* arena)
{
    *plan = (ForeignLinkBounds){ 0 };
    const uint32_t candidates = foreign_link_bound_count(&foreign->names);
    ForeignLinkError result = FOREIGN_LINK_ERROR_NONE;
    LinkSectionIndex index = { 0 };
    // By group, how many of its sections are SHF_LINK_ORDER ones.
    uint32_t* ordered = NULL;
    if (candidates != 0)
    {
        plan->names = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, candidates);
        plan->name_groups = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, candidates);
        plan->stops = BUSTER_ARENA_PUSH_ARRAY(arena, uint8_t, candidates);
        plan->group_atoms = BUSTER_ARENA_PUSH_ARRAY(arena, AtomId, candidates);
        plan->group_sizes = BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, candidates);
        plan->group_begin = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, (uint64_t)candidates + 1);
        const uint64_t words = ((uint64_t)foreign->names.count + 63) / 64;
        plan->defined = BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, words);
        plan->deferred = BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, words);
        ordered = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, candidates);
        String8* spellings = BUSTER_ARENA_PUSH_ARRAY(arena, String8, candidates);
        index = link_section_index(arena, spellings, candidates);
        if (plan->names == NULL || plan->name_groups == NULL || plan->stops == NULL || plan->group_atoms == NULL || plan->group_sizes == NULL ||
            plan->group_begin == NULL || plan->defined == NULL || plan->deferred == NULL || ordered == NULL || spellings == NULL || index.slots == NULL)
        {
            result = FOREIGN_LINK_ERROR_MEMORY;
        }
        else
        {
            foreign_link_bound_names(&foreign->names, plan, spellings, &index);
            memset(plan->group_begin, 0, ((uint64_t)plan->group_count + 1) * sizeof(*plan->group_begin));
            memset(plan->defined, 0, words * sizeof(*plan->defined));
            memset(plan->deferred, 0, words * sizeof(*plan->deferred));
            memset(ordered, 0, (uint64_t)candidates * sizeof(*ordered));
        }
    }
    for (uint32_t pass = 0; result == FOREIGN_LINK_ERROR_NONE && plan->group_count != 0 && pass < 2; pass += 1)
    {
        uint64_t found = 0;
        for (uint32_t at = 0; result == FOREIGN_LINK_ERROR_NONE && at < foreign->object_count; at += 1)
        {
            const uint32_t id = order[at];
            const ForeignObject* input = &foreign->objects[id];
            const uint64_t saved = arena->length;
            uint32_t* relocations = NULL;
            for (uint32_t section = 1; id != 0 && input->library == 0 && section < input->elf.section_count; section += 1)
            {
                const Elf64_Shdr header = import_section_header(&input->elf, section);
                String8 name = { 0 };
                if ((header.sh_flags & (SHF_ALLOC | SHF_EXCLUDE)) != SHF_ALLOC || (input->discarded != NULL && input->discarded[section] != 0) || !import_section_name(&input->elf, &header, &name))
                {
                    continue;
                }
                const uint32_t slot = *link_section_slot(&index, name);
                // A deferred group's sections are the writer's (ForeignLinkBounds.deferred).
                if (slot == 0 || (pass == 1 && ordered[slot - 1] != 0))
                {
                    continue;
                }
                if (pass == 0)
                {
                    found += 1;
                    if (found > UINT32_MAX)
                    {
                        result = FOREIGN_LINK_ERROR_CAPACITY;
                        break;
                    }
                    plan->group_begin[slot] += 1;
                    ordered[slot - 1] += (header.sh_flags & SHF_LINK_ORDER) != 0 && header.sh_link != SHN_UNDEF ? 1 : 0;
                }
                else
                {
                    if (relocations == NULL && input->relocation_count != 0)
                    {
                        relocations = foreign_link_index_bound_relocations(input, arena);
                        if (relocations == NULL)
                        {
                            result = FOREIGN_LINK_ERROR_MEMORY;
                            break;
                        }
                    }
                    // group_atoms holds fill cursors until the merge assigns output atoms.
                    const uint32_t dest = plan->group_atoms[slot - 1]++;
                    plan->sections[dest] = (ForeignLinkBound){
                        .object = id,
                        .section = section,
                        .relocation_section = relocations != NULL ? relocations[section] : 0,
                    };
                }
            }
            arena_pop_to(arena, saved);
        }
        if (pass == 0 && result == FOREIGN_LINK_ERROR_NONE)
        {
            // A group of SHF_LINK_ORDER sections alone is deferred: it merges nothing here, and its names are marked.
            // One that has others too would need its other sections kept in place between them, which the writer's
            // runs don't do: refused.
            for (uint32_t g = 0; g < plan->group_count; g += 1)
            {
                const uint32_t sections = plan->group_begin[g + 1];
                result = ordered[g] != 0 && ordered[g] != sections ? FOREIGN_LINK_ERROR_LINK_ORDER : result;
                found -= ordered[g] != 0 ? sections : 0;
                plan->group_begin[g + 1] = ordered[g] != 0 ? 0 : sections;
            }
            for (uint32_t n = 0; n < plan->name_count; n += 1)
            {
                const uint32_t name = plan->names[n];
                plan->deferred[name / 64] |= ordered[plan->name_groups[n]] != 0 ? UINT64_C(1) << (name % 64) : 0;
            }
            for (uint32_t g = 0; g < plan->group_count; g += 1)
            {
                plan->group_atoms[g] = plan->group_begin[g];
                plan->group_begin[g + 1] += plan->group_begin[g];
            }
            plan->sections = result == FOREIGN_LINK_ERROR_NONE ? BUSTER_ARENA_PUSH_ARRAY(arena, ForeignLinkBound, found + 1) : NULL;
            result = result != FOREIGN_LINK_ERROR_NONE || plan->sections != NULL ? result : FOREIGN_LINK_ERROR_MEMORY;
        }
    }
    // A name whose group has no section stays undefined.
    uint32_t kept = 0;
    for (uint32_t n = 0; result == FOREIGN_LINK_ERROR_NONE && n < plan->name_count; n += 1)
    {
        const uint32_t group = plan->name_groups[n];
        const bool sectioned = plan->group_begin[group] != plan->group_begin[group + 1];
        if (sectioned)
        {
            const uint32_t name = plan->names[n];
            plan->defined[name / 64] |= UINT64_C(1) << (name % 64);
        }
        plan->names[kept] = plan->names[n];
        plan->name_groups[kept] = plan->name_groups[n];
        plan->stops[kept] = plan->stops[n];
        kept += sectioned ? 1 : 0;
    }
    plan->name_count = result == FOREIGN_LINK_ERROR_NONE ? kept : 0;
    return result;
}

// Whether foreign name `name` is one the plan defines.
static bool foreign_link_bounded(const ForeignLinkBounds* plan, uint32_t name)
{
    return plan != NULL && plan->defined != NULL && (plan->defined[name / 64] & (UINT64_C(1) << (name % 64))) != 0;
}

// Whether foreign name `name` is one of a deferred group's (ForeignLinkBounds.deferred), which the writer defines.
static bool foreign_link_deferred(const ForeignLinkBounds* plan, uint32_t name)
{
    return plan != NULL && plan->deferred != NULL && (plan->deferred[name / 64] & (UINT64_C(1) << (name % 64))) != 0;
}

typedef struct ForeignLinkBoundCopy ForeignLinkBoundCopy;
struct ForeignLinkBoundCopy
{
    uint8_t* dest;
    const uint8_t* src;
    uint64_t size;
};

// Each group's sections merged into an atom, the symbols moved and the names defined (see the section's comment), before
// the relocations: foreign_link_bounds_relocations imports the sections' relocations into the merged atoms afterwards.
static ForeignLinkResult foreign_link_bounds_merge_prepare(ForeignLink* output, const Foreign* foreign, const ForeignLinkBounds* plan, Arena* arena, Arena* scratch_arena,
                                                           AtomId** out_merged, uint64_t** out_bases, uint32_t* out_min_old, uint32_t* out_max_old,
                                                           ForeignLinkBoundCopy** out_copies, uint32_t* out_copy_count, uint64_t* out_copy_bytes)
{
    Link* link = &output->link;
    ForeignLinkResult result = { 0 };
    if (output->script != NULL)
    {
        // A linker script defines its bounds itself (or the scripted layout synthesizes orphans'): no merge.
        if (out_merged != NULL)
        {
            *out_merged = 0;
        }
        if (out_bases != NULL)
        {
            *out_bases = 0;
        }
    }
    else
    {
        AtomId min_old = UINT32_MAX;
        AtomId max_old = 0;
        for (uint32_t group = 0; group < plan->group_count; group += 1)
        {
            for (uint32_t b = plan->group_begin[group]; b < plan->group_begin[group + 1]; b += 1)
            {
                const AtomId atom = output->objects[plan->sections[b].object].section_atoms[plan->sections[b].section];
                if (atom != 0)
                {
                    min_old = atom < min_old ? atom : min_old;
                    max_old = atom > max_old ? atom : max_old;
                }
            }
        }
        const bool any = min_old <= max_old;
        const uint32_t span = any ? max_old - min_old + 1 : 0;
        // Each old atom in [min_old, max_old]'s merged atom (0 for none) and its place there.
        AtomId* merged = any ? BUSTER_ARENA_PUSH_ARRAY(scratch_arena, AtomId, span) : 0;
        uint64_t* bases = any ? BUSTER_ARENA_PUSH_ARRAY(scratch_arena, uint64_t, span) : 0;
        const uint64_t total_sections = plan->group_count != 0 ? plan->group_begin[plan->group_count] : 0;
        ForeignLinkBoundCopy* copies = any && out_copies != 0 ? BUSTER_ARENA_PUSH_ARRAY(scratch_arena, ForeignLinkBoundCopy, total_sections * 2 + plan->group_count + 1) : 0;
        const bool copies_ok = out_copies == 0 || !any || copies != 0;
        result.error = any && (merged == 0 || bases == 0 || !copies_ok) ? FOREIGN_LINK_ERROR_MEMORY : FOREIGN_LINK_ERROR_NONE;
        if (merged != 0)
        {
            memset(merged, 0, (uint64_t)span * sizeof(AtomId));
        }
        uint32_t copy_count = 0;
        uint64_t copy_bytes = 0;
        for (uint32_t group = 0; result.error == FOREIGN_LINK_ERROR_NONE && group < plan->group_count; group += 1)
        {
            uint8_t class = BUSTER_LINK_CLASS_NONE;
            uint8_t alignment = 0;
            uint64_t size = 0;
            bool alike = true;
            uint32_t non_empty = 0;
            AtomId sole_old = 0;
            // The group's uniform section type and entry size over its old atoms: the merged atom carries them
            // where they agree (a .notes group's SHT_NOTE), as the scripted walk's own uniformity reads them.
            uint32_t group_type = SHT_PROGBITS;
            uint64_t group_entsize = 0;
            uint64_t group_flags = 0;
            bool group_uniform = true;
            bool group_seen = false;
            for (uint32_t b = plan->group_begin[group]; b < plan->group_begin[group + 1]; b += 1)
            {
                const AtomId atom = output->objects[plan->sections[b].object].section_atoms[plan->sections[b].section];
                if (atom != 0)
                {
                    // Sections of one name but of other flags make one writable section, as GNU ld's and lld's do: read-only,
                    // RELRO, writable and zero-fill ones merge as data (the zero-fill ones' bytes zeros); code and TLS
                    // sections merge only with their own class.
                    const uint8_t own = link->atoms.class[atom];
                    const bool data = own == BUSTER_LINK_CLASS_RODATA || own == BUSTER_LINK_CLASS_DATA_RELRO || own == BUSTER_LINK_CLASS_DATA || own == BUSTER_LINK_CLASS_BSS;
                    const bool data_class = class == BUSTER_LINK_CLASS_RODATA || class == BUSTER_LINK_CLASS_DATA_RELRO || class == BUSTER_LINK_CLASS_DATA || class == BUSTER_LINK_CLASS_BSS;
                    alike = alike && !link_class_is_tls(own) && (class == BUSTER_LINK_CLASS_NONE || own == class || (data && data_class));
                    class = class == BUSTER_LINK_CLASS_NONE || own == class ? own : BUSTER_LINK_CLASS_DATA;
                    alignment = link->atoms.alignment_log2[atom] > alignment ? link->atoms.alignment_log2[atom] : alignment;
                    {
                        const uint32_t own_type = link->atoms.type[atom] != 0 ? link->atoms.type[atom] : SHT_PROGBITS;
                        group_flags |= link->atoms.flags[atom];
                        if (!group_seen)
                        {
                            group_type = own_type;
                            group_entsize = link->atoms.entsize[atom];
                            group_seen = true;
                        }
                        else
                        {
                            group_uniform = group_uniform && own_type == group_type && link->atoms.entsize[atom] == group_entsize;
                        }
                    }
                    const uint64_t mask = ((uint64_t)1 << link->atoms.alignment_log2[atom]) - 1;
                    const uint32_t slot = atom - min_old;
                    bases[slot] = (size + mask) & ~mask;
                    size = bases[slot] + link->atoms.size[atom];
                    if (link->atoms.size[atom] != 0)
                    {
                        non_empty += 1;
                        sole_old = atom;
                    }
                }
            }
            // A group whose name no section has (a weak reference's) merges nothing; its names stay undefined.
            const bool sectioned = class != BUSTER_LINK_CLASS_NONE;
            const bool zero_fill = link_class_is_zero_fill(class);
            const bool reuse_sole = alike && sectioned && !zero_fill && non_empty == 1 && bases[sole_old - min_old] == 0 &&
                                    size == link->atoms.size[sole_old] && link->atoms.bytes[sole_old] != 0;
            uint8_t* bytes = reuse_sole ? link->atoms.bytes[sole_old] : (alike && sectioned && !zero_fill && size != 0 ? arena_push(arena, size, 64) : 0);
            const AtomId atom = alike && sectioned && (zero_fill || size == 0 || bytes != 0) ? link_add_atom(link, class, alignment, size, bytes, BUSTER_LINK_UNIT_SHARED) : 0;
            if (atom != 0 && plan->group_begin[group] < plan->group_begin[group + 1])
            {
                // The merged atom carries the group's section name (#5069): the writer groups and names it by it.
                const ForeignLinkBound* first_bound = &plan->sections[plan->group_begin[group]];
                const ForeignObject* first_input = &foreign->objects[first_bound->object];
                const Elf64_Shdr first_header = import_section_header(&first_input->elf, first_bound->section);
                String8 first_name = { 0 };
                if (import_section_name(&first_input->elf, &first_header, &first_name))
                {
                    (void)link_set_atom_section(link, atom, first_name);
                }
            }
            if (atom != 0 && group_seen && group_uniform)
            {
                link->atoms.type[atom] = group_type;
                link->atoms.entsize[atom] = group_entsize;
                // Its members' flags with the type (#5199): an allocated member's SHF_ALLOC tells the writer the merged
                // section is loaded, as an atom of a recorded type without it is a non-alloc section's.
                link->atoms.flags[atom] = group_flags & ~(uint64_t)SHF_GROUP;
            }
            result.error = !alike ? FOREIGN_LINK_ERROR_UNSUPPORTED : sectioned && atom == 0 ? FOREIGN_LINK_ERROR_LINK : FOREIGN_LINK_ERROR_NONE;
            plan->group_atoms[group] = atom;
            plan->group_sizes[group] = size;
            uint64_t written_end = 0;
            for (uint32_t b = plan->group_begin[group]; result.error == FOREIGN_LINK_ERROR_NONE && b < plan->group_begin[group + 1]; b += 1)
            {
                const AtomId old = output->objects[plan->sections[b].object].section_atoms[plan->sections[b].section];
                if (old != 0)
                {
                    const uint32_t slot = old - min_old;
                    merged[slot] = atom;
                    plan->sections[b].base = bases[slot];
                    if (!reuse_sole && bytes != 0)
                    {
                        if (bases[slot] > written_end)
                        {
                            const uint64_t gap = bases[slot] - written_end;
                            if (copies != 0)
                            {
                                copies[copy_count] = (ForeignLinkBoundCopy){ .dest = bytes + written_end, .src = 0, .size = gap };
                                copy_count += 1;
                                copy_bytes += gap;
                            }
                            else
                            {
                                memset(bytes + written_end, 0, gap);
                            }
                        }
                        if (link->atoms.size[old] != 0)
                        {
                            const uint64_t part_size = link->atoms.size[old];
                            const uint8_t* part_src = link->atoms.bytes[old];
                            if (copies != 0)
                            {
                                copies[copy_count] = (ForeignLinkBoundCopy){ .dest = bytes + bases[slot], .src = part_src, .size = part_size };
                                copy_count += 1;
                                copy_bytes += part_size;
                            }
                            else if (part_src != 0)
                            {
                                memcpy(bytes + bases[slot], part_src, part_size);
                            }
                            else
                            {
                                memset(bytes + bases[slot], 0, part_size);
                            }
                        }
                        written_end = bases[slot] + link->atoms.size[old];
                    }
                    link->atoms.size[old] = 0;
                    link->atoms.alignment_log2[old] = 0;
                    // From now on the section is the group's atom, at its base (which the relocations take from the plan):
                    // the passes after the conversion find a section's atom through the map (GC's retained roots and its
                    // unwind frames, linker/gc_link.c), and must find the atom that holds its bytes.
                    output->objects[plan->sections[b].object].section_atoms[plan->sections[b].section] = atom;
                }
            }
            if (result.error == FOREIGN_LINK_ERROR_NONE && !reuse_sole && bytes != 0 && written_end < size)
            {
                const uint64_t tail = size - written_end;
                if (copies != 0)
                {
                    copies[copy_count] = (ForeignLinkBoundCopy){ .dest = bytes + written_end, .src = 0, .size = tail };
                    copy_count += 1;
                    copy_bytes += tail;
                }
                else
                {
                    memset(bytes + written_end, 0, tail);
                }
            }
        }
        *out_merged = merged;
        *out_bases = bases;
        *out_min_old = min_old;
        *out_max_old = max_old;
        if (out_copies != 0)
        {
            *out_copies = result.error == FOREIGN_LINK_ERROR_NONE ? copies : 0;
            *out_copy_count = result.error == FOREIGN_LINK_ERROR_NONE ? copy_count : 0;
            *out_copy_bytes = result.error == FOREIGN_LINK_ERROR_NONE ? copy_bytes : 0;
        }
    }
    return result;
}

static void foreign_link_bounds_copy_range(const ForeignLinkBoundCopy* copies, uint32_t copy_count, uint64_t begin, uint64_t end)
{
    uint64_t offset = 0;
    for (uint32_t i = 0; i < copy_count && offset < end; i += 1)
    {
        const ForeignLinkBoundCopy copy = copies[i];
        const uint64_t next = offset + copy.size;
        if (next > begin)
        {
            const uint64_t lo = begin > offset ? begin - offset : 0;
            const uint64_t hi = end < next ? end - offset : copy.size;
            if (hi > lo)
            {
                if (copy.src != 0)
                {
                    memcpy(copy.dest + lo, copy.src + lo, hi - lo);
                }
                else
                {
                    memset(copy.dest + lo, 0, hi - lo);
                }
            }
        }
        offset = next;
    }
}

static void foreign_link_bounds_remap_symbols_range(Link* link, const AtomId* merged, const uint64_t* bases, uint32_t min_old, uint32_t max_old, uint64_t begin, uint64_t end)
{
    if (merged != 0 && min_old <= max_old)
    {
        const uint32_t span = max_old - min_old + 1;
        const __m512i v_min = _mm512_set1_epi32((int)min_old);
        const __m512i v_span = _mm512_set1_epi32((int)span);
        LinkSymbols* symbols = &link->symbols;
        for (uint64_t first = begin; first < end; first += 16)
        {
            const uint32_t left = (uint32_t)(end - first);
            const __mmask16 lanes = (__mmask16)_bzhi_u32(0xffff, left < 16 ? left : 16);
            const __m512i atoms = _mm512_maskz_loadu_epi32(lanes, symbols->atom + first);
            const __m512i shifted = _mm512_sub_epi32(atoms, v_min);
            const __mmask16 inside = _mm512_mask_cmpge_epu32_mask(lanes, atoms, v_min) & _mm512_mask_cmplt_epu32_mask(lanes, shifted, v_span);
            const __m512i targets = _mm512_mask_i32gather_epi32(_mm512_setzero_si512(), inside, shifted, merged, 4);
            for (uint32_t moved = _mm512_mask_test_epi32_mask(inside, targets, targets); moved != 0; moved &= moved - 1)
            {
                const SymbolId symbol = (SymbolId)(first + (uint32_t)__builtin_ctz(moved));
                const uint32_t slot = symbols->atom[symbol] - min_old;
                symbols->value[symbol] += bases[slot];
                symbols->atom[symbol] = merged[slot];
            }
        }
    }
}

static ForeignLinkResult foreign_link_bounds_merge_names(ForeignLink* output, const ForeignLinkBounds* plan)
{
    Link* link = &output->link;
    LinkSymbols* symbols = &link->symbols;
    ForeignLinkResult result = { 0 };
    for (uint32_t n = 0; result.error == FOREIGN_LINK_ERROR_NONE && n < plan->name_count; n += 1)
    {
        const uint32_t group = plan->name_groups[n];
        const SymbolId symbol = output->names[plan->names[n]];
        const bool defined = symbol != 0 && link_define_symbol(link, symbol, plan->group_atoms[group], plan->stops[n] != 0 ? plan->group_sizes[group] : 0, 0);
        result.error = defined ? FOREIGN_LINK_ERROR_NONE : FOREIGN_LINK_ERROR_LINK;
        result.name = defined ? 0 : plan->names[n] + 1;
        if (defined)
        {
            symbols->source[symbol] = BUSTER_LINK_SOURCE_FOREIGN_OBJECT;
        }
    }
    return result;
}

static ForeignLinkResult foreign_link_bounds_merge(ForeignLink* output, const Foreign* foreign, const ForeignLinkBounds* plan, Arena* arena)
{
    ForeignLinkResult result = { 0 };
    if (output->script == NULL)
    {
        Scratch scratch = scratch_begin(arena);
        AtomId* merged = 0;
        uint64_t* bases = 0;
        uint32_t min_old = UINT32_MAX;
        uint32_t max_old = 0;
        result = foreign_link_bounds_merge_prepare(output, foreign, plan, arena, scratch.arena, &merged, &bases, &min_old, &max_old, 0, 0, 0);
        if (result.error == FOREIGN_LINK_ERROR_NONE)
        {
            foreign_link_bounds_remap_symbols_range(&output->link, merged, bases, min_old, max_old, 1, output->link.symbols.count);
            result = foreign_link_bounds_merge_names(output, plan);
        }
        scratch_end(scratch);
    }
    return result;
}

// The bound sections' relocations, after every other atom's, into their groups' merged atoms in plan order: each section's
// records with its place in the merged atom added to their offsets, so that the atom's fixups are one range in order.
static ImportResult foreign_link_bounds_relocations(ForeignLink* output, const Foreign* foreign, const ForeignLinkBounds* plan, Arena* arena)
{
    ImportResult result = { 0 };
    for (uint32_t group = 0; result.error == IMPORT_ERROR_NONE && group < plan->group_count; group += 1)
    {
        for (uint32_t b = plan->group_begin[group]; result.error == IMPORT_ERROR_NONE && b < plan->group_begin[group + 1]; b += 1)
        {
            const ForeignLinkBound* bound = &plan->sections[b];
            if (bound->relocation_section != 0)
            {
                const ForeignObject* input = &foreign->objects[bound->object];
                const Elf64_Shdr header = import_section_header(&input->elf, bound->relocation_section);
                const String8 entries = foreign_link_relocation_bytes(output, input, bound->object, &header);
                result = foreign_link_unwind_references(output, foreign, bound->object, bound->relocation_section, entries);
                Scratch scratch = scratch_begin(arena);
                Elf64_Rela* rebased = result.error == IMPORT_ERROR_NONE ? arena_push(scratch.arena, entries.length + 1, 8) : 0;
                result = result.error == IMPORT_ERROR_NONE && rebased == 0 ? import_fail(IMPORT_ERROR_MEMORY, 0) : result;
                for (uint64_t i = 0; rebased != 0 && i < entries.length / sizeof(Elf64_Rela); i += 1)
                {
                    memcpy(&rebased[i], entries.pointer + i * sizeof(Elf64_Rela), sizeof(Elf64_Rela));
                    rebased[i].r_offset += bound->base;
                }
                if (rebased != 0)
                {
                    const String8 moved = { .pointer = (char*)rebased, .length = entries.length };
                    result = import_relocation_entries(&output->link, &input->symbols, &output->objects[bound->object], plan->group_atoms[group], moved, 0, scratch.arena);
                    result.section = result.error != IMPORT_ERROR_NONE ? bound->relocation_section : 0;
                }
                scratch_end(scratch);
            }
        }
    }
    return result;
}

static uint64_t foreign_link_bound_relocation_entries(const ForeignLink* output, const Foreign* foreign, const ForeignLinkBounds* bounds)
{
    uint64_t total = 0;
    const uint32_t bound_count = bounds->group_count != 0 ? bounds->group_begin[bounds->group_count] : 0;
    for (uint32_t b = 0; b < bound_count; b += 1)
    {
        const ForeignLinkBound* bound = &bounds->sections[b];
        if (bound->relocation_section != 0)
        {
            const ForeignObject* input = &foreign->objects[bound->object];
            const Elf64_Shdr header = import_section_header(&input->elf, bound->relocation_section);
            total += foreign_link_relocation_bytes(output, input, bound->object, &header).length / sizeof(Elf64_Rela);
        }
    }
    return total;
}

// Whether the bounds' fixups, all those after `pre_bounds_fixups`, keep the link's rules. Marks their copies in `copied`,
// if it isn't 0, the read-only words' among them with `words`.
static bool foreign_link_check_bound_fixups(const Link* link, const ForeignLinkBounds* bounds, FixupId pre_bounds_fixups, uint32_t* copied, bool words)
{
    bool valid = bounds->group_count != 0 && link->fixups.count >= pre_bounds_fixups;
    const uint64_t total_added = valid ? link->fixups.count - pre_bounds_fixups : 0;
    const LinkCheckColumns columns = link_check_columns(link);
    uint64_t accounted = 0;
    for (uint32_t g = 0; valid && g < bounds->group_count; g += 1)
    {
        const AtomId atom = bounds->group_atoms[g];
        if (atom != 0)
        {
            const FixupId begin = link->atoms.fixup_begin[atom];
            const uint32_t count = link->atoms.fixup_count[atom];
            if (count != 0)
            {
                const uint64_t end = (uint64_t)begin + count;
                // The record and binding rules in one pass over the fixups (link_check_fixup_range, #4812).
                valid = begin == pre_bounds_fixups + accounted && end <= link->fixups.count && link->atoms.bytes[atom] != 0 &&
                        link_check_fixup_range(&columns, atom, begin, end, NULL, false) == LINK_ERROR_NONE;
                accounted += count;
            }
        }
    }
    valid = valid && accounted == total_added;
    if (valid && copied != 0 && total_added != 0)
    {
        foreign_link_mark_copies_range(link, copied, pre_bounds_fixups, link->fixups.count, false);
        for (uint32_t g = 0; words && g < bounds->group_count; g += 1)
        {
            const AtomId atom = bounds->group_atoms[g];
            foreign_link_mark_word_copies(link, copied, atom, atom + (atom != 0 ? 1 : 0), false);
        }
    }
    return valid;
}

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

static ForeignLinkResult foreign_link_orders(const Foreign* foreign, const ImportObject* objects, Arena* arena, ForeignLinkOrders* orders)
{
    ForeignLinkResult result = { 0 };
    *orders = (ForeignLinkOrders){ 0 };
    uint64_t room = 0;
    for (uint32_t id = 1; id < foreign->object_count; id += 1)
    {
        const ForeignObject* object = &foreign->objects[id];
        const uint32_t sections = objects[id].section_count < object->elf.section_count ? objects[id].section_count : object->elf.section_count;
        const bool read = object->library == 0 && object->link_order_section != 0 && objects[id].section_atoms != 0 && object->link_order_section < sections;
        room += read ? sections - object->link_order_section + 8 : 0;
    }
    if (room != 0)
    {
        orders->dependent = room < UINT32_MAX ? BUSTER_ARENA_PUSH_ARRAY(arena, AtomId, room) : 0;
        orders->linked = room < UINT32_MAX ? BUSTER_ARENA_PUSH_ARRAY(arena, AtomId, room) : 0;
        result.error = orders->dependent != 0 && orders->linked != 0 ? FOREIGN_LINK_ERROR_NONE : room < UINT32_MAX ? FOREIGN_LINK_ERROR_MEMORY : FOREIGN_LINK_ERROR_CAPACITY;
    }
    for (uint32_t id = 1; result.error == FOREIGN_LINK_ERROR_NONE && room != 0 && id < foreign->object_count; id += 1)
    {
        const ForeignObject* object = &foreign->objects[id];
        const ImportObject* imported = &objects[id];
        const uint32_t sections = imported->section_count < object->elf.section_count ? imported->section_count : object->elf.section_count;
        const bool read = object->library == 0 && object->link_order_section != 0 && imported->section_atoms != 0 && object->link_order_section < sections;
        for (uint32_t first = object->link_order_section; read && result.error == FOREIGN_LINK_ERROR_NONE && first < sections; first += 8)
        {
            __m512i links;
            const __mmask8 lanes = (__mmask8)_bzhi_u32(0xff, sections - first < 8 ? sections - first : 8);
            // Both indices are below `sections`: the lanes' own by `lanes`, the links by foreign_link_order_lanes and
            // the check against the map's count.
            const __mmask8 ordered = (__mmask8)foreign_link_order_lanes(&object->elf, first, &links) & lanes &
                                     _mm512_cmplt_epu64_mask(links, _mm512_set1_epi64(sections));
            const __m512i own = _mm512_add_epi64(_mm512_set_epi64(7, 6, 5, 4, 3, 2, 1, 0), _mm512_set1_epi64(first));
            const __m256i dependent = _mm512_mask_i64gather_epi32(_mm256_setzero_si256(), ordered, own, imported->section_atoms, sizeof(AtomId));
            const __m256i linked = _mm512_mask_i64gather_epi32(_mm256_setzero_si256(), ordered, links, imported->section_atoms, sizeof(AtomId));
            const __mmask8 kept = _mm256_mask_test_epi32_mask(ordered, dependent, dependent);
            const __mmask8 unlinked = kept & ~_mm256_mask_test_epi32_mask(kept, linked, linked);
            if (unlinked != 0)
            {
                result.error = FOREIGN_LINK_ERROR_LINK_ORDER;
                result.object = id;
                result.import.section = first + (uint32_t)__builtin_ctz(unlinked);
            }
            _mm256_mask_compressstoreu_epi32(orders->dependent + orders->count, kept, dependent);
            _mm256_mask_compressstoreu_epi32(orders->linked + orders->count, kept, linked);
            orders->count += (uint32_t)__builtin_popcount(kept);
        }
    }
    return result;
}

// The writer's column (Link.order_links) for the link as it will be written, after section GC and the passes that
// rebuild it: by atom, its linked atom; left null for a link without such a section.
static BUSTER_MAYBE_UNUSED ForeignLinkResult foreign_link_publish_orders(ForeignLink* output, const Foreign* foreign, Arena* arena)
{
    ForeignLinkOrders orders;
    const uint64_t saved = arena->length;
    Scratch scratch = scratch_begin(arena);
    ForeignLinkResult result = foreign_link_orders(foreign, output->objects, scratch.arena, &orders);
    const uint32_t count = output->link.atoms.count;
    AtomId* links = result.error == FOREIGN_LINK_ERROR_NONE && orders.count != 0 ? BUSTER_ARENA_PUSH_ARRAY(arena, AtomId, count) : 0;
    result.error = result.error == FOREIGN_LINK_ERROR_NONE && orders.count != 0 && links == 0 ? FOREIGN_LINK_ERROR_MEMORY : result.error;
    if (links != 0)
    {
        memset(links, 0, (uint64_t)count * sizeof(*links));
        for (uint32_t i = 0; i < orders.count; i += 16)
        {
            const __mmask16 lanes = (__mmask16)_bzhi_u32(0xffff, orders.count - i < 16 ? orders.count - i : 16);
            const __m512i dependent = _mm512_maskz_loadu_epi32(lanes, orders.dependent + i);
            const __m512i linked = _mm512_maskz_loadu_epi32(lanes, orders.linked + i);
            const __mmask16 inside = _mm512_mask_cmplt_epu32_mask(lanes, dependent, _mm512_set1_epi32((int)count)) &
                                     _mm512_mask_cmplt_epu32_mask(lanes, linked, _mm512_set1_epi32((int)count));
            result.error = inside != lanes ? FOREIGN_LINK_ERROR_INPUT : result.error;
            _mm512_mask_i32scatter_epi32(links, inside, dependent, linked, sizeof(AtomId));
        }
    }
    scratch_end(scratch);
    output->link.order_links = result.error == FOREIGN_LINK_ERROR_NONE ? links : 0;
    if (result.error != FOREIGN_LINK_ERROR_NONE)
    {
        arena_pop_to(arena, saved);
    }
    return result;
}

// The IFUNCs an output can't take that it defines and refers to. The writer gives an IFUNC a stub and an IRELATIVE
// relocation, which something must apply before the IFUNC is called: in a dynamic PIE the loader, which applies them
// all; in a static executable the startup code that reads them between __rela_iplt_start and __rela_iplt_end (libc.a's
// __libc_start_main), and in a static PIE the one that relocates the image through _DYNAMIC (libc.a's
// _dl_relocate_static_pie). Other static startup (a program without libc, whose own _start applies nothing) may have
// no such code, and the kernel applies no relocations, where GNU ld and lld would write a program whose first call
// faults: so for a static link every IFUNC a fixup reaches is found (`every`), and the conversion refuses it unless the
// startup applies it (foreign_link_startup_applies, asked only then). A shared library takes them all (#5026): the
// writer stubs local and hidden IFUNCs with IRELATIVE slots the loader applies, and a preemptible one's GOT slot gets
// a GLOB_DAT that the loader binds by calling its resolver, as it binds an IFUNC that another library defines. The first refused
// IFUNC a fixup reaches is refused, by its name and object, rather than written as a plain function, which calls the
// resolver; one that nothing reaches is written as it is. The refused IFUNCs are a bitset, 64 symbols' flags at a time,
// and only a link with one tests the fixups' targets against it, 16 at a time.
static ForeignLinkResult foreign_link_refuse_ifuncs(const ForeignLink* output, const Foreign* foreign, Arena* arena, bool every)
{
    const Link* link = &output->link;
    const LinkSymbols* symbols = &link->symbols;
    ForeignLinkResult result = { 0 };
    Scratch scratch = scratch_begin(arena);
    const uint32_t words = 2 * ((symbols->count + 63) / 64);
    uint32_t* ifuncs = BUSTER_ARENA_PUSH_ARRAY(scratch.arena, uint32_t, words);
    result.error = ifuncs != 0 ? FOREIGN_LINK_ERROR_NONE : FOREIGN_LINK_ERROR_MEMORY;
    uint64_t defined = 0;
    for (uint32_t first = 0; ifuncs != 0 && first < symbols->count; first += 64)
    {
        const __mmask64 lanes = _bzhi_u64(~0ull, symbols->count - first < 64 ? symbols->count - first : 64);
        const __m512i flags = _mm512_maskz_loadu_epi8(lanes, symbols->flags + first);
        const __m512i types = _mm512_and_si512(flags, _mm512_set1_epi8(BUSTER_LINK_SYMBOL_TYPE));
        uint64_t mask = _mm512_mask_cmpeq_epi8_mask(lanes, types, _mm512_set1_epi8(BUSTER_LINK_SYMBOL_IFUNC)) & (every ? ~0ull : 0ull);
        for (uint64_t left = mask; left != 0; left &= left - 1)
        {
            const uint32_t bit = (uint32_t)__builtin_ctzll(left);
            mask &= symbols->atom[first + bit] != 0 ? ~0ull : ~(1ull << bit);
        }
        ifuncs[first / 32] = (uint32_t)mask;
        ifuncs[first / 32 + 1] = (uint32_t)(mask >> 32);
        defined += (uint64_t)__builtin_popcountll(mask);
    }
    const LinkFixups* fixups = &link->fixups;
    SymbolId reached = 0;
    for (FixupId first = 1; defined != 0 && reached == 0 && first < fixups->count; first += 16)
    {
        const __mmask16 lanes = (__mmask16)_bzhi_u32(0xffff, fixups->count - first < 16 ? fixups->count - first : 16);
        const __m512i targets = _mm512_maskz_loadu_epi32(lanes, fixups->target + first);
        const __m512i bits = _mm512_srlv_epi32(_mm512_mask_i32gather_epi32(_mm512_setzero_si512(), lanes, _mm512_srli_epi32(targets, 5), ifuncs, 4),
                                               _mm512_and_si512(targets, _mm512_set1_epi32(31)));
        const uint32_t hits = _mm512_mask_test_epi32_mask(lanes, bits, _mm512_set1_epi32(1));
        reached = hits != 0 ? fixups->target[first + (FixupId)__builtin_ctz(hits)] : 0;
    }
    if (reached != 0)
    {
        const NameId named = symbols->name[reached];
        const uint64_t hash = named != 0 ? link_hash(link->names.bytes[named], link->names.length[named]) : 0;
        const uint32_t name = named != 0 ? foreign_find_name(foreign, link->names.bytes[named], link->names.length[named], hash) : 0;
        const uint32_t unit = link->atoms.unit[symbols->atom[reached]];
        result.error = FOREIGN_LINK_ERROR_IFUNC;
        result.name = name != 0 && output->names[name - 1] == reached ? name : 0;
        result.object = unit < foreign->object_count ? unit : 0;
    }
    scratch_end(scratch);
    return result;
}

// _DYNAMIC, which every linker defines in a dynamic image (lld weak and hidden) whether or not anything refers to it,
// so that a regular symbol table has it: added if the link has no symbol of it.
static ForeignLinkError foreign_link_dynamic_symbol(ForeignLink* output, const Foreign* foreign)
{
    const uint8_t* text = (const uint8_t*)"_DYNAMIC";
    const uint32_t length = 8;
    const uint64_t hash = link_hash(text, length);
    const uint32_t name = foreign_find_name(foreign, text, length, hash);
    ForeignLinkError result = FOREIGN_LINK_ERROR_NONE;
    if (name == 0 || output->names[name - 1] == 0)
    {
        const uint8_t flags = BUSTER_LINK_SYMBOL_WEAK | BUSTER_LINK_SYMBOL_HIDDEN;
        const NameId named = link_add_name_hashed(&output->link, text, length, hash);
        const SymbolId symbol = named != 0 ? link_add_symbol(&output->link, named, 0, 0, 0, flags, BUSTER_LINK_SOURCE_LINKER) : 0;
        result = symbol != 0 ? FOREIGN_LINK_ERROR_NONE : FOREIGN_LINK_ERROR_LINK;
    }
    return result;
}

static SymbolId foreign_link_named(const ForeignLink* output, const Foreign* foreign, const char* text)
{
    const uint32_t length = (uint32_t)strlen(text);
    const uint32_t name = foreign_find_name(foreign, (const uint8_t*)text, length, link_hash((const uint8_t*)text, length));
    const SymbolId symbol = name != 0 ? output->names[name - 1] : 0;
    const AtomId atom = output->link.symbols.atom[symbol];
    const uint8_t class = output->link.atoms.class[atom];
    // DT_INIT/DT_FINI name callbacks in this image. An undefined weak name or a DSO's definition is not one.
    const bool code = atom != 0 && (class == BUSTER_LINK_CLASS_TEXT || class == BUSTER_LINK_CLASS_INIT || class == BUSTER_LINK_CLASS_FINI);
    return code ? symbol : 0;
}

// The ABI note of the first regular object that has one: the start file's (Scrt1.o's, crt1.o's or rcrt1.o's), which the
// output repeats, borrowed from Foreign's mapping.
static String8 foreign_link_abi_note(const Foreign* foreign)
{
    String8 result = { 0 };
    for (uint32_t id = 1; id < foreign->object_count && result.length == 0; id += 1)
    {
        // The vector header pass found each object's first section of the name (ForeignObject.abi_note_section); an
        // object it didn't read, or whose first one is empty, is read as runtime_section reads it, for a later one.
        const ForeignObject* object = &foreign->objects[id];
        const uint32_t section = object->abi_note_section;
        if (object->library == 0 && section != 0 && section != BUSTER_FOREIGN_ABI_NOTE_UNKNOWN)
        {
            const Elf64_Shdr header = import_section_header(&object->elf, section);
            result = import_section_bytes(&object->elf, &header);
        }
        if (object->library == 0 && section != 0 && result.length == 0)
        {
            result = runtime_section(object->bytes, ".note.ABI-tag");
        }
    }
    return result;
}

// The discarded bitset for `input`'s sections with the .note.ABI-tag ones marked (#5052) when the writer will
// emit its own ABI note from the same inputs (foreign_link_abi_note): the input sections then make no atoms, so
// the note reaches the output once (in the writer's section) instead of twice. The input's own bitset when there
// is no such note or no such section. `arena` owns a supplement copy when one is made.
static const uint8_t* foreign_link_discarded_with_abi(const Foreign* foreign, const ForeignObject* input, Arena* arena)
{
    const uint8_t* result = input->discarded;
    // The header pass found the object's first section of the name, or that it has none.
    if (input->abi_note_section != 0 && foreign_link_abi_note(foreign).length != 0)
    {
        bool any = false;
        for (uint32_t section = 1; section < input->elf.section_count && !any; section += 1)
        {
            const Elf64_Shdr header = import_section_header(&input->elf, section);
            String8 name = { 0 };
            any = import_section_name(&input->elf, &header, &name) && import_equal(name, ".note.ABI-tag");
        }
        if (any)
        {
            uint8_t* const copy = BUSTER_ARENA_PUSH_ARRAY(arena, uint8_t, input->elf.section_count);
            if (copy != 0)
            {
                memset(copy, 0, input->elf.section_count);
                if (result != 0)
                {
                    memcpy(copy, result, input->elf.section_count);
                }
                for (uint32_t section = 1; section < input->elf.section_count; section += 1)
                {
                    const Elf64_Shdr header = import_section_header(&input->elf, section);
                    String8 name = { 0 };
                    if (import_section_name(&input->elf, &header, &name) && import_equal(name, ".note.ABI-tag"))
                    {
                        copy[section] = 1;
                    }
                }
                result = copy;
            }
        }
    }
    return result;
}

// The link's symbol of a global name, or 0.
static SymbolId foreign_link_symbol(const ForeignLink* output, const Foreign* foreign, const char* text)
{
    const uint32_t length = (uint32_t)strlen(text);
    const uint32_t name = foreign_find_name(foreign, (const uint8_t*)text, length, link_hash((const uint8_t*)text, length));
    return name != 0 ? output->names[name - 1] : 0;
}

// Marks a name of the link's for export, for `name` an id from 1, or 0 for none.
static inline void foreign_link_dynamic_mark(uint8_t* marked, uint32_t name, bool atomic_set, uint64_t* marked_count)
{
    if (name != 0)
    {
        if (atomic_set)
        {
            if (__atomic_load_n(&marked[name - 1], __ATOMIC_RELAXED) == 0)
            {
                __atomic_store_n(&marked[name - 1], 1, __ATOMIC_RELAXED);
            }
            *marked_count = 1;
        }
        else if (marked[name - 1] == 0)
        {
            marked[name - 1] = 1;
            *marked_count += 1;
        }
    }
}

// A needed library may refer back to the executable, or define a name the executable interposes. Export those
// visible definitions once in canonical name order. Borrowed version strings and note bytes live with Foreign.
// The ranges are this lane's of the library's definitions, of its references and of the link's names. The names that both
// have are found from the shorter side: a small program has a few dozen, and libc defines 3,100.
static void foreign_link_dynamic_mark_library(const Foreign* foreign, const ForeignLibrary* library, uint8_t* marked, bool atomic_set, uint64_t* out_marked_count,
                                              Range64 definition_range, Range64 reference_range, Range64 name_range)
{
    uint64_t marked_count = 0;
    const ForeignNames* names = &foreign->names;
    const ImportExports* definitions = &library->library.exports;
    const ImportReferences* references = &library->library.references;
    if (names->count < definitions->count)
    {
        for (uint64_t n = name_range.begin; n < name_range.end; n += 1)
        {
            const bool defined = import_library_lookup(&library->library, names->bytes[n], names->length[n], names->hash[n], 0) != 0;
            foreign_link_dynamic_mark(marked, defined ? (uint32_t)n + 1 : 0, atomic_set, &marked_count);
        }
    }
    else
    {
        for (uint64_t d = definition_range.begin; d < definition_range.end; d += 1)
        {
            foreign_link_dynamic_mark(marked, foreign_find_name(foreign, definitions->name[d], definitions->length[d], definitions->hash[d]), atomic_set, &marked_count);
        }
    }
    for (uint64_t r = reference_range.begin; r < reference_range.end; r += 1)
    {
        foreign_link_dynamic_mark(marked, foreign_find_name(foreign, references->name[r], references->length[r], references->hash[r]), atomic_set, &marked_count);
    }
    *out_marked_count += marked_count;
}

static void foreign_link_dynamic_unmark_copies(const ForeignLink* output, const Foreign* foreign, uint8_t* marked)
{
    const LinkSymbols* symbols = &output->link.symbols;
    // The copies' names go last, each once, at their versions; a copied name is a library's, so marked.
    for (uint32_t c = 0; c < output->copy_export_count; c += 1)
    {
        const NameId named = symbols->name[output->copy_exports[c]];
        const uint32_t name = foreign_find_named(foreign, output->link.names.bytes[named], output->link.names.length[named], output->link.names.hash[named]);
        if (name != 0 && output->names[name - 1] == output->copy_exports[c])
        {
            marked[name - 1] = 0;
        }
    }
}

// Whether a version script leaves a name exported: unless it makes the name local.
static bool foreign_link_export_kept(const ForeignLink* output, uint32_t name)
{
    const ForeignScript* script = output->version_script;
    return script == 0 || !script->decisions[name].matched || script->decisions[name].global;
}

// Appends a name's exports to a list: its symbol, if the caller found it to be one (`plain`), and its .symver aliases (#5025),
// which foreign_link_version_aliases found to be.
static uint32_t foreign_link_append_exports(const ForeignLink* output, SymbolId* exports, uint32_t count, SymbolId symbol, bool plain)
{
    const bool aliased = output->version_aliased != 0 && (output->version_aliased[symbol / 64] >> (symbol % 64) & 1) != 0;
    // A symbol that is an alias itself is exported at that version, once.
    bool own = false;
    for (uint32_t a = 0; aliased && a < output->version_alias_count; a += 1)
    {
        own = own || (output->version_alias_for[a] == symbol && output->version_aliases[a] == symbol);
    }
    if (plain && !own)
    {
        exports[count] = symbol;
        count += 1;
    }
    for (uint32_t a = 0; aliased && a < output->version_alias_count; a += 1)
    {
        if (output->version_alias_for[a] == symbol)
        {
            exports[count] = output->version_aliases[a];
            count += 1;
        }
    }
    return count;
}

static uint32_t foreign_link_dynamic_collect_range(const ForeignLink* output, const Foreign* foreign, const uint8_t* marked,
                                                   uint64_t begin, uint64_t end, SymbolId* out_exports, const uint64_t* canonical)
{
    const LinkSymbols* symbols = &output->link.symbols;
    uint32_t count = 0;
    for (uint64_t at = begin; at < end; at += 1)
    {
        const uint32_t n = (uint32_t)foreign->names.order[at];
        if (marked[n] != 0)
        {
            const SymbolId symbol = output->names[n];
            // A canonical PLT entry's symbol (#4950) is exported at its stub though it has no atom here, and so is a name that
            // the linker places, as _end and __data_start, which a library may refer to.
            const bool defined = symbol != 0 && (symbols->atom[symbol] != 0 || symbols->source[symbol] == BUSTER_LINK_SOURCE_ABSOLUTE || symbols->source[symbol] == BUSTER_LINK_SOURCE_LINKER ||
                                                 (canonical != 0 && (canonical[symbol / 64] >> (symbol % 64) & 1) != 0));
            const uint8_t visibility = symbols->flags[symbol] & BUSTER_LINK_SYMBOL_VISIBILITY;
            // A base name with only .symver definitions exports the aliases, not a second default entry (#5554).
            const bool plain = defined && (visibility == BUSTER_LINK_SYMBOL_DEFAULT || visibility == BUSTER_LINK_SYMBOL_PROTECTED) &&
                               (foreign->names.flags[n] & BUSTER_FOREIGN_NAME_VERSIONED_ONLY) == 0;
            count = foreign_link_append_exports(output, out_exports, count, symbol, plain);
        }
    }
    return count;
}

// A node no exported definition took as its default version is weak, as GNU ld marks it (#5025).
static void foreign_link_version_mark_weak(ForeignLink* output)
{
    for (uint32_t node = 1; output->dynamic.version_defs != 0 && node <= output->version_node_count; node += 1)
    {
        bool used = false;
        for (uint32_t e = 0; !used && e < output->dynamic.export_count; e += 1)
        {
            const uint16_t version = output->dynamic.export_versions != 0 ? output->dynamic.export_versions[e]
                                                                         : output->link.symbols.version[output->dynamic.exports[e]];
            used = (version & 0x7fffu) == node + 1;
        }
        if (!used)
        {
            ((ExecutableVersionDef*)output->dynamic.version_defs)[node].flags |= VER_FLG_WEAK;
        }
    }
}

static void foreign_link_dynamic_apply(ForeignLink* output, const Foreign* foreign, SymbolId* exports, uint16_t* versions, uint32_t count)
{
    const LinkSymbols* symbols = &output->link.symbols;
    if (versions != 0 && count != 0)
    {
        memset(versions, 0, (uint64_t)count * sizeof(*versions));
        for (uint32_t e = 0; e < count; e += 1)
        {
            versions[e] = symbols->version[exports[e]];
        }
    }
    for (uint32_t c = 0; c < output->copy_export_count; c += 1)
    {
        exports[count] = output->copy_exports[c];
        versions[count] = symbols->version[output->copy_exports[c]];
        count += 1;
    }
    output->dynamic.exports = exports;
    output->dynamic.export_count = count;
    output->dynamic.export_versions = versions;
    output->dynamic.copies = output->copies;
    output->dynamic.copy_count = output->copy_count;
    output->dynamic.init = foreign_link_named(output, foreign, "_init");
    output->dynamic.fini = foreign_link_named(output, foreign, "_fini");
    output->dynamic.note = foreign_link_abi_note(foreign);
    // The link's __tls_get_addr (#2101), the loader's, whose general- and local-dynamic accesses (-fPIC's objects')
    // the writer relaxes to local- and initial-exec, consuming their calls, as the direct path's dynamic_inputs has it.
    output->dynamic.tls_get_addr = foreign_link_symbol(output, foreign, "__tls_get_addr");
    foreign_link_version_mark_weak(output);
}

// One [...] item of a pattern at `*at` (advanced past the ']') against a name byte, as GNU ld's script matcher
// takes them (#5038): ranges a-z, a leading '!' or '^' negating, a leading ']' literal. False when the class
// does not close or the byte is outside it.
static bool foreign_link_class_match(const String8* pattern, uint32_t* at, uint8_t byte)
{
    uint32_t p = *at + 1;
    bool negate = false;
    if (p < pattern->length && (pattern->pointer[p] == '!' || pattern->pointer[p] == '^'))
    {
        negate = true;
        p += 1;
    }
    bool matched = false;
    bool first = true;
    while (p < pattern->length && (first || pattern->pointer[p] != ']'))
    {
        first = false;
        const uint8_t lo = pattern->pointer[p];
        p += 1;
        if (p + 1 < pattern->length && pattern->pointer[p] == '-' && pattern->pointer[p + 1] != ']')
        {
            const uint8_t hi = pattern->pointer[p + 1];
            p += 2;
            matched = matched || (byte >= lo && byte <= hi);
        }
        else
        {
            matched = matched || byte == lo;
        }
    }
    const bool closed = p < pattern->length;
    *at = closed && matched != negate ? p + 1 : *at;
    return closed && matched != negate;
}

// One --version-script pattern (`*` any run, `?` one byte, `[...]` one byte from a class) against a name, as
// GNU ld's script matcher takes them.
static bool foreign_link_pattern_match(const uint8_t* name, uint32_t length, const String8* pattern)
{
    uint32_t at = 0;
    uint32_t starred = UINT32_MAX;
    uint32_t retry = 0;
    bool result = false;
    for (uint32_t p = 0;;)
    {
        if (p == pattern->length && at == length)
        {
            result = true;
            break;
        }
        else if (p < pattern->length && pattern->pointer[p] == '*')
        {
            starred = p;
            retry = at;
            p += 1;
        }
        else if (p < pattern->length && pattern->pointer[p] == '[' && at < length && foreign_link_class_match(pattern, &p, name[at]))
        {
            at += 1;
        }
        else if (p < pattern->length && at < length && (pattern->pointer[p] == '?' || pattern->pointer[p] == name[at]))
        {
            p += 1;
            at += 1;
        }
        else if (starred != UINT32_MAX && retry < length)
        {
            p = starred + 1;
            retry += 1;
            at = retry;
        }
        else
        {
            break;
        }
    }
    return result;
}

static uint32_t foreign_link_name_id(const Foreign* foreign, String8 name);

// Find a required literal to screen for. A quoted special byte is written as a class of one by
// foreign_driver_escape_pattern and still ranks as exact. Leave the contents of classes to the glob matcher.
static String8 foreign_script_literal(String8 text, bool* exact)
{
    String8 longest = { 0 };
    *exact = true;
    for (uint64_t at = 0; at < text.length;)
    {
        const uint64_t start = at;
        while (at < text.length && text.pointer[at] != '*' && text.pointer[at] != '?' && text.pointer[at] != '[')
        {
            at += 1;
        }
        if (at - start > longest.length)
        {
            longest.pointer = text.pointer + start;
            longest.length = at - start;
        }
        if (at < text.length)
        {
            const bool escaped = text.pointer[at] == '[' && at + 2 < text.length && text.pointer[at + 2] == ']' &&
                                 (text.pointer[at + 1] == '*' || text.pointer[at + 1] == '?' || text.pointer[at + 1] == '[');
            *exact = *exact && escaped;
            if (text.pointer[at] == '[' && !escaped)
            {
                break;
            }
            at += escaped ? 3 : 1;
        }
    }
    return longest;
}

// Named nodes count before the flat lists, which include anonymous scripts. Within either set the first exact
// name wins, then the last global wildcard, the last local wildcard and finally the last node's bare star.
// Within a node the global wins a tie. Comparing priorities makes the order of the filter hits immaterial.
static bool foreign_script_precedes(ForeignScriptDecision a, ForeignScriptDecision b)
{
    bool result = a.rank > b.rank;
    if (a.matched && b.matched && (a.node == UINT32_MAX) != (b.node == UINT32_MAX))
    {
        result = a.node != UINT32_MAX;
    }
    else if (a.rank == b.rank && a.matched)
    {
        result = a.node == b.node ? a.global && !b.global : a.rank == 4 ? a.node < b.node : a.node > b.node;
    }
    return result;
}

static void foreign_script_choose(ForeignScriptDecision* best, ForeignScriptDecision choice)
{
    if (foreign_script_precedes(choice, *best))
    {
        *best = choice;
    }
}

// A substring match must have all the first three literal bytes at consecutive positions. A shorter
// literal places no constraint on the remaining positions. VPERMB indexes by the low six bits of a byte.
static void foreign_script_filter(ForeignScript* script, String8 literal)
{
    const uint8_t group = (uint8_t)(1u << (script->runs & 7));
    script->runs += 1;
    for (uint32_t i = 0; i < 3; i += 1)
    {
        if (i < literal.length)
        {
            script->filter[i][literal.pointer[i] & 63] |= group;
        }
        else
        {
            for (uint32_t j = 0; j < 64; j += 1)
            {
                script->filter[i][j] |= group;
            }
        }
    }
}

static bool foreign_script_add(ForeignScript* script, const Foreign* foreign, Arena* arena, const String8* patterns, uint32_t count, uint32_t node, bool global)
{
    bool ok = true;
    for (uint32_t i = 0; ok && i < count; i += 1)
    {
        const String8 text = patterns[i];
        bool exact;
        const String8 literal = foreign_script_literal(text, &exact);
        const bool bare = text.length == 1 && text.pointer[0] == '*';
        const ForeignScriptDecision choice = {
            .node = node,
            .rank = exact ? 4 : bare ? 1 : global ? 3 : 2,
            .global = global,
            .matched = true,
        };
        if (bare)
        {
            foreign_script_choose(&script->fallback, choice);
            continue;
        }
        ForeignScriptRule* rule = BUSTER_ARENA_PUSH_ARRAY(arena, ForeignScriptRule, 1);
        ok = rule != 0;
        if (!ok)
        {
            break;
        }
        *rule = (ForeignScriptRule){
            .text = text,
            .decision = choice,
        };
        if (exact && text.length != 0 && text.length == literal.length)
        {
            const uint32_t id = foreign_link_name_id(foreign, text);
            if (id != 0)
            {
                foreign_script_choose(&script->decisions[id - 1], choice);
            }
            const ForeignScriptRule** same = &script->exact[link_hash((const uint8_t*)text.pointer, text.length) >> 58];
            rule->next = *same;
            *same = rule;
            continue;
        }
        foreign_script_choose(&script->strongest, choice);
        const ForeignScriptRule** list = &script->other;
        const bool leading = text.length != 0 && text.pointer[0] == '*';
        const bool trailing = text.length != 0 && text.pointer[text.length - 1] == '*';
        if (literal.length != 0 && literal.length + leading + trailing == text.length)
        {
            rule->literal = true;
            rule->text = literal;
            if (!leading)
            {
                list = &script->prefix[literal.pointer[0] & 63];
            }
            else if (!trailing)
            {
                list = &script->suffix[literal.pointer[literal.length - 1] & 63];
            }
        }
        if (literal.length != 0 && list == &script->other)
        {
            foreign_script_filter(script, literal);
            list = &script->contains[literal.pointer[0] & 63];
        }
        rule->next = *list;
        *list = rule;
    }
    return ok;
}

static ForeignScript* foreign_link_script_compile(const Foreign* foreign, const ForeignLinkOptions* options, Arena* arena)
{
    ForeignScript* script = BUSTER_ARENA_PUSH_ARRAY(arena, ForeignScript, 1);
    const uint32_t count = foreign->names.count;
    bool ok = script != 0;
    if (ok)
    {
        *script = (ForeignScript){ 0 };
        script->decisions = BUSTER_ARENA_PUSH_ARRAY(arena, ForeignScriptDecision, count);
        ok = count == 0 || script->decisions != 0;
        if (ok && count != 0)
        {
            memset(script->decisions, 0, (uint64_t)count * sizeof(*script->decisions));
        }
    }
    for (uint32_t n = 0; ok && n < options->version_node_count; n += 1)
    {
        const ForeignVersionNode* node = &options->version_nodes[n];
        ok = foreign_script_add(script, foreign, arena, node->globals, node->global_count, n, true) &&
             foreign_script_add(script, foreign, arena, node->locals, node->local_count, n, false);
    }
    // A named bare star covers every name, so none can reach the flat lists.
    if (ok && !script->fallback.matched)
    {
        ok = foreign_script_add(script, foreign, arena, options->version_globals, options->version_global_count, UINT32_MAX, true) &&
             foreign_script_add(script, foreign, arena, options->version_locals, options->version_local_count, UINT32_MAX, false);
    }
    return ok ? script : 0;
}

static __m512i foreign_script_block(const uint8_t* bytes, uint32_t length)
{
    const __mmask64 valid = length >= 64 ? ~0ull : _bzhi_u64(~0ull, length);
    return _mm512_maskz_loadu_epi8(valid, bytes);
}

// Load each 64-byte block once. Two permutes put the following bytes beside every potential start,
// including starts in the last two lanes. The last block's padding may complete a filter hit only.
// Compare a plain *text* at the hit itself. Check general globs once per candidate bucket per name,
// even if a long name repeats the same literal many times.
static ForeignScriptDecision foreign_script_scan(const ForeignScript* script, const uint8_t* name, uint32_t length, ForeignScriptDecision best)
{
    const __m512i plus_one = _mm512_setr_epi32(0x04030201, 0x08070605, 0x0c0b0a09, 0x100f0e0d, 0x14131211, 0x18171615, 0x1c1b1a19, 0x201f1e1d,
                                             0x24232221, 0x28272625, 0x2c2b2a29, 0x302f2e2d, 0x34333231, 0x38373635, 0x3c3b3a39, 0x403f3e3d);
    const __m512i plus_two = _mm512_add_epi8(plus_one, _mm512_set1_epi8(1));
    const __m512i first = _mm512_loadu_si512(script->filter[0]);
    const __m512i second = _mm512_loadu_si512(script->filter[1]);
    const __m512i third = _mm512_loadu_si512(script->filter[2]);
    __m512i bytes = foreign_script_block(name, length);
    uint64_t checked = 0;
    for (uint64_t begin = 0; begin < length; begin += 64)
    {
        const uint32_t left = length - begin;
        const __m512i next = left > 64 ? foreign_script_block(name + begin + 64, left - 64) : _mm512_setzero_si512();
        const __m512i a = _mm512_permutexvar_epi8(bytes, first);
        const __m512i b = _mm512_permutexvar_epi8(_mm512_permutex2var_epi8(bytes, plus_one, next), second);
        const __m512i c = _mm512_permutexvar_epi8(_mm512_permutex2var_epi8(bytes, plus_two, next), third);
        const __mmask64 valid = left >= 64 ? ~0ull : _bzhi_u64(~0ull, left);
        uint64_t hits = valid & _mm512_test_epi8_mask(a, _mm512_and_si512(b, c));
        while (hits != 0)
        {
            const uint32_t at = begin + __builtin_ctzll(hits);
            const uint32_t bucket = name[at] & 63;
            const uint64_t bit = 1ull << bucket;
            for (const ForeignScriptRule* rule = script->contains[bucket]; rule != 0; rule = rule->next)
            {
                if (foreign_script_precedes(rule->decision, best))
                {
                    const String8 text = rule->text;
                    const bool match = rule->literal ? text.length <= length - at && memcmp(name + at, text.pointer, text.length) == 0 :
                                                       (checked & bit) == 0 && foreign_link_pattern_match(name, length, &text);
                    if (match)
                    {
                        best = rule->decision;
                    }
                }
            }
            checked |= bit;
            hits &= hits - 1;
        }
        if (!foreign_script_precedes(script->strongest, best))
        {
            break;
        }
        bytes = next;
    }
    return best;
}

static ForeignScriptDecision foreign_link_script_match(const ForeignScript* script, uint32_t id, const uint8_t* name, uint32_t length, uint64_t hash)
{
    ForeignScriptDecision best = script->decisions[id];
    if (BUSTER_UNLIKELY((hash & BUSTER_FOREIGN_VERSION_MARK) == BUSTER_FOREIGN_VERSION_MARK))
    {
        for (const ForeignScriptRule* rule = script->exact[hash >> 58]; rule != 0; rule = rule->next)
        {
            if (rule->text.length == length && memcmp(name, rule->text.pointer, length) == 0)
            {
                foreign_script_choose(&best, rule->decision);
            }
        }
    }
    foreign_script_choose(&best, script->fallback);
    if (foreign_script_precedes(script->strongest, best))
    {
        for (const ForeignScriptRule* rule = script->other; rule != 0; rule = rule->next)
        {
            if (foreign_script_precedes(rule->decision, best) && foreign_link_pattern_match(name, length, &rule->text))
            {
                best = rule->decision;
            }
        }
        if (length != 0)
        {
            for (const ForeignScriptRule* rule = script->prefix[name[0] & 63]; rule != 0; rule = rule->next)
            {
                const String8 text = rule->text;
                if (text.length <= length && memcmp(name, text.pointer, text.length) == 0)
                {
                    foreign_script_choose(&best, rule->decision);
                }
            }
            for (const ForeignScriptRule* rule = script->suffix[name[length - 1] & 63]; rule != 0; rule = rule->next)
            {
                const String8 text = rule->text;
                if (text.length <= length && memcmp(name + (length - text.length), text.pointer, text.length) == 0)
                {
                    foreign_script_choose(&best, rule->decision);
                }
            }
            if (script->runs != 0 && foreign_script_precedes(script->strongest, best))
            {
                best = foreign_script_scan(script, name, length, best);
            }
        }
    }
    return best;
}

static bool foreign_link_pattern_listed(const String8* patterns, uint32_t count, const uint8_t* name, uint32_t length)
{
    bool result = false;
    for (uint32_t i = 0; !result && i < count; i += 1)
    {
        result = foreign_link_pattern_match(name, length, &patterns[i]);
    }
    return result;
}

static ForeignLinkError foreign_link_dynamic_finish(ForeignLink* output, const Foreign* foreign, Arena* arena, ForeignLinkOptions options, bool position_dependent)
{
    Scratch scratch = scratch_begin(arena);
    uint8_t* marked = BUSTER_ARENA_PUSH_ARRAY(scratch.arena, uint8_t, foreign->names.count);
    const uint64_t capacity = (uint64_t)foreign->names.count + output->copy_export_count + output->version_alias_count;
    SymbolId* exports = BUSTER_ARENA_PUSH_ARRAY(arena, SymbolId, capacity);
    const bool versioned = output->copy_export_count != 0 || output->dynamic.version_defs != 0 || position_dependent;
    uint16_t* versions = versioned ? BUSTER_ARENA_PUSH_ARRAY(arena, uint16_t, capacity) : 0;
    ForeignLinkError result = marked == 0 || exports == 0 || (versioned && versions == 0) ? FOREIGN_LINK_ERROR_MEMORY : FOREIGN_LINK_ERROR_NONE;
    if (result == FOREIGN_LINK_ERROR_NONE)
    {
        memset(marked, 0, foreign->names.count);
        uint64_t marked_count = 0;
        for (uint32_t l = 0; l < foreign->library_count; l += 1)
        {
            const ForeignLibrary* library = &foreign->libraries[l];
            if (library->needed)
            {
                const Range64 definitions = { .end = library->library.exports.count };
                const Range64 references = { .end = library->library.references.count };
                foreign_link_dynamic_mark_library(foreign, library, marked, false, &marked_count, definitions, references, (Range64){ .end = foreign->names.count });
            }
        }
        // --dynamic-list's patterns are exported too, where the link defines them (collect filters the rest), #5038.
        for (uint32_t n = 0; n < foreign->names.count; n += 1)
        {
            if (marked[n] == 0 && foreign_link_pattern_listed(options.dynamic_list, options.dynamic_list_count, foreign->names.bytes[n], foreign->names.length[n]))
            {
                marked[n] = 1;
                marked_count += 1;
            }
        }
        if (options.export_dynamic)
        {
            // -E: every name a regular object defines (strong, weak or common), as GNU ld exports them.
            for (uint32_t n = 0; n < foreign->names.count; n += 1)
            {
                const uint8_t resolution = foreign->names.resolution[n];
                if ((resolution == FOREIGN_RESOLUTION_STRONG || resolution == FOREIGN_RESOLUTION_WEAK ||
                     resolution == FOREIGN_RESOLUTION_COMMON) &&
                    marked[n] == 0)
                {
                    marked[n] = 1;
                    marked_count += 1;
                }
            }
        }
        if (output->version_script != 0)
        {
            // --version-script (#4989, #5038): unlisted names keep the marks above.
            for (uint32_t n = 0; n < foreign->names.count; n += 1)
            {
                const ForeignScriptDecision decision = output->version_script->decisions[n];
                if (decision.matched && decision.global && marked[n] == 0)
                {
                    marked[n] = 1;
                    marked_count += 1;
                }
                else if (decision.matched && !decision.global && marked[n] != 0)
                {
                    marked[n] = 0;
                    marked_count -= 1;
                }
            }
        }
        uint64_t* canonical = 0;
        if (position_dependent && !output->defer_copies)
        {
            // Canonical PLT entries (link_mark_canonical) are exported at their stubs, so however the library or the
            // executable refers to such a function, it binds there too.
            const uint64_t canonical_words = (output->link.symbols.count + 63) / 64;
            canonical = BUSTER_ARENA_PUSH_ARRAY(scratch.arena, uint64_t, canonical_words);
            if (canonical != 0)
            {
                link_mark_canonical(&output->link, canonical);
                for (uint32_t n = 0; n < foreign->names.count; n += 1)
                {
                    const SymbolId symbol = output->names[n];
                    if (foreign->names.resolution[n] == FOREIGN_RESOLUTION_SHARED &&
                        (canonical[symbol / 64] >> (symbol % 64) & 1) != 0 && marked[n] == 0)
                    {
                        marked[n] = 1;
                        marked_count += 1;
                    }
                }
            }
            else
            {
                result = FOREIGN_LINK_ERROR_MEMORY;
            }
        }
        foreign_link_dynamic_unmark_copies(output, foreign, marked);
        const uint32_t count = marked_count != 0 ? foreign_link_dynamic_collect_range(output, foreign, marked, 0, foreign->names.count, exports, canonical) : 0;
        foreign_link_dynamic_apply(output, foreign, exports, versions, count);
    }
    scratch_end(scratch);
    return result;
}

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

// Whether a frame that this conversion took whole holds an orphan, into build->found_orphans. Called when the import of
// the relocations met an R_X86_64_NONE.
static bool foreign_link_find_orphans(ForeignLinkBuild* build)
{
    const Foreign* foreign = build->foreign;
    const ForeignLink* output = build->output;
    for (uint32_t id = 1; !build->prune_orphans && !build->found_orphans && id < foreign->object_count; id += 1)
    {
        const ForeignObject* input = &foreign->objects[id];
        for (uint32_t r = 0; input->library == 0 && !build->found_orphans && r < input->relocation_count; r += 1)
        {
            const uint32_t target = input->reloc_targets[r];
            const AtomId atom = target < input->elf.section_count ? output->objects[id].section_atoms[target] : 0;
            if (atom != 0 && output->link.atoms.class[atom] == BUSTER_LINK_CLASS_EH_FRAME && foreign_link_unwind(output, id, target) == 0)
            {
                const Elf64_Shdr header = import_section_header(&input->elf, input->relocations[r]);
                build->found_orphans = foreign_unwind_orphans(import_section_bytes(&input->elf, &header));
            }
        }
    }
    return build->found_orphans;
}

// The first steps: the libraries, the order, the __start_ and __stop_ plan and the link's tables.
static void foreign_link_build_start(ForeignLinkBuild* build)
{
    ForeignLink* output = build->output;
    const Foreign* foreign = build->foreign;
    Arena* arena = build->arena;
    const RuntimeKind kind = build->kind;
    *output = (ForeignLink){ 0 };
    output->script = build->options.script;
    output->symbolic = build->options.symbolic;
    output->pack_relative_relocs = build->options.pack_relative_relocs;
    output->defsyms = build->options.defsyms;
    output->defsym_count = build->options.defsym_count;
    output->version_nodes = build->options.version_nodes;
    output->version_node_count = build->options.version_node_count;
    output->version_base = build->options.version_base;
    output->allow_multiple = build->options.allow_multiple;
    output->defer_copies = build->defer_copies;
    output->exclude_libs = build->options.exclude_libs;
    output->exclude_lib_count = build->options.exclude_lib_count;
    output->no_undefined = build->options.no_undefined;
    output->no_copy_reloc = build->options.no_copy_reloc;
    output->notext = build->options.notext;
    ForeignLinkResult result = { 0 };
    LinkCapacity capacity = { 0 };
    const bool executable = runtime_kind_is_dynamic_executable(kind);
    const bool kind_known = kind == RUNTIME_KIND_STATIC || kind == RUNTIME_KIND_STATIC_PIE || executable || kind == RUNTIME_KIND_SHARED;
    if (!foreign->started || foreign->failure.error != FOREIGN_ERROR_NONE || !kind_known || (executable && (build->interpreter.pointer == 0 || build->interpreter.length == 0)))
    {
        result.error = FOREIGN_LINK_ERROR_INPUT;
    }
    for (uint32_t library = 0; result.error == FOREIGN_LINK_ERROR_NONE && runtime_kind_is_static(kind) && library < foreign->library_count; library += 1)
    {
        result.error = foreign->libraries[library].needed ? FOREIGN_LINK_ERROR_UNSUPPORTED : FOREIGN_LINK_ERROR_NONE;
    }
    if (result.error == FOREIGN_LINK_ERROR_NONE && !build->options.allow_multiple)
    {
        result = foreign_link_version_conflicts(foreign, kind == RUNTIME_KIND_SHARED && !build->options.relink, arena);
    }
    // A shared library's libraries and versions are a dynamic executable's, without the interpreter.
    if (result.error == FOREIGN_LINK_ERROR_NONE && (executable || kind == RUNTIME_KIND_SHARED))
    {
        result.error = foreign_link_libraries(output, foreign, arena, executable ? build->interpreter : (String8){ 0 });
    }
    build->scratch = scratch_begin(arena);
    if (result.error == FOREIGN_LINK_ERROR_NONE &&
        (build->options.version_global_count != 0 || build->options.version_local_count != 0 || build->options.version_node_count != 0))
    {
        output->version_script = foreign_link_script_compile(foreign, &build->options, build->scratch.arena);
        result.error = output->version_script != 0 ? FOREIGN_LINK_ERROR_NONE : FOREIGN_LINK_ERROR_MEMORY;
    }
    uint32_t* order = result.error == FOREIGN_LINK_ERROR_NONE ? foreign_link_order(foreign, build->scratch.arena) : 0;
    build->order = order;
    build->bounds = (ForeignLinkBounds){ 0 };
    if (result.error == FOREIGN_LINK_ERROR_NONE)
    {
        // A partial link leaves a section's bounds open: the final link may have more of the section.
        result.error = order == 0                    ? FOREIGN_LINK_ERROR_MEMORY :
                       build->options.relink         ? FOREIGN_LINK_ERROR_NONE :
                                                       foreign_link_bounds_plan(foreign, order, &build->bounds, build->scratch.arena);
    }
    uint64_t extra_atoms = 0;
    uint64_t extra_names = 0;
    if (result.error == FOREIGN_LINK_ERROR_NONE && build->options.script != NULL)
    {
        for (uint32_t id = 1; id < foreign->object_count; id += 1)
        {
            extra_atoms += foreign->objects[id].elf.section_count;
        }
        extra_names = build->options.script->defined_count + build->options.script->provided_count;
    }
    if (result.error == FOREIGN_LINK_ERROR_NONE &&
        !foreign_link_capacity(foreign, build->bounds.group_count, extra_atoms, extra_names, &capacity, &build->has_shared_names))
    {
        result.error = FOREIGN_LINK_ERROR_CAPACITY;
    }
    output->has_shared_names = build->has_shared_names;
    output->rare = 0;
    output->crt_first = UINT32_MAX;
    output->crt_last = UINT32_MAX;
    for (uint32_t id = 1; id < foreign->object_count; id += 1)
    {
        const uint8_t rare = foreign->objects[id].library == 0 ? foreign->objects[id].rare : 0;
        output->rare |= rare;
        if ((rare & BUSTER_FOREIGN_RARE_CRT) != 0)
        {
            output->crt_first = output->crt_first == UINT32_MAX ? id : output->crt_first;
            output->crt_last = id;
        }
    }
    if (result.error == FOREIGN_LINK_ERROR_NONE)
    {
        output->names = BUSTER_ARENA_PUSH_ARRAY(arena, SymbolId, foreign->names.count);
        output->objects = BUSTER_ARENA_PUSH_ARRAY(arena, ImportObject, foreign->object_count);
        const LinkCapacity initial = {
            .names = capacity.names,
            .atoms = capacity.atoms,
            .symbols = capacity.symbols,
            .priorities = capacity.priorities,
        };
        const bool allocated = order != 0 && output->names != 0 && output->objects != 0 && link_initialize_deferred(&output->link, arena, build->name_arena, initial, true);
        result.error = allocated ? FOREIGN_LINK_ERROR_NONE : FOREIGN_LINK_ERROR_MEMORY;
        if (allocated)
        {
            memset(output->names, 0, (uint64_t)foreign->names.count * sizeof(SymbolId));
            memset(output->objects, 0, (uint64_t)foreign->object_count * sizeof(ImportObject));
        }
    }
    build->result = result;
}

// How many objects ahead of the vector path's section pass foreign_link_prefetch_object asks for an object's lines.
#define BUSTER_FOREIGN_LINK_PREFETCH 2

// Asks for the lines of object `id` that the vector path's section pass reads first (buster#4359): its first batch's
// section headers with the last one's tail (foreign_prefetch_sections), which the pass loads at once, where the core's
// prefetchers have no pattern to follow, and the first line of its symbol table, for its locals. The header pass read
// them long before, with every other object's: on 4,097 objects of nine sections the vector section pass took 429 µs
// to the exact one's 386 without it, and 327 with it, on the 9700X.
static void foreign_link_prefetch_object(const Foreign* foreign, uint32_t id)
{
    const ForeignObject* object = &foreign->objects[id];
    const uint32_t sections = object->library == 0 ? object->elf.section_count : 0;
    const uint32_t rows = sections < BUSTER_IMPORT_BATCH + 1 ? sections : BUSTER_IMPORT_BATCH + 1;
    foreign_prefetch_sections(object->elf.bytes.pointer + (rows != 0 ? object->elf.section_offset : 0), 0, rows);
    if (rows != 0 && object->symbols.entries.length != 0)
    {
        _mm_prefetch(object->symbols.entries.pointer, _MM_HINT_T0);
    }
}

// Every object's sections and locals, in the link's order, on the calling thread.
static void foreign_link_build_objects(ForeignLinkBuild* build)
{
    ForeignLink* output = build->output;
    const Foreign* foreign = build->foreign;
    Arena* arena = build->arena;
    const uint32_t* order = build->order;
    ForeignLinkResult result = build->result;
    const bool prefetch = true;
    for (uint32_t at = 0; result.error == FOREIGN_LINK_ERROR_NONE && at < foreign->object_count; at += 1)
    {
        if (prefetch && at + BUSTER_FOREIGN_LINK_PREFETCH < foreign->object_count)
        {
            foreign_link_prefetch_object(foreign, order[at + BUSTER_FOREIGN_LINK_PREFETCH]);
        }
        const uint32_t id = order[at];
        const ForeignObject* input = &foreign->objects[id];
        if (id != 0 && input->library == 0)
        {
            result.import = foreign_link_sections(output, foreign, input, id, arena);
            // A kept .preinit_array in a shared library is refused by input and section, as GNU ld refuses it
            // (#5027): a discarded copy (a losing COMDAT group) made no atom and does not refuse.
            uint32_t preinit_section = 0;
            if (result.import.error == IMPORT_ERROR_NONE && build->kind == RUNTIME_KIND_SHARED)
            {
                for (uint32_t section = 1; section < input->elf.section_count && preinit_section == 0; section += 1)
                {
                    const Elf64_Shdr header = import_section_header(&input->elf, section);
                    preinit_section = header.sh_type == SHT_PREINIT_ARRAY && output->objects[id].section_atoms[section] != 0 ? section : 0;
                }
            }
            if (preinit_section != 0)
            {
                const Elf64_Shdr header = import_section_header(&input->elf, preinit_section);
                result.import = import_fail(IMPORT_ERROR_UNSUPPORTED, input->elf.section_offset + (uint64_t)preinit_section * sizeof(Elf64_Shdr));
                result.import.section = preinit_section;
                result.import.type = header.sh_type;
            }
            const uint32_t stack_section = output->objects[id].executable_stack_section;
            const bool stack_refused = result.import.error == IMPORT_ERROR_NONE && stack_section != 0 && build->options.executable_stack == 0;
            if (stack_refused)
            {
                // The writer's stack is NX unless -z execstack was given, so a selected object's explicit request
                // is refused by input and section, as lld refuses it. The request survives removal of its code:
                // conservatively include a marker itself discarded by COMDAT or SHF_EXCLUDE as well; that edge is
                // our refusal policy, not a claim that every other linker makes the same choice (#5031). With
                // -z noexecstack the option overrides the request instead, and with -z execstack the writer emits
                // an executable stack.
                const Elf64_Shdr header = import_section_header(&input->elf, stack_section);
                result.import = import_fail(IMPORT_ERROR_UNSUPPORTED, input->elf.section_offset + (uint64_t)stack_section * sizeof(Elf64_Shdr));
                result.import.section = stack_section;
                result.import.type = header.sh_type;
            }
            if (result.import.error == IMPORT_ERROR_NONE)
            {
                result.import = foreign_link_locals(output, input, id, build->options.skip_local_hashes, arena);
            }
            result.error = preinit_section != 0 ? FOREIGN_LINK_ERROR_PREINIT :
                           stack_refused ? FOREIGN_LINK_ERROR_EXEC_STACK :
                           result.import.error != IMPORT_ERROR_NONE ? FOREIGN_LINK_ERROR_IMPORT : FOREIGN_LINK_ERROR_NONE;
            result.object = result.error != FOREIGN_LINK_ERROR_NONE ? id : 0;
        }
    }
    build->result = result;
}

// The names the link requires, once the objects' sections, locals and unwind plans are in.
static void foreign_link_build_required(ForeignLinkBuild* build)
{
    if (build->result.error == FOREIGN_LINK_ERROR_NONE)
    {
        if (!foreign_link_undefined(build->output, build->foreign, build->kind, build->scratch.arena, &build->required))
        {
            build->result.error = FOREIGN_LINK_ERROR_MEMORY;
        }
    }
}

// The merged .note.gnu.property (#5024), as GNU ld merges it: X86_FEATURE_1_AND is the AND over every
// regular object (one without the note, or the bit, contributes 0), the ISA-needed/used and feature-used
// properties and the generic OR range are ORed, the generic AND range is ANDed likewise, STACK_SIZE is
// the largest, NO_COPY_ON_PROTECTED is kept when any input has it; shared libraries are not inputs to
// the AND. The inputs' own property sections make no atoms (their symbols lose the atom, as a dropped
// section's do) and the one merged note goes to the writer (ExecutableOptions.gnu_property) for its own
// section and PT_GNU_PROPERTY. A scripted layout keeps the concatenated atoms (the script places notes
// itself) and merges nothing. Unknown property types are dropped, as GNU ld drops the ones it does not
// know; a malformed entry (an undsized feature value, a note running past its section) is ignored.
#define BUSTER_FOREIGN_PROPERTY_STACK_SIZE 1u
#define BUSTER_FOREIGN_PROPERTY_NO_COPY_ON_PROTECTED 2u
#define BUSTER_FOREIGN_PROPERTY_X86_FEATURE_1_AND 0xc0000002u
#define BUSTER_FOREIGN_PROPERTY_X86_ISA_1_NEEDED 0xc0008002u
#define BUSTER_FOREIGN_PROPERTY_X86_FEATURE_1_USED 0xc0010001u
#define BUSTER_FOREIGN_PROPERTY_X86_ISA_1_USED 0xc0010002u
#define BUSTER_FOREIGN_PROPERTY_X86_FEATURE_2_USED 0xc0010003u
#define BUSTER_FOREIGN_PROPERTY_GENERIC_MAX 8

typedef struct ForeignLinkPropertyGeneric ForeignLinkPropertyGeneric;
struct ForeignLinkPropertyGeneric
{
    uint32_t type;
    uint32_t value;
};

static uint32_t foreign_link_property_generic(const ForeignLinkPropertyGeneric* table, uint32_t count, uint32_t type)
{
    uint32_t result = 0;
    for (uint32_t i = 0; i < count; i += 1)
    {
        result = table[i].type == type ? table[i].value : result;
    }
    return result;
}

static uint32_t foreign_link_property_generic_slot(const ForeignLinkPropertyGeneric* table, uint32_t count, uint32_t type)
{
    uint32_t slot = 0;
    while (slot < count && table[slot].type != type)
    {
        slot += 1;
    }
    return slot;
}

// Sets `type` to `value` in a generic table (the first BUSTER_FOREIGN_PROPERTY_GENERIC_MAX types kept).
static void foreign_link_property_generic_set(ForeignLinkPropertyGeneric* table, uint32_t* count, uint32_t type, uint32_t value)
{
    const uint32_t slot = foreign_link_property_generic_slot(table, *count, type);
    if (slot == *count && *count < BUSTER_FOREIGN_PROPERTY_GENERIC_MAX)
    {
        table[(*count)++] = (ForeignLinkPropertyGeneric){ .type = type, .value = value };
    }
    else if (slot < *count)
    {
        table[slot].value = value;
    }
}

static void foreign_link_gnu_property_merge(ForeignLinkBuild* build)
{
    ForeignLink* output = build->output;
    const Foreign* foreign = build->foreign;
    output->gnu_property = 0;
    output->gnu_property_bytes = 0;
    // A relinked image (a kernel module) takes the merged note the writer below emits once, though its
    // script places .note.gnu.property like a final link's does.
    if ((output->script == NULL || build->options.relink) && build->result.error == FOREIGN_LINK_ERROR_NONE)
    {
        uint32_t feature1_and = UINT32_MAX;
        uint32_t isa_needed = 0;
        uint32_t feature1_used = 0;
        uint32_t isa_used = 0;
        uint32_t feature2_used = 0;
        uint64_t stack_size = 0;
        bool no_copy = false;
        bool any_regular = false;
        ForeignLinkPropertyGeneric generic_and_value[BUSTER_FOREIGN_PROPERTY_GENERIC_MAX] = { 0 };
        ForeignLinkPropertyGeneric generic_or_value[BUSTER_FOREIGN_PROPERTY_GENERIC_MAX] = { 0 };
        uint32_t generic_and_count = 0;
        uint32_t generic_or_count = 0;
        for (uint32_t id = 1; id < foreign->object_count; id += 1)
        {
            const ForeignObject* input = &foreign->objects[id];
            if (input->library != 0)
            {
                continue;
            }
            any_regular = true;
            uint32_t object_and = 0;
            bool object_has_section = false;
            ForeignLinkPropertyGeneric object_and_value[BUSTER_FOREIGN_PROPERTY_GENERIC_MAX] = { 0 };
            ForeignLinkPropertyGeneric object_or_value[BUSTER_FOREIGN_PROPERTY_GENERIC_MAX] = { 0 };
            uint32_t object_and_count = 0;
            uint32_t object_or_count = 0;
            const uint32_t section_end = (input->rare & BUSTER_FOREIGN_RARE_NOTE) != 0 ? input->elf.section_count : 0;
            for (uint32_t section = 1; section < section_end; section += 1)
            {
                const Elf64_Shdr header = import_section_header(&input->elf, section);
                String8 name = { 0 };
                if (header.sh_type != SHT_NOTE || (header.sh_flags & SHF_ALLOC) == 0 || !import_section_name(&input->elf, &header, &name) ||
                    !import_equal(name, ".note.gnu.property"))
                {
                    continue;
                }
                const String8 bytes = import_section_bytes(&input->elf, &header);
                uint32_t section_and = 0;
                bool section_and_seen = false;
                ForeignLinkPropertyGeneric section_and_value[BUSTER_FOREIGN_PROPERTY_GENERIC_MAX] = { 0 };
                ForeignLinkPropertyGeneric section_or_value[BUSTER_FOREIGN_PROPERTY_GENERIC_MAX] = { 0 };
                uint32_t section_and_count = 0;
                uint32_t section_or_count = 0;
                uint64_t at = 0;
                while (at + sizeof(Elf64_Nhdr) <= bytes.length)
                {
                    Elf64_Nhdr note;
                    memcpy(&note, bytes.pointer + at, sizeof(note));
                    const uint64_t name_at = at + sizeof(Elf64_Nhdr);
                    const uint64_t desc_at = name_at + ((note.n_namesz + 3ull) & ~3ull);
                    const uint64_t next = desc_at + ((note.n_descsz + 3ull) & ~3ull);
                    if (next <= at || next > bytes.length)
                    {
                        break;
                    }
                    if (note.n_type == NT_GNU_PROPERTY_TYPE_0 && note.n_namesz == 4 && memcmp(bytes.pointer + name_at, "GNU", 4) == 0)
                    {
                        uint64_t entry = desc_at;
                        const uint64_t desc_end = desc_at + note.n_descsz;
                        while (entry + 8 <= desc_end)
                        {
                            uint32_t type = 0;
                            uint32_t datasz = 0;
                            memcpy(&type, bytes.pointer + entry, 4);
                            memcpy(&datasz, bytes.pointer + entry + 4, 4);
                            const uint64_t data_at = entry + 8;
                            if (data_at + datasz > desc_end)
                            {
                                break;
                            }
                            uint32_t value32 = 0;
                            if (datasz == 4)
                            {
                                memcpy(&value32, bytes.pointer + data_at, 4);
                            }
                            if (type == BUSTER_FOREIGN_PROPERTY_X86_FEATURE_1_AND && datasz == 4)
                            {
                                section_and = section_and_seen ? section_and & value32 : value32;
                                section_and_seen = true;
                            }
                            else if (type == BUSTER_FOREIGN_PROPERTY_X86_ISA_1_NEEDED && datasz == 4)
                            {
                                isa_needed |= value32;
                            }
                            else if (type == BUSTER_FOREIGN_PROPERTY_X86_FEATURE_1_USED && datasz == 4)
                            {
                                feature1_used |= value32;
                            }
                            else if (type == BUSTER_FOREIGN_PROPERTY_X86_ISA_1_USED && datasz == 4)
                            {
                                isa_used |= value32;
                            }
                            else if (type == BUSTER_FOREIGN_PROPERTY_X86_FEATURE_2_USED && datasz == 4)
                            {
                                feature2_used |= value32;
                            }
                            else if (type == BUSTER_FOREIGN_PROPERTY_STACK_SIZE && datasz == 8)
                            {
                                uint64_t value64 = 0;
                                memcpy(&value64, bytes.pointer + data_at, 8);
                                stack_size = value64 > stack_size ? value64 : stack_size;
                            }
                            else if (type == BUSTER_FOREIGN_PROPERTY_NO_COPY_ON_PROTECTED)
                            {
                                no_copy = true;
                            }
                            else if (datasz == 4 && type >= 0xb0000000u && type <= 0xb0007fffu)
                            {
                                const uint32_t slot = foreign_link_property_generic_slot(section_and_value, section_and_count, type);
                                if (slot < section_and_count)
                                {
                                    section_and_value[slot].value &= value32;
                                }
                                else
                                {
                                    foreign_link_property_generic_set(section_and_value, &section_and_count, type, value32);
                                }
                            }
                            else if (datasz == 4 && type >= 0xb0008000u && type <= 0xb000ffffu)
                            {
                                const uint32_t slot = foreign_link_property_generic_slot(section_or_value, section_or_count, type);
                                if (slot < section_or_count)
                                {
                                    section_or_value[slot].value |= value32;
                                }
                                else
                                {
                                    foreign_link_property_generic_set(section_or_value, &section_or_count, type, value32);
                                }
                            }
                            entry = data_at + ((datasz + 7ull) & ~7ull);
                        }
                    }
                    at = next;
                }
                // Fold this section into the object's accumulators (a type absent here contributes 0 to its AND).
                if (!object_has_section)
                {
                    object_and = section_and;
                    for (uint32_t i = 0; i < section_and_count; i += 1)
                    {
                        foreign_link_property_generic_set(object_and_value, &object_and_count, section_and_value[i].type, section_and_value[i].value);
                    }
                }
                else
                {
                    object_and &= section_and;
                    for (uint32_t i = 0; i < object_and_count; i += 1)
                    {
                        object_and_value[i].value &= foreign_link_property_generic(section_and_value, section_and_count, object_and_value[i].type);
                    }
                    for (uint32_t i = 0; i < section_and_count; i += 1)
                    {
                        if (foreign_link_property_generic_slot(object_and_value, object_and_count, section_and_value[i].type) == object_and_count)
                        {
                            foreign_link_property_generic_set(object_and_value, &object_and_count, section_and_value[i].type, 0);
                        }
                    }
                }
                for (uint32_t i = 0; i < section_or_count; i += 1)
                {
                    const uint32_t slot = foreign_link_property_generic_slot(object_or_value, object_or_count, section_or_value[i].type);
                    if (slot < object_or_count)
                    {
                        object_or_value[slot].value |= section_or_value[i].value;
                    }
                    else
                    {
                        foreign_link_property_generic_set(object_or_value, &object_or_count, section_or_value[i].type, section_or_value[i].value);
                    }
                }
                object_has_section = true;
                // This section makes no bytes: empty its atom (its class stays, so the writer's tables take it)
                // and unbind the symbols defined in it, as a dropped section's are. The section's own symbol
                // (unnamed) stays bound to the emptied atom: unbound, it is a local of no source, which the
                // representation check refuses.
                const AtomId atom = output->objects[id].section_atoms[section];
                if (atom != 0)
                {
                    output->link.atoms.size[atom] = 0;
                    output->objects[id].section_atoms[section] = 0;
                    for (uint32_t s = 0; output->objects[id].symbols != 0 && s < output->objects[id].symbol_count; s += 1)
                    {
                        const SymbolId symbol = output->objects[id].symbols[s];
                        if (symbol != 0 && symbol < output->link.symbols.count && output->link.symbols.atom[symbol] == atom &&
                            output->link.symbols.name[symbol] != 0)
                        {
                            output->link.symbols.atom[symbol] = 0;
                            output->link.symbols.source[symbol] = BUSTER_LINK_SOURCE_NONE;
                        }
                    }
                }
            }
            feature1_and &= object_has_section ? object_and : 0;
            // Generic AND: a type this object lacks contributes 0; a type first seen here already lost to the
            // objects before it (they lacked it), so its slot starts at 0.
            for (uint32_t i = 0; i < object_and_count; i += 1)
            {
                if (foreign_link_property_generic_slot(generic_and_value, generic_and_count, object_and_value[i].type) == generic_and_count)
                {
                    foreign_link_property_generic_set(generic_and_value, &generic_and_count, object_and_value[i].type, 0);
                }
            }
            for (uint32_t i = 0; i < generic_and_count; i += 1)
            {
                generic_and_value[i].value &= object_has_section ? foreign_link_property_generic(object_and_value, object_and_count, generic_and_value[i].type) : 0;
            }
            for (uint32_t i = 0; i < object_or_count; i += 1)
            {
                const uint32_t slot = foreign_link_property_generic_slot(generic_or_value, generic_or_count, object_or_value[i].type);
                if (slot < generic_or_count)
                {
                    generic_or_value[slot].value |= object_or_value[i].value;
                }
                else
                {
                    foreign_link_property_generic_set(generic_or_value, &generic_or_count, object_or_value[i].type, object_or_value[i].value);
                }
            }
        }
        if (any_regular)
        {
            // Emit the merged note: GNU ld's order (stack size, no-copy, feature-and, ISA needed, feature used,
            // ISA used), then the generics in first-seen order. Zero values are omitted.
            const uint32_t known_types[] = { BUSTER_FOREIGN_PROPERTY_X86_FEATURE_1_AND, BUSTER_FOREIGN_PROPERTY_X86_ISA_1_NEEDED,
                                             BUSTER_FOREIGN_PROPERTY_X86_FEATURE_1_USED, BUSTER_FOREIGN_PROPERTY_X86_ISA_1_USED,
                                             BUSTER_FOREIGN_PROPERTY_X86_FEATURE_2_USED };
            const uint32_t known_values[] = { feature1_and, isa_needed, feature1_used, isa_used, feature2_used };
            uint32_t entries = 0;
            uint64_t descsz = 0;
            if (stack_size != 0)
            {
                entries += 1;
                descsz += 16;
            }
            if (no_copy)
            {
                entries += 1;
                descsz += 16;
            }
            // GNU ld emits the *_USED properties only when FEATURE_1_AND or ISA_1_NEEDED survives the merge.
            const bool emit_used = feature1_and != 0 || isa_needed != 0;
            for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(known_values); i += 1)
            {
                if (known_values[i] != 0 && (emit_used || i < 2))
                {
                    entries += 1;
                    descsz += 16;
                }
            }
            for (uint32_t i = 0; i < generic_or_count; i += 1)
            {
                if (generic_or_value[i].value != 0)
                {
                    entries += 1;
                    descsz += 16;
                }
            }
            for (uint32_t i = 0; i < generic_and_count; i += 1)
            {
                if (generic_and_value[i].value != 0)
                {
                    entries += 1;
                    descsz += 16;
                }
            }
            if (entries != 0 && descsz <= UINT32_MAX - sizeof(Elf64_Nhdr) - 4)
            {
                uint8_t* note = BUSTER_ARENA_PUSH_ARRAY(build->arena, uint8_t, sizeof(Elf64_Nhdr) + 4 + descsz);
                if (note == 0)
                {
                    build->result.error = FOREIGN_LINK_ERROR_MEMORY;
                }
                else
                {
                    const Elf64_Nhdr header = { .n_namesz = 4, .n_descsz = (uint32_t)descsz, .n_type = NT_GNU_PROPERTY_TYPE_0 };
                    memcpy(note, &header, sizeof(header));
                    memcpy(note + sizeof(header), "GNU", 4);
                    uint8_t* at = note + sizeof(Elf64_Nhdr) + 4;
                    if (stack_size != 0)
                    {
                        const uint32_t type = BUSTER_FOREIGN_PROPERTY_STACK_SIZE;
                        const uint32_t datasz = 8;
                        memcpy(at, &type, 4);
                        memcpy(at + 4, &datasz, 4);
                        memcpy(at + 8, &stack_size, 8);
                        at += 16;
                    }
                    if (no_copy)
                    {
                        const uint32_t type = BUSTER_FOREIGN_PROPERTY_NO_COPY_ON_PROTECTED;
                        const uint32_t datasz = 4;
                        const uint32_t value = 1;
                        memcpy(at, &type, 4);
                        memcpy(at + 4, &datasz, 4);
                        memcpy(at + 8, &value, 4);
                        at += 16;
                    }
                    for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(known_values); i += 1)
                    {
                        if (known_values[i] != 0 && (emit_used || i < 2))
                        {
                            const uint32_t datasz = 4;
                            memcpy(at, &known_types[i], 4);
                            memcpy(at + 4, &datasz, 4);
                            memcpy(at + 8, &known_values[i], 4);
                            at += 16;
                        }
                    }
                    for (uint32_t pass = 0; pass < 2; pass += 1)
                    {
                        const ForeignLinkPropertyGeneric* table = pass == 0 ? generic_or_value : generic_and_value;
                        const uint32_t count = pass == 0 ? generic_or_count : generic_and_count;
                        for (uint32_t i = 0; i < count; i += 1)
                        {
                            if (table[i].value != 0)
                            {
                                const uint32_t datasz = 4;
                                memcpy(at, &table[i].type, 4);
                                memcpy(at + 4, &datasz, 4);
                                memcpy(at + 8, &table[i].value, 4);
                                at += 16;
                            }
                        }
                    }
                    output->gnu_property = note;
                    output->gnu_property_bytes = (uint32_t)(sizeof(Elf64_Nhdr) + 4 + descsz);
                }
            }
        }
    }
}

// The steps up to the global names, on the calling thread: the first ones, every object's sections and locals, the
// COMDAT unwind plans and the names the link requires. The conversion on lanes takes the objects' two steps on every
// lane (linker/convert_lanes.c).
static void foreign_link_build_begin(ForeignLinkBuild* build)
{
    foreign_link_build_start(build);
    foreign_link_build_objects(build);
    foreign_link_gnu_property_merge(build);
    if (build->result.error == FOREIGN_LINK_ERROR_NONE)
    {
        build->result = foreign_link_prepare_unwind(build->output, build->foreign, build->prune_orphans, build->arena);
    }
    foreign_link_build_required(build);
}

// Global symbol ordinals follow object id and then input symbol order. Keeping the least typed reference lets the
// lanes recover the same type the serial walk assigns when it first sees one.
static void foreign_link_map_object(ForeignLink* output, const Foreign* foreign, uint32_t id, uint32_t* first_typed, const ForeignUntypedUndefs* untyped)
{
    const ForeignObject* input = &foreign->objects[id];
    if (input->library == 0 && input->global_count != 0)
    {
        const ForeignRound* round = foreign_symbol_round(foreign, input->global_begin);
        const uint32_t count = input->global_count;
        const uint32_t base_at = input->global_begin - round->first_symbol;
        const uint32_t* name_ids = round->symbols.name_id + base_at;
        const SymbolId* out_names = output->names;
        SymbolId* dst = output->objects[id].symbols + input->first_global;
        if (untyped == 0 || untyped->count == 0)
        {
            uint32_t i = 0;
            for (; i + 4 <= count; i += 4)
            {
                if (i + 19 < count)
                {
                    __builtin_prefetch(&out_names[name_ids[i + 16]], 0, 3);
                    __builtin_prefetch(&out_names[name_ids[i + 17]], 0, 3);
                    __builtin_prefetch(&out_names[name_ids[i + 18]], 0, 3);
                    __builtin_prefetch(&out_names[name_ids[i + 19]], 0, 3);
                }
                dst[i + 0] = out_names[name_ids[i + 0]];
                dst[i + 1] = out_names[name_ids[i + 1]];
                dst[i + 2] = out_names[name_ids[i + 2]];
                dst[i + 3] = out_names[name_ids[i + 3]];
            }
            for (; i < count; i += 1)
            {
                dst[i] = out_names[name_ids[i]];
            }
        }
        else if (untyped->count <= 8)
        {
            const uint8_t* infos = round->symbols.info + base_at;
            const uint32_t ucount = untyped->count;
            __m256i uv[8] = { 0 };
            for (uint32_t k = 0; k < ucount; k += 1)
            {
                uv[k] = _mm256_set1_epi32((int)untyped->syms[k]);
            }
            uint32_t i = 0;
            for (; i + 8 <= count; i += 8)
            {
                if (i + 23 < count)
                {
                    __builtin_prefetch(&out_names[name_ids[i + 16]], 0, 3);
                    __builtin_prefetch(&out_names[name_ids[i + 17]], 0, 3);
                    __builtin_prefetch(&out_names[name_ids[i + 18]], 0, 3);
                    __builtin_prefetch(&out_names[name_ids[i + 19]], 0, 3);
                    __builtin_prefetch(&out_names[name_ids[i + 20]], 0, 3);
                    __builtin_prefetch(&out_names[name_ids[i + 21]], 0, 3);
                    __builtin_prefetch(&out_names[name_ids[i + 22]], 0, 3);
                    __builtin_prefetch(&out_names[name_ids[i + 23]], 0, 3);
                }
                const SymbolId t0 = out_names[name_ids[i + 0]];
                const SymbolId t1 = out_names[name_ids[i + 1]];
                const SymbolId t2 = out_names[name_ids[i + 2]];
                const SymbolId t3 = out_names[name_ids[i + 3]];
                const SymbolId t4 = out_names[name_ids[i + 4]];
                const SymbolId t5 = out_names[name_ids[i + 5]];
                const SymbolId t6 = out_names[name_ids[i + 6]];
                const SymbolId t7 = out_names[name_ids[i + 7]];
                dst[i + 0] = t0;
                dst[i + 1] = t1;
                dst[i + 2] = t2;
                dst[i + 3] = t3;
                dst[i + 4] = t4;
                dst[i + 5] = t5;
                dst[i + 6] = t6;
                dst[i + 7] = t7;
                const uint64_t p01 = (uint64_t)t0 | ((uint64_t)t1 << 32);
                const uint64_t p23 = (uint64_t)t2 | ((uint64_t)t3 << 32);
                const uint64_t p45 = (uint64_t)t4 | ((uint64_t)t5 << 32);
                const uint64_t p67 = (uint64_t)t6 | ((uint64_t)t7 << 32);
                const __m256i tv = _mm256_set_epi64x((long long)p67, (long long)p45, (long long)p23, (long long)p01);
                __mmask8 hit = 0;
                for (uint32_t k = 0; k < ucount; k += 1)
                {
                    hit |= _mm256_cmpeq_epi32_mask(tv, uv[k]);
                }
                if (BUSTER_UNLIKELY(hit != 0))
                {
                    for (uint32_t m = (uint32_t)hit; m != 0; m &= m - 1)
                    {
                        const uint32_t lane = (uint32_t)__builtin_ctz(m);
                        const SymbolId target = dst[i + lane];
                        const uint8_t type = ELF64_ST_TYPE(infos[i + lane]);
                        if (type != 0 && output->link.symbols.source[target] == BUSTER_LINK_SOURCE_NONE &&
                            (output->link.symbols.flags[target] & BUSTER_LINK_SYMBOL_TYPE) == BUSTER_LINK_SYMBOL_NOTYPE)
                        {
                            if (first_typed != 0)
                            {
                                for (uint32_t k = 0; k < ucount; k += 1)
                                {
                                    if (untyped->syms[k] == target)
                                    {
                                        __atomic_fetch_min(&first_typed[k], input->global_begin + i + lane, __ATOMIC_RELAXED);
                                    }
                                }
                            }
                            else
                            {
                                output->link.symbols.flags[target] |= type;
                            }
                        }
                    }
                }
            }
            for (; i < count; i += 1)
            {
                const SymbolId target = out_names[name_ids[i]];
                dst[i] = target;
                if (BUSTER_UNLIKELY(target >= untyped->min_sym && target <= untyped->max_sym))
                {
                    const uint8_t type = ELF64_ST_TYPE(infos[i]);
                    if (type != 0 && output->link.symbols.source[target] == BUSTER_LINK_SOURCE_NONE &&
                        (output->link.symbols.flags[target] & BUSTER_LINK_SYMBOL_TYPE) == BUSTER_LINK_SYMBOL_NOTYPE)
                    {
                        if (first_typed != 0)
                        {
                            for (uint32_t k = 0; k < ucount; k += 1)
                            {
                                if (untyped->syms[k] == target)
                                {
                                    __atomic_fetch_min(&first_typed[k], input->global_begin + i, __ATOMIC_RELAXED);
                                }
                            }
                        }
                        else
                        {
                            output->link.symbols.flags[target] |= type;
                        }
                    }
                }
            }
        }
        else
        {
            const uint8_t* infos = round->symbols.info + base_at;
            const SymbolId min_sym = untyped->min_sym;
            const SymbolId max_sym = untyped->max_sym;
            for (uint32_t i = 0; i < count; i += 1)
            {
                if (i + 16 < count)
                {
                    __builtin_prefetch(&out_names[name_ids[i + 16]], 0, 3);
                }
                const SymbolId target = out_names[name_ids[i]];
                dst[i] = target;
                if (BUSTER_UNLIKELY(target >= min_sym && target <= max_sym))
                {
                    const uint8_t type = ELF64_ST_TYPE(infos[i]);
                    if (type != 0 && output->link.symbols.source[target] == BUSTER_LINK_SOURCE_NONE &&
                        (output->link.symbols.flags[target] & BUSTER_LINK_SYMBOL_TYPE) == BUSTER_LINK_SYMBOL_NOTYPE)
                    {
                        if (first_typed != 0)
                        {
                            __atomic_fetch_min(&first_typed[target - min_sym], input->global_begin + i, __ATOMIC_RELAXED);
                        }
                        else
                        {
                            output->link.symbols.flags[target] |= type;
                        }
                    }
                }
            }
        }
    }
}

// The name id (from 1) of `name` among the inputs' names, or 0.
static uint32_t foreign_link_name_id(const Foreign* foreign, String8 name)
{
    const uint32_t length = (uint32_t)name.length;
    return name.length != 0 && name.length <= UINT32_MAX ? foreign_find_name(foreign, (const uint8_t*)name.pointer, length, link_hash((const uint8_t*)name.pointer, length)) : 0;
}

// The index of the last --defsym of `name`, which counts, or the count for none.
static uint32_t foreign_link_defsym_of(const ForeignLink* output, String8 name)
{
    uint32_t result = output->defsym_count;
    for (uint32_t d = output->defsym_count; d != 0 && result == output->defsym_count; d -= 1)
    {
        const String8 other = output->defsyms[d - 1].name;
        result = other.length == name.length && memcmp(other.pointer, name.pointer, name.length) == 0 ? d - 1 : result;
    }
    return result;
}

// --defsym NAME=SYMBOL[+N] (#5848), once every name has its symbol and the bounds' merges have moved theirs: NAME gets
// SYMBOL's atom, so that it moves with it wherever a PIE is loaded, its value there plus the offset, and with no offset
// its type (lld's rule; GNU ld keeps the type), with a size of 0. SYMBOL may be another --defsym's name, in any order,
// whose own offsets add up. Refused where SYMBOL has no definition in the link's objects: a shared library's is the
// loader's to place, as GNU ld and lld refuse it, and a name the linker defines gets its value only from the layout.
// So is a place outside the section that SYMBOL is in, which no atom could carry.
static ForeignLinkResult foreign_link_defsyms(ForeignLink* output, const Foreign* foreign)
{
    ForeignLinkResult result = { 0 };
    LinkSymbols* symbols = &output->link.symbols;
    for (uint32_t d = 0; result.error == FOREIGN_LINK_ERROR_NONE && d < output->defsym_count; d += 1)
    {
        const ForeignDefsym* defsym = &output->defsyms[d];
        const uint32_t id = foreign_link_name_id(foreign, defsym->name);
        const SymbolId symbol = id != 0 ? output->names[id - 1] : 0;
        if (defsym->target.length != 0 && symbol != 0 && foreign_link_defsym_of(output, defsym->name) == d)
        {
            // Along the --defsyms between the two; one that comes back to a name it passed has taken as many steps as
            // there are.
            uint64_t offset = 0;
            uint32_t at = d;
            uint32_t steps = 0;
            String8 target = defsym->target;
            while (at < output->defsym_count && output->defsyms[at].target.length != 0 && steps <= output->defsym_count)
            {
                offset += output->defsyms[at].value;
                target = output->defsyms[at].target;
                at = foreign_link_defsym_of(output, target);
                steps += 1;
            }
            const bool numeric = at < output->defsym_count && output->defsyms[at].target.length == 0;
            const uint32_t target_id = foreign_link_name_id(foreign, target);
            const SymbolId source = target_id != 0 ? output->names[target_id - 1] : 0;
            const uint8_t kind = source != 0 ? symbols->source[source] : BUSTER_LINK_SOURCE_NONE;
            const AtomId atom = source != 0 ? symbols->atom[source] : 0;
            const uint64_t value = (numeric ? output->defsyms[at].value : source != 0 ? symbols->value[source] : 0) + offset;
            const char* refusal = 0;
            if (steps > output->defsym_count)
            {
                refusal = "it is defined by itself";
            }
            else if (numeric && output->defsyms[at].label)
            {
                refusal = "a linker script's INSERT defines it, once the output is laid out";
            }
            else if (numeric || (kind == BUSTER_LINK_SOURCE_ABSOLUTE && atom == 0))
            {
                symbols->value[symbol] = value;
            }
            else if (atom == 0)
            {
                refusal = kind == BUSTER_LINK_SOURCE_FOREIGN_SHARED ? "a shared library defines it" :
                          kind == BUSTER_LINK_SOURCE_LINKER         ? "the linker defines it, once the output is laid out" :
                                                                      "nothing defines it";
            }
            else if (value > output->link.atoms.size[atom])
            {
                refusal = "the place is outside its section";
            }
            else
            {
                const uint8_t type = symbols->flags[source] & BUSTER_LINK_SYMBOL_TYPE;
                const uint8_t kept = offset == 0 || type == BUSTER_LINK_SYMBOL_TLS ? type : BUSTER_LINK_SYMBOL_NOTYPE;
                symbols->atom[symbol] = atom;
                symbols->value[symbol] = value;
                symbols->source[symbol] = kind;
                symbols->flags[symbol] = (uint8_t)((symbols->flags[symbol] & ~BUSTER_LINK_SYMBOL_TYPE) | kept);
            }
            if (refusal != 0)
            {
                result.error = FOREIGN_LINK_ERROR_DEFSYM;
                result.name = id;
                result.symbol_name = target;
                result.place_section = foreign_string(refusal);
            }
        }
    }
    return result;
}

// The steps between the global names and the relocations: the COMDAT unwind plans' symbols, and the __start_ and
// __stop_ sections merged. Each object's map of its global symbols comes before (foreign_link_map_object).
static void foreign_link_build_middle(ForeignLinkBuild* build)
{
    ForeignLink* output = build->output;
    const Foreign* foreign = build->foreign;
    ForeignLinkResult result = build->result;
    if (result.error == FOREIGN_LINK_ERROR_NONE)
    {
        result = foreign_link_finish_unwind(output, foreign, build->arena);
    }
    if (result.error == FOREIGN_LINK_ERROR_NONE && build->bounds.group_count != 0 && output->script == NULL)
    {
        // With a linker script the script defines its bounds (or the layout synthesizes orphans'): no merge.
        result = foreign_link_bounds_merge(output, build->foreign, &build->bounds, build->arena);
    }
    if (result.error == FOREIGN_LINK_ERROR_NONE && output->defsym_count != 0)
    {
        result = foreign_link_defsyms(output, foreign);
    }
    build->result = result;
}

// Whether the object the link takes name `definer`'s definition from (name ids from 1) refers to name `referenced`: an
// undefined symbol of that name among its global ones.
static bool foreign_link_refers(const Foreign* foreign, uint32_t definer, uint32_t referenced)
{
    const uint8_t resolution = definer != 0 ? foreign->names.resolution[definer - 1] : FOREIGN_RESOLUTION_UNDEFINED;
    const bool by_object = referenced != 0 && (resolution == FOREIGN_RESOLUTION_STRONG || resolution == FOREIGN_RESOLUTION_WEAK);
    const ForeignObject* object = by_object ? &foreign->objects[foreign_symbol_object(foreign, foreign->names.symbol[definer - 1])] : 0;
    bool result = false;
    for (uint32_t s = 0; object != 0 && !result && s < object->global_count; s += 1)
    {
        const uint32_t symbol = object->global_begin + s;
        const ForeignRound* round = foreign_symbol_round(foreign, symbol);
        const uint32_t at = symbol - round->first_symbol;
        result = round->symbols.name_id[at] + 1 == referenced && round->symbols.section[at] == SHN_UNDEF;
    }
    return result;
}

// Whether the object the link takes name `definer`'s definition from (a name id from 1) was read from `file`: an object
// file of that identity, or a member of an archive of that identity (the archive's input, even for a thin archive's),
// as the resolution opened it (ForeignInput.identity).
static bool foreign_link_defined_in(const Foreign* foreign, uint32_t definer, ForeignFileIdentity file)
{
    const uint8_t resolution = definer != 0 ? foreign->names.resolution[definer - 1] : FOREIGN_RESOLUTION_UNDEFINED;
    const bool by_object = file.inode != 0 && (resolution == FOREIGN_RESOLUTION_STRONG || resolution == FOREIGN_RESOLUTION_WEAK);
    const ForeignObject* object = by_object ? &foreign->objects[foreign_symbol_object(foreign, foreign->names.symbol[definer - 1])] : 0;
    const ForeignInput* input = object != 0 && object->input < foreign->input_count ? &foreign->inputs[object->input] : 0;
    return input != 0 && input->identity.inode != 0 && input->identity.device == file.device && input->identity.inode == file.inode;
}

// Whether no input defines name `id` (from 1), which the linker then defines; false for a name no input has.
static bool foreign_link_left_to_linker(const Foreign* foreign, uint32_t id)
{
    const uint8_t resolution = id != 0 ? foreign->names.resolution[id - 1] : FOREIGN_RESOLUTION_STRONG;
    return resolution == FOREIGN_RESOLUTION_UNDEFINED || resolution == FOREIGN_RESOLUTION_WEAK_UNDEFINED;
}

// Whether a static link's startup applies its IRELATIVE relocations, which the kernel doesn't: the caller says the
// output's own does (link-foreign's --startup-applies-irelative), or it is glibc's, recognized by the files its code
// comes from, not by names, which any input may mention without running what they name (#405's reviews). The entry must
// be defined by the system's start file (crt1.o, or rcrt1.o for a static PIE: the first library directory's, where
// GCC's driver finds it, runtime_library_identity), whose _start calls __libc_start_main. That must be defined by a
// member of the system's libc.a (found the same way, so that one only in GCC's installation isn't recognized, which
// can only refuse), whose libc-start.o applies a static executable's relocations between __rela_iplt_start and
// __rela_iplt_end, and for a static PIE calls _dl_relocate_static_pie, from libc.a too, which applies the image's
// relocations through _DYNAMIC; glibc 2.44's also calls _dl_relocate_static_pie_ifunc for the IRELATIVE ones, which
// must then come from libc.a as well, not be an empty one like crt1.o's. Each step refers to the next name, as glibc's
// files do, and the names whose places the startup reads must be left to the linker, which defines them where the
// relocations are. Another C library's startup isn't these files (musl's applies no IRELATIVE relocation), nor is a
// copy of them elsewhere: such a link needs the caller's word. The inputs' identities are the files the resolution
// read, and only a link with an IFUNC that a fixup reaches asks (foreign_link_build_end): a few stats, and none for a
// static link without one.
static bool foreign_link_startup_applies(const Foreign* foreign, RuntimeKind kind, ForeignLinkOptions options)
{
    ForeignFileIdentity start_file = { 0 };
    ForeignFileIdentity libc_archive = { 0 };
    if (!options.applies_irelative)
    {
        runtime_library_identity(runtime_object_names[kind][RUNTIME_OBJECT_START], &start_file.device, &start_file.inode);
        runtime_library_identity("libc.a", &libc_archive.device, &libc_archive.inode);
    }
    const uint32_t start = foreign_link_name_id(foreign, options.entry);
    const uint32_t main_start = foreign_link_name_id(foreign, foreign_string("__libc_start_main"));
    const uint32_t relocator = foreign_link_name_id(foreign, foreign_string("_dl_relocate_static_pie"));
    const uint32_t ifunc_relocator = foreign_link_name_id(foreign, foreign_string("_dl_relocate_static_pie_ifunc"));
    const uint32_t first = foreign_link_name_id(foreign, foreign_string("__rela_iplt_start"));
    const uint32_t last = foreign_link_name_id(foreign, foreign_string("__rela_iplt_end"));
    const uint32_t dynamic = foreign_link_name_id(foreign, foreign_string("_DYNAMIC"));
    const bool entered = foreign_link_defined_in(foreign, start, start_file) && foreign_link_refers(foreign, start, main_start) &&
                         foreign_link_defined_in(foreign, main_start, libc_archive);
    const bool applies = kind == RUNTIME_KIND_STATIC ? foreign_link_refers(foreign, main_start, first) && foreign_link_left_to_linker(foreign, first) &&
                                                           foreign_link_left_to_linker(foreign, last) :
                                                       foreign_link_refers(foreign, main_start, relocator) && foreign_link_defined_in(foreign, relocator, libc_archive) &&
                                                           foreign_link_refers(foreign, relocator, dynamic) && foreign_link_left_to_linker(foreign, dynamic) &&
                                                           (!foreign_link_refers(foreign, main_start, ifunc_relocator) || foreign_link_defined_in(foreign, ifunc_relocator, libc_archive));
    return options.applies_irelative || (entered && applies);
}

// The steps after the relocations but the check: the __start_ and __stop_ sections' relocations, a dynamic
// executable's copies, the dynamic images' _DYNAMIC, and the refusal of the IFUNCs a fixup reaches that the output
// can't take (foreign_link_refuse_ifuncs): a shared library's that the loader can't bind, and every one of a static
// link whose startup applies no IRELATIVE relocation (foreign_link_startup_applies).
static void foreign_link_build_end_before_copies(ForeignLinkBuild* build)
{
    ForeignLink* output = build->output;
    const Foreign* foreign = build->foreign;
    ForeignLinkResult result = build->result;
    if (result.error == FOREIGN_LINK_ERROR_NONE && build->bounds.group_count != 0 && output->script == NULL)
    {
        result.import = foreign_link_bounds_relocations(output, foreign, &build->bounds, build->arena);
        result.error = result.import.error != IMPORT_ERROR_NONE ? FOREIGN_LINK_ERROR_IMPORT : FOREIGN_LINK_ERROR_NONE;
    }
    build->result = result;
}

static void foreign_link_build_end_after_copies(ForeignLinkBuild* build)
{
    ForeignLink* output = build->output;
    const Foreign* foreign = build->foreign;
    ForeignLinkResult result = build->result;
    if (result.error == FOREIGN_LINK_ERROR_NONE && build->kind != RUNTIME_KIND_STATIC && !build->options.relink)
    {
        result.error = foreign_link_dynamic_symbol(output, foreign);
    }
    const bool static_kind = runtime_kind_is_static(build->kind);
    if (result.error == FOREIGN_LINK_ERROR_NONE && (build->kind == RUNTIME_KIND_SHARED || static_kind) && !build->options.relink)
    {
        result = foreign_link_refuse_ifuncs(output, foreign, build->arena, static_kind);
    }
    // A static link's IFUNCs stand when its startup applies their IRELATIVE relocations, which only a link with one
    // reached asks (from the resolution's names and objects: _DYNAMIC's own symbol, added above, isn't one).
    if (result.error == FOREIGN_LINK_ERROR_IFUNC && static_kind && foreign_link_startup_applies(foreign, build->kind, build->options))
    {
        result = (ForeignLinkResult){ 0 };
    }
    build->result = result;
}

// A static executable's and a static PIE's ExecutableRuntime, and a static PIE's ExecutableDynamic, as dynamic.c's
// dynamic_static_inputs and dynamic_static_pie_inputs give the direct path's: the start file's ABI note, the link's
// __tls_get_addr (foreign_link_relaxed_name) and for a static PIE, _init and _fini for DT_INIT and DT_FINI, without
// RELR, as lld writes -static-pie without -z pack-relative-relocs (libc.a's startup applies .rela.dyn whatever its
// release).
static ForeignLinkError foreign_link_static_finish(ForeignLink* output, const Foreign* foreign, RuntimeKind kind, Arena* arena, ForeignLinkOptions options)
{
    const String8 note = foreign_link_abi_note(foreign);
    ForeignLinkError result = FOREIGN_LINK_ERROR_NONE;
    output->runtime = (ExecutableRuntime){
        .note = note,
        .tls_get_addr = foreign_link_symbol(output, foreign, "__tls_get_addr"),
    };
    if (kind == RUNTIME_KIND_STATIC_PIE)
    {
        output->dynamic = (ExecutableDynamic){
            .note = note,
            .init = foreign_link_named(output, foreign, "_init"),
            .fini = foreign_link_named(output, foreign, "_fini"),
        };
        if (options.dynamic_list_count != 0 || options.export_dynamic || output->version_script != 0)
        {
            // A static PIE's --dynamic-list exports, in name order: its listed names the link defines visibly
            // (with -E, every name a regular object defines).
            const LinkSymbols* symbols = &output->link.symbols;
            uint8_t* listed = BUSTER_ARENA_PUSH_ARRAY(arena, uint8_t, foreign->names.count);
            SymbolId* exports = listed != 0 ? BUSTER_ARENA_PUSH_ARRAY(arena, SymbolId, (uint64_t)foreign->names.count + 1 + output->version_alias_count) : 0;
            result = listed != 0 && exports != 0 ? FOREIGN_LINK_ERROR_NONE : FOREIGN_LINK_ERROR_MEMORY;
            if (result == FOREIGN_LINK_ERROR_NONE)
            {
                memset(listed, 0, foreign->names.count);
                for (uint32_t n = 0; n < foreign->names.count; n += 1)
                {
                    listed[n] = foreign_link_pattern_listed(options.dynamic_list, options.dynamic_list_count, foreign->names.bytes[n], foreign->names.length[n]) ? 1 : 0;
                }
                uint32_t count = 0;
                for (uint32_t at = 0; at < foreign->names.count; at += 1)
                {
                    const uint32_t n = (uint32_t)foreign->names.order[at];
                    const SymbolId symbol = output->names[n];
                    const uint8_t flags = symbols->flags[symbol];
                    const uint8_t visibility = flags & BUSTER_LINK_SYMBOL_VISIBILITY;
                    const bool defined = symbol != 0 && (symbols->atom[symbol] != 0 || symbols->source[symbol] == BUSTER_LINK_SOURCE_ABSOLUTE);
                    const bool global = (flags & BUSTER_LINK_SYMBOL_BINDING) != BUSTER_LINK_SYMBOL_LOCAL;
                    const ForeignScriptDecision decision = output->version_script != 0 ? output->version_script->decisions[n] : (ForeignScriptDecision){ 0 };
                    const bool kept = !decision.matched || decision.global;
                    if (listed[n] != 0 || options.export_dynamic || (decision.matched && decision.global))
                    {
                        const bool plain = kept && defined && global && (visibility == BUSTER_LINK_SYMBOL_DEFAULT || visibility == BUSTER_LINK_SYMBOL_PROTECTED) &&
                                           (foreign->names.flags[n] & BUSTER_FOREIGN_NAME_VERSIONED_ONLY) == 0;
                        count = foreign_link_append_exports(output, exports, count, symbol, plain);
                    }
                }
                output->dynamic.exports = exports;
                output->dynamic.export_count = count;
                if (output->dynamic.version_defs != 0 && count != 0)
                {
                    uint16_t* versions = BUSTER_ARENA_PUSH_ARRAY(arena, uint16_t, count);
                    result = versions != 0 ? result : FOREIGN_LINK_ERROR_MEMORY;
                    if (versions != 0)
                    {
                        for (uint32_t e = 0; e < count; e += 1)
                        {
                            versions[e] = symbols->version[exports[e]];
                        }
                        output->dynamic.export_versions = versions;
                    }
                }
            }
        }
    }
    return result;
}

// Builds a shared library's per-symbol preemptibility bitset for --dynamic-list (#6639) or -Bsymbolic* with
// --export-dynamic-symbol(-list). With --dynamic-list (or -Bsymbolic + listed names), symbolic mode becomes 4:
// every defined symbol binds locally except those marked here, without emitting DT_SYMBOLIC/DF_SYMBOLIC.
static ForeignLinkError foreign_link_shared_dynamic_list(ForeignLink* output, const Foreign* foreign, Arena* arena, ForeignLinkOptions options)
{
    ForeignLinkError error = FOREIGN_LINK_ERROR_NONE;
    if (options.has_dynamic_list || (output->dynamic.symbolic == 3 && options.dynamic_list_count != 0))
    {
        output->symbolic = 4;
        output->dynamic.symbolic = 4;
    }
    if (options.dynamic_list_count != 0)
    {
        const uint64_t words = (uint64_t)output->link.symbols.count / 64 + 1;
        uint64_t* bits = BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, words);
        if (bits == 0)
        {
            error = FOREIGN_LINK_ERROR_MEMORY;
        }
        else
        {
            memset(bits, 0, words * sizeof(uint64_t));
            bool has_wildcards = false;
            for (uint32_t p = 0; p < options.dynamic_list_count; p += 1)
            {
                const String8 pattern = options.dynamic_list[p];
                const bool wild = memchr(pattern.pointer, '*', pattern.length) != 0 || memchr(pattern.pointer, '?', pattern.length) != 0 ||
                                  memchr(pattern.pointer, '[', pattern.length) != 0;
                if (wild)
                {
                    has_wildcards = true;
                }
                else
                {
                    const uint32_t name = foreign_find_name(foreign, (const uint8_t*)pattern.pointer, (uint32_t)pattern.length,
                                                            link_hash((const uint8_t*)pattern.pointer, pattern.length));
                    const SymbolId symbol = name != 0 ? output->names[name - 1] : 0;
                    if (symbol != 0)
                    {
                        bits[symbol / 64] |= 1ull << (symbol % 64);
                    }
                }
            }
            if (has_wildcards)
            {
                for (uint32_t n = 0; n < foreign->names.count; n += 1)
                {
                    const SymbolId symbol = output->names[n];
                    if (symbol != 0 && ((bits[symbol / 64] >> (symbol % 64)) & 1) == 0 &&
                        foreign_link_pattern_listed(options.dynamic_list, options.dynamic_list_count, foreign->names.bytes[n], foreign->names.length[n]))
                    {
                        bits[symbol / 64] |= 1ull << (symbol % 64);
                    }
                }
            }
            for (uint32_t a = 0; a < output->version_alias_count; a += 1)
            {
                const SymbolId alias = output->version_aliases[a];
                const NameId name_id = alias != 0 ? output->link.symbols.name[alias] : 0;
                if (name_id != 0 && ((bits[alias / 64] >> (alias % 64)) & 1) == 0 &&
                    foreign_link_pattern_listed(options.dynamic_list, options.dynamic_list_count, output->link.names.bytes[name_id], output->link.names.length[name_id]))
                {
                    bits[alias / 64] |= 1ull << (alias % 64);
                }
            }
            output->dynamic.dynamic_list_bits = bits;
            output->dynamic.dynamic_list_words = words;
        }
    }
    return error;
}

// A shared library's ExecutableDynamic, as lld's -shared writes one without a version script: its libraries and
// versions (foreign_link_libraries's), every global, weak and unique definition of default or protected visibility
// exported, in an atom or absolute, in name order (the writer orders .dynsym's exports by .gnu.hash's buckets), at the
// library's own base version, and _init and _fini for DT_INIT and DT_FINI. Its soname is the caller's.
static ForeignLinkError foreign_link_shared_finish(ForeignLink* output, const Foreign* foreign, Arena* arena, ForeignLinkOptions options)
{
    ForeignLinkError error = FOREIGN_LINK_ERROR_NONE;
    const LinkSymbols* symbols = &output->link.symbols;
    SymbolId* exports = BUSTER_ARENA_PUSH_ARRAY(arena, SymbolId,
                                                 (uint64_t)foreign->names.count + 1 + output->version_alias_count + output->dynamic.version_def_count);
    uint32_t count = 0;
    for (uint32_t at = 0; exports != 0 && at < foreign->names.count; at += 1)
    {
        const uint32_t n = (uint32_t)foreign->names.order[at];
        const SymbolId symbol = output->names[n];
        const uint8_t flags = symbols->flags[symbol];
        const uint8_t visibility = flags & BUSTER_LINK_SYMBOL_VISIBILITY;
        const bool defined = symbol != 0 && (symbols->atom[symbol] != 0 || symbols->source[symbol] == BUSTER_LINK_SOURCE_ABSOLUTE);
        const bool global = (flags & BUSTER_LINK_SYMBOL_BINDING) != BUSTER_LINK_SYMBOL_LOCAL;
        const bool kept = foreign_link_export_kept(output, n);
        const bool plain = kept && defined && global && (visibility == BUSTER_LINK_SYMBOL_DEFAULT || visibility == BUSTER_LINK_SYMBOL_PROTECTED) &&
                           (foreign->names.flags[n] & BUSTER_FOREIGN_NAME_VERSIONED_ONLY) == 0;
        count = foreign_link_append_exports(output, exports, count, symbol, plain);
    }
    // Each version node's name stands as an absolute symbol at its own version, as GNU ld emits it.
    for (uint32_t d = 1; exports != 0 && !options.relink && d < output->dynamic.version_def_count; d += 1)
    {
        const String8 name = output->dynamic.version_defs[d].name;
        if (name.length == 0)
        {
            continue;
        }
        const NameId named = link_add_name_hashed(&output->link, (const uint8_t*)name.pointer, (uint32_t)name.length,
                                                  link_hash((const uint8_t*)name.pointer, name.length));
        bool exists = false;
        for (SymbolId existing = 1; !exists && existing < output->link.symbols.count; existing += 1)
        {
            exists = output->link.symbols.name[existing] == named && output->link.symbols.atom[existing] == 0;
        }
        if (named != 0 && !exists)
        {
            const SymbolId symbol = link_add_symbol(&output->link, named, 0, 0, 0,
                                                    BUSTER_LINK_SYMBOL_GLOBAL | BUSTER_LINK_SYMBOL_OBJECT, BUSTER_LINK_SOURCE_ABSOLUTE);
            if (symbol != 0)
            {
                output->link.symbols.version[symbol] = (uint16_t)(d + 1);
                exports[count++] = symbol;
            }
        }
    }
    output->dynamic.exports = exports;
    output->dynamic.export_count = count;
    if (output->dynamic.version_defs != 0 && count != 0)
    {
        uint16_t* versions = BUSTER_ARENA_PUSH_ARRAY(arena, uint16_t, count);
        if (versions == 0)
        {
            error = FOREIGN_LINK_ERROR_MEMORY;
        }
        else
        {
            for (uint32_t e = 0; e < count; e += 1)
            {
                versions[e] = output->link.symbols.version[exports[e]];
            }
            output->dynamic.export_versions = versions;
        }
    }
    if (error == FOREIGN_LINK_ERROR_NONE)
    {
        output->dynamic.init = foreign_link_named(output, foreign, "_init");
        output->dynamic.fini = foreign_link_named(output, foreign, "_fini");
        output->dynamic.shared = true;
        foreign_link_version_mark_weak(output);
        error = exports != 0 ? FOREIGN_LINK_ERROR_NONE : FOREIGN_LINK_ERROR_MEMORY;
    }
    if (error == FOREIGN_LINK_ERROR_NONE && !options.relink &&
        (options.has_dynamic_list || (output->dynamic.symbolic != 0 && options.dynamic_list_count != 0)))
    {
        error = foreign_link_shared_dynamic_list(output, foreign, arena, options);
    }
    return error;
}

#include <buster/linker/debug.c>

// Whether a definition of `base` at a version is exported, by the patterns of that version's node alone, as GNU ld decides
// it: unless they make the name local. Another node's `local: *` is about names without a version.
static bool foreign_link_version_kept(const ForeignLink* output, uint16_t version, const String8* base)
{
    const uint32_t node = (uint32_t)version - 2;
    bool result = true;
    if (version >= 2 && node < output->version_node_count)
    {
        const ForeignVersionNode* own = &output->version_nodes[node];
        const uint8_t* name = (const uint8_t*)base->pointer;
        const uint32_t length = (uint32_t)base->length;
        result = foreign_link_pattern_listed(own->globals, own->global_count, name, length) || !foreign_link_pattern_listed(own->locals, own->local_count, name, length);
    }
    return result;
}

// The name, plus 1, of the plain definition that `.symver name,name@VERSION` leaves beside the hidden version it makes, at the
// same place of the same object, or 0. GNU ld, lld and mold take the two for one. Not where it is the default version's too.
static uint32_t foreign_link_version_twin(const Foreign* foreign, const ForeignSymver* records, uint32_t count, const ForeignSymver* record, const Elf64_Sym* defined)
{
    const uint8_t* base = (const uint8_t*)record->base.pointer;
    const uint32_t length = (uint32_t)record->base.length;
    const uint32_t plain = record->hidden ? foreign_find_name(foreign, base, length, link_hash(base, length)) : 0;
    const ForeignWinnerMeta winner = plain != 0 ? foreign->names.winner[plain - 1] : (ForeignWinnerMeta){ 0 };
    uint32_t defined_section = 0;
    const bool defined_indexed = foreign_link_symbol_section(&foreign->objects[record->object].symbols, record->symbol, defined, &defined_section);
    bool same = plain != 0 && defined_indexed && winner.object == record->object && winner.section == defined_section && winner.value == defined->st_value;
    for (uint32_t e = 0; same && e < count; e += 1)
    {
        if (!records[e].hidden && foreign_link_same_text(&records[e].base, &record->base))
        {
            const Elf64_Sym other = import_symbol(&foreign->objects[records[e].object].symbols, records[e].symbol);
            uint32_t other_section = 0;
            const bool other_indexed = foreign_link_symbol_section(&foreign->objects[records[e].object].symbols, records[e].symbol, &other, &other_section);
            same = records[e].object != record->object || !other_indexed || other_section != defined_section || other.st_value != defined->st_value;
        }
    }
    return same ? plain : 0;
}

static void foreign_link_show_symbol(Link* link, SymbolId symbol, uint8_t visibility)
{
    link->symbols.flags[symbol] = (uint8_t)((link->symbols.flags[symbol] & ~BUSTER_LINK_SYMBOL_VISIBILITY) | visibility << BUSTER_LINK_SYMBOL_VISIBILITY_SHIFT);
}

// One .symver definition's export, at its version (`version`, with the bit of a hidden one): the symbol of its name, or
// where that stands elsewhere or has another version from the script, a second symbol of the name at the definition's place.
static void foreign_link_version_alias(ForeignLinkBuild* build, const ForeignSymver* records, uint32_t count, const ForeignSymver* record, uint16_t version, SymbolId* aliases,
                                       SymbolId* alias_for)
{
    ForeignLink* output = build->output;
    const Foreign* foreign = build->foreign;
    const ForeignNames* names = &foreign->names;
    Link* link = &output->link;
    const uint32_t name = record->name - 1;
    const SymbolId canonical = output->names[name];
    // The alias stands at the @ definition's own place, which may differ from the canonical winner's; but at that one's where
    // the name's strong definition overrides a weak default version, so that all callers reach the same.
    const ForeignObject* definer = &foreign->objects[record->object];
    const Elf64_Sym defined = import_symbol(&definer->symbols, record->symbol);
    const bool overridden = !record->hidden && !record->strong && names->resolution[name] == FOREIGN_RESOLUTION_STRONG;
    uint32_t defined_section = 0;
    const bool defined_indexed = foreign_link_symbol_section(&definer->symbols, record->symbol, &defined, &defined_section);
    const bool defined_is_section = defined_indexed && (defined_section & BUSTER_FOREIGN_SECTION_RESERVED) == 0 && defined_section != SHN_UNDEF &&
                                    defined_section < definer->elf.section_count;
    const bool defined_is_abs = defined_indexed && defined_section == BUSTER_FOREIGN_SECTION_ABS;
    const AtomId own = defined_is_section ? output->objects[record->object].section_atoms[defined_section] : 0;
    const AtomId atom = overridden ? link->symbols.atom[canonical] : own;
    const uint8_t own_source = defined_is_abs ? BUSTER_LINK_SOURCE_ABSOLUTE : BUSTER_LINK_SOURCE_FOREIGN_OBJECT;
    const uint8_t source = overridden ? link->symbols.source[canonical] : (own != 0 || defined_is_abs) ? own_source : link->symbols.source[canonical];
    const uint64_t value = overridden ? link->symbols.value[canonical] : defined.st_value;
    const uint64_t size = overridden ? link->symbols.size[canonical] : defined.st_size;
    // The default version's definition stands for the bare name (foreign_win_versioned), and a hidden one for a name of its
    // own, so the name's own symbol is its export: a reference to the name is then to an export, and .symtab has the name
    // once. A name that is also defined without a version, and has another from the script, keeps both, as GNU ld has it.
    const bool versioned_only = (names->flags[name] & BUSTER_FOREIGN_NAME_VERSIONED_ONLY) != 0;
    const uint16_t scripted = versioned_only || record->hidden ? 0 : link->symbols.version[canonical];
    // So is a plain definition's symbol the default version's beside it, and a hidden version's in the same place.
    const bool place = source == link->symbols.source[canonical] && atom == link->symbols.atom[canonical] && value == link->symbols.value[canonical];
    const bool stands = (place || (!record->hidden && !versioned_only)) && (scripted == 0 || scripted == (version & 0x7fff));
    const uint32_t twin = build->kind == RUNTIME_KIND_SHARED ? foreign_link_version_twin(foreign, records, count, record, &defined) : 0;
    const uint32_t shown = twin != 0 && output->names[twin - 1] != 0 ? twin - 1 : name;
    const SymbolId holder = output->names[shown];
    const bool kept = foreign_link_version_kept(output, version & 0x7fff, &record->base) && !(build->kind == RUNTIME_KIND_SHARED && foreign_link_excluded(foreign, output, record->object));
    const uint8_t visibility = kept ? names->visibility[shown] : STV_HIDDEN;
    // A plain definition elsewhere can't have the version from the script, too: it isn't exported then, as with GNU ld and mold.
    const uint32_t plain = record->hidden && shown == name ? foreign_find_name(foreign, (const uint8_t*)record->base.pointer, (uint32_t)record->base.length, link_hash((const uint8_t*)record->base.pointer, record->base.length)) : 0;
    const SymbolId rival = plain != 0 ? output->names[plain - 1] : 0;
    if (rival != 0 && link->symbols.version[rival] == (version & 0x7fff) && (names->flags[plain - 1] & BUSTER_FOREIGN_NAME_VERSIONED_ONLY) == 0)
    {
        foreign_link_show_symbol(link, rival, STV_HIDDEN);
        link->symbols.version[rival] = 0;
    }
    SymbolId symbol = holder;
    if (!stands && shown == name)
    {
        symbol = link_add_symbol(link, link->symbols.name[canonical], atom, value, size, link->symbols.flags[canonical], source);
        link->symbols.version[canonical] = !record->hidden && link->symbols.version[canonical] == 0 ? version : link->symbols.version[canonical];
    }
    else if (shown != name)
    {
        // Calls to the plain name reach the export through it, as with GNU ld and lld.
        foreign_link_show_symbol(link, canonical, STV_HIDDEN);
    }
    if (symbol == 0)
    {
        build->result.error = FOREIGN_LINK_ERROR_MEMORY;
    }
    else
    {
        link->symbols.version[symbol] = version;
        foreign_link_show_symbol(link, symbol, visibility);
        if (visibility == STV_DEFAULT || visibility == STV_PROTECTED)
        {
            aliases[output->version_alias_count] = symbol;
            alias_for[output->version_alias_count] = holder;
            output->version_alias_count += 1;
        }
    }
}

// The exports of the .symver definitions (#5025), each defined name@VER and name@@VER of a regular object at its version.
// Dynamic outputs only: a partial link's keeps the names as they are (relink_whole_names).
static void foreign_link_version_aliases(ForeignLinkBuild* build)
{
    ForeignLink* output = build->output;
    const Foreign* foreign = build->foreign;
    const bool wanted = !output->version_aliases_created && build->result.error == FOREIGN_LINK_ERROR_NONE && !build->options.relink &&
                        (build->kind == RUNTIME_KIND_SHARED || runtime_kind_is_dynamic_executable(build->kind) || build->kind == RUNTIME_KIND_STATIC_PIE);
    output->version_aliases_created = true;
    const uint32_t total = wanted ? foreign_link_symver_scan(foreign, 0) : 0;
    if (total != 0)
    {
        const uint64_t words = (uint64_t)output->link.symbols.count / 64 + 1;
        ForeignSymver* records = BUSTER_ARENA_PUSH_ARRAY(build->arena, ForeignSymver, total);
        SymbolId* aliases = BUSTER_ARENA_PUSH_ARRAY(build->arena, SymbolId, total);
        SymbolId* alias_for = BUSTER_ARENA_PUSH_ARRAY(build->arena, SymbolId, total);
        uint64_t* aliased = BUSTER_ARENA_PUSH_ARRAY(build->arena, uint64_t, words);
        if (records == 0 || aliases == 0 || alias_for == 0 || aliased == 0)
        {
            build->result.error = FOREIGN_LINK_ERROR_MEMORY;
        }
        else
        {
            const uint32_t count = foreign_link_symver_scan(foreign, records);
            if (build->kind == RUNTIME_KIND_SHARED)
            {
                foreign_link_symver_join(records, count);
            }
            memset(aliased, 0, words * sizeof(uint64_t));
            // The hidden versions first: a plain name that is one's is then not taken for the default version's.
            for (uint32_t turn = 0; turn < 2 * count && build->result.error == FOREIGN_LINK_ERROR_NONE; turn += 1)
            {
                const ForeignSymver* record = &records[turn % count];
                const bool now = record->hidden == (turn < count);
                // A version is exported once, its default one before a hidden one. A weak default version gives way to another
                // strong one, as with lld and mold: a name has one default version.
                bool beside = false;
                for (uint32_t e = 0; now && !beside && e < count; e += 1)
                {
                    const bool rival = !records[e].hidden && foreign_link_same_text(&records[e].base, &record->base);
                    beside = rival && (record->hidden ? foreign_link_same_text(&records[e].version, &record->version) : !record->strong && records[e].strong);
                }
                uint16_t version = 0;
                for (uint32_t d = 0; now && d < output->dynamic.version_def_count; d += 1)
                {
                    version = foreign_link_same_text(&output->dynamic.version_defs[d].name, &record->version) ? (uint16_t)(d + 1) : version;
                }
                const SymbolId symbol = output->names[record->name - 1];
                if (now && symbol != 0 && !beside && version != 0)
                {
                    foreign_link_version_alias(build, records, count, record, (uint16_t)(version | (record->hidden ? 0x8000u : 0)), aliases, alias_for);
                }
                else if (now && beside && record->hidden && symbol != 0)
                {
                    // Without an export of its own the hidden one's references bind here.
                    foreign_link_show_symbol(&output->link, symbol, STV_HIDDEN);
                }
            }
            for (uint32_t a = 0; a < output->version_alias_count; a += 1)
            {
                aliased[alias_for[a] / 64] |= 1ull << (alias_for[a] % 64);
            }
            output->version_aliases = aliases;
            output->version_alias_for = alias_for;
            output->version_aliased = aliased;
        }
    }
}

// The step after the check: a dynamic PIE's exports, a shared library's or a static executable's inputs for the writer.
static void foreign_link_build_finish(ForeignLinkBuild* build)
{
    foreign_link_version_aliases(build);
    if (build->result.error == FOREIGN_LINK_ERROR_NONE && runtime_kind_is_dynamic_executable(build->kind))
    {
        build->result.error = foreign_link_dynamic_finish(build->output, build->foreign, build->arena, build->options, build->kind == RUNTIME_KIND_NO_PIE);
        // -no-pie's: an ET_EXEC at a fixed address, with a dynamic PIE's dynamic metadata (#1503).
        build->output->dynamic.position_dependent = build->kind == RUNTIME_KIND_NO_PIE;
    }
    else if (build->result.error == FOREIGN_LINK_ERROR_NONE && build->kind == RUNTIME_KIND_SHARED)
    {
        build->result.error = foreign_link_shared_finish(build->output, build->foreign, build->arena, build->options);
    }
    else if (build->result.error == FOREIGN_LINK_ERROR_NONE)
    {
        build->result.error = foreign_link_static_finish(build->output, build->foreign, build->kind, build->arena, build->options);
    }
}

// The last step: the debug sections, unless the output leaves them out; and the scratch given back.
static void foreign_link_build_debug(ForeignLinkBuild* build)
{
    if (build->result.error == FOREIGN_LINK_ERROR_NONE && !build->options.strip_debug)
    {
        build->result = foreign_debug_build(build->output, build->foreign, build->order, !build->options.concatenate_debug_strings, build->arena);
        if (build->result.error != FOREIGN_LINK_ERROR_NONE && build->result.object != 0)
        {
            // The debug failure's place is its section by name (#5037); it has no offset within it to print.
            foreign_link_describe_relocation_failure(&build->result, build->output, build->foreign, build->result.object);
            build->result.place_offset = 0;
        }
    }
    scratch_end(build->scratch);
}

// Whether the scripted layout is to give `name` its value from a PROVIDE: nothing else defines it, no object, --defsym,
// plain assignment of the script or assignment of an implicit script (foreign_link_decide_name's order).
static bool foreign_link_script_provides(const ForeignLink* output, const Foreign* foreign, String8 name, uint8_t resolution)
{
    bool result = resolution != FOREIGN_RESOLUTION_STRONG && resolution != FOREIGN_RESOLUTION_WEAK && resolution != FOREIGN_RESOLUTION_COMMON &&
                  !linker_script_defines(output->script, name) && foreign_link_defsym_of(output, name) == output->defsym_count;
    for (uint32_t a = 0; result && a < foreign->script_assignment_count; a += 1)
    {
        const String8 assigned = foreign->script_assignments[a].name;
        result = assigned.length != name.length || memcmp(assigned.pointer, name.pointer, name.length) != 0;
    }
    return result;
}

// The names that the scripted layout may define, undefined until it does (executable_script_define), where
// foreign_link_decide_name decided them:
// - a PROVIDE's, decided absolute at 0, which a definition of 0 looks like, though that one comes before the PROVIDE;
// - a __start_ or __stop_ name of the bounds plan. The script may discard the input's section or rename it, and then
//   nothing defines the name (executable_script_bounds), so one with weak references alone is weak again. The plan
//   itself went with the conversion's scratch arena: the names' resolutions, 64 at a time, and their spellings say which.
static __attribute__((noinline)) void foreign_link_script_names(ForeignLink* output, const Foreign* foreign)
{
    const ForeignNames* names = &foreign->names;
    LinkSymbols* symbols = &output->link.symbols;
    for (uint32_t i = 0; i < output->script->provided_count; i += 1)
    {
        const String8 name = output->script->provided[i];
        const uint32_t id = foreign_link_name_id(foreign, name);
        const SymbolId symbol = id != 0 ? output->names[id - 1] : 0;
        if (symbol != 0 && symbols->source[symbol] == BUSTER_LINK_SOURCE_ABSOLUTE && foreign_link_script_provides(output, foreign, name, names->resolution[id - 1]))
        {
            symbols->source[symbol] = BUSTER_LINK_SOURCE_NONE;
        }
    }
    for (uint64_t first = 0; first < names->count; first += 64)
    {
        const uint32_t count = names->count - first < 64 ? (uint32_t)(names->count - first) : 64;
        const __mmask64 lanes = _bzhi_u64(~0ull, count);
        const __m512i resolutions = _mm512_maskz_loadu_epi8(lanes, names->resolution + first);
        const uint64_t weak = _mm512_mask_cmpeq_epi8_mask(lanes, resolutions, _mm512_set1_epi8(FOREIGN_RESOLUTION_WEAK_UNDEFINED));
        const uint64_t strong = _mm512_mask_cmpeq_epi8_mask(lanes, resolutions, _mm512_set1_epi8(FOREIGN_RESOLUTION_UNDEFINED));
        for (uint64_t undefined = weak | strong; undefined != 0; undefined &= undefined - 1)
        {
            const uint32_t at = (uint32_t)__builtin_ctzll(undefined);
            const uint32_t name = (uint32_t)first + at;
            const SymbolId symbol = output->names[name];
            const uint8_t source = symbol != 0 ? symbols->source[symbol] : BUSTER_LINK_SOURCE_ABSOLUTE;
            if ((source == BUSTER_LINK_SOURCE_NONE || source == BUSTER_LINK_SOURCE_LINKER) &&
                foreign_link_bound_suffix(names, name, NULL).length != 0)
            {
                symbols->source[symbol] = BUSTER_LINK_SOURCE_NONE;
                if ((weak >> at & 1) != 0)
                {
                    const uint8_t type = symbols->flags[symbol] & BUSTER_LINK_SYMBOL_TYPE;
                    symbols->flags[symbol] = (uint8_t)(type | BUSTER_LINK_SYMBOL_WEAK | names->visibility[name] << BUSTER_LINK_SYMBOL_VISIBILITY_SHIFT);
                }
            }
        }
    }
}

#include <buster/linker/convert_lanes.c>

// Match a linker-script-defined symbol name against --version-script options directly (used for script-only
// symbols created after conversion, independent of the conversion-time version-script cache).
static void foreign_link_script_weigh_options(const String8* patterns, uint32_t count, bool global, uint32_t node, const uint8_t* name, uint32_t length,
                                              bool* matched, bool* out_global, uint32_t* out_node, uint32_t* best)
{
    for (uint32_t i = 0; i < count; i += 1)
    {
        if (foreign_link_pattern_match(name, length, &patterns[i]))
        {
            const String8 pattern = patterns[i];
            uint32_t specificity = 2;
            for (uint64_t at = 0; at < pattern.length; at += 1)
            {
                const char byte = pattern.pointer[at];
                const bool escaped = byte == '[' && at + 2 < pattern.length && pattern.pointer[at + 2] == ']' &&
                                     (pattern.pointer[at + 1] == '*' || pattern.pointer[at + 1] == '?' || pattern.pointer[at + 1] == '[');
                specificity = !escaped && (byte == '*' || byte == '?' || byte == '[') ? 1 : specificity;
                at += escaped ? 2 : 0;
            }
            specificity = pattern.length == 1 && pattern.pointer[0] == '*' ? 0 : specificity;
            const uint32_t rank = specificity == 2 ? 5 : specificity == 1 ? (global ? 4 : 3) : 1;
            const bool beside = rank == 1 && !global && *out_global && *out_node == node;
            if (rank > *best || (rank == *best && rank != 5 && !beside))
            {
                *best = rank;
                *matched = true;
                *out_global = global;
                *out_node = node;
            }
        }
    }
}

static bool foreign_link_script_decide_options(const ForeignLinkOptions* options, const uint8_t* name, uint32_t length, bool* out_global, uint32_t* out_node)
{
    bool matched = false;
    *out_global = false;
    *out_node = UINT32_MAX;
    uint32_t best = 0;
    for (uint32_t node = 0; node < options->version_node_count; node += 1)
    {
        const ForeignVersionNode* version_node = &options->version_nodes[node];
        foreign_link_script_weigh_options(version_node->globals, version_node->global_count, true, node, name, length, &matched, out_global, out_node, &best);
        foreign_link_script_weigh_options(version_node->locals, version_node->local_count, false, node, name, length, &matched, out_global, out_node, &best);
    }
    if (best == 0)
    {
        foreign_link_script_weigh_options(options->version_globals, options->version_global_count, true, UINT32_MAX, name, length, &matched, out_global, out_node,
                                          &best);
        foreign_link_script_weigh_options(options->version_locals, options->version_local_count, false, UINT32_MAX, name, length, &matched, out_global, out_node,
                                          &best);
    }
    return matched;
}

// One conversion. With *orphans it prunes the frames that hold an orphan too; without, it fails and sets *orphans when
// it finds one, for the caller to convert again.
static ForeignLinkResult foreign_link_build_once(ForeignLink* output, const Foreign* foreign, Arena* arena, Arena* name_arena, RuntimeKind kind, String8 interpreter, bool defer_undefined,
                                                 ForeignLinkOptions options, bool* orphans)
{
    ForeignLinkBuild build = {
        .output = output,
        .foreign = foreign,
        .arena = arena,
        .name_arena = name_arena,
        .kind = kind,
        .interpreter = interpreter,
        .defer_undefined = defer_undefined || options.relink,
        .defer_copies = defer_undefined && !options.relink && runtime_kind_is_dynamic_executable(kind),
        .options = options,
        .prune_orphans = *orphans,
        .start = foreign_now(),
    };
    if (foreign->lanes > 1)
    {
        foreign_link_build_lanes(&build, foreign->lanes);
    }
    else
    {
        foreign_link_build_begin(&build);
        build.ends[FOREIGN_LINK_PHASE_SECTIONS] = foreign_now();
        const SymbolId global_sym_begin = output->link.symbols.count;
        ForeignUntypedUndefs untyped = { .min_sym = UINT32_MAX };
        if (build.result.error == FOREIGN_LINK_ERROR_NONE)
        {
            build.result = foreign_link_names(output, foreign, build.required, &build.bounds, kind, build.defer_undefined, &untyped);
        }
        build.ends[FOREIGN_LINK_PHASE_NAMES] = foreign_now();
        for (uint32_t id = 1; build.result.error == FOREIGN_LINK_ERROR_NONE && id < foreign->object_count; id += 1)
        {
            foreign_link_map_object(output, foreign, id, 0, &untyped);
        }
        build.ends[FOREIGN_LINK_PHASE_MAPS] = foreign_now();
        foreign_link_build_middle(&build);
        build.ends[FOREIGN_LINK_PHASE_UNWIND] = foreign_now();
        uint32_t* special_bits = 0;
        uint32_t* shared_func_bits = 0;
        uint32_t* copied = 0;
        SymbolId min_local_special = UINT32_MAX;
        SymbolId max_local_special = 0;
        SymbolId min_global_special = UINT32_MAX;
        SymbolId max_global_special = 0;
        bool all_checked = false;
        uint64_t imported_entries = 0;
        if (build.result.error == FOREIGN_LINK_ERROR_NONE)
        {
            const uint64_t bound_entries = foreign_link_bound_relocation_entries(output, foreign, &build.bounds);
            uint64_t exact_entries = bound_entries;
            for (uint32_t id = 1; id < foreign->object_count; id += 1)
            {
                const ForeignObject* input = &foreign->objects[id];
                const ImportObject* object = &output->objects[id];
                for (uint32_t r = 0; input->library == 0 && r < input->relocation_count; r += 1)
                {
                    const uint32_t target = input->reloc_targets[r];
                    const AtomId atom = target < input->elf.section_count ? object->section_atoms[target] : 0;
                    if (atom != 0 && output->link.atoms.unit[atom] != BUSTER_LINK_UNIT_SHARED)
                    {
                        if (output->unwind != 0 && foreign_link_unwind(output, id, target) != 0)
                        {
                            const Elf64_Shdr header = import_section_header(&input->elf, input->relocations[r]);
                            exact_entries += foreign_link_relocation_bytes(output, input, id, &header).length / sizeof(Elf64_Rela);
                        }
                        else
                        {
                            exact_entries += input->reloc_sizes[r] / sizeof(Elf64_Rela);
                        }
                    }
                }
            }
            imported_entries = exact_entries - bound_entries;
            if (exact_entries >= UINT32_MAX)
            {
                build.result.error = FOREIGN_LINK_ERROR_CAPACITY;
            }
            else if (!link_reserve_fixups(&output->link, arena, (uint32_t)exact_entries, (uint32_t)exact_entries, build.options.relink || build.options.emit_relocs))
            {
                build.result.error = FOREIGN_LINK_ERROR_MEMORY;
            }
            else
            {
                const uint64_t qwords = ((uint64_t)output->link.symbols.count + 63) / 64;
                const uint64_t words = qwords * 2;
                special_bits = BUSTER_ARENA_PUSH_ARRAY(build.scratch.arena, uint32_t, words);
                shared_func_bits = special_bits != 0 ? BUSTER_ARENA_PUSH_ARRAY(build.scratch.arena, uint32_t, words) : 0;
                const bool need_copied = runtime_kind_is_dynamic_executable(kind) && build.has_shared_names;
                copied = need_copied && shared_func_bits != 0 ? BUSTER_ARENA_PUSH_ARRAY(build.scratch.arena, uint32_t, words) : 0;
                if (special_bits == 0 || shared_func_bits == 0 || (need_copied && copied == 0))
                {
                    build.result.error = FOREIGN_LINK_ERROR_MEMORY;
                    special_bits = 0;
                    shared_func_bits = 0;
                    copied = 0;
                }
                else
                {
                    if (copied != 0)
                    {
                        memset(copied, 0, words * sizeof(*copied));
                    }
                    bool globals_nonlocal = true;
                    const LinkError sym_err = link_check_symbols_and_mark_special(&output->link, special_bits, shared_func_bits, 0, qwords, global_sym_begin,
                                                                                  &globals_nonlocal, &min_local_special, &max_local_special,
                                                                                  &min_global_special, &max_global_special);
                    all_checked = sym_err == LINK_ERROR_NONE && globals_nonlocal && link_groups_valid(&output->link) &&
                                  link_check_priorities(&output->link) == LINK_ERROR_NONE;
                }
            }
        }
        const SymbolId min_special_sym = min_local_special < min_global_special ? min_local_special : min_global_special;
        const SymbolId max_special_sym = max_local_special > max_global_special ? max_local_special : max_global_special;
        const ImportFixupCheck check = {
            .special_bits = special_bits,
            .shared_func_bits = shared_func_bits,
            .sym_flags = output->link.symbols.flags,
            .sym_source = output->link.symbols.source,
            .copied = copied,
            .word_classes = foreign_link_word_classes(output, kind, copied),
            .min_special_sym = min_special_sym,
            .max_special_sym = max_special_sym,
            .min_local_special = min_local_special,
            .max_local_special = max_local_special,
            .min_global_special = min_global_special,
            .max_global_special = max_global_special,
            .obj_special_count = 9,
            .atomic_copied = false,
        };
        const ImportFixupCheck* active_check = special_bits != 0 ? &check : 0;
        ImportFixupCheck cached_check = check;
        const FixupId first_fixup = output->link.fixups.count;
        for (uint32_t id = 1; build.result.error == FOREIGN_LINK_ERROR_NONE && id < foreign->object_count; id += 1)
        {
            if (foreign->objects[id].library == 0)
            {
                const ImportFixupCheck* obj_check = active_check;
                if (active_check != 0)
                {
                    import_fixup_check_for_object(active_check, output->objects[id].symbols, foreign->objects[id].first_global,
                                                  foreign->objects[id].symbols.count, &cached_check);
                    obj_check = &cached_check;
                }
                bool obj_checked = false;
                build.result.import = foreign_link_relocations_checked(output, foreign, id, obj_check, &obj_checked, arena);
                build.result.error = build.result.import.error != IMPORT_ERROR_NONE ? FOREIGN_LINK_ERROR_IMPORT : FOREIGN_LINK_ERROR_NONE;
                build.result.object = build.result.error != FOREIGN_LINK_ERROR_NONE ? id : 0;
                if (build.result.error != FOREIGN_LINK_ERROR_NONE)
                {
                    foreign_link_describe_relocation_failure(&build.result, output, foreign, id);
                }
                all_checked = all_checked && obj_checked;
            }
        }
        output->has_none = build.result.error == FOREIGN_LINK_ERROR_NONE && output->link.fixups.count - first_fixup != imported_entries;
        if (output->has_none && foreign_link_find_orphans(&build))
        {
            build.result.error = FOREIGN_LINK_ERROR_INPUT;
        }
        // Legacy .ctors/.dtors entries reverse once their fixups exist (#5028).
        for (uint32_t id = 1; build.result.error == FOREIGN_LINK_ERROR_NONE && id < foreign->object_count; id += 1)
        {
            if (foreign->objects[id].library == 0 && (foreign->objects[id].rare & BUSTER_FOREIGN_RARE_REVERSED) != 0)
            {
                build.result.import = foreign_link_reverse_ctors(output, foreign, &foreign->objects[id], id, arena);
                build.result.error = build.result.import.error != IMPORT_ERROR_NONE ? FOREIGN_LINK_ERROR_IMPORT : FOREIGN_LINK_ERROR_NONE;
                build.result.object = build.result.error != FOREIGN_LINK_ERROR_NONE ? id : 0;
            }
        }
        build.ends[FOREIGN_LINK_PHASE_RELOCATIONS] = foreign_now();
        const FixupId pre_bounds_fixups = output->link.fixups.count;
        const SymbolId pre_copy_symbols = output->link.symbols.count;
        foreign_link_build_end_before_copies(&build);
        all_checked = all_checked &&
                      (build.result.error != FOREIGN_LINK_ERROR_NONE || output->link.fixups.count == pre_bounds_fixups ||
                       foreign_link_check_bound_fixups(&output->link, &build.bounds, pre_bounds_fixups, copied,
                                                       foreign_link_word_classes(output, kind, copied) != 0));
        if (build.result.error == FOREIGN_LINK_ERROR_NONE && !build.defer_copies && runtime_kind_is_dynamic_executable(kind))
        {
            if (all_checked)
            {
                const uint64_t marked = copied != 0 ? foreign_link_mark_copies_count(&output->link, copied) : 0;
                build.result = foreign_link_copies_marked(output, foreign, arena, build.scratch.arena, copied, marked, kind == RUNTIME_KIND_NO_PIE);
            }
            else
            {
                build.result = foreign_link_copies(output, foreign, arena, build.has_shared_names, kind);
            }
        }
        foreign_link_build_end_after_copies(&build);
        build.ends[FOREIGN_LINK_PHASE_COPIES] = foreign_now();
        if (all_checked)
        {
            const Link* link = &output->link;
            bool post_ok = link_groups_valid(link) && link_check_priorities(link) == LINK_ERROR_NONE;
            for (SymbolId s = pre_copy_symbols; post_ok && s < link->symbols.count; s += 1)
            {
                post_ok = link_check_symbol(link, s);
            }
            for (uint32_t c = 0; post_ok && c < output->copy_count; c += 1)
            {
                post_ok = link_check_symbol(link, output->copies[c]);
            }
            for (uint32_t c = 0; post_ok && c < output->copy_export_count; c += 1)
            {
                post_ok = link_check_symbol(link, output->copy_exports[c]);
            }
            all_checked = post_ok;
        }
        if (build.result.error == FOREIGN_LINK_ERROR_NONE && !all_checked && !build.defer_copies && link_check(&output->link) != LINK_ERROR_NONE)
        {
            build.result.error = FOREIGN_LINK_ERROR_LINK;
        }
        build.ends[FOREIGN_LINK_PHASE_CHECK] = foreign_now();
        foreign_link_build_finish(&build);
        build.ends[FOREIGN_LINK_PHASE_EXPORTS] = foreign_now();
        foreign_link_build_debug(&build);
        build.ends[FOREIGN_LINK_PHASE_DEBUG] = foreign_now();
    }
    if (build.result.error == FOREIGN_LINK_ERROR_NONE && output->script != NULL)
    {
        foreign_link_script_names(output, foreign);
        // A scripted layout places atoms by their input section names, which the fixed layout never names.
        for (uint32_t id = 1; id < foreign->object_count; id += 1)
        {
            const ForeignObject* input = &foreign->objects[id];
            const ImportObject* object = &output->objects[id];
            for (uint32_t s = 1; s < input->elf.section_count; s += 1)
            {
                const AtomId atom = object->section_atoms[s];
                const Elf64_Shdr header = import_section_header(&input->elf, s);
                String8 name = { 0 };
                if (atom != 0)
                {
                    if (import_section_name(&input->elf, &header, &name))
                    {
                        (void)link_set_atom_section(&output->link, atom, name);
                    }
                }
                else if (import_section_name(&input->elf, &header, &name) && linker_script_matches_name(output->script, name) &&
                         header.sh_type == SHT_NOTE && (header.sh_flags & SHF_ALLOC) != 0)
                {
                    // Import drops notes and .comment (no class for them in the fixed layout); a script that
                    // names them gets their atoms here, with no fixups (notes and comments carry none).
                    uint8_t alignment = 0;
                    while (alignment < 32 && (1ull << alignment) < header.sh_addralign)
                    {
                        alignment += 1;
                    }
                    uint8_t* bytes = header.sh_type == SHT_NOBITS ? NULL : (uint8_t*)input->elf.bytes.pointer + header.sh_offset;
                    const AtomId created = link_add_atom(&output->link, header.sh_type == SHT_NOTE ? BUSTER_LINK_CLASS_RODATA : BUSTER_LINK_CLASS_NONE,
                                                         alignment, header.sh_size, bytes, id);
                    if (created != 0)
                    {
                        output->objects[id].section_atoms[s] = created;
                        output->link.atoms.type[created] = header.sh_type;
                        output->link.atoms.entsize[created] = header.sh_entsize;
                        output->link.atoms.flags[created] = header.sh_flags;
                        (void)link_set_atom_section(&output->link, created, name);
                    }
                }
            }
        }
        // Script-only assignment names (in no input): absolute placeholders the layout values, as GNU ld emits
        // every script-defined name in the output symbol table. PROVIDED names unreferenced stay absent, as
        // GNU ld leaves an unreferenced PROVIDE undefined and unevaluated. Deduplicate and check existing
        // atom-less symbols in one O(script_names + symbols) pass via a small hash table in scratch.
        const uint32_t script_names = output->script->defined_count;
        Scratch script_scratch = scratch_begin(arena);
        SymbolId* const script_added = kind == RUNTIME_KIND_SHARED && !options.relink && script_names != 0
                                           ? BUSTER_ARENA_PUSH_ARRAY(script_scratch.arena, SymbolId, script_names)
                                           : 0;
        uint32_t script_added_count = 0;
        if (kind == RUNTIME_KIND_SHARED && !options.relink && script_names != 0 && script_added == 0)
        {
            build.result.error = FOREIGN_LINK_ERROR_MEMORY;
        }
        if (build.result.error == FOREIGN_LINK_ERROR_NONE && script_names != 0)
        {
            uint64_t table_cap = 16;
            while (table_cap < (uint64_t)script_names * 2 && table_cap < (1ull << 30))
            {
                table_cap *= 2;
            }
            typedef struct ForeignScriptUnique ForeignScriptUnique;
            struct ForeignScriptUnique
            {
                String8 name;
                uint64_t hash;
                bool exists;
            };
            ForeignScriptUnique* const unique = BUSTER_ARENA_PUSH_ARRAY(script_scratch.arena, ForeignScriptUnique, script_names);
            uint32_t* const slots = BUSTER_ARENA_PUSH_ARRAY(script_scratch.arena, uint32_t, table_cap);
            if (unique == 0 || slots == 0)
            {
                build.result.error = FOREIGN_LINK_ERROR_MEMORY;
            }
            else
            {
                memset(slots, 0, table_cap * sizeof(uint32_t));
                const uint64_t mask = table_cap - 1;
                uint32_t unique_count = 0;
                for (uint32_t i = 0; i < script_names; i += 1)
                {
                    const String8 name = output->script->defined[i];
                    if (name.length == 0 || foreign_link_name_id(foreign, name) != 0)
                    {
                        continue;
                    }
                    const uint64_t hash = link_hash((const uint8_t*)name.pointer, name.length);
                    uint64_t slot = hash & mask;
                    bool dup = false;
                    while (slots[slot] != 0)
                    {
                        const uint32_t idx = slots[slot] - 1;
                        if (unique[idx].hash == hash && unique[idx].name.length == name.length &&
                            memcmp(unique[idx].name.pointer, name.pointer, name.length) == 0)
                        {
                            dup = true;
                            break;
                        }
                        slot = (slot + 1) & mask;
                    }
                    if (!dup)
                    {
                        unique[unique_count].name = name;
                        unique[unique_count].hash = hash;
                        unique[unique_count].exists = false;
                        slots[slot] = unique_count + 1;
                        unique_count += 1;
                    }
                }
                if (unique_count != 0)
                {
                    for (SymbolId s = 1; s < output->link.symbols.count; s += 1)
                    {
                        if (output->link.symbols.atom[s] != 0 ||
                            (output->link.symbols.flags[s] & BUSTER_LINK_SYMBOL_BINDING) == BUSTER_LINK_SYMBOL_LOCAL)
                        {
                            continue;
                        }
                        const NameId sym_name = output->link.symbols.name[s];
                        if (sym_name == 0)
                        {
                            continue;
                        }
                        const uint64_t hash = output->link.names.hash[sym_name];
                        const uint32_t len = output->link.names.length[sym_name];
                        const uint8_t* const bytes = output->link.names.bytes[sym_name];
                        uint64_t slot = hash & mask;
                        while (slots[slot] != 0)
                        {
                            const uint32_t idx = slots[slot] - 1;
                            if (unique[idx].hash == hash && unique[idx].name.length == len &&
                                memcmp(unique[idx].name.pointer, bytes, len) == 0)
                            {
                                unique[idx].exists = true;
                                break;
                            }
                            slot = (slot + 1) & mask;
                        }
                    }
                    for (uint32_t u = 0; build.result.error == FOREIGN_LINK_ERROR_NONE && u < unique_count; u += 1)
                    {
                        if (unique[u].exists)
                        {
                            continue;
                        }
                        const NameId named = link_add_name_hashed(&output->link, (const uint8_t*)unique[u].name.pointer,
                                                                  (uint32_t)unique[u].name.length, unique[u].hash);
                        const SymbolId added = named != 0 ? link_add_symbol(&output->link, named, 0, 0, 0, BUSTER_LINK_SYMBOL_GLOBAL,
                                                                            BUSTER_LINK_SOURCE_ABSOLUTE)
                                                          : 0;
                        if (added == 0)
                        {
                            build.result.error = FOREIGN_LINK_ERROR_LINK;
                        }
                        else if (script_added != 0)
                        {
                            script_added[script_added_count++] = added;
                        }
                    }
                }
            }
        }
        // HIDDEN and PROVIDE_HIDDEN names (#5053) take hidden visibility on their symbols: local binding with it,
        // as GNU ld writes hidden symbols among the locals.
        for (uint32_t i = 0; build.result.error == FOREIGN_LINK_ERROR_NONE && i < output->script->hidden_count; i += 1)
        {
            const String8 name = output->script->hidden[i];
            for (SymbolId s = 1; s < output->link.symbols.count; s += 1)
            {
                const NameId named = output->link.symbols.name[s];
                if (named != 0 && output->link.names.length[named] == name.length &&
                    memcmp(output->link.names.bytes[named], name.pointer, name.length) == 0)
                {
                    output->link.symbols.flags[s] =
                        (uint8_t)((output->link.symbols.flags[s] & ~(BUSTER_LINK_SYMBOL_VISIBILITY | BUSTER_LINK_SYMBOL_BINDING)) | BUSTER_LINK_SYMBOL_LOCAL |
                                  BUSTER_LINK_SYMBOL_HIDDEN);
                }
            }
        }
        // In -shared -T (#6947), script-defined global symbols are exported into .dynsym unless hidden by
        // HIDDEN/PROVIDE_HIDDEN or localized by a version script, and any previously collected export that
        // HIDDEN/PROVIDE_HIDDEN localized leaves .dynsym.
        const bool version_scripted = options.version_global_count != 0 || options.version_local_count != 0 || options.version_node_count != 0;
        if (build.result.error == FOREIGN_LINK_ERROR_NONE && kind == RUNTIME_KIND_SHARED && !options.relink)
        {
            uint32_t kept_script = 0;
            for (uint32_t i = 0; i < script_added_count; i += 1)
            {
                const SymbolId sym = script_added[i];
                const uint8_t flags = output->link.symbols.flags[sym];
                const bool visible = (flags & BUSTER_LINK_SYMBOL_BINDING) != BUSTER_LINK_SYMBOL_LOCAL &&
                                     (flags & BUSTER_LINK_SYMBOL_VISIBILITY) != BUSTER_LINK_SYMBOL_HIDDEN;
                if (!visible)
                {
                    continue;
                }
                if (version_scripted)
                {
                    const NameId named = output->link.symbols.name[sym];
                    const uint8_t* const bytes = output->link.names.bytes[named];
                    const uint32_t length = output->link.names.length[named];
                    bool is_global = false;
                    uint32_t node = UINT32_MAX;
                    const bool matched = foreign_link_script_decide_options(&options, bytes, length, &is_global, &node);
                    if (matched && !is_global)
                    {
                        output->link.symbols.flags[sym] =
                            (uint8_t)((flags & ~(BUSTER_LINK_SYMBOL_VISIBILITY | BUSTER_LINK_SYMBOL_BINDING)) | BUSTER_LINK_SYMBOL_LOCAL |
                                      BUSTER_LINK_SYMBOL_HIDDEN);
                        continue;
                    }
                    if (matched && is_global && node != UINT32_MAX)
                    {
                        output->link.symbols.version[sym] = (uint16_t)(node + 2);
                    }
                }
                script_added[kept_script++] = sym;
            }
            uint32_t kept_existing = 0;
            for (uint32_t e = 0; e < output->dynamic.export_count; e += 1)
            {
                const SymbolId sym = output->dynamic.exports[e];
                const uint8_t flags = output->link.symbols.flags[sym];
                const bool visible = (flags & BUSTER_LINK_SYMBOL_BINDING) != BUSTER_LINK_SYMBOL_LOCAL &&
                                     (flags & BUSTER_LINK_SYMBOL_VISIBILITY) != BUSTER_LINK_SYMBOL_HIDDEN;
                if (visible)
                {
                    kept_existing += 1;
                }
            }
            if (kept_script != 0 || kept_existing != output->dynamic.export_count)
            {
                const uint32_t total_exports = kept_existing + kept_script;
                SymbolId* const new_exports = total_exports != 0 ? BUSTER_ARENA_PUSH_ARRAY(arena, SymbolId, total_exports) : 0;
                uint16_t* const new_versions = output->dynamic.version_defs != 0 && total_exports != 0
                                                   ? BUSTER_ARENA_PUSH_ARRAY(arena, uint16_t, total_exports)
                                                   : 0;
                if ((total_exports != 0 && new_exports == 0) || (output->dynamic.version_defs != 0 && total_exports != 0 && new_versions == 0))
                {
                    build.result.error = FOREIGN_LINK_ERROR_MEMORY;
                }
                else
                {
                    uint32_t out_at = 0;
                    for (uint32_t e = 0; e < output->dynamic.export_count; e += 1)
                    {
                        const SymbolId sym = output->dynamic.exports[e];
                        const uint8_t flags = output->link.symbols.flags[sym];
                        const bool visible = (flags & BUSTER_LINK_SYMBOL_BINDING) != BUSTER_LINK_SYMBOL_LOCAL &&
                                             (flags & BUSTER_LINK_SYMBOL_VISIBILITY) != BUSTER_LINK_SYMBOL_HIDDEN;
                        if (visible)
                        {
                            new_exports[out_at] = sym;
                            if (new_versions != 0)
                            {
                                new_versions[out_at] = output->dynamic.export_versions != 0 ? output->dynamic.export_versions[e]
                                                                                            : output->link.symbols.version[sym];
                            }
                            out_at += 1;
                        }
                    }
                    for (uint32_t i = 0; i < kept_script; i += 1)
                    {
                        const SymbolId sym = script_added[i];
                        new_exports[out_at] = sym;
                        if (new_versions != 0)
                        {
                            new_versions[out_at] = output->link.symbols.version[sym];
                        }
                        out_at += 1;
                    }
                    output->dynamic.exports = new_exports;
                    output->dynamic.export_count = out_at;
                    output->dynamic.export_versions = new_versions;
                    foreign_link_version_mark_weak(output);
                }
            }
        }
        scratch_end(script_scratch);
    }
    uint64_t previous = build.start;
    for (uint32_t phase = 0; phase < FOREIGN_LINK_PHASES; phase += 1)
    {
        const uint64_t end = build.ends[phase] > previous ? build.ends[phase] : previous;
        output->phase_nanoseconds[phase] = end - previous;
        previous = end;
    }
    output->version_script = 0;
    *orphans = build.found_orphans;
    return build.result;
}

static ForeignLinkResult foreign_link_build_mode(ForeignLink* output, const Foreign* foreign, Arena* arena, Arena* name_arena, RuntimeKind kind, String8 interpreter, bool defer_undefined,
                                                 ForeignLinkOptions options)
{
    const uint64_t saved = arena->length;
    const uint64_t saved_names = name_arena->length;
    bool orphans = false;
    ForeignLinkResult result = foreign_link_build_once(output, foreign, arena, name_arena, kind, interpreter, defer_undefined, options, &orphans);
    if (orphans)
    {
        // Zero again: the conversion's pushes expect what a fresh arena gives.
        arena_rewind(arena, saved);
        arena_rewind(name_arena, saved_names);
        uint64_t first[FOREIGN_LINK_PHASES];
        memcpy(first, output->phase_nanoseconds, sizeof(first));
        result = foreign_link_build_once(output, foreign, arena, name_arena, kind, interpreter, defer_undefined, options, &orphans);
        for (uint32_t phase = 0; phase < FOREIGN_LINK_PHASES; phase += 1)
        {
            // Each phase's time is both conversions'.
            output->phase_nanoseconds[phase] += first[phase];
        }
    }
    return result;
}

// A static executable whose entry is _start.
static ForeignLinkResult foreign_link_build(ForeignLink* output, const Foreign* foreign, Arena* arena, Arena* name_arena)
{
    const ForeignLinkOptions options = { .entry = foreign_string("_start") };
    return foreign_link_build_mode(output, foreign, arena, name_arena, RUNTIME_KIND_STATIC, (String8){ 0 }, false, options);
}

static ForeignLinkResult foreign_link_build_dynamic(ForeignLink* output, const Foreign* foreign, Arena* arena, Arena* name_arena, String8 interpreter)
{
    return foreign_link_build_mode(output, foreign, arena, name_arena, RUNTIME_KIND_DYNAMIC, interpreter, false, (ForeignLinkOptions){ 0 });
}

static ForeignLinkResult foreign_link_build_kind(ForeignLink* output, const Foreign* foreign, Arena* arena, Arena* name_arena, RuntimeKind kind, String8 interpreter,
                                                 ForeignLinkOptions options)
{
    return foreign_link_build_mode(output, foreign, arena, name_arena, kind, interpreter, false, options);
}

// Reachability, including FDE/CIE dependencies, decides which unresolved references remain errors. Preserve those
// names as GLOBAL/NONE until foreign_gc_link diagnoses the surviving closure; ordinary producers remain eager.
static ForeignLinkResult foreign_link_build_for_gc(ForeignLink* output, const Foreign* foreign, Arena* arena, Arena* name_arena, RuntimeKind kind, String8 interpreter,
                                                   ForeignLinkOptions options)
{
    return foreign_link_build_mode(output, foreign, arena, name_arena, kind, interpreter, true, options);
}
