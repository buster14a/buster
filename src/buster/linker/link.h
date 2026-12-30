// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// A link's tables: names, symbols, sections, atoms and fixups.
#pragma once

#include <buster/base.h>
#include <buster/string.h>
#include <buster/isa.h>
#include <buster/arena.h>
#include <buster/linker/link_x86.h>

// The helpers the linker's files share (the encoder defined them until #5396 deleted it).
#define BUSTER_INLINE static inline __attribute__((always_inline))

// ---------------------------------------------------------------------------------------------------------------------
// API

typedef uint32_t NameId;
typedef uint32_t AtomId;
typedef uint32_t SymbolId;
typedef uint32_t FixupId;

// Atom classes: the output section an atom goes to, numbered in the order of lld's segments, so that sorting atoms by
// class gives the layout's order of sections: R (.rodata, the string pools and .eh_frame), RX (.text, .init and
// .fini), RW and RELRO (.tdata, .tbss, .init_array, .fini_array, .data.rel.ro), RW (.data, .bss). TBSS and BSS are
// zero-fill: their atoms have no bytes. The atoms of the classes whose order is what the program runs keep the order of
// their ids: EH_FRAME, INIT, FINI, INIT_ARRAY and FINI_ARRAY.
#define BUSTER_LINK_CLASS_NONE 0
#define BUSTER_LINK_CLASS_RODATA 1
// Pools of string literals: .rodata.str1.1 in an object (SHF_MERGE | SHF_STRINGS), .rodata in an executable.
#define BUSTER_LINK_CLASS_STRINGS 2
// Unwind tables: CIEs and FDEs, as an object's .eh_frame holds them, the C runtime's (crtendS.o's terminator last).
#define BUSTER_LINK_CLASS_EH_FRAME 3
#define BUSTER_LINK_CLASS_TEXT 4
// The C runtime's .init and .fini: fragments of one function each, from crti.o's prologue to crtn.o's epilogue, which
// run into each other.
#define BUSTER_LINK_CLASS_INIT 5
#define BUSTER_LINK_CLASS_FINI 6
#define BUSTER_LINK_CLASS_TDATA 7
#define BUSTER_LINK_CLASS_TBSS 8
#define BUSTER_LINK_CLASS_INIT_ARRAY 9
#define BUSTER_LINK_CLASS_FINI_ARRAY 10
#define BUSTER_LINK_CLASS_DATA_RELRO 11
#define BUSTER_LINK_CLASS_DATA 12
#define BUSTER_LINK_CLASS_BSS 13
// Exception tables (#4701): LSDA bytes a personality reads through an FDE's augmentation, .gcc_except_table in
// an object. In an executable they go to .rodata, which nothing parses as frames.
#define BUSTER_LINK_CLASS_EXCEPT_TABLE 14
// Pre-initializers (#5027): a SHT_PREINIT_ARRAY input section's entries, run before every constructor. Its own
// .preinit_array section, before .init_array in the RELRO span; classed last though placed there, as EXCEPT_TABLE is.
#define BUSTER_LINK_CLASS_PREINIT_ARRAY 15
#define BUSTER_LINK_CLASS_COUNT 16
// An atom's alignment is at most 2^this: 4 GB.
#define BUSTER_LINK_MAX_ALIGNMENT_LOG2 32
// The unit of an atom that merges several units' input sections (a foreign link's section of a name that __start_ and
// __stop_ bound): its locals may be referred to from any unit, and it may refer to any unit's.
#define BUSTER_LINK_UNIT_SHARED UINT32_MAX

// Symbol flags, laid out so that an Elf64_Sym's st_info is flags & BUSTER_LINK_SYMBOL_INFO and its st_other is
// flags >> BUSTER_LINK_SYMBOL_VISIBILITY_SHIFT: the type (STT_*) in bits 0 to 3, the binding (STB_*) in bits 4 and 5
// and the visibility (STV_*) in bits 6 and 7, but for BUSTER_LINK_SYMBOL_UNIQUE, which an Elf64_Sym writes as
// STB_GNU_UNIQUE (link_symbol_elf_info).
#define BUSTER_LINK_SYMBOL_TYPE 0x0f
#define BUSTER_LINK_SYMBOL_NOTYPE 0x00
#define BUSTER_LINK_SYMBOL_OBJECT 0x01
#define BUSTER_LINK_SYMBOL_FUNCTION 0x02
// A section's own symbol: an unnamed local at its atom's start. A reference through it is to the place that it and the
// addend make together, where one through another symbol is to that symbol's place, and the addend past it.
#define BUSTER_LINK_SYMBOL_SECTION 0x03
// STT_COMMON's number: a tentative definition of GNU's common attribute (#147), an object defined in its zero-filled BSS
// atom, which a relocatable object writes as SHN_COMMON (st_value its atom's alignment), the units' merge keeps the
// largest of (and gives a strong definition's place to), and an executable writes as an object (link_symbol_elf_info).
#define BUSTER_LINK_SYMBOL_COMMON 0x05
#define BUSTER_LINK_SYMBOL_TLS 0x06
// STT_GNU_IFUNC: a function whose address its resolver, the code at the symbol, returns when the program starts (as
// libc.a's memcpy and strlen are).
#define BUSTER_LINK_SYMBOL_IFUNC 0x0a
#define BUSTER_LINK_SYMBOL_BINDING 0x30
#define BUSTER_LINK_SYMBOL_LOCAL 0x00
#define BUSTER_LINK_SYMBOL_GLOBAL 0x10
#define BUSTER_LINK_SYMBOL_WEAK 0x20
// STB_GNU_UNIQUE, which GCC gives C++'s inline variables and the static data of templates and inline functions: a
// definition that binds as a global one does, kept unique in the process by the loader, and written back as it came.
#define BUSTER_LINK_SYMBOL_UNIQUE 0x30
#define BUSTER_LINK_SYMBOL_VISIBILITY 0xc0
#define BUSTER_LINK_SYMBOL_DEFAULT 0x00
#define BUSTER_LINK_SYMBOL_INTERNAL 0x40
#define BUSTER_LINK_SYMBOL_HIDDEN 0x80
#define BUSTER_LINK_SYMBOL_PROTECTED 0xc0
#define BUSTER_LINK_SYMBOL_INFO 0x3f
#define BUSTER_LINK_SYMBOL_VISIBILITY_SHIFT 6

// Where a symbol is defined. A symbol of the program, of the C runtime's objects and archive members (RUNTIME_ARCHIVE:
// the crt objects, libc_nonshared.a's or libc.a's members) or of a foreign object is defined in an atom; one of a shared
// library or of the linker (__init_array_start, _GLOBAL_OFFSET_TABLE_) has none, and neither has one defined nowhere
// (NONE: undefined, or a weak reference that binds to 0) or an absolute one (ABSOLUTE: an object's SHN_ABS symbol, such
// as libc.a's _nl_current_LC_CTYPE_used), which is its value wherever the executable loads.
#define BUSTER_LINK_SOURCE_NONE 0

#define BUSTER_LINK_SOURCE_RUNTIME_SHARED 2

#define BUSTER_LINK_SOURCE_FOREIGN_OBJECT 4
#define BUSTER_LINK_SOURCE_FOREIGN_SHARED 5
#define BUSTER_LINK_SOURCE_LINKER 6
#define BUSTER_LINK_SOURCE_ABSOLUTE 7
#define BUSTER_LINK_SOURCE_COUNT 8

// Fixup kinds: how the instruction or the data reaches the target S, with addend A, from the field at P. G is the
// address of S's GOT slot. Each kind names the relocation an object gets and the value an executable gets (the table in
// docs/object-writer-and-linker.md, "Representation"):
//   - CALL: a branch's rel32 (call f, jmp f, jcc f): R_X86_64_PLT32; S + A - P.
//   - CALL_GOT: call or jmp [rip + slot] (ff 15, ff 25): R_X86_64_GOTPCRELX; G + A - P.
//   - LOAD_GOT: mov r64 or r32, [rip + slot] with a REX prefix: R_X86_64_REX_GOTPCRELX; G + A - P, or S + A - P with the
//     mov rewritten to lea when S turns out to be local.
//   - GOTPCREL: another instruction that reads the slot (push [rip + slot]): R_X86_64_GOTPCREL; G + A - P. Linkers
//     never rewrite it.
//   - PC32: any other RIP-relative operand or rel32, or 4 bytes of data: R_X86_64_PC32; S + A - P, checked to fit in
//     int32.
//   - TPOFF32: a 32-bit displacement or immediate with S's offset from the end of the TLS block (local-exec, mov rax,
//     qword ptr fs:[x@tpoff]): R_X86_64_TPOFF32; that offset + A.
//   - GOTTPOFF: mov or add r64, [rip + slot] reading S's offset from the slot (initial-exec): R_X86_64_GOTTPOFF;
//     G + A - P, with a TPOFF64 for the slot.
//   - ABS64: 8 bytes of data, or a 64-bit immediate: R_X86_64_64; S + A, and in a PIE a relative relocation (a symbolic
//     one for an import).
//   - PC64: 8 bytes of data (unwind tables): R_X86_64_PC64; S + A - P.
//   - ABS32, ABS32S: a 32-bit immediate or displacement, or 4 bytes of data, non-PIE only: R_X86_64_32, R_X86_64_32S;
//     S + A, checked to fit when zero- or sign-extended.
//   - SIZE32, SIZE64: 4 or 8 bytes: R_X86_64_SIZE32, R_X86_64_SIZE64; S's size + A.
//   - TLSGD: the displacement of a general-dynamic access's lea rdi, [rip + x@tlsgd], in the 16 bytes of data16 lea
//     rdi, [rip + x@tlsgd]; data16 data16 rex.W call __tls_get_addr (or data16 rex.W call [rip + __tls_get_addr's
//     slot], a CALL_GOT or, as GNU as 2.42 writes it, a GOTPCREL), whose call is the next fixup: R_X86_64_TLSGD;
//     G + A - P for the pair of slots of x's module and offset.
//     An executable relaxes the 16 bytes to mov rax, fs:0; lea rax, [rax + x's offset from the end of the TLS block],
//     the call's fixup with them.
//   - TLSLD: the displacement of a local-dynamic access's lea rdi, [rip + x@tlsld], in the 12 bytes of lea rdi,
//     [rip + x@tlsld]; call __tls_get_addr (or the 13 with call [rip + slot]), whose call is the next fixup:
//     R_X86_64_TLSLD; G + A - P for the pair of slots of x's module. An executable relaxes them to data16 data16
//     data16 mov rax, fs:0 (or with four prefixes), the call's fixup with them.
//   - DTPOFF32: 32 bits of S's offset in its module's TLS block, after a TLSLD (lea rax, [rax + x@dtpoff]):
//     R_X86_64_DTPOFF32; that offset + A, which in an executable is TPOFF32's, from the end of the block.
//   - TPOFF64, DTPOFF64: TPOFF32's and DTPOFF32's values in 8 bytes, a 64-bit immediate (movabs rax, x@tpoff) or data
//     (DWARF's location of a TLS variable, `.quad x@dtpoff`): R_X86_64_TPOFF64, R_X86_64_DTPOFF64 (#1115).
//   - GOTPC32, GOTPC64: the medium and large PIC models' GOT-relative accesses, 4 or 8 bytes: R_X86_64_GOTPC32,
//     R_X86_64_GOTPC64; G + GOT + A - P, G the offset of S's GOT slot from the GOT's base (0 for
//     _GLOBAL_OFFSET_TABLE_ itself, whose value is the base). GOT64: 8 bytes giving the slot's offset from the GOT's
//     base, R_X86_64_GOT64; G + GOT + A - GOT as a link-time constant. GOTOFF64: 8 bytes of
//     S's offset from the GOT's base, R_X86_64_GOTOFF64; S + A - GOT, defined targets only. PLTOFF64: 8 bytes of
//     S's PLT entry's offset from the GOT's base, R_X86_64_PLTOFF64; L + A - GOT (#4948).
//   - GOTPC32_TLSDESC, TLSDESC_CALL: the gnu2 descriptor access: the descriptor pair's GOT slot as TLSGD's
//     pair, R_X86_64_GOTPC32_TLSDESC; G + GOT + A - P. TLSDESC_CALL marks the access's call, R_X86_64_TLSDESC_CALL,
//     with no field of its own (#4944).
// Imported objects have the last five (libgcc.a's decimal floating point and split-stack members,
// GCC 16's libgcc_eh.a's heap trampolines, and compilers' -S output); the code generator makes local-exec and
// initial-exec accesses, and in position-independent code (-fPIC's, #2101) TLSGD, TLSLD and DTPOFF32 in its
// thread-locals' accessors (check_program_emit_tls_atoms).
#define BUSTER_LINK_FIXUP_NONE 0
#define BUSTER_LINK_FIXUP_CALL 1
#define BUSTER_LINK_FIXUP_CALL_GOT 2
#define BUSTER_LINK_FIXUP_LOAD_GOT 3
#define BUSTER_LINK_FIXUP_GOTPCREL 4
#define BUSTER_LINK_FIXUP_PC32 5
#define BUSTER_LINK_FIXUP_TPOFF32 6
#define BUSTER_LINK_FIXUP_GOTTPOFF 7
#define BUSTER_LINK_FIXUP_ABS64 8
#define BUSTER_LINK_FIXUP_PC64 9
#define BUSTER_LINK_FIXUP_ABS32 10
#define BUSTER_LINK_FIXUP_ABS32S 11
#define BUSTER_LINK_FIXUP_SIZE32 12
#define BUSTER_LINK_FIXUP_SIZE64 13
#define BUSTER_LINK_FIXUP_TLSGD 14
#define BUSTER_LINK_FIXUP_TLSLD 15
#define BUSTER_LINK_FIXUP_DTPOFF32 16
#define BUSTER_LINK_FIXUP_TPOFF64 17
#define BUSTER_LINK_FIXUP_DTPOFF64 18
#define BUSTER_LINK_FIXUP_GOTPC32 19
#define BUSTER_LINK_FIXUP_GOT64 20
#define BUSTER_LINK_FIXUP_GOTPC64 21
#define BUSTER_LINK_FIXUP_GOTOFF64 22
#define BUSTER_LINK_FIXUP_PLTOFF64 23
// Small fields and an absolute GOT offset (#5030), from hand-written assembly's .byte/.word and sym@GOT forms.
#define BUSTER_LINK_FIXUP_ABS8 24
#define BUSTER_LINK_FIXUP_ABS16 25
#define BUSTER_LINK_FIXUP_PC8 26
#define BUSTER_LINK_FIXUP_PC16 27
#define BUSTER_LINK_FIXUP_GOT32 28
#define BUSTER_LINK_FIXUP_GOTPC32_TLSDESC 29
#define BUSTER_LINK_FIXUP_TLSDESC_CALL 30
// R_386_GOTOFF (S + A - GOT): only ELF32 import makes it; no 64-bit relocation names it.
#define BUSTER_LINK_FIXUP_GOTOFF32 31
#define BUSTER_LINK_FIXUP_KINDS 32
// A fixup's kind is its BUSTER_LINK_FIXUP_KIND bits, and BUSTER_LINK_FIXUP_WIDE says its addend is in the side table.
#define BUSTER_LINK_FIXUP_KIND 0x7f
#define BUSTER_LINK_FIXUP_WIDE 0x80

// What a kind is: its name (for diagnostics), its field's width, whether its value is measured from the field (so that
// an instruction's addend loses the distance to its end), and the instruction fields it can patch (a bit per LinkField;
// none for PC64, which is only data). The table's rows are the kinds.
typedef struct LinkFixupKind LinkFixupKind;
struct LinkFixupKind
{
    const char* name;
    uint8_t width;
    bool pc_relative;
    uint8_t fields;
};

extern const LinkFixupKind link_fixup_kinds[BUSTER_LINK_FIXUP_KINDS];

typedef enum LinkError
{
    LINK_ERROR_NONE,
    // A table is at its capacity, the name arena can't hold a name, or the arena can't hold the tables.
    LINK_ERROR_FULL,
    // A record names an id that doesn't exist, or 0 where it needs one.
    LINK_ERROR_ID,
    // A record breaks one of the rules above: a class, alignment, size or bytes an atom can't have, flags or a source
    // that don't exist, a symbol outside its atom, defined twice or absolute in an atom, a fixup out of order,
    // overlapping another or outside its atom, a kind that doesn't exist, or a priority out of order, too high or for an
    // atom that isn't an init or fini array's.
    LINK_ERROR_RECORD,
    // A code fixup's field isn't one its kind can patch, or the references don't match the marked instructions.
    LINK_ERROR_FIELD,
    // link_check: a program symbol without an atom, a TLS kind whose target isn't a TLS symbol or another kind whose
    // target is one, a local symbol referred to from another unit, or a shared library's symbol referred to by a kind
    // that can't reach it.
    LINK_ERROR_BINDING,
} LinkError;

// The tables. Each column has room for `capacity` records, record 0 among them, of which `count` are in use.
typedef struct LinkNames LinkNames;
struct LinkNames
{
    const uint8_t** bytes;
    uint32_t* length;
    uint64_t* hash;
    uint32_t count;
    uint32_t capacity;
};

typedef struct LinkAtoms LinkAtoms;
struct LinkAtoms
{
    uint8_t* class;
    uint8_t* alignment_log2;
    uint32_t* unit;
    uint64_t* size;
    // The input section the atom came from (an object's section name, or the name check_program_sections gave its
    // definition), or none for its class's: what a __start_ or __stop_ reference bounds (link_bound_suffix).
    String8* section;
    // Mutable, so that an executable's chunks can be patched where they are.
    uint8_t** bytes;
    // The atom's fixups: fixup_count of them from fixup_begin, or none (both 0).
    FixupId* fixup_begin;
    uint32_t* fixup_count;
    // After layout: an image offset for a loaded atom, a file offset otherwise.
    uint64_t* address;
    // The input section's ELF type and entry size (0 where the creator set none): a scripted layout's output
    // section inherits them when its inputs agree, as GNU ld inherits them.
    uint32_t* type;
    uint64_t* entsize;
    uint64_t* flags;
    uint32_t count;
    uint32_t capacity;
};

typedef struct LinkSymbols LinkSymbols;
struct LinkSymbols
{
    NameId* name;
    AtomId* atom;
    uint64_t* value;
    uint64_t* size;
    uint8_t* flags;
    uint8_t* source;
    // The linker's: 0 until it assigns them.
    uint32_t* got_slot;
    uint32_t* dynamic_index;
    uint16_t* version;
    // After layout: what code that refers to the symbol uses (its address, its GOT slot's for an import, its offset in
    // the TLS block for a TLS variable).
    uint32_t* reference;
    uint32_t count;
    uint32_t capacity;
};

typedef struct LinkFixups LinkFixups;
struct LinkFixups
{
    uint32_t* offset;
    SymbolId* target;
    // Relative to the field, or with BUSTER_LINK_FIXUP_WIDE, the index of the addend in wide_addends.
    int32_t* addend;
    uint8_t* kind;
    // The ELF relocation type this fixup was imported from (import.c), or 0 for a synthesized one: --emit-relocs
    // writes this type back, which the kind alone cannot recover (the GOTPCRELX family's prefixes). Cleared by
    // link_add_fixup, so a reused slot never inherits a rolled-back fixup's type. Null where no output has them
    // (link_reserve_fixups' elf_types): four of a fixup's 17 bytes, which only those outputs read.
    uint32_t* elf_type;
    uint32_t count;
    uint32_t capacity;
    // The side table, with room for wide_capacity addends, entry 0 among them, of which wide_count are in use.
    int64_t* wide_addends;
    uint32_t wide_count;
    uint32_t wide_capacity;
};

// A priority value: an unbounded decimal number, as the digits of an input section's name (leading zeros allowed), or
// the legacy .ctors.N/.dtors.N form whose effective value is 65535 - N. Borrowed from bytes that outlive the link.
#define BUSTER_LINK_PRIORITY_COMPLEMENT 1u

typedef struct LinkPriorityRef LinkPriorityRef;
struct LinkPriorityRef
{
    const uint8_t* digits;
    uint32_t length;
    uint32_t flags;
};

// The init and fini array atoms that have a priority (an object's .init_array.N and .fini_array.N), by atom in id
// order, entry 0 among them unused: the executable places them before those without one, in the order of their
// priorities and then of their ids, as GNU ld's and lld's SORT_BY_INIT_PRIORITY lay them out.
typedef struct LinkPriorities LinkPriorities;
struct LinkPriorities
{
    AtomId* atom;
    LinkPriorityRef* priority;
    uint32_t count;
    uint32_t capacity;
};

typedef struct LinkGroup LinkGroup;
struct LinkGroup
{
    NameId name;
    SymbolId signature;
    AtomId signature_atom;
    uint32_t unit;
    uint32_t flags;
};

typedef struct LinkGroups LinkGroups;
struct LinkGroups
{
    const LinkGroup* data;
    const uint32_t* atom_groups;
    uint32_t count;
    uint32_t atom_count;
};

typedef struct Link Link;
struct Link
{
    LinkNames names;
    LinkAtoms atoms;
    LinkSymbols symbols;
    LinkFixups fixups;
    LinkPriorities priorities;
    LinkGroups groups;
    // Optional, null for none: by atom, the atom whose address orders it, for an input section with SHF_LINK_ORDER its
    // sh_link section's (0 for an atom without one), published by the foreign linker once its atoms are final
    // (foreign_link_publish_orders). The writer orders such atoms of one output section by their linked atoms'
    // addresses, as the gABI asks and GNU ld and lld order them (executable_link_order), and keeps the column in step
    // with the atoms it moves.
    AtomId* order_links;
    // Where link_add_name copies names' bytes.
    Arena* name_arena;
    // The first failure, or LINK_ERROR_NONE.
    LinkError error;
    // Set when an atom receives a nonempty section name. It may stay set after a rollback or a discarded group.
    bool has_section_names;
};

// How many records of each table there is room for, besides record 0.
typedef struct LinkCapacity LinkCapacity;
struct LinkCapacity
{
    uint32_t names;
    uint32_t atoms;
    uint32_t symbols;
    uint32_t fixups;
    uint32_t wide_addends;
    uint32_t priorities;
};

// The 64-bit hash of a name's bytes. A library's exports' index is built on it (ImportNameIndex), so
// link_hash_names computes the same function eight names at a time.
uint64_t link_hash(const uint8_t* bytes, uint64_t length);
// hashes[i] = link_hash(names[i], lengths[i]) for `count` names, eight at a time in vectors.
void link_hash_names(const uint8_t* const* names, const uint32_t* lengths, uint64_t count, uint64_t* hashes);

// Pushes the columns of every table from `arena`, with room for `capacity`, and has names' bytes copied to `name_arena`.
// Returns false, with LINK_ERROR_FULL and every table without room, if the arena can't hold them or a capacity is
// UINT32_MAX (ids are 32-bit); the arena is then as it was.
bool link_initialize(Link* link, Arena* arena, Arena* name_arena, LinkCapacity capacity);
bool link_initialize_deferred(Link* link, Arena* arena, Arena* name_arena, LinkCapacity capacity, bool defer_fixups);
bool link_reserve_fixups(Link* link, Arena* arena, uint32_t fixups, uint32_t wide_addends, bool elf_types);
// Room for `extra` more atoms, the columns copied to longer ones from `arena` where there is less: false without memory.
bool link_reserve_atoms(Link* link, Arena* arena, uint32_t extra);
// A copy of the name, with its hash: its id, or 0 if the table or the name arena is full or the name is empty.
NameId link_add_name(Link* link, const uint8_t* bytes, uint32_t length);
// The same with the name's hash given, which the caller computed with link_hash or link_hash_names.
NameId link_add_name_hashed(Link* link, const uint8_t* bytes, uint32_t length, uint64_t hash);
// Registers a NUL-terminated borrowed name pointer without copying bytes into name_arena (#4273).
NameId link_add_name_borrowed_hashed(Link* link, const uint8_t* bytes, uint32_t length, uint64_t hash);
// An atom: its id, or 0. Its fixups are added after it, with link_add_fixup or link_add_code_fixups, and its address
// starts at 0.
AtomId link_add_atom(Link* link, uint8_t class, uint8_t alignment_log2, uint64_t size, uint8_t* bytes, uint32_t unit);
// Gives `atom` the input section it came from, as a __start_ and __stop_ reference bounds it: false for an atom that
// doesn't exist, or section bytes without a pointer or a length.
bool link_set_atom_section(Link* link, AtomId atom, String8 section);
// The suffix of `name` after __start_ or __stop_, and whether it is __stop_'s: an empty String8 for another name, or
// one whose suffix isn't a C identifier, which no output section name in C can be.
String8 link_bound_suffix(const Link* link, NameId name, bool* stop);
// Takes `delta` off each of `count` ids that isn't 0, the id of nothing: the ids of records that link_move_* moved down
// by it, 16 at a time, the last ones under a mask.
void link_rebase_ids(uint32_t* ids, uint64_t count, uint32_t delta);
// A symbol, defined in `atom` at `value` or (atom 0) defined later with link_define_symbol, elsewhere or nowhere: its id,
// or 0. The linker's columns start at 0.
SymbolId link_add_symbol(Link* link, NameId name, AtomId atom, uint64_t value, uint64_t size, uint8_t flags, uint8_t source);
// Defines a symbol added without an atom (a function the code refers to before it is encoded). Returns false if it has
// an atom already, or the definition breaks the symbol rules.
bool link_define_symbol(Link* link, SymbolId symbol, AtomId atom, uint64_t value, uint64_t size);
// A fixup of `atom`'s field at `offset`, of `kind` (without BUSTER_LINK_FIXUP_WIDE), which the addend gets if it doesn't
// fit in int32: its id, or 0. It must follow the atom's other fixups, in id and in offset.
FixupId link_add_fixup(Link* link, AtomId atom, uint32_t offset, uint8_t kind, SymbolId target, int64_t addend);
// A fixup's addend, from the side table if it is wide.
int64_t link_fixup_addend(const Link* link, FixupId fixup);
// Compares two priority values numerically. Returns -1, 0 or 1.
int link_priority_compare(const LinkPriorityRef* a, const LinkPriorityRef* b);
// Gives `atom`, an init or fini array atom after every atom that has one, decimal digits `digits` of `length` (an
// arbitrary-length decimal value, or 65535 - value with `complement`), which it borrows. Returns false if the table is
// full, or the atom or the priority breaks those rules.
bool link_add_priority_digits(Link* link, AtomId atom, const uint8_t* digits, uint32_t length, bool complement);

// Checks what only the whole representation shows (see the rules above) and returns the first problem, which it also
// records in link->error, or LINK_ERROR_NONE.
LinkError link_check(Link* link);
// link_check by every lane of the calling thread's group (lane.c), each a range of the symbols and of the atoms, with
// the same result on every lane. A link without a problem passes in a lane's share of the time; a link with one is
// checked again by link_check on lane 0, whose first problem it returns, and records in link->error.
LinkError link_check_lanes(Link* link);

// ---------------------------------------------------------------------------------------------------------------------
// Names

// The name hash: eight bytes at a time, the last eight or fewer zero-extended (at least one word, so the empty name has
// one), each word mixed in with an XOR, a 64-bit multiplication and a shift that folds the product's high half into its
// low half; then SplitMix64's finalizer (THIRD_PARTY_NOTICES.md has its reference). The length is in the seed, so that
// names that differ only in trailing zero bytes differ. Each step is an AVX-512 instruction on eight 64-bit lanes
// (vpxorq, vpmullq, vpsrlq), which is what lets link_hash_names give each of eight names what link_hash gives it.
#define BUSTER_LINK_HASH_SEED 0x243F6A8885A308D3ull
#define BUSTER_LINK_HASH_MULTIPLIER 0x9E3779B97F4A7C15ull

// link_hash_names' batch, and the longest name it hashes in vectors: a 64-byte load each. A longer one goes to
// link_hash.
#define BUSTER_LINK_HASH_BATCH 8

uint64_t link_hash_finish(uint64_t hash);

__m512i link_hash_finish_vector(__m512i hash);

void link_transpose_words_n(const __m512i* rows, __m512i* words, uint64_t word_count);

static inline void link_transpose_words(const __m512i* rows, __m512i* words)
{
    link_transpose_words_n(rows, words, BUSTER_LINK_HASH_BATCH);
}

__m512i link_hash_mix_steps(__m512i hash, const __m512i* words, __m512i word_counts, uint64_t first, uint64_t steps);

// Eight words of eight names mixed into their hashes, as link_hash_mix_steps does: as many of them as the longest of
// the names has past `first` (word_counts, at least one of which is past it).
static inline __m512i link_hash_mix(__m512i hash, const __m512i* words, __m512i word_counts, uint64_t first)
{
    const uint64_t most = _mm512_reduce_max_epu64(word_counts) - first;
    return link_hash_mix_steps(hash, words, word_counts, first, most < BUSTER_LINK_HASH_BATCH ? most : BUSTER_LINK_HASH_BATCH);
}

__m512i link_hash_word_counts(__m512i lengths);

__m512i link_hash_rows(const __m512i* rows, __m512i lengths);

__m512i link_hash_batch_rows2(const __m512i* rows0, const __m512i* rows1, __m512i lengths, const uint8_t* const* names, const uint32_t* scalar_lengths, uint32_t batch);

__m512i link_hash_batch_rows(const __m512i* rows, __m512i lengths, const uint8_t* const* names, const uint32_t* scalar_lengths, uint32_t batch);

bool link_class_is_zero_fill(uint8_t class);

bool link_class_is_written(uint8_t class);

void link_mark_canonical(const Link* link, uint64_t* marks);

bool link_class_is_tls(uint8_t class);

bool link_c_identifier(const uint8_t* bytes, uint64_t length);

String8 link_bound_suffix_bytes(const uint8_t* bytes, uint32_t length, bool* stop);

// A phase's index of section names. A slot is zero or the one-based id of its bounded spelling in names.
typedef struct LinkSectionIndex LinkSectionIndex;
struct LinkSectionIndex
{
    const String8* names;
    uint32_t* slots;
    uint64_t mask;
};

LinkSectionIndex link_section_index(Arena* arena, const String8* names, uint32_t capacity);

uint32_t* link_section_slot(const LinkSectionIndex* index, String8 name);

bool link_symbol_flags_are_valid(uint8_t flags);

uint8_t link_symbol_elf_info(uint8_t flags);

bool link_symbol_fits(const Link* link, AtomId atom, uint64_t value, uint64_t size, uint8_t flags);

bool link_absolute_fits(AtomId atom, uint8_t flags);

bool link_class_is_array(uint8_t class);

bool link_priority_digits_valid(const uint8_t* digits, uint32_t length, bool complement);

// ---------------------------------------------------------------------------------------------------------------------
// Checks

// link_check's vectors: eight records a batch, one in each 64-bit lane, a mask of the lanes whose record exists.
#define BUSTER_LINK_CHECK_BATCH 8

__mmask8 link_check_lanes_below(uint64_t count);

bool link_groups_valid(const Link* link);

__mmask8 link_check_in_set(__m512i values, uint64_t set);

__m512i link_check_gather_bytes(const uint8_t* column, __m512i index, __mmask8 lanes);

__m512i link_check_gather_words(const uint32_t* column, __m512i index, __mmask8 lanes);

// Facts that a fixup needs about its target. The low 32 bits hold the target atom's unit in full.
#define BUSTER_LINK_TARGET_LOCAL (1ull << 32)
#define BUSTER_LINK_TARGET_PLACED (1ull << 33)
#define BUSTER_LINK_TARGET_POOLED (1ull << 34)
#define BUSTER_LINK_TARGET_TLS (1ull << 35)
#define BUSTER_LINK_TARGET_SHARED (1ull << 36)
#define BUSTER_LINK_TARGET_FUNCTION (1ull << 37)

__m512i link_check_target_facts(const uint32_t* atom_unit, __m512i atom, __m512i class, __m512i flags, __m512i source, __mmask8 placed);

// What the fixups' checks read of the link, loaded once for a pass over many atoms (#4812): under -fno-strict-aliasing a
// store to the ownership marks may alias the link's columns and counts, which the compiler then loads again, and
// broadcasts again, for every atom.
typedef struct LinkCheckColumns LinkCheckColumns;
struct LinkCheckColumns
{
    const uint8_t* kind;
    const uint32_t* offset;
    const SymbolId* target;
    const int32_t* addend;
    const uint8_t* symbol_flags;
    const uint8_t* symbol_source;
    const AtomId* symbol_atom;
    const uint64_t* atom_size;
    const uint8_t* atom_class;
    const uint32_t* atom_unit;
    const FixupId* fixup_begin;
    const uint32_t* fixup_count;
    uint8_t* const* atom_bytes;
    uint32_t fixups;
    uint32_t wide_count;
    uint32_t symbols;
    uint32_t atoms;
};

static inline __attribute__((always_inline)) LinkCheckColumns link_check_columns(const Link* link)
{
    const LinkCheckColumns result = {
        .kind = link->fixups.kind,
        .offset = link->fixups.offset,
        .target = link->fixups.target,
        .addend = link->fixups.addend,
        .symbol_flags = link->symbols.flags,
        .symbol_source = link->symbols.source,
        .symbol_atom = link->symbols.atom,
        .atom_size = link->atoms.size,
        .atom_class = link->atoms.class,
        .atom_unit = link->atoms.unit,
        .fixup_begin = link->atoms.fixup_begin,
        .fixup_count = link->atoms.fixup_count,
        .atom_bytes = (uint8_t* const*)link->atoms.bytes,
        .fixups = link->fixups.count,
        .wide_count = link->fixups.wide_count,
        .symbols = link->symbols.count,
        .atoms = link->atoms.count,
    };
    return result;
}

__m256i link_fixup_widths(void);

// link_check's rules for the fixups [begin, end) of `atom`, eight a batch, in one pass over their columns (#4812).
// A record error: a kind that doesn't exist, a target outside the symbol table, a field that starts before the
// previous one ends or ends past the atom (the ends in 64 bits, the previous batch's last one among them, since a
// 32-bit offset plus a field's width can pass UINT32_MAX), or a wide addend outside the side table. With `bindings`,
// a binding error: a fixup that may not refer to its target (link_check_target's rules), from the kinds and targets
// the batch has loaded for the record rules, and its targets' facts from `targets` (link_check_symbols's) or, without
// them, from the symbols' and atoms' columns. The facts are gathered for every lane of the batch, by its target clamped
// to the table, so that the gather waits only for the targets' load and not for the record rules: a lane those refuse
// reads some symbol's facts, and its binding doesn't matter, since a batch with a record error ends the pass and the
// record error comes first. A binding error doesn't end it: a record error anywhere in the range still comes first.
// Without `symbols_checked`, a target's atom is also held to the table, as link_check_target holds a local one's;
// link_check's symbols are checked before their fixups (link_check_symbols), so its passes leave that out.
static inline __attribute__((always_inline)) LinkError link_check_fixup_batches(const LinkCheckColumns* columns, AtomId atom, FixupId begin, uint64_t end, const uint64_t* targets, bool bindings,
                                                                                 bool symbols_checked)
{
    const uint8_t* kind_column = columns->kind;
    const uint32_t* offset_column = columns->offset;
    const SymbolId* target_column = columns->target;
    const int32_t* addend_column = columns->addend;
    const __m512i size = _mm512_set1_epi64((long long)columns->atom_size[atom]);
    const __m256i symbol_count = _mm256_set1_epi32((int)columns->symbols);
    // The clamp's bound. A table without even record 0 refuses every target: its range ends before a batch.
    const __m512i last_symbol = _mm512_set1_epi64(columns->symbols - (columns->symbols != 0));
    const __m256i wide_count = _mm256_set1_epi32((int)columns->wide_count);
    const __m256i widths = link_fixup_widths();
    const __m512i atom_count = _mm512_set1_epi64(columns->atoms);
    // What the binding rules need of `atom`.
    const uint8_t class = columns->atom_class[atom];
    const uint32_t unit = columns->atom_unit[atom];
    const __mmask8 unwind_pool = class == BUSTER_LINK_CLASS_EH_FRAME && unit == 0 ? 0xff : 0;
    const __mmask8 shared_atom = unit == BUSTER_LINK_UNIT_SHARED ? 0xff : 0;
    const __m512i own_unit = _mm512_set1_epi64(unit);
    const __m512i shared_unit = _mm512_set1_epi64(BUSTER_LINK_UNIT_SHARED);
    const uint64_t tls_kinds = (1ull << BUSTER_LINK_FIXUP_TPOFF32) | (1ull << BUSTER_LINK_FIXUP_GOTTPOFF) | (1ull << BUSTER_LINK_FIXUP_TLSGD) | (1ull << BUSTER_LINK_FIXUP_TLSLD) |
                               (1ull << BUSTER_LINK_FIXUP_DTPOFF32) | (1ull << BUSTER_LINK_FIXUP_TPOFF64) | (1ull << BUSTER_LINK_FIXUP_DTPOFF64) |
                               (1ull << BUSTER_LINK_FIXUP_GOTPC32_TLSDESC) | (1ull << BUSTER_LINK_FIXUP_TLSDESC_CALL);
    const uint64_t size_kinds = (1ull << BUSTER_LINK_FIXUP_SIZE32) | (1ull << BUSTER_LINK_FIXUP_SIZE64);
    const uint64_t got_kinds = (1ull << BUSTER_LINK_FIXUP_CALL_GOT) | (1ull << BUSTER_LINK_FIXUP_LOAD_GOT) | (1ull << BUSTER_LINK_FIXUP_GOTPCREL) |
                               (1ull << BUSTER_LINK_FIXUP_GOTTPOFF) | (1ull << BUSTER_LINK_FIXUP_GOTPC32) | (1ull << BUSTER_LINK_FIXUP_GOT64) |
                               (1ull << BUSTER_LINK_FIXUP_GOTPC64) | (1ull << BUSTER_LINK_FIXUP_PLTOFF64);
    const uint64_t shared_reaching_kinds = got_kinds | (1ull << BUSTER_LINK_FIXUP_TLSGD) | (1ull << BUSTER_LINK_FIXUP_ABS64) |
                                               (1ull << BUSTER_LINK_FIXUP_GOTPC32_TLSDESC) | (1ull << BUSTER_LINK_FIXUP_TLSDESC_CALL);
    __m512i previous_ends = _mm512_setzero_si512();
    __mmask8 record = columns->symbols == 0 && begin < end ? 1 : 0;
    __mmask8 binding = 0;
    for (uint64_t first = begin; record == 0 && first < end; first += BUSTER_LINK_CHECK_BATCH)
    {
        const __mmask8 active = link_check_lanes_below(end - first);
        const __m128i raw = _mm_maskz_loadu_epi8(active, kind_column + first);
        const __m128i kinds = _mm_and_si128(raw, _mm_set1_epi8(BUSTER_LINK_FIXUP_KIND));
        const __m256i field_widths = _mm256_permutexvar_epi8(_mm256_castsi128_si256(kinds), widths);
        const __m512i offsets = _mm512_cvtepu32_epi64(_mm256_maskz_loadu_epi32(active, offset_column + first));
        const __m512i ends = _mm512_add_epi64(offsets, _mm512_cvtepu8_epi64(_mm256_castsi256_si128(field_widths)));
        const __m512i previous = _mm512_alignr_epi64(ends, previous_ends, 7);
        const __m256i target_ids = _mm256_maskz_loadu_epi32(active, target_column + first);
        __mmask8 invalid = _mm_cmpeq_epi8_mask(kinds, _mm_setzero_si128()) | _mm_cmpge_epu8_mask(kinds, _mm_set1_epi8(BUSTER_LINK_FIXUP_KINDS));
        invalid |= _mm256_testn_epi32_mask(target_ids, target_ids) | _mm256_cmpge_epu32_mask(target_ids, symbol_count);
        invalid |= _mm512_cmplt_epu64_mask(offsets, previous) | _mm512_cmpgt_epu64_mask(ends, size);
        const __mmask8 wide = (__mmask8)_mm_movepi8_mask(raw) & active;
        if (wide != 0)
        {
            const __m256i indices = _mm256_maskz_loadu_epi32(wide, addend_column + first);
            invalid |= wide & (_mm256_testn_epi32_mask(indices, indices) | _mm256_cmpge_epu32_mask(indices, wide_count));
        }
        record = invalid & active;
        previous_ends = ends;
        if (bindings)
        {
            const __mmask8 lanes = active;
            const __m512i kind = _mm512_cvtepu8_epi64(kinds);
            const __m512i target = _mm512_min_epu64(_mm512_cvtepu32_epi64(target_ids), last_symbol);
            __m512i facts;
            if (targets != NULL)
            {
                facts = _mm512_mask_i64gather_epi64(_mm512_setzero_si512(), lanes, target, (const long long*)targets, 8);
            }
            else
            {
                const __m512i flags = link_check_gather_bytes(columns->symbol_flags, target, lanes);
                const __m512i source = link_check_gather_bytes(columns->symbol_source, target, lanes);
                const __m512i target_atom = link_check_gather_words(columns->symbol_atom, target, lanes);
                const __mmask8 in_table = symbols_checked ? 0xff : _mm512_cmplt_epu64_mask(target_atom, atom_count);
                const __mmask8 placed = lanes & _mm512_test_epi64_mask(target_atom, target_atom) & in_table;
                const __m512i target_class = link_check_gather_bytes(columns->atom_class, target_atom, placed);
                facts = link_check_target_facts(columns->atom_unit, target_atom, target_class, flags, source, placed);
            }
            const __mmask8 placed = _mm512_test_epi64_mask(facts, _mm512_set1_epi64(BUSTER_LINK_TARGET_PLACED));
            const __mmask8 local = _mm512_test_epi64_mask(facts, _mm512_set1_epi64(BUSTER_LINK_TARGET_LOCAL));
            const __m512i target_unit = _mm512_and_si512(facts, _mm512_set1_epi64(UINT32_MAX));
            const __mmask8 tls_target = _mm512_test_epi64_mask(facts, _mm512_set1_epi64(BUSTER_LINK_TARGET_TLS));
            const __mmask8 shared = _mm512_test_epi64_mask(facts, _mm512_set1_epi64(BUSTER_LINK_TARGET_SHARED));
            const __mmask8 call = _mm512_cmpeq_epi64_mask(kind, _mm512_set1_epi64(BUSTER_LINK_FIXUP_CALL)) &
                                  _mm512_test_epi64_mask(facts, _mm512_set1_epi64(BUSTER_LINK_TARGET_FUNCTION));
            const __mmask8 canonical_kinds = link_check_in_set(kind, (1ull << BUSTER_LINK_FIXUP_PC32) | (1ull << BUSTER_LINK_FIXUP_PC64) |
                                                                 (1ull << BUSTER_LINK_FIXUP_ABS32) | (1ull << BUSTER_LINK_FIXUP_ABS32S));
            const __mmask8 canonical = canonical_kinds & _mm512_test_epi64_mask(facts, _mm512_set1_epi64(BUSTER_LINK_TARGET_FUNCTION));
            const __mmask8 reaches_shared = link_check_in_set(kind, shared_reaching_kinds) | call | canonical;
            const __mmask8 pooled = _mm512_test_epi64_mask(facts, _mm512_set1_epi64(BUSTER_LINK_TARGET_POOLED));
            const __mmask8 merged = shared_atom | (placed & _mm512_cmpeq_epi64_mask(target_unit, shared_unit));
            const __mmask8 same_unit = placed & (unwind_pool | _mm512_cmpeq_epi64_mask(target_unit, own_unit));
            const __mmask8 typed = link_check_in_set(kind, size_kinds) | (__mmask8)~(link_check_in_set(kind, tls_kinds) ^ tls_target);
            const __mmask8 reachable = (__mmask8)(~local | pooled | merged | same_unit);
            const __mmask8 allowed = typed & reachable & (__mmask8)(~shared | reaches_shared);
            binding |= lanes & (__mmask8)~allowed;
        }
    }
    return record != 0 ? LINK_ERROR_RECORD : binding != 0 ? LINK_ERROR_BINDING : LINK_ERROR_NONE;
}

// link_check's record and binding rules for the fixups [begin, end) of `atom`, in one pass (link_check_fixup_batches's):
// a record error first, then a binding error, or none, from `columns` (link_check_columns's of the link). `targets` and
// `symbols_checked` as link_check_fixup_batches takes them. Inlined into the atom loops, whose vector constants a call
// would make them load again for every atom (#4812).
static inline __attribute__((always_inline)) LinkError link_check_fixup_range(const LinkCheckColumns* columns, AtomId atom, FixupId begin, uint64_t end, const uint64_t* targets,
                                                                               bool symbols_checked)
{
    return link_check_fixup_batches(columns, atom, begin, end, targets, true, symbols_checked);
}

bool link_check_fixups(const Link* link, AtomId atom, uint64_t* owned, bool shared);

LinkError link_check_symbols_and_mark_special(const Link* link, uint32_t* special_bits, uint32_t* shared_func_bits, uint64_t qword_begin,
                                                                             uint64_t qword_end, uint32_t global_sym_begin, bool* out_globals_nonlocal,
                                                                             SymbolId* out_min_local_special, SymbolId* out_max_local_special,
                                                                             SymbolId* out_min_global_special, SymbolId* out_max_global_special);

LinkError link_check_priorities(const Link* link);

bool link_check_symbol(const Link* link, SymbolId symbol);
