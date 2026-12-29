// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The link representation: encoded code and data as the linker takes them
// (docs/object-writer-and-linker.md, "Representation"). Four tables of column arrays, each indexed by a 32-bit id of its
// own, in which id 0 means none and its record is zero:
//   - Names (NameId): a spelling's bytes in the name arena, followed by a NUL for the ELF string tables, its length, and
//     its 64-bit hash (link_hash), computed once when the name is added. The table doesn't deduplicate: the front end
//     interns, and gives each spelling one id.
//   - Atoms (AtomId): what the linker places, and keeps or drops, as a whole (a function, a global object, a pool of
//     string literals, a piece of a synthetic section): its class (BUSTER_LINK_CLASS_*, the output section it goes
//     to), alignment, size, bytes (null for the zero-fill classes), unit (the translation unit or input it comes from,
//     which is the object it comes from), the range of its fixups, and after layout its address.
//   - Symbols (SymbolId): what binding is about: a name (or none, for a string literal or another local the code
//     refers to only by id), the atom that defines it and the offset there (value), size, flags (ELF's type, binding
//     and visibility: BUSTER_LINK_SYMBOL_*), source (where it is defined: BUSTER_LINK_SOURCE_*), and four columns the
//     linker fills in: its GOT slot, its .dynsym index, its version, and `reference`, the only symbol column the
//     patch kernel reads.
//   - Fixups (FixupId): the references the encoder couldn't fill in, 13 bytes each in four columns: the field's offset
//     in its atom, the target symbol, the addend relative to the field, and the kind (BUSTER_LINK_FIXUP_*), which says
//     how the instruction or the data reaches the target, and so both the object's relocation and the executable's
//     arithmetic. An addend outside int32 goes to a side table: the kind gets BUSTER_LINK_FIXUP_WIDE and the addend
//     column holds the addend's index there. link_fixup_addend reads either.
//
// Who writes what: the import (and a code generator, and the tests' links made by hand) add the records, and define
// the symbols they added before their atoms existed; after that, only the linker writes, and only the columns that are
// its own: atoms' address, and symbols' got_slot, dynamic_index, version and reference. The atoms' bytes are the code generator's until the executable's patching, which writes the fields in place.
//
// Memory: link_initialize pushes every column from one arena (link_capacity_bytes says how much), with room for the
// counts it is given: count, place, fill, so the counts come first, from the front end or the test program's options.
// A small program's tables then share a few base pages. Names' bytes go to a name arena of their own. An add past a
// table's capacity, or a name the name arena can't hold, fails and returns 0: nothing is truncated, and link->error
// keeps the first failure.
//
// What the adds enforce, so that the linker can rely on it:
//   - Every id a record holds exists, and every record a table holds was added whole.
//   - An atom of a zero-fill class has no bytes, and any other atom with a size has them. Alignments are powers of two
//     up to 2^BUSTER_LINK_MAX_ALIGNMENT_LOG2.
//   - A symbol defined in an atom (with link_add_symbol or later with link_define_symbol) lies within it, and it is a
//     TLS symbol exactly when the atom's class is TDATA or TBSS.
//   - An absolute symbol (source ABSOLUTE) has no atom, and is neither a TLS variable nor an IFUNC.
//   - An atom's fixups are one range of consecutive ids, sorted by offset, whose fields don't overlap and lie within
//     the atom, which has bytes. The ranges of different atoms don't interleave: an atom's fixups are added together.
//     The ranges are in the order the atoms' first fixups were added, which is atom order when atoms are built one
//     after another.
//   - The priorities are an init or fini array atom's each, by atom in id order.
// link_check verifies what only the whole representation shows, once it is built: every program symbol is defined, a
// TLS kind targets a TLS symbol and no other kind does, a local symbol is referred to only from its own unit, and a
// shared library's symbol only by the kinds that can reach one from an executable: through the GOT (CALL_GOT, LOAD_GOT,
// GOTPCREL and GOTTPOFF), by ABS64, which the executable relocates when it loads, and for a function by CALL, which
// the executable sends through a stub. It checks the fixup rules above again too, for columns that lanes filled
// themselves. Its checks go eight records a vector (link_check_symbols, link_check_priorities and, an atom at a time,
// link_check_atom_fixups, whose one pass over an atom's fixups checks their records and their targets, #4812), the
// records' rows gathered by their ids: it reads every record of a link that is about to be written, which a compile's
// static hello world, whose runtime joins 12,000 fixups, paid for a record at a time (#2546).
//
// Code: link_add_code_fixups turns a code generator's encoded instructions into an atom's fixups
// (docs/object-writer-and-linker.md, "Fixups from the encoder"). The code generator marks each instruction with a
// symbolic field (BUSTER_X86_FORM_FIXUP, linker/link_x86.h) and gives a LinkReference per field: the target and the
// addend as the source has them, and the kind, and each marked instruction's end in its bytes. The form's description
// says how far before the end the field starts, and a PC-relative kind's addend loses that distance, since the
// processor measures from the instruction's end: -4 for call f and lea rax, [rip + x], -5 for cmp byte ptr [rip + x], 1.
// The fields are zero in the atom's bytes, as GNU as writes them, so that an executable patches over them. (#5396
// deleted the encoder that made such bytes; the interface stays for the next code generator.)
//
// Lanes: the tables are plain columns, so a phase split across lanes counts its records per lane, has one lane reserve
// each table's range (count += the total), and has each lane fill its own part of the columns (docs/object-writer-and-
// linker.md, "Lanes", rule 3). The adds below are the one-lane path, which the first implementation and the test
// programs use.
//
// main.c includes this file after lane.c, whose Arena it uses; it includes linker/link_x86.h, whose X86Instruction
// and form descriptions link_add_code_fixups reads. Layout, in this order:
//   - API: the ids, the classes (BUSTER_LINK_CLASS_*), the symbol flags (BUSTER_LINK_SYMBOL_*) and sources
//     (BUSTER_LINK_SOURCE_*), the fixup kinds (BUSTER_LINK_FIXUP_*), the instruction fields they patch (LinkField) and
//     their properties (LinkFixupKind and link_fixup_kinds), LinkError, the tables (LinkNames, LinkAtoms, LinkSymbols,
//     LinkFixups and LinkPriorities), Link, LinkCapacity, LinkReference and the entry points' prototypes.
//   - Names: link_hash, link_hash_rows, link_hash_names, link_add_name and link_add_name_hashed.
//   - Tables: link_capacity_bytes, link_initialize, link_add_atom, link_add_symbol, link_define_symbol, link_add_fixup,
//     link_fixup_addend and link_add_priority.
//   - Code: link_instruction_field, link_kind_fits and link_add_code_fixups.
//   - Checks: link_check_lanes_below, link_check_target, link_groups_valid, link_check_in_set, link_check_gather_bytes,
//     link_check_gather_words, link_check_target_facts, link_fixup_widths, link_check_fixup_batches,
//     link_fixup_fields_valid, link_check_fixup_range, link_check_own_fixups, link_check_fixups, link_check_first,
//     link_check_symbols, link_check_priorities, link_check_atom_fixups and link_check.

#include <buster/base.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>

// CPU architecture dependent includes
#include <buster/isa.h>
#include <buster/linker/link_x86.h>

// The helpers the linker's files share (the encoder defined them until #5396 deleted it).
#ifndef BUSTER_ARRAY_LENGTH
#define BUSTER_ARRAY_LENGTH(x) (sizeof(x) / sizeof((x)[0]))
#endif
#define BUSTER_INLINE static inline __attribute__((always_inline))

// The linkage of the linker's entry points that main.c's units compile in one of them, their home, and call there
// (main.c), in the modules that build on this file (import.c, runtime.c and linker/write.c): a unit of its own, such as
// a benchmark's, has them static, as every other function there.
#ifndef BUSTER_LINKER_ENTRY
#define BUSTER_LINKER_ENTRY static
#endif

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
#define BUSTER_LINK_SOURCE_PROGRAM 1
#define BUSTER_LINK_SOURCE_RUNTIME_SHARED 2
#define BUSTER_LINK_SOURCE_RUNTIME_ARCHIVE 3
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

// The fields of an instruction a fixup can patch, as link_instruction_field classifies them: a branch's rel32, a
// RIP-relative displacement, any other 32-bit displacement or a 32-bit immediate, and a 64-bit immediate or address.
// Fields of 8 and 16 bits, and displacements that aren't 32-bit, are none of these.
typedef enum LinkField
{
    LINK_FIELD_NONE,
    LINK_FIELD_BRANCH32,
    LINK_FIELD_RIP32,
    LINK_FIELD_ABSOLUTE32,
    LINK_FIELD_ABSOLUTE64,
} LinkField;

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

#define BUSTER_LINK_FIELD_BIT(field) (1u << (field))
#define BUSTER_LINK_FIELDS_BRANCH (BUSTER_LINK_FIELD_BIT(LINK_FIELD_BRANCH32))
#define BUSTER_LINK_FIELDS_RIP (BUSTER_LINK_FIELD_BIT(LINK_FIELD_RIP32))
#define BUSTER_LINK_FIELDS_ABSOLUTE32 (BUSTER_LINK_FIELD_BIT(LINK_FIELD_ABSOLUTE32))
#define BUSTER_LINK_FIELDS_ABSOLUTE64 (BUSTER_LINK_FIELD_BIT(LINK_FIELD_ABSOLUTE64))

static const LinkFixupKind link_fixup_kinds[BUSTER_LINK_FIXUP_KINDS] = {
    [BUSTER_LINK_FIXUP_NONE] = {
        .name = "none",
        .width = 0,
        .pc_relative = false,
        .fields = 0,
    },
    [BUSTER_LINK_FIXUP_CALL] = {
        .name = "call",
        .width = 4,
        .pc_relative = true,
        .fields = BUSTER_LINK_FIELDS_BRANCH,
    },
    [BUSTER_LINK_FIXUP_CALL_GOT] = {
        .name = "call_got",
        .width = 4,
        .pc_relative = true,
        .fields = BUSTER_LINK_FIELDS_RIP,
    },
    [BUSTER_LINK_FIXUP_LOAD_GOT] = {
        .name = "load_got",
        .width = 4,
        .pc_relative = true,
        .fields = BUSTER_LINK_FIELDS_RIP,
    },
    [BUSTER_LINK_FIXUP_GOTPCREL] = {
        .name = "gotpcrel",
        .width = 4,
        .pc_relative = true,
        .fields = BUSTER_LINK_FIELDS_RIP,
    },
    [BUSTER_LINK_FIXUP_PC32] = {
        .name = "pc32",
        .width = 4,
        .pc_relative = true,
        .fields = BUSTER_LINK_FIELDS_BRANCH | BUSTER_LINK_FIELDS_RIP,
    },
    [BUSTER_LINK_FIXUP_TPOFF32] = {
        .name = "tpoff32",
        .width = 4,
        .pc_relative = false,
        .fields = BUSTER_LINK_FIELDS_ABSOLUTE32,
    },
    [BUSTER_LINK_FIXUP_GOTTPOFF] = {
        .name = "gottpoff",
        .width = 4,
        .pc_relative = true,
        .fields = BUSTER_LINK_FIELDS_RIP,
    },
    [BUSTER_LINK_FIXUP_ABS64] = {
        .name = "abs64",
        .width = 8,
        .pc_relative = false,
        .fields = BUSTER_LINK_FIELDS_ABSOLUTE64,
    },
    [BUSTER_LINK_FIXUP_PC64] = {
        .name = "pc64",
        .width = 8,
        .pc_relative = true,
        .fields = 0,
    },
    [BUSTER_LINK_FIXUP_ABS32] = {
        .name = "abs32",
        .width = 4,
        .pc_relative = false,
        .fields = BUSTER_LINK_FIELDS_ABSOLUTE32,
    },
    [BUSTER_LINK_FIXUP_ABS32S] = {
        .name = "abs32s",
        .width = 4,
        .pc_relative = false,
        .fields = BUSTER_LINK_FIELDS_ABSOLUTE32,
    },
    [BUSTER_LINK_FIXUP_SIZE32] = {
        .name = "size32",
        .width = 4,
        .pc_relative = false,
        .fields = BUSTER_LINK_FIELDS_ABSOLUTE32,
    },
    [BUSTER_LINK_FIXUP_SIZE64] = {
        .name = "size64",
        .width = 8,
        .pc_relative = false,
        .fields = BUSTER_LINK_FIELDS_ABSOLUTE64,
    },
    [BUSTER_LINK_FIXUP_TLSGD] = {
        .name = "tlsgd",
        .width = 4,
        .pc_relative = true,
        .fields = BUSTER_LINK_FIELDS_RIP,
    },
    [BUSTER_LINK_FIXUP_TLSLD] = {
        .name = "tlsld",
        .width = 4,
        .pc_relative = true,
        .fields = BUSTER_LINK_FIELDS_RIP,
    },
    [BUSTER_LINK_FIXUP_DTPOFF32] = {
        .name = "dtpoff32",
        .width = 4,
        .pc_relative = false,
        .fields = BUSTER_LINK_FIELDS_ABSOLUTE32,
    },
    [BUSTER_LINK_FIXUP_TPOFF64] = {
        .name = "tpoff64",
        .width = 8,
        .pc_relative = false,
        .fields = BUSTER_LINK_FIELDS_ABSOLUTE64,
    },
    [BUSTER_LINK_FIXUP_DTPOFF64] = {
        .name = "dtpoff64",
        .width = 8,
        .pc_relative = false,
        .fields = BUSTER_LINK_FIELDS_ABSOLUTE64,
    },
    [BUSTER_LINK_FIXUP_GOTPC32] = {
        .name = "gotpc32",
        .width = 4,
        .pc_relative = true,
        .fields = BUSTER_LINK_FIELDS_RIP,
    },
    [BUSTER_LINK_FIXUP_GOT64] = {
        .name = "got64",
        .width = 8,
        .pc_relative = false,
        .fields = BUSTER_LINK_FIELDS_ABSOLUTE64,
    },
    [BUSTER_LINK_FIXUP_GOTPC64] = {
        .name = "gotpc64",
        .width = 8,
        .pc_relative = true,
        .fields = BUSTER_LINK_FIELDS_ABSOLUTE64,
    },
    [BUSTER_LINK_FIXUP_GOTOFF64] = {
        .name = "gotoff64",
        .width = 8,
        .pc_relative = false,
        .fields = BUSTER_LINK_FIELDS_ABSOLUTE64,
    },
    [BUSTER_LINK_FIXUP_PLTOFF64] = {
        .name = "pltoff64",
        .width = 8,
        .pc_relative = false,
        .fields = BUSTER_LINK_FIELDS_ABSOLUTE64,
    },
    [BUSTER_LINK_FIXUP_ABS8] = {
        .name = "abs8",
        .width = 1,
        .pc_relative = false,
        .fields = 0,
    },
    [BUSTER_LINK_FIXUP_ABS16] = {
        .name = "abs16",
        .width = 2,
        .pc_relative = false,
        .fields = 0,
    },
    [BUSTER_LINK_FIXUP_PC8] = {
        .name = "pc8",
        .width = 1,
        .pc_relative = true,
        .fields = 0,
    },
    [BUSTER_LINK_FIXUP_PC16] = {
        .name = "pc16",
        .width = 2,
        .pc_relative = true,
        .fields = 0,
    },
    [BUSTER_LINK_FIXUP_GOT32] = {
        .name = "got32",
        .width = 4,
        .pc_relative = false,
        .fields = 0,
    },
    // The gnu2 TLS descriptor access: GOTPC32_TLSDESC's field reaches the symbol's descriptor pair (as
    // TLSGD's does), and TLSDESC_CALL marks the access's call with no field of its own (#4944).
    [BUSTER_LINK_FIXUP_GOTPC32_TLSDESC] = {
        .name = "gotpc32_tlsdesc",
        .width = 4,
        .pc_relative = true,
        .fields = BUSTER_LINK_FIELDS_RIP,
    },
    [BUSTER_LINK_FIXUP_TLSDESC_CALL] = {
        .name = "tlsdesc_call",
        .width = 0,
        .pc_relative = false,
        .fields = 0,
    },
    [BUSTER_LINK_FIXUP_GOTOFF32] = {
        .name = "gotoff32",
        .width = 4,
        .pc_relative = false,
        .fields = BUSTER_LINK_FIELDS_ABSOLUTE32,
    },
};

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

// Optional immutable section groups, published after the producer has built its atoms and symbols. Group 0 and
// atom_groups[0] are null. Every other group belongs to one unit, and its atoms share its COMDAT selection. An absent
// signature symbol (signature == 0 and signature_atom == 0) asks a writer of objects for a local NOTYPE symbol in
// the group's own section. Otherwise signature is an ordinary Link symbol, or signature_atom identifies the section
// whose STT_SECTION symbol is the signature. At most one of the two can be nonzero.
#define BUSTER_LINK_GROUP_COMDAT 1u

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

// A symbolic field of a marked instruction, for link_add_code_fixups.
typedef struct LinkReference LinkReference;
struct LinkReference
{
    // The instruction's index among the code generator's, and which of its fields this is (an X86FixupField).
    uint32_t instruction;
    uint8_t field;
    // BUSTER_LINK_FIXUP_*, without BUSTER_LINK_FIXUP_WIDE.
    uint8_t kind;
    SymbolId target;
    // What the field refers to is target + addend, as the source has it: for a PC-relative kind, before the distance to
    // the instruction's end is taken off.
    int64_t addend;
};

// The 64-bit hash of a name's bytes. A library's exports' index is built on it (ImportNameIndex), so
// link_hash_names computes the same function eight names at a time.
static BUSTER_MAYBE_UNUSED uint64_t link_hash(const uint8_t* bytes, uint64_t length);
// hashes[i] = link_hash(names[i], lengths[i]) for `count` names, eight at a time in vectors.
static BUSTER_MAYBE_UNUSED void link_hash_names(const uint8_t* const* names, const uint32_t* lengths, uint64_t count, uint64_t* hashes);
// At most how many bytes link_initialize pushes for `capacity`: what to reserve for the tables' arena.
static BUSTER_MAYBE_UNUSED uint64_t link_capacity_bytes(LinkCapacity capacity);
// Pushes the columns of every table from `arena`, with room for `capacity`, and has names' bytes copied to `name_arena`.
// Returns false, with LINK_ERROR_FULL and every table without room, if the arena can't hold them or a capacity is
// UINT32_MAX (ids are 32-bit); the arena is then as it was.
static BUSTER_MAYBE_UNUSED bool link_initialize(Link* link, Arena* arena, Arena* name_arena, LinkCapacity capacity);
static BUSTER_MAYBE_UNUSED bool link_initialize_deferred(Link* link, Arena* arena, Arena* name_arena, LinkCapacity capacity, bool defer_fixups);
static BUSTER_MAYBE_UNUSED bool link_reserve_fixups(Link* link, Arena* arena, uint32_t fixups, uint32_t wide_addends, bool elf_types);
// Room for `extra` more atoms, the columns copied to longer ones from `arena` where there is less: false without memory.
static BUSTER_MAYBE_UNUSED bool link_reserve_atoms(Link* link, Arena* arena, uint32_t extra);
// A copy of the name, with its hash: its id, or 0 if the table or the name arena is full or the name is empty.
static BUSTER_MAYBE_UNUSED NameId link_add_name(Link* link, const uint8_t* bytes, uint32_t length);
// The same with the name's hash given, which the caller computed with link_hash or link_hash_names.
static BUSTER_MAYBE_UNUSED NameId link_add_name_hashed(Link* link, const uint8_t* bytes, uint32_t length, uint64_t hash);
// Registers a NUL-terminated borrowed name pointer without copying bytes into name_arena (#4273).
static BUSTER_MAYBE_UNUSED NameId link_add_name_borrowed_hashed(Link* link, const uint8_t* bytes, uint32_t length, uint64_t hash);
// An atom: its id, or 0. Its fixups are added after it, with link_add_fixup or link_add_code_fixups, and its address
// starts at 0.
static BUSTER_MAYBE_UNUSED AtomId link_add_atom(Link* link, uint8_t class, uint8_t alignment_log2, uint64_t size, uint8_t* bytes, uint32_t unit);
// Gives `atom` the input section it came from, as a __start_ and __stop_ reference bounds it: false for an atom that
// doesn't exist, or section bytes without a pointer or a length.
static BUSTER_MAYBE_UNUSED bool link_set_atom_section(Link* link, AtomId atom, String8 section);
// The suffix of `name` after __start_ or __stop_, and whether it is __stop_'s: an empty String8 for another name, or
// one whose suffix isn't a C identifier, which no output section name in C can be.
static BUSTER_MAYBE_UNUSED String8 link_bound_suffix(const Link* link, NameId name, bool* stop);
// Takes `delta` off each of `count` ids that isn't 0, the id of nothing: the ids of records that link_move_* moved down
// by it, 16 at a time, the last ones under a mask.
static BUSTER_MAYBE_UNUSED void link_rebase_ids(uint32_t* ids, uint64_t count, uint32_t delta);
// A symbol, defined in `atom` at `value` or (atom 0) defined later with link_define_symbol, elsewhere or nowhere: its id,
// or 0. The linker's columns start at 0.
static BUSTER_MAYBE_UNUSED SymbolId link_add_symbol(Link* link, NameId name, AtomId atom, uint64_t value, uint64_t size, uint8_t flags, uint8_t source);
// Defines a symbol added without an atom (a function the code refers to before it is encoded). Returns false if it has
// an atom already, or the definition breaks the symbol rules.
static BUSTER_MAYBE_UNUSED bool link_define_symbol(Link* link, SymbolId symbol, AtomId atom, uint64_t value, uint64_t size);
// A fixup of `atom`'s field at `offset`, of `kind` (without BUSTER_LINK_FIXUP_WIDE), which the addend gets if it doesn't
// fit in int32: its id, or 0. It must follow the atom's other fixups, in id and in offset.
static BUSTER_MAYBE_UNUSED FixupId link_add_fixup(Link* link, AtomId atom, uint32_t offset, uint8_t kind, SymbolId target, int64_t addend);
// A fixup's addend, from the side table if it is wide.
static BUSTER_MAYBE_UNUSED int64_t link_fixup_addend(const Link* link, FixupId fixup);
// Compares two priority values numerically. Returns -1, 0 or 1.
static BUSTER_MAYBE_UNUSED int link_priority_compare(const LinkPriorityRef* a, const LinkPriorityRef* b);
// Gives `atom`, an init or fini array atom after every atom that has one, decimal digits `digits` of `length` (an
// arbitrary-length decimal value, or 65535 - value with `complement`), which it borrows. Returns false if the table is
// full, or the atom or the priority breaks those rules.
static BUSTER_MAYBE_UNUSED bool link_add_priority_digits(Link* link, AtomId atom, const uint8_t* digits, uint32_t length, bool complement);
// Gives `atom`, an init or fini array atom after every atom that has one, a numeric priority. Returns false if the
// table is full, or the atom or the priority breaks those rules.
static BUSTER_MAYBE_UNUSED bool link_add_priority(Link* link, AtomId atom, uint64_t priority);
// Adds the fixups of `atom`, whose bytes are `instructions` encoded from the atom's start: one fixup per reference.
// fixup_ends are the ends of the instructions marked with BUSTER_X86_FORM_FIXUP in those bytes, of
// which there are `marked`. References are sorted by instruction, and an instruction's displacement comes before its
// immediate; every marked instruction has at least one, and every reference's instruction is marked. Returns false if
// they don't match, or if a field isn't one its kind can patch (link_instruction_field and LinkFixupKind.fields; and
// CALL_GOT only on call and jmp, LOAD_GOT only on mov r64 and GOTTPOFF only on mov and add r64, without a segment
// override, since linkers rewrite those instructions); the fixups added before the failure stay.
static BUSTER_MAYBE_UNUSED bool link_add_code_fixups(Link* link, AtomId atom, const X86Instruction* instructions, uint64_t instruction_count, const uint32_t* fixup_ends,
                                                         uint64_t marked, const LinkReference* references, uint64_t reference_count);
// Checks what only the whole representation shows (see the rules above) and returns the first problem, which it also
// records in link->error, or LINK_ERROR_NONE.
static BUSTER_MAYBE_UNUSED LinkError link_check(Link* link);
// link_check by every lane of the calling thread's group (lane.c), each a range of the symbols and of the atoms, with
// the same result on every lane. A link without a problem passes in a lane's share of the time; a link with one is
// checked again by link_check on lane 0, whose first problem it returns, and records in link->error.
static BUSTER_MAYBE_UNUSED LinkError link_check_lanes(Link* link);

// Records the link's first failure.
static void link_fail(Link* link, LinkError error)
{
    if (link->error == LINK_ERROR_NONE)
    {
        link->error = error;
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// Names

// The name hash: eight bytes at a time, the last eight or fewer zero-extended (at least one word, so the empty name has
// one), each word mixed in with an XOR, a 64-bit multiplication and a shift that folds the product's high half into its
// low half; then SplitMix64's finalizer (THIRD_PARTY_NOTICES.md has its reference). The length is in the seed, so that
// names that differ only in trailing zero bytes differ. Each step is an AVX-512 instruction on eight 64-bit lanes
// (vpxorq, vpmullq, vpsrlq), which is what lets link_hash_names give each of eight names what link_hash gives it.
#define BUSTER_LINK_HASH_SEED 0x243F6A8885A308D3ull
#define BUSTER_LINK_HASH_MULTIPLIER 0x9E3779B97F4A7C15ull
#define BUSTER_LINK_HASH_FINISH0 0xbf58476d1ce4e5b9ull
#define BUSTER_LINK_HASH_FINISH1 0x94d049bb133111ebull
// link_hash_names' batch, and the longest name it hashes in vectors: a 64-byte load each. A longer one goes to
// link_hash.
#define BUSTER_LINK_HASH_BATCH 8
#define BUSTER_LINK_HASH_VECTOR_BYTES 64

static uint64_t link_hash_finish(uint64_t hash)
{
    uint64_t result = (hash ^ (hash >> 30)) * BUSTER_LINK_HASH_FINISH0;
    result = (result ^ (result >> 27)) * BUSTER_LINK_HASH_FINISH1;
    return result ^ (result >> 31);
}

// The last word's bytes, zero-extended: the masked load reads only the `take` bytes the name has, and faults on none
// past them. Its mask is the low `take` bits of 0xff, so take is 0 through 8.
static uint64_t link_hash_tail_word(const uint8_t* bytes, uint64_t take)
{
    const __mmask16 mask = (__mmask16)_bzhi_u32(0xffu, (uint32_t)take);
    return (uint64_t)_mm_cvtsi128_si64(_mm_maskz_loadu_epi8(mask, bytes));
}

// Every load is within the name. The full words are constant-length loads (one mov each); only the last partial word,
// if any, is a masked load.
static uint64_t link_hash(const uint8_t* bytes, uint64_t length)
{
    uint64_t hash = BUSTER_LINK_HASH_SEED ^ length;
    const uint64_t full_words = length / 8;
    const uint64_t tail = length % 8;
    for (uint64_t i = 0; i < full_words; i += 1)
    {
        uint64_t word = 0;
        memcpy(&word, bytes + i * 8, 8);
        hash = (hash ^ word) * BUSTER_LINK_HASH_MULTIPLIER;
        hash ^= hash >> 32;
    }
    if (tail != 0 || length == 0)
    {
        const uint64_t word = link_hash_tail_word(bytes + full_words * 8, tail);
        hash = (hash ^ word) * BUSTER_LINK_HASH_MULTIPLIER;
        hash ^= hash >> 32;
    }
    return link_hash_finish(hash);
}

static __m512i link_hash_finish_vector(__m512i hash)
{
    __m512i result = _mm512_mullo_epi64(_mm512_xor_si512(hash, _mm512_srli_epi64(hash, 30)), _mm512_set1_epi64((long long)BUSTER_LINK_HASH_FINISH0));
    result = _mm512_mullo_epi64(_mm512_xor_si512(result, _mm512_srli_epi64(result, 27)), _mm512_set1_epi64((long long)BUSTER_LINK_HASH_FINISH1));
    return _mm512_xor_si512(result, _mm512_srli_epi64(result, 31));
}

// Transposes `word_count` 64-bit words across eight rows so that words[j] holds word j of rows 0 to 7.
static void link_transpose_words_n(const __m512i* rows, __m512i* words, uint64_t word_count)
{
    const __m512i t0 = _mm512_unpacklo_epi64(rows[0], rows[1]);
    const __m512i t2 = _mm512_unpacklo_epi64(rows[2], rows[3]);
    const __m512i t4 = _mm512_unpacklo_epi64(rows[4], rows[5]);
    const __m512i t6 = _mm512_unpacklo_epi64(rows[6], rows[7]);
    // Words 0, 1, 8, 9, 4, 5, 12, 13 and 2, 3, 10, 11, 6, 7, 14, 15 of the pair (_mm512_set_epi64 lists the last first).
    const __m512i even = _mm512_set_epi64(13, 12, 5, 4, 9, 8, 1, 0);
    const __m512i s0 = _mm512_permutex2var_epi64(t0, even, t2);
    const __m512i s4 = _mm512_permutex2var_epi64(t4, even, t6);
    words[0] = _mm512_shuffle_i64x2(s0, s4, 0x44);
    if (word_count > 1)
    {
        const __m512i t1 = _mm512_unpackhi_epi64(rows[0], rows[1]);
        const __m512i t3 = _mm512_unpackhi_epi64(rows[2], rows[3]);
        const __m512i t5 = _mm512_unpackhi_epi64(rows[4], rows[5]);
        const __m512i t7 = _mm512_unpackhi_epi64(rows[6], rows[7]);
        const __m512i s2 = _mm512_permutex2var_epi64(t1, even, t3);
        const __m512i s6 = _mm512_permutex2var_epi64(t5, even, t7);
        words[1] = _mm512_shuffle_i64x2(s2, s6, 0x44);
        if (word_count > 2)
        {
            const __m512i odd = _mm512_set_epi64(15, 14, 7, 6, 11, 10, 3, 2);
            const __m512i s1 = _mm512_permutex2var_epi64(t0, odd, t2);
            const __m512i s3 = _mm512_permutex2var_epi64(t1, odd, t3);
            const __m512i s5 = _mm512_permutex2var_epi64(t4, odd, t6);
            const __m512i s7 = _mm512_permutex2var_epi64(t5, odd, t7);
            words[2] = _mm512_shuffle_i64x2(s1, s5, 0x44);
            words[3] = _mm512_shuffle_i64x2(s3, s7, 0x44);
            if (word_count > 4)
            {
                words[4] = _mm512_shuffle_i64x2(s0, s4, 0xee);
                words[5] = _mm512_shuffle_i64x2(s2, s6, 0xee);
                words[6] = _mm512_shuffle_i64x2(s1, s5, 0xee);
                words[7] = _mm512_shuffle_i64x2(s3, s7, 0xee);
            }
        }
    }
}

static inline void link_transpose_words(const __m512i* rows, __m512i* words)
{
    link_transpose_words_n(rows, words, BUSTER_LINK_HASH_BATCH);
}

// `steps` words of eight names mixed into their hashes: words[j] holds the names' word `first + j`, and each is mixed
// into the lanes whose names have it (word_counts). Every lane has word_count >= 1, so first == 0 step 0 is always live.
static __m512i link_hash_mix_steps(__m512i hash, const __m512i* words, __m512i word_counts, uint64_t first, uint64_t steps)
{
    const __m512i multiplier = _mm512_set1_epi64((long long)BUSTER_LINK_HASH_MULTIPLIER);
    const uint64_t min_words = _mm512_reduce_min_epu64(word_counts);
    const uint64_t unconditional = min_words > first ? (min_words - first < steps ? min_words - first : steps) : 0;
    __m512i result = hash;
    uint64_t j = 0;
    for (; j < unconditional; j += 1)
    {
        result = _mm512_mullo_epi64(_mm512_xor_si512(result, words[j]), multiplier);
        result = _mm512_xor_si512(result, _mm512_srli_epi64(result, 32));
    }
    for (; j < steps; j += 1)
    {
        const __mmask8 active = _mm512_cmpgt_epu64_mask(word_counts, _mm512_set1_epi64((long long)(first + j)));
        __m512i mixed = _mm512_mullo_epi64(_mm512_xor_si512(result, words[j]), multiplier);
        mixed = _mm512_xor_si512(mixed, _mm512_srli_epi64(mixed, 32));
        result = _mm512_mask_mov_epi64(result, active, mixed);
    }
    return result;
}

// Eight words of eight names mixed into their hashes, as link_hash_mix_steps does: as many of them as the longest of
// the names has past `first` (word_counts, at least one of which is past it).
static inline __m512i link_hash_mix(__m512i hash, const __m512i* words, __m512i word_counts, uint64_t first)
{
    const uint64_t most = _mm512_reduce_max_epu64(word_counts) - first;
    return link_hash_mix_steps(hash, words, word_counts, first, most < BUSTER_LINK_HASH_BATCH ? most : BUSTER_LINK_HASH_BATCH);
}

// The words a name of each length has: eight bytes each, and one for the empty name.
static __m512i link_hash_word_counts(__m512i lengths)
{
    return _mm512_max_epu64(_mm512_srli_epi64(_mm512_add_epi64(lengths, _mm512_set1_epi64(7)), 3), _mm512_set1_epi64(1));
}

// The hashes of eight names of up to 64 bytes, rows[lane] holding a name's bytes and zeros past its length: the rows
// transposed so that a vector holds word j of the eight names, then the words mixed in lane by lane while a lane's name
// has them. Each lane's hash is link_hash's for its name; a longer name's is not, and is the caller's to replace.
static BUSTER_MAYBE_UNUSED __m512i link_hash_rows(const __m512i* rows, __m512i lengths)
{
    __m512i words[BUSTER_LINK_HASH_BATCH];
    const __m512i word_counts = link_hash_word_counts(lengths);
    const uint64_t max_words = _mm512_reduce_max_epu64(word_counts);
    link_transpose_words_n(rows, words, max_words);
    const __m512i seeded = _mm512_xor_si512(_mm512_set1_epi64((long long)BUSTER_LINK_HASH_SEED), lengths);
    return link_hash_finish_vector(link_hash_mix_steps(seeded, words, word_counts, 0, max_words < BUSTER_LINK_HASH_BATCH ? max_words : BUSTER_LINK_HASH_BATCH));
}

// Finishes one lane's remaining 8-byte words starting at `word_offset` and any trailing bytes, before link_hash_finish.
static inline uint64_t link_hash_tail_scalar(uint64_t hash, const uint8_t* ptr, uint32_t length, uint64_t word_offset)
{
    const uint64_t full_words = length / 8;
    const uint64_t tail = length % 8;
    for (uint64_t i = word_offset; i < full_words; i += 1)
    {
        uint64_t word = 0;
        memcpy(&word, ptr + i * 8, 8);
        hash = (hash ^ word) * BUSTER_LINK_HASH_MULTIPLIER;
        hash ^= hash >> 32;
    }
    if (tail != 0)
    {
        const uint64_t word = link_hash_tail_word(ptr + full_words * 8, tail);
        hash = (hash ^ word) * BUSTER_LINK_HASH_MULTIPLIER;
        hash ^= hash >> 32;
    }
    return hash;
}

// Hashes two lanes' remaining full 8-byte words in lockstep so Zen 5's dual multipliers overlap their imul chains, then finishes each lane.
static inline void link_hash_tail_scalar2(uint64_t* hash0, const uint8_t* ptr0, uint32_t length0, uint64_t* hash1, const uint8_t* ptr1, uint32_t length1, uint64_t word_offset)
{
    uint64_t h0 = *hash0;
    uint64_t h1 = *hash1;
    const uint64_t full0 = length0 / 8;
    const uint64_t full1 = length1 / 8;
    const uint64_t shared = full0 < full1 ? full0 : full1;
    for (uint64_t i = word_offset; i < shared; i += 1)
    {
        uint64_t word0 = 0;
        uint64_t word1 = 0;
        memcpy(&word0, ptr0 + i * 8, 8);
        memcpy(&word1, ptr1 + i * 8, 8);
        h0 = (h0 ^ word0) * BUSTER_LINK_HASH_MULTIPLIER;
        h1 = (h1 ^ word1) * BUSTER_LINK_HASH_MULTIPLIER;
        h0 ^= h0 >> 32;
        h1 ^= h1 >> 32;
    }
    const uint64_t next = shared > word_offset ? shared : word_offset;
    *hash0 = link_hash_tail_scalar(h0, ptr0, length0, next);
    *hash1 = link_hash_tail_scalar(h1, ptr1, length1, next);
}

// Mixes remaining 64-byte chunks from `(start_word_offset, start_offset)` across up to `batch` active lanes without reading past lengths[lane].
static inline __m512i link_hash_batch_tail_from(__m512i hash, __m512i word_counts, uint64_t max_words, const uint8_t* const* names, const uint32_t* lengths, uint32_t batch,
                                                  uint64_t start_word_offset, uint64_t start_offset)
{
    bool done = false;
    for (uint64_t word_offset = start_word_offset, offset = start_offset; !done && word_offset < max_words;
         word_offset += BUSTER_LINK_HASH_BATCH, offset += BUSTER_LINK_HASH_VECTOR_BYTES)
    {
        const __mmask8 active_mask = _mm512_cmpgt_epu64_mask(word_counts, _mm512_set1_epi64((long long)word_offset));
        uint32_t m = (uint32_t)active_mask;
        const uint32_t pop = (uint32_t)__builtin_popcount(m);
        if (pop <= 3)
        {
            uint64_t state[BUSTER_LINK_HASH_BATCH];
            _mm512_storeu_si512(state, hash);
            if (pop >= 2)
            {
                const uint32_t l0 = (uint32_t)__builtin_ctz(m);
                m &= m - 1;
                const uint32_t l1 = (uint32_t)__builtin_ctz(m);
                m &= m - 1;
                link_hash_tail_scalar2(&state[l0], names[l0], lengths[l0], &state[l1], names[l1], lengths[l1], word_offset);
            }
            if (m != 0)
            {
                const uint32_t lane = (uint32_t)__builtin_ctz(m);
                state[lane] = link_hash_tail_scalar(state[lane], names[lane], lengths[lane], word_offset);
            }
            hash = _mm512_loadu_si512(state);
            done = true;
        }
        else
        {
            __m512i rows[BUSTER_LINK_HASH_BATCH];
            for (uint32_t lane = 0; lane < batch; lane += 1)
            {
                const uint32_t length = lengths[lane];
                const uint64_t remaining = length > offset ? length - offset : 0;
                rows[lane] = remaining >= BUSTER_LINK_HASH_VECTOR_BYTES ? _mm512_loadu_si512(names[lane] + offset) :
                             remaining != 0                           ? _mm512_maskz_loadu_epi8(_bzhi_u64(~0ull, (uint32_t)remaining), names[lane] + offset) :
                                                                        _mm512_setzero_si512();
            }
            for (uint32_t lane = batch; lane < BUSTER_LINK_HASH_BATCH; lane += 1)
            {
                rows[lane] = _mm512_setzero_si512();
            }
            __m512i words[BUSTER_LINK_HASH_BATCH];
            const uint64_t chunk_words = max_words - word_offset < BUSTER_LINK_HASH_BATCH ? max_words - word_offset : BUSTER_LINK_HASH_BATCH;
            link_transpose_words_n(rows, words, chunk_words);
            hash = link_hash_mix_steps(hash, words, word_counts, word_offset, chunk_words);
        }
    }
    return link_hash_finish_vector(hash);
}

// Hashes up to `batch` names starting from preloaded chunk-0 `rows0` (and optional chunk-1 `rows1`) and continues past it when needed.
static __m512i link_hash_batch_rows2(const __m512i* rows0, const __m512i* rows1, __m512i lengths, const uint8_t* const* names, const uint32_t* scalar_lengths, uint32_t batch)
{
    __m512i words[BUSTER_LINK_HASH_BATCH];
    const __m512i word_counts = link_hash_word_counts(lengths);
    const uint64_t max_words = _mm512_reduce_max_epu64(word_counts);
    link_transpose_words_n(rows0, words, max_words);
    const __m512i seeded = _mm512_xor_si512(_mm512_set1_epi64((long long)BUSTER_LINK_HASH_SEED), lengths);
    const uint64_t first_steps = max_words < BUSTER_LINK_HASH_BATCH ? max_words : BUSTER_LINK_HASH_BATCH;
    __m512i mixed = link_hash_mix_steps(seeded, words, word_counts, 0, first_steps);
    __m512i result;
    if (BUSTER_LIKELY(max_words <= BUSTER_LINK_HASH_BATCH))
    {
        result = link_hash_finish_vector(mixed);
    }
    else
    {
        const __mmask8 long_mask = _mm512_cmpgt_epu64_mask(word_counts, _mm512_set1_epi64(BUSTER_LINK_HASH_BATCH));
        uint32_t m = (uint32_t)long_mask;
        const uint32_t pop = (uint32_t)__builtin_popcount(m);
        if (pop <= 3)
        {
            uint64_t state[BUSTER_LINK_HASH_BATCH];
            _mm512_storeu_si512(state, mixed);
            if (pop >= 2)
            {
                const uint32_t l0 = (uint32_t)__builtin_ctz(m);
                m &= m - 1;
                const uint32_t l1 = (uint32_t)__builtin_ctz(m);
                m &= m - 1;
                link_hash_tail_scalar2(&state[l0], names[l0], scalar_lengths[l0], &state[l1], names[l1], scalar_lengths[l1], BUSTER_LINK_HASH_BATCH);
            }
            if (m != 0)
            {
                const uint32_t lane = (uint32_t)__builtin_ctz(m);
                state[lane] = link_hash_tail_scalar(state[lane], names[lane], scalar_lengths[lane], BUSTER_LINK_HASH_BATCH);
            }
            result = link_hash_finish_vector(_mm512_loadu_si512(state));
        }
        else if (rows1 != 0)
        {
            const uint64_t chunk1_words = max_words - BUSTER_LINK_HASH_BATCH < BUSTER_LINK_HASH_BATCH ? max_words - BUSTER_LINK_HASH_BATCH : BUSTER_LINK_HASH_BATCH;
            link_transpose_words_n(rows1, words, chunk1_words);
            mixed = link_hash_mix_steps(mixed, words, word_counts, BUSTER_LINK_HASH_BATCH, chunk1_words);
            if (max_words <= 2 * BUSTER_LINK_HASH_BATCH)
            {
                result = link_hash_finish_vector(mixed);
            }
            else
            {
                result = link_hash_batch_tail_from(mixed, word_counts, max_words, names, scalar_lengths, batch, 2 * BUSTER_LINK_HASH_BATCH,
                                                   2 * BUSTER_LINK_HASH_VECTOR_BYTES);
            }
        }
        else
        {
            result = link_hash_batch_tail_from(mixed, word_counts, max_words, names, scalar_lengths, batch, BUSTER_LINK_HASH_BATCH, BUSTER_LINK_HASH_VECTOR_BYTES);
        }
    }
    return result;
}

// Hashes up to `batch` names starting from preloaded chunk-0 `rows` and continues past 64 bytes when any name exceeds it.
static __m512i link_hash_batch_rows(const __m512i* rows, __m512i lengths, const uint8_t* const* names, const uint32_t* scalar_lengths, uint32_t batch)
{
    return link_hash_batch_rows2(rows, 0, lengths, names, scalar_lengths, batch);
}

// Hashes 1 to 8 arbitrary-length names eight lanes at a time in 64-byte SIMD chunks without scalar fallback.
static __m512i link_hash_batch(const uint8_t* const* names, const uint32_t* lengths, uint32_t batch)
{
    __m512i rows[BUSTER_LINK_HASH_BATCH];
    for (uint32_t lane = 0; lane < batch; lane += 1)
    {
        const uint32_t length = lengths[lane];
        const uint64_t loaded = length < BUSTER_LINK_HASH_VECTOR_BYTES ? length : BUSTER_LINK_HASH_VECTOR_BYTES;
        rows[lane] = loaded != 0 ? _mm512_maskz_loadu_epi8(_bzhi_u64(~0ull, (uint32_t)loaded), names[lane]) : _mm512_setzero_si512();
    }
    for (uint32_t lane = batch; lane < BUSTER_LINK_HASH_BATCH; lane += 1)
    {
        rows[lane] = _mm512_setzero_si512();
    }
    const __m512i length_vector = _mm512_cvtepu32_epi64(_mm256_maskz_loadu_epi32((__mmask8)_bzhi_u32(0xff, batch), lengths));
    return link_hash_batch_rows(rows, length_vector, names, lengths, batch);
}

// Each batch of eight: eight names hashed at a time in 64-byte SIMD chunks across all lengths, without touching bytes
// past each name's length or loading when zero bytes remain (avoiding Zen 5 fault-suppression stalls on null pointers).
static void link_hash_names(const uint8_t* const* names, const uint32_t* lengths, uint64_t count, uint64_t* hashes)
{
    for (uint64_t i = 0; i < count; i += BUSTER_LINK_HASH_BATCH)
    {
        const uint32_t batch = count - i < BUSTER_LINK_HASH_BATCH ? (uint32_t)(count - i) : BUSTER_LINK_HASH_BATCH;
        _mm512_mask_storeu_epi64(hashes + i, (__mmask8)_bzhi_u32(0xff, batch), link_hash_batch(names + i, lengths + i, batch));
    }
}

static NameId link_add_name(Link* link, const uint8_t* bytes, uint32_t length)
{
    return link_add_name_hashed(link, bytes, length, link_hash(bytes, length));
}

static NameId link_add_name_hashed(Link* link, const uint8_t* bytes, uint32_t length, uint64_t hash)
{
    LinkNames* names = &link->names;
    NameId result = 0;
    if (names->count == names->capacity)
    {
        link_fail(link, LINK_ERROR_FULL);
    }
    else if (length == 0)
    {
        link_fail(link, LINK_ERROR_RECORD);
    }
    else
    {
        uint8_t* copy = arena_push(link->name_arena, (uint64_t)length + 1, 1);
        if (copy == 0)
        {
            link_fail(link, LINK_ERROR_FULL);
        }
        else
        {
            memcpy(copy, bytes, length);
            copy[length] = 0;
            result = names->count;
            names->bytes[result] = copy;
            names->length[result] = length;
            names->hash[result] = hash;
            names->count += 1;
        }
    }
    return result;
}

static NameId link_add_name_borrowed_hashed(Link* link, const uint8_t* bytes, uint32_t length, uint64_t hash)
{
    LinkNames* names = &link->names;
    NameId result = 0;
    if (names->count == names->capacity)
    {
        link_fail(link, LINK_ERROR_FULL);
    }
    else if (length == 0 || bytes == 0)
    {
        link_fail(link, LINK_ERROR_RECORD);
    }
    else
    {
        result = names->count;
        names->bytes[result] = bytes;
        names->length[result] = length;
        names->hash[result] = hash;
        names->count += 1;
    }
    return result;
}

// ---------------------------------------------------------------------------------------------------------------------
// Tables

// Each column starts on a cache line of its own.
#define BUSTER_LINK_COLUMN_ALIGNMENT 64

// Each table's bytes per record, over its columns, and its number of columns.
#define BUSTER_LINK_NAME_BYTES (sizeof(const uint8_t*) + sizeof(uint32_t) + sizeof(uint64_t))
#define BUSTER_LINK_NAME_COLUMNS 3
#define BUSTER_LINK_ATOM_BYTES                                                                                                         \
    (2 * sizeof(uint8_t) + sizeof(uint32_t) + sizeof(uint64_t) + sizeof(String8) + sizeof(uint8_t*) + sizeof(FixupId) + sizeof(uint32_t) + \
     sizeof(uint64_t) + sizeof(uint32_t) + sizeof(uint64_t) + sizeof(uint64_t))
#define BUSTER_LINK_ATOM_COLUMNS 12
#define BUSTER_LINK_SYMBOL_BYTES (sizeof(NameId) + sizeof(AtomId) + 2 * sizeof(uint64_t) + 2 * sizeof(uint8_t) + 2 * sizeof(uint32_t) + sizeof(uint16_t) + sizeof(uint32_t))
#define BUSTER_LINK_SYMBOL_COLUMNS 10
#define BUSTER_LINK_FIXUP_BYTES (sizeof(uint32_t) + sizeof(SymbolId) + sizeof(int32_t) + sizeof(uint8_t) + sizeof(uint32_t))
#define BUSTER_LINK_FIXUP_COLUMNS 5
_Static_assert(BUSTER_LINK_FIXUP_BYTES == 17, "a fixup is 17 bytes");

static uint64_t link_capacity_bytes(LinkCapacity capacity)
{
    const uint64_t padding = BUSTER_LINK_COLUMN_ALIGNMENT - 1;
    uint64_t result = ((uint64_t)capacity.names + 1) * BUSTER_LINK_NAME_BYTES + BUSTER_LINK_NAME_COLUMNS * padding;
    result += ((uint64_t)capacity.atoms + 1) * BUSTER_LINK_ATOM_BYTES + BUSTER_LINK_ATOM_COLUMNS * padding;
    result += ((uint64_t)capacity.symbols + 1) * BUSTER_LINK_SYMBOL_BYTES + BUSTER_LINK_SYMBOL_COLUMNS * padding;
    result += ((uint64_t)capacity.fixups + 1) * BUSTER_LINK_FIXUP_BYTES + BUSTER_LINK_FIXUP_COLUMNS * padding;
    result += ((uint64_t)capacity.wide_addends + 1) * sizeof(int64_t) + padding;
    result += ((uint64_t)capacity.priorities + 1) * (sizeof(AtomId) + sizeof(LinkPriorityRef)) + 2 * padding;
    return result;
}

// A column of `records` elements of `element_bytes`, record 0 cleared, while every column before it has fit: 0, and
// *fits false, once one hasn't.
static void* link_push_column(Arena* arena, uint32_t records, uint64_t element_bytes, bool* fits)
{
    void* result = 0;
    if (*fits)
    {
        result = arena_push_array(arena, records, element_bytes, BUSTER_LINK_COLUMN_ALIGNMENT);
        *fits = result != 0;
    }
    if (result != 0)
    {
        memset(result, 0, element_bytes);
    }
    return result;
}

static bool link_reserve_fixups(Link* link, Arena* arena, uint32_t fixups, uint32_t wide_addends, bool elf_types)
{
    const uint64_t saved = arena != 0 ? arena->length : 0;
    bool fits = arena != 0 && fixups < UINT32_MAX && wide_addends < UINT32_MAX;
    if (fits)
    {
        const uint32_t fixup_slots = fixups + 1;
        const uint32_t wide_slots = wide_addends + 1;
        link->fixups.offset = link_push_column(arena, fixup_slots, sizeof(*link->fixups.offset), &fits);
        link->fixups.target = link_push_column(arena, fixup_slots, sizeof(*link->fixups.target), &fits);
        link->fixups.addend = link_push_column(arena, fixup_slots, sizeof(*link->fixups.addend), &fits);
        link->fixups.kind = link_push_column(arena, fixup_slots, sizeof(*link->fixups.kind), &fits);
        link->fixups.elf_type = elf_types ? link_push_column(arena, fixup_slots, sizeof(*link->fixups.elf_type), &fits) : 0;
        link->fixups.wide_addends = link_push_column(arena, wide_slots, sizeof(*link->fixups.wide_addends), &fits);
        if (fits)
        {
            link->fixups.count = 1;
            link->fixups.capacity = fixup_slots;
            link->fixups.wide_count = 1;
            link->fixups.wide_capacity = wide_slots;
        }
    }
    if (!fits && arena != 0)
    {
        arena_pop_to(arena, saved);
    }
    return fits;
}

// A copy of a column's first `count` entries in one of `capacity`.
static void* link_longer_column(Arena* arena, const void* column, uint32_t count, uint32_t capacity, uint64_t bytes, bool* fits)
{
    void* result = link_push_column(arena, capacity, bytes, fits);
    if (*fits)
    {
        memcpy(result, column, count * bytes);
    }
    return result;
}

static bool link_reserve_atoms(Link* link, Arena* arena, uint32_t extra)
{
    LinkAtoms atoms = link->atoms;
    const uint64_t saved = arena->length;
    const uint64_t capacity = (uint64_t)atoms.count + extra;
    bool fits = capacity <= UINT32_MAX;
    if (fits && capacity > atoms.capacity)
    {
        const uint32_t count = atoms.count;
        const uint32_t slots = (uint32_t)capacity;
        atoms.class = link_longer_column(arena, atoms.class, count, slots, sizeof(*atoms.class), &fits);
        atoms.alignment_log2 = link_longer_column(arena, atoms.alignment_log2, count, slots, sizeof(*atoms.alignment_log2), &fits);
        atoms.unit = link_longer_column(arena, atoms.unit, count, slots, sizeof(*atoms.unit), &fits);
        atoms.size = link_longer_column(arena, atoms.size, count, slots, sizeof(*atoms.size), &fits);
        atoms.section = link_longer_column(arena, atoms.section, count, slots, sizeof(*atoms.section), &fits);
        atoms.bytes = link_longer_column(arena, atoms.bytes, count, slots, sizeof(*atoms.bytes), &fits);
        atoms.fixup_begin = link_longer_column(arena, atoms.fixup_begin, count, slots, sizeof(*atoms.fixup_begin), &fits);
        atoms.fixup_count = link_longer_column(arena, atoms.fixup_count, count, slots, sizeof(*atoms.fixup_count), &fits);
        atoms.address = link_longer_column(arena, atoms.address, count, slots, sizeof(*atoms.address), &fits);
        atoms.type = link_longer_column(arena, atoms.type, count, slots, sizeof(*atoms.type), &fits);
        atoms.entsize = link_longer_column(arena, atoms.entsize, count, slots, sizeof(*atoms.entsize), &fits);
        atoms.flags = link_longer_column(arena, atoms.flags, count, slots, sizeof(*atoms.flags), &fits);
        atoms.capacity = slots;
        if (fits)
        {
            link->atoms = atoms;
        }
        else
        {
            arena_pop_to(arena, saved);
        }
    }
    return fits;
}

static bool link_initialize_deferred(Link* link, Arena* arena, Arena* name_arena, LinkCapacity capacity, bool defer_fixups)
{
    const uint64_t length = arena->length;
    Link result = {
        .name_arena = name_arena,
        .error = LINK_ERROR_NONE,
    };
    bool fits = capacity.names < UINT32_MAX && capacity.atoms < UINT32_MAX && capacity.symbols < UINT32_MAX && capacity.fixups < UINT32_MAX &&
                capacity.wide_addends < UINT32_MAX && capacity.priorities < UINT32_MAX;
    if (fits)
    {
        const uint32_t names = capacity.names + 1;
        const uint32_t atoms = capacity.atoms + 1;
        const uint32_t symbols = capacity.symbols + 1;
        const uint32_t fixups = capacity.fixups + 1;
        const uint32_t wide_addends = capacity.wide_addends + 1;
        const uint32_t priorities = capacity.priorities + 1;
        result.names.bytes = link_push_column(arena, names, sizeof(*result.names.bytes), &fits);
        result.names.length = link_push_column(arena, names, sizeof(*result.names.length), &fits);
        result.names.hash = link_push_column(arena, names, sizeof(*result.names.hash), &fits);
        result.atoms.class = link_push_column(arena, atoms, sizeof(*result.atoms.class), &fits);
        result.atoms.alignment_log2 = link_push_column(arena, atoms, sizeof(*result.atoms.alignment_log2), &fits);
        result.atoms.unit = link_push_column(arena, atoms, sizeof(*result.atoms.unit), &fits);
        result.atoms.size = link_push_column(arena, atoms, sizeof(*result.atoms.size), &fits);
        result.atoms.section = link_push_column(arena, atoms, sizeof(*result.atoms.section), &fits);
        result.atoms.bytes = link_push_column(arena, atoms, sizeof(*result.atoms.bytes), &fits);
        result.atoms.fixup_begin = link_push_column(arena, atoms, sizeof(*result.atoms.fixup_begin), &fits);
        result.atoms.fixup_count = link_push_column(arena, atoms, sizeof(*result.atoms.fixup_count), &fits);
        result.atoms.address = link_push_column(arena, atoms, sizeof(*result.atoms.address), &fits);
        result.atoms.type = link_push_column(arena, atoms, sizeof(*result.atoms.type), &fits);
        result.atoms.entsize = link_push_column(arena, atoms, sizeof(*result.atoms.entsize), &fits);
        result.atoms.flags = link_push_column(arena, atoms, sizeof(*result.atoms.flags), &fits);
        result.symbols.name = link_push_column(arena, symbols, sizeof(*result.symbols.name), &fits);
        result.symbols.atom = link_push_column(arena, symbols, sizeof(*result.symbols.atom), &fits);
        result.symbols.value = link_push_column(arena, symbols, sizeof(*result.symbols.value), &fits);
        result.symbols.size = link_push_column(arena, symbols, sizeof(*result.symbols.size), &fits);
        result.symbols.flags = link_push_column(arena, symbols, sizeof(*result.symbols.flags), &fits);
        result.symbols.source = link_push_column(arena, symbols, sizeof(*result.symbols.source), &fits);
        result.symbols.got_slot = link_push_column(arena, symbols, sizeof(*result.symbols.got_slot), &fits);
        result.symbols.dynamic_index = link_push_column(arena, symbols, sizeof(*result.symbols.dynamic_index), &fits);
        result.symbols.version = link_push_column(arena, symbols, sizeof(*result.symbols.version), &fits);
        result.symbols.reference = link_push_column(arena, symbols, sizeof(*result.symbols.reference), &fits);
        if (!defer_fixups)
        {
            result.fixups.offset = link_push_column(arena, fixups, sizeof(*result.fixups.offset), &fits);
            result.fixups.target = link_push_column(arena, fixups, sizeof(*result.fixups.target), &fits);
            result.fixups.addend = link_push_column(arena, fixups, sizeof(*result.fixups.addend), &fits);
            result.fixups.kind = link_push_column(arena, fixups, sizeof(*result.fixups.kind), &fits);
            result.fixups.elf_type = link_push_column(arena, fixups, sizeof(*result.fixups.elf_type), &fits);
            result.fixups.wide_addends = link_push_column(arena, wide_addends, sizeof(*result.fixups.wide_addends), &fits);
        }
        result.priorities.atom = link_push_column(arena, priorities, sizeof(*result.priorities.atom), &fits);
        result.priorities.priority = link_push_column(arena, priorities, sizeof(*result.priorities.priority), &fits);
        if (fits)
        {
            result.names.count = 1;
            result.names.capacity = names;
            result.atoms.count = 1;
            result.atoms.capacity = atoms;
            result.symbols.count = 1;
            result.symbols.capacity = symbols;
            result.fixups.count = 1;
            result.fixups.capacity = defer_fixups ? 1 : fixups;
            result.fixups.wide_count = 1;
            result.fixups.wide_capacity = defer_fixups ? 1 : wide_addends;
            result.priorities.count = 1;
            result.priorities.capacity = priorities;
        }
    }
    if (!fits)
    {
        arena_pop_to(arena, length);
        result = (Link){
            .name_arena = name_arena,
            .error = LINK_ERROR_FULL,
        };
    }
    *link = result;
    return fits;
}

static bool link_initialize(Link* link, Arena* arena, Arena* name_arena, LinkCapacity capacity)
{
    return link_initialize_deferred(link, arena, name_arena, capacity, false);
}

// Whether atoms of the class have no bytes.
static bool link_class_is_zero_fill(uint8_t class)
{
    return class == BUSTER_LINK_CLASS_TBSS || class == BUSTER_LINK_CLASS_BSS;
}

// Whether an atom's class is one the loader's dynamic relocations write: the RELRO and RW segments with bytes.
static BUSTER_MAYBE_UNUSED bool link_class_is_written(uint8_t class)
{
    return class == BUSTER_LINK_CLASS_TDATA || class == BUSTER_LINK_CLASS_INIT_ARRAY || class == BUSTER_LINK_CLASS_FINI_ARRAY ||
           class == BUSTER_LINK_CLASS_PREINIT_ARRAY || class == BUSTER_LINK_CLASS_DATA_RELRO || class == BUSTER_LINK_CLASS_DATA;
}

// The canonical PLT entries of a position-dependent executable (#4950, #5555), as a bitset by symbol: the imported
// functions whose addresses the link has to know, which PC32, PC64, ABS32 and ABS32S fixups reach, and the ABS64 ones of
// atoms that nothing writes. Each one's stub stands for the function everywhere, so it is exported there.
static BUSTER_MAYBE_UNUSED void link_mark_canonical(const Link* link, uint64_t* marks)
{
    static const uint8_t direct[16] = {
        [BUSTER_LINK_FIXUP_PC32] = 0x80, [BUSTER_LINK_FIXUP_PC64] = 0x80, [BUSTER_LINK_FIXUP_ABS32] = 0x80, [BUSTER_LINK_FIXUP_ABS32S] = 0x80, [BUSTER_LINK_FIXUP_ABS64] = 0x40,
    };
    const __m512i lookup = _mm512_broadcast_i32x4(_mm_loadu_si128((const __m128i*)direct));
    const uint8_t* kinds = link->fixups.kind;
    memset(marks, 0, ((uint64_t)link->symbols.count + 63) / 64 * sizeof(*marks));
    for (AtomId atom = 1; atom < link->atoms.count; atom += 1)
    {
        const __m512i wanted = _mm512_set1_epi8((char)(link_class_is_written(link->atoms.class[atom]) ? 0x80 : 0xc0));
        const FixupId begin = link->atoms.fixup_begin[atom];
        const uint32_t count = link->atoms.fixup_count[atom];
        for (uint32_t first = 0; first < count; first += 64)
        {
            const __mmask64 lanes = _bzhi_u64(UINT64_MAX, count - first < 64 ? count - first : 64);
            const __m512i kind = _mm512_and_si512(_mm512_maskz_loadu_epi8(lanes, kinds + begin + first), _mm512_set1_epi8(BUSTER_LINK_FIXUP_KIND));
            const __mmask64 known = _mm512_mask_cmplt_epu8_mask(lanes, kind, _mm512_set1_epi8(16));
            for (uint64_t hits = _mm512_mask_test_epi8_mask(known, _mm512_shuffle_epi8(lookup, kind), wanted); hits != 0; hits &= hits - 1)
            {
                const SymbolId target = link->fixups.target[begin + first + (uint32_t)__builtin_ctzll(hits)];
                const uint8_t source = link->symbols.source[target];
                if ((source == BUSTER_LINK_SOURCE_RUNTIME_SHARED || source == BUSTER_LINK_SOURCE_FOREIGN_SHARED) &&
                    (link->symbols.flags[target] & BUSTER_LINK_SYMBOL_TYPE) == BUSTER_LINK_SYMBOL_FUNCTION)
                {
                    marks[target / 64] |= 1ull << (target % 64);
                }
            }
        }
    }
}

static bool link_class_is_tls(uint8_t class)
{
    return class == BUSTER_LINK_CLASS_TDATA || class == BUSTER_LINK_CLASS_TBSS;
}

static AtomId link_add_atom(Link* link, uint8_t class, uint8_t alignment_log2, uint64_t size, uint8_t* bytes, uint32_t unit)
{
    LinkAtoms* atoms = &link->atoms;
    const bool bytes_valid = link_class_is_zero_fill(class) ? bytes == 0 : bytes != 0 || size == 0;
    AtomId result = 0;
    if (atoms->count == atoms->capacity)
    {
        link_fail(link, LINK_ERROR_FULL);
    }
    else if (class == BUSTER_LINK_CLASS_NONE || class >= BUSTER_LINK_CLASS_COUNT || alignment_log2 > BUSTER_LINK_MAX_ALIGNMENT_LOG2 || !bytes_valid)
    {
        link_fail(link, LINK_ERROR_RECORD);
    }
    else
    {
        result = atoms->count;
        atoms->class[result] = class;
        atoms->alignment_log2[result] = alignment_log2;
        atoms->unit[result] = unit;
        atoms->size[result] = size;
        atoms->section[result] = (String8){ 0 };
        atoms->bytes[result] = bytes;
        atoms->fixup_begin[result] = 0;
        atoms->fixup_count[result] = 0;
        atoms->address[result] = 0;
        atoms->type[result] = 0;
        atoms->entsize[result] = 0;
        atoms->flags[result] = 0;
        atoms->count += 1;
    }
    return result;
}

static bool link_set_atom_section(Link* link, AtomId atom, String8 section)
{
    const bool result = atom != 0 && atom < link->atoms.count && (section.length == 0 || section.pointer != 0);
    if (result)
    {
        link->atoms.section[atom] = section;
        if (section.length != 0)
        {
            link->has_section_names = true;
        }
    }
    return result;
}

// Whether `bytes` of `length` are a C identifier: a letter or '_' first, then letters, digits and '_'.
static bool link_c_identifier(const uint8_t* bytes, uint64_t length)
{
    bool result = length != 0 && !(bytes[0] >= '0' && bytes[0] <= '9');
    for (uint64_t i = 0; result && i < length; i += 1)
    {
        const uint8_t c = bytes[i];
        result = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
    }
    return result;
}

// The suffix of the `length`-byte name `bytes` after __start_ or __stop_, and whether it is __stop_'s: an empty String8
// for another name, or one whose suffix isn't a C identifier, which no output section name in C can be.
static String8 link_bound_suffix_bytes(const uint8_t* bytes, uint32_t length, bool* stop)
{
    const bool start_prefix = length > 8 && memcmp(bytes, "__start_", 8) == 0;
    const bool is_stop = length > 7 && memcmp(bytes, "__stop_", 7) == 0;
    const uint32_t prefix = start_prefix ? 8 : is_stop ? 7 : length;
    const String8 suffix = { .pointer = (char*)bytes + prefix, .length = length - prefix };
    if (stop != 0)
    {
        *stop = is_stop;
    }
    return link_c_identifier((const uint8_t*)suffix.pointer, suffix.length) ? suffix : (String8){ 0 };
}

static String8 link_bound_suffix(const Link* link, NameId name, bool* stop)
{
    String8 result = { 0 };
    if (name != 0 && name < link->names.count)
    {
        result = link_bound_suffix_bytes(link->names.bytes[name], link->names.length[name], stop);
    }
    else if (stop != 0)
    {
        *stop = false;
    }
    return result;
}

// A phase's index of section names. A slot is zero or the one-based id of its bounded spelling in names.
typedef struct LinkSectionIndex LinkSectionIndex;
struct LinkSectionIndex
{
    const String8* names;
    uint32_t* slots;
    uint64_t mask;
};

static BUSTER_MAYBE_UNUSED LinkSectionIndex link_section_index(Arena* arena, const String8* names, uint32_t capacity)
{
    uint64_t slots = 2;
    while (slots < 2 * (uint64_t)capacity)
    {
        slots *= 2;
    }
    LinkSectionIndex index = {
        .names = names,
        .slots = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, slots),
        .mask = slots - 1,
    };
    if (index.slots != NULL)
    {
        memset(index.slots, 0, slots * sizeof(*index.slots));
    }
    return index;
}

// The matching or first empty slot. At most half the slots are occupied.
static BUSTER_MAYBE_UNUSED uint32_t* link_section_slot(const LinkSectionIndex* index, String8 name)
{
    uint64_t slot = link_hash((const uint8_t*)name.pointer, name.length) & index->mask;
    while (index->slots[slot] != 0)
    {
        const String8 key = index->names[index->slots[slot] - 1];
        if (key.length == name.length && memcmp(key.pointer, name.pointer, name.length) == 0)
        {
            break;
        }
        slot = (slot + 1) & index->mask;
    }
    return &index->slots[slot];
}

static void link_rebase_ids(uint32_t* ids, uint64_t count, uint32_t delta)
{
    const __m512i step = _mm512_set1_epi32((int)delta);
    for (uint64_t first = 0; delta != 0 && first < count; first += 16)
    {
        const uint64_t left = count - first;
        const __mmask16 loaded = (__mmask16)_bzhi_u32(0xffff, (uint32_t)(left < 16 ? left : 16));
        const __m512i old = _mm512_maskz_loadu_epi32(loaded, ids + first);
        _mm512_mask_storeu_epi32(ids + first, loaded, _mm512_mask_sub_epi32(old, _mm512_test_epi32_mask(old, old), old, step));
    }
}

// Flags whose type is one the representation has: each of its bindings exists.
static bool link_symbol_flags_are_valid(uint8_t flags)
{
    const uint8_t type = flags & BUSTER_LINK_SYMBOL_TYPE;
    return type == BUSTER_LINK_SYMBOL_NOTYPE || type == BUSTER_LINK_SYMBOL_OBJECT || type == BUSTER_LINK_SYMBOL_FUNCTION || type == BUSTER_LINK_SYMBOL_TLS ||
           type == BUSTER_LINK_SYMBOL_IFUNC || type == BUSTER_LINK_SYMBOL_COMMON ||
           (type == BUSTER_LINK_SYMBOL_SECTION && (flags & BUSTER_LINK_SYMBOL_BINDING) == BUSTER_LINK_SYMBOL_LOCAL);
}

// An Elf64_Sym's st_info for symbol flags: their type and binding, BUSTER_LINK_SYMBOL_UNIQUE's STB_GNU_UNIQUE (10), and
// a common symbol's STT_OBJECT, as a linker writes the object it allocates for one.
static BUSTER_MAYBE_UNUSED uint8_t link_symbol_elf_info(uint8_t flags)
{
    const bool unique = (flags & BUSTER_LINK_SYMBOL_BINDING) == BUSTER_LINK_SYMBOL_UNIQUE;
    const uint8_t type = (flags & BUSTER_LINK_SYMBOL_TYPE) == BUSTER_LINK_SYMBOL_COMMON ? BUSTER_LINK_SYMBOL_OBJECT : flags & BUSTER_LINK_SYMBOL_TYPE;
    return (uint8_t)(unique ? 10u << 4 | type : (flags & BUSTER_LINK_SYMBOL_BINDING) | type);
}

// Whether a symbol with `flags` can be defined in `atom`, which exists, at `value` with `size`: within the atom, and a
// TLS symbol exactly when the atom is a TLS one.
static bool link_symbol_fits(const Link* link, AtomId atom, uint64_t value, uint64_t size, uint8_t flags)
{
    const uint64_t atom_size = link->atoms.size[atom];
    const bool tls = (flags & BUSTER_LINK_SYMBOL_TYPE) == BUSTER_LINK_SYMBOL_TLS;
    return value <= atom_size && size <= atom_size - value && tls == link_class_is_tls(link->atoms.class[atom]);
}

// Whether a symbol with `flags` can be absolute: in no atom, and neither a TLS variable nor an IFUNC, which need one.
static bool link_absolute_fits(AtomId atom, uint8_t flags)
{
    const uint8_t type = flags & BUSTER_LINK_SYMBOL_TYPE;
    return atom == 0 && type != BUSTER_LINK_SYMBOL_TLS && type != BUSTER_LINK_SYMBOL_IFUNC;
}

static SymbolId link_add_symbol(Link* link, NameId name, AtomId atom, uint64_t value, uint64_t size, uint8_t flags, uint8_t source)
{
    LinkSymbols* symbols = &link->symbols;
    SymbolId result = 0;
    if (symbols->count == symbols->capacity)
    {
        link_fail(link, LINK_ERROR_FULL);
    }
    else if (name >= link->names.count || atom >= link->atoms.count)
    {
        link_fail(link, LINK_ERROR_ID);
    }
    else if (!link_symbol_flags_are_valid(flags) || source >= BUSTER_LINK_SOURCE_COUNT || (atom != 0 && !link_symbol_fits(link, atom, value, size, flags)) ||
             (source == BUSTER_LINK_SOURCE_ABSOLUTE && !link_absolute_fits(atom, flags)))
    {
        link_fail(link, LINK_ERROR_RECORD);
    }
    else
    {
        result = symbols->count;
        symbols->name[result] = name;
        symbols->atom[result] = atom;
        symbols->value[result] = value;
        symbols->size[result] = size;
        symbols->flags[result] = flags;
        symbols->source[result] = source;
        symbols->got_slot[result] = 0;
        symbols->dynamic_index[result] = 0;
        symbols->version[result] = 0;
        symbols->reference[result] = 0;
        symbols->count += 1;
    }
    return result;
}

static bool link_define_symbol(Link* link, SymbolId symbol, AtomId atom, uint64_t value, uint64_t size)
{
    LinkSymbols* symbols = &link->symbols;
    bool result = false;
    if (symbol == 0 || symbol >= symbols->count || atom == 0 || atom >= link->atoms.count)
    {
        link_fail(link, LINK_ERROR_ID);
    }
    else if (symbols->atom[symbol] != 0 || symbols->source[symbol] == BUSTER_LINK_SOURCE_ABSOLUTE || !link_symbol_fits(link, atom, value, size, symbols->flags[symbol]))
    {
        link_fail(link, LINK_ERROR_RECORD);
    }
    else
    {
        symbols->atom[symbol] = atom;
        symbols->value[symbol] = value;
        symbols->size[symbol] = size;
        result = true;
    }
    return result;
}

// Whether a fixup of `kind` at `offset` can follow the fixups of `atom`, which exists: a kind that exists, an atom with
// bytes whose field it lies within, and if the atom has fixups, a range that is the table's last and a field after its
// last fixup's.
static bool link_fixup_follows(const Link* link, AtomId atom, uint32_t offset, uint8_t kind)
{
    const LinkAtoms* atoms = &link->atoms;
    const uint32_t count = atoms->fixup_count[atom];
    bool result = kind != BUSTER_LINK_FIXUP_NONE && kind < BUSTER_LINK_FIXUP_KINDS && atoms->bytes[atom] != 0;
    if (result)
    {
        result = (uint64_t)offset + link_fixup_kinds[kind].width <= atoms->size[atom];
    }
    if (result && count != 0)
    {
        const FixupId last = atoms->fixup_begin[atom] + count - 1;
        const uint8_t last_kind = link->fixups.kind[last] & BUSTER_LINK_FIXUP_KIND;
        result = last + 1 == link->fixups.count && (uint64_t)link->fixups.offset[last] + link_fixup_kinds[last_kind].width <= offset;
    }
    return result;
}

static FixupId link_add_fixup(Link* link, AtomId atom, uint32_t offset, uint8_t kind, SymbolId target, int64_t addend)
{
    LinkFixups* fixups = &link->fixups;
    const bool wide = addend < INT32_MIN || addend > INT32_MAX;
    FixupId result = 0;
    if (fixups->count == fixups->capacity || (wide && fixups->wide_count == fixups->wide_capacity))
    {
        link_fail(link, LINK_ERROR_FULL);
    }
    else if (atom == 0 || atom >= link->atoms.count || target == 0 || target >= link->symbols.count)
    {
        link_fail(link, LINK_ERROR_ID);
    }
    else if (!link_fixup_follows(link, atom, offset, kind))
    {
        link_fail(link, LINK_ERROR_RECORD);
    }
    else
    {
        result = fixups->count;
        fixups->offset[result] = offset;
        fixups->target[result] = target;
        fixups->kind[result] = kind;
        if (fixups->elf_type != 0)
        {
            fixups->elf_type[result] = 0;
        }
        fixups->addend[result] = (int32_t)addend;
        if (wide)
        {
            // The index, as the column's 32 bits.
            fixups->kind[result] = kind | BUSTER_LINK_FIXUP_WIDE;
            fixups->addend[result] = (int32_t)fixups->wide_count;
            fixups->wide_addends[fixups->wide_count] = addend;
            fixups->wide_count += 1;
        }
        if (link->atoms.fixup_count[atom] == 0)
        {
            link->atoms.fixup_begin[atom] = result;
        }
        link->atoms.fixup_count[atom] += 1;
        fixups->count += 1;
    }
    return result;
}

static int64_t link_fixup_addend(const Link* link, FixupId fixup)
{
    const int32_t addend = link->fixups.addend[fixup];
    int64_t result = addend;
    if ((link->fixups.kind[fixup] & BUSTER_LINK_FIXUP_WIDE) != 0)
    {
        result = link->fixups.wide_addends[(uint32_t)addend];
    }
    return result;
}

// Whether atoms of the class are an init, fini or preinit array's entries.
static bool link_class_is_array(uint8_t class)
{
    return class == BUSTER_LINK_CLASS_INIT_ARRAY || class == BUSTER_LINK_CLASS_FINI_ARRAY || class == BUSTER_LINK_CLASS_PREINIT_ARRAY;
}

static bool link_priority_digits_valid(const uint8_t* digits, uint32_t length, bool complement)
{
    bool result = digits != 0 && length != 0;
    uint32_t value = 0;
    for (uint32_t i = 0; result && i < length; i += 1)
    {
        const uint8_t digit = digits[i];
        result = digit >= '0' && digit <= '9';
        if (result && complement)
        {
            const uint32_t number = (uint32_t)(digit - '0');
            result = value <= (UINT16_MAX - number) / 10;
            value = result ? value * 10 + number : value;
        }
    }
    return result;
}

static void link_priority_effective(const LinkPriorityRef* priority, uint8_t buffer[6], const uint8_t** digits, uint32_t* length)
{
    if ((priority->flags & BUSTER_LINK_PRIORITY_COMPLEMENT) != 0)
    {
        uint32_t value = 0;
        for (uint32_t i = 0; i < priority->length; i += 1)
        {
            value = value * 10 + (uint32_t)(priority->digits[i] - '0');
        }
        uint32_t effective = UINT16_MAX - value;
        uint32_t count = 0;
        do
        {
            buffer[count] = (uint8_t)('0' + effective % 10);
            effective /= 10;
            count += 1;
        } while (effective != 0);
        for (uint32_t i = 0; i < count / 2; i += 1)
        {
            const uint8_t swap = buffer[i];
            buffer[i] = buffer[count - 1 - i];
            buffer[count - 1 - i] = swap;
        }
        *digits = buffer;
        *length = count;
    }
    else
    {
        const uint8_t* first = priority->digits;
        uint32_t count = priority->length;
        while (count > 1 && first[0] == '0')
        {
            first += 1;
            count -= 1;
        }
        *digits = first;
        *length = count;
    }
}

static int link_priority_compare(const LinkPriorityRef* a, const LinkPriorityRef* b)
{
    uint8_t a_buffer[6] = { 0 };
    uint8_t b_buffer[6] = { 0 };
    const uint8_t* a_digits = 0;
    const uint8_t* b_digits = 0;
    uint32_t a_length = 0;
    uint32_t b_length = 0;
    link_priority_effective(a, a_buffer, &a_digits, &a_length);
    link_priority_effective(b, b_buffer, &b_digits, &b_length);
    int result = 0;
    if (a_length != b_length)
    {
        result = a_length < b_length ? -1 : 1;
    }
    else
    {
        const int order = memcmp(a_digits, b_digits, a_length);
        result = order < 0 ? -1 : order > 0 ? 1 : 0;
    }
    return result;
}

static bool link_add_priority_digits(Link* link, AtomId atom, const uint8_t* digits, uint32_t length, bool complement)
{
    LinkPriorities* priorities = &link->priorities;
    const uint32_t count = priorities->count;
    bool result = false;
    if (count == priorities->capacity)
    {
        link_fail(link, LINK_ERROR_FULL);
    }
    else if (atom == 0 || atom >= link->atoms.count)
    {
        link_fail(link, LINK_ERROR_ID);
    }
    else if (!link_class_is_array(link->atoms.class[atom]) || !link_priority_digits_valid(digits, length, complement) ||
             (count > 1 && priorities->atom[count - 1] >= atom))
    {
        link_fail(link, LINK_ERROR_RECORD);
    }
    else
    {
        priorities->atom[count] = atom;
        priorities->priority[count] = (LinkPriorityRef){
            .digits = digits,
            .length = length,
            .flags = complement ? BUSTER_LINK_PRIORITY_COMPLEMENT : 0,
        };
        priorities->count += 1;
        result = true;
    }
    return result;
}

static bool link_add_priority(Link* link, AtomId atom, uint64_t priority)
{
    uint8_t text[20];
    uint32_t length = 0;
    do
    {
        text[length] = (uint8_t)('0' + priority % 10);
        length += 1;
        priority /= 10;
    } while (priority != 0);
    for (uint32_t i = 0; i < length / 2; i += 1)
    {
        const uint8_t swap = text[i];
        text[i] = text[length - 1 - i];
        text[length - 1 - i] = swap;
    }
    LinkPriorities* priorities = &link->priorities;
    bool result = false;
    if (priorities->count == priorities->capacity)
    {
        link_fail(link, LINK_ERROR_FULL);
    }
    else if (atom == 0 || atom >= link->atoms.count)
    {
        link_fail(link, LINK_ERROR_ID);
    }
    else if (!link_class_is_array(link->atoms.class[atom]) || (priorities->count > 1 && priorities->atom[priorities->count - 1] >= atom))
    {
        link_fail(link, LINK_ERROR_RECORD);
    }
    else
    {
        uint8_t* copy = arena_push(link->name_arena, length, 1);
        if (copy == 0)
        {
            link_fail(link, LINK_ERROR_FULL);
        }
        else
        {
            memcpy(copy, text, length);
            result = link_add_priority_digits(link, atom, copy, length, false);
        }
    }
    return result;
}

// ---------------------------------------------------------------------------------------------------------------------
// Code

// What field `field` of an instruction is (LinkField), from its form and operands. A memory operand's displacement is
// 32-bit when it is RIP-relative, absolute or index-only. After a base it is 32-bit when explicitly requested or
// when it doesn't fit in a scaled byte (symbolic operands normally use INT32_MIN as their placeholder).
static LinkField link_instruction_field(const X86Instruction* instruction, const X86FormDescription* form, X86FixupField field)
{
    const uint8_t mode = instruction->mode;
    const bool has_modrm = form->encoding == BUSTER_X86_ENCODING_R || (form->encoding & BUSTER_X86_ENCODING_DIGIT) != 0;
    const bool memory = has_modrm && (form->rm & BUSTER_X86_OPERAND_MEMORY) != 0 && (mode & BUSTER_X86_MODE_MEMORY) != 0;
    // (The division only where a displacement after a base reads it: most references are branches and RIP-relative ones.)
    const bool based = field == X86_FIXUP_DISPLACEMENT && form->relative_bytes == 0 && memory && (mode & BUSTER_X86_MODE_RIP) == 0 && (mode & BUSTER_X86_MODE_BASE) != 0;
    const int32_t scale = based ? form->disp8_scale : 1;
    const int32_t scaled = based ? instruction->displacement / scale : 0;
    const bool short_displacement = based && !(mode & BUSTER_X86_MODE_DISP32) && instruction->displacement % scale == 0 && scaled >= -128 && scaled <= 127;
    LinkField result = LINK_FIELD_NONE;
    if (field == X86_FIXUP_DISPLACEMENT && form->relative_bytes == 4)
    {
        result = LINK_FIELD_BRANCH32;
    }
    else if (field == X86_FIXUP_DISPLACEMENT && form->relative_bytes == 0 && memory && (mode & BUSTER_X86_MODE_RIP) != 0)
    {
        result = LINK_FIELD_RIP32;
    }
    else if (field == X86_FIXUP_DISPLACEMENT && form->relative_bytes == 0 && memory && ((mode & BUSTER_X86_MODE_BASE) == 0 || !short_displacement))
    {
        result = LINK_FIELD_ABSOLUTE32;
    }
    else if (field == X86_FIXUP_IMMEDIATE && form->immediate_bytes == 4)
    {
        result = LINK_FIELD_ABSOLUTE32;
    }
    else if (field == X86_FIXUP_IMMEDIATE && form->immediate_bytes == 8)
    {
        result = LINK_FIELD_ABSOLUTE64;
    }
    return result;
}

// Whether `kind` can patch the instruction's field: one of the kind's fields and, for the kinds whose instructions
// linkers rewrite (call and jmp through the GOT into direct ones, mov from the GOT into lea, initial-exec into
// local-exec), one of those instructions.
static bool link_kind_fits(uint8_t kind, const X86Instruction* instruction, const X86FormDescription* description, X86FixupField field)
{
    const uint32_t form = instruction->form & BUSTER_X86_FORM_NUMBER;
    bool result = kind < BUSTER_LINK_FIXUP_KINDS && (link_fixup_kinds[kind].fields & BUSTER_LINK_FIELD_BIT(link_instruction_field(instruction, description, field))) != 0;
    if (kind == BUSTER_LINK_FIXUP_CALL_GOT)
    {
        result = result && (form == X86_FORM_CALL_RM64 || form == X86_FORM_JMP_RM64);
    }
    else if (kind == BUSTER_LINK_FIXUP_LOAD_GOT)
    {
        result = result && form == X86_FORM_MOV_R64_RM64;
    }
    else if (kind == BUSTER_LINK_FIXUP_GOTTPOFF)
    {
        result = result && (form == X86_FORM_MOV_R64_RM64 || form == X86_FORM_ADD_R64_RM64);
    }
    else if (kind == BUSTER_LINK_FIXUP_TLSGD || kind == BUSTER_LINK_FIXUP_TLSLD || kind == BUSTER_LINK_FIXUP_DTPOFF32 || kind == BUSTER_LINK_FIXUP_TPOFF64 ||
             kind == BUSTER_LINK_FIXUP_DTPOFF64)
    {
        // Only imported objects have them (see the kinds above).
        result = false;
    }
    return result;
}

// Scalar, a reference at a time: a version of eight references a batch (their instructions, forms' descriptions, kinds
// and ends gathered, ten gathers a batch) took 69 microseconds more on the 9700X over sqlite3.c's 22,406 references in
// 2,602 bodies (#3393): Zen 5 issues gathers slowly, and a body's 8.6 references on average make short batches.
static bool link_add_code_fixups(Link* link, AtomId atom, const X86Instruction* instructions, uint64_t instruction_count, const uint32_t* fixup_ends,
                                 uint64_t marked, const LinkReference* references, uint64_t reference_count)
{
    bool result = atom != 0 && atom < link->atoms.count;
    if (!result)
    {
        link_fail(link, LINK_ERROR_ID);
    }
    // The previous reference's instruction and field, and its instruction's ordinal among the marked ones: one less
    // than the first's, before the first, so that it wraps to 0 there.
    uint64_t previous = UINT64_MAX;
    uint8_t previous_field = X86_FIXUP_IMMEDIATE;
    uint64_t ordinal = UINT64_MAX;
    for (uint64_t i = 0; result && i < reference_count; i += 1)
    {
        const LinkReference* reference = &references[i];
        const uint64_t index = reference->instruction;
        const bool next_instruction = previous == UINT64_MAX || index > previous;
        const bool next_field = index == previous && previous_field == X86_FIXUP_DISPLACEMENT && reference->field == X86_FIXUP_IMMEDIATE;
        ordinal += next_instruction ? 1 : 0;
        // The instruction's form's description, which its field's class and its distance from the end read (#3393: once).
        const X86FormDescription* description = index < instruction_count ? x86_form_description(instructions[index].form) : NULL;
        result = index < instruction_count && (next_instruction || next_field) && reference->field <= X86_FIXUP_IMMEDIATE && ordinal < marked &&
                 (instructions[index].form & BUSTER_X86_FORM_FIXUP) != 0 && link_kind_fits(reference->kind, &instructions[index], description, reference->field);
        uint32_t offset = 0;
        int64_t addend = reference->addend;
        if (result)
        {
            const uint32_t end = fixup_ends[ordinal];
            const uint32_t distance = description->immediate_bytes +
                                      (reference->field == X86_FIXUP_DISPLACEMENT ? (description->relative_bytes != 0 ? description->relative_bytes : 4u) : 0u);
            offset = end - distance;
            result = distance <= end && !(link_fixup_kinds[reference->kind].pc_relative && __builtin_sub_overflow(reference->addend, (int64_t)distance, &addend));
        }
        if (!result)
        {
            link_fail(link, LINK_ERROR_FIELD);
        }
        else
        {
            result = link_add_fixup(link, atom, offset, reference->kind, reference->target, addend) != 0;
        }
        if (result)
        {
            // The placeholder's bytes cleared: a field of 8 bytes at most, by one masked store.
            _mm_mask_storeu_epi8(link->atoms.bytes[atom] + offset, (__mmask16)_bzhi_u32(0xffff, link_fixup_kinds[reference->kind].width), _mm_setzero_si128());
        }
        previous = index;
        previous_field = reference->field;
    }
    // Every marked instruction has a reference.
    if (result && ordinal + 1 != marked)
    {
        link_fail(link, LINK_ERROR_FIELD);
        result = false;
    }
    return result;
}

// ---------------------------------------------------------------------------------------------------------------------
// Checks

// link_check's vectors: eight records a batch, one in each 64-bit lane, a mask of the lanes whose record exists.
#define BUSTER_LINK_CHECK_BATCH 8

static __mmask8 link_check_lanes_below(uint64_t count)
{
    return (__mmask8)_bzhi_u32(0xff, count < BUSTER_LINK_CHECK_BATCH ? (uint32_t)count : BUSTER_LINK_CHECK_BATCH);
}

// Whether a fixup of `kind` in `atom` can refer to `target`: a TLS kind to a TLS symbol and no other kind to one (but
// a size of either), a local symbol only from its own unit (or an absolute one or an interned STRINGS pool at unit
// zero, which are shared across units), except that terminal EH_FRAME pools at unit zero can refer to the locals of
// their combined units, and a shared library's
// symbol only through the GOT, by its absolute address (which the executable relocates when it loads), or for a function
// by a call (through a stub).
static BUSTER_MAYBE_UNUSED bool link_check_target(const Link* link, AtomId atom, uint8_t kind, SymbolId target)
{
    const uint8_t flags = link->symbols.flags[target];
    const uint8_t source = link->symbols.source[target];
    const bool tls_kind = kind == BUSTER_LINK_FIXUP_TPOFF32 || kind == BUSTER_LINK_FIXUP_GOTTPOFF || kind == BUSTER_LINK_FIXUP_TLSGD || kind == BUSTER_LINK_FIXUP_TLSLD ||
                          kind == BUSTER_LINK_FIXUP_DTPOFF32 || kind == BUSTER_LINK_FIXUP_TPOFF64 || kind == BUSTER_LINK_FIXUP_DTPOFF64 ||
                          kind == BUSTER_LINK_FIXUP_GOTPC32_TLSDESC || kind == BUSTER_LINK_FIXUP_TLSDESC_CALL;
    const bool size_kind = kind == BUSTER_LINK_FIXUP_SIZE32 || kind == BUSTER_LINK_FIXUP_SIZE64;
    const bool tls_target = (flags & BUSTER_LINK_SYMBOL_TYPE) == BUSTER_LINK_SYMBOL_TLS;
    const bool local = (flags & BUSTER_LINK_SYMBOL_BINDING) == BUSTER_LINK_SYMBOL_LOCAL;
    const bool shared = source == BUSTER_LINK_SOURCE_RUNTIME_SHARED || source == BUSTER_LINK_SOURCE_FOREIGN_SHARED;
    bool valid = size_kind || tls_kind == tls_target;
    if (valid && local && source != BUSTER_LINK_SOURCE_ABSOLUTE && link->atoms.unit[atom] != BUSTER_LINK_UNIT_SHARED)
    {
        const AtomId target_atom = link->symbols.atom[target];
        valid = target_atom != 0 && target_atom < link->atoms.count;
        if (valid)
        {
            const uint32_t unit = link->atoms.unit[atom];
            const uint32_t target_unit = link->atoms.unit[target_atom];
            valid = unit == target_unit || target_unit == BUSTER_LINK_UNIT_SHARED ||
                    (target_unit == 0 && link->atoms.class[target_atom] == BUSTER_LINK_CLASS_STRINGS) ||
                    (unit == 0 && link->atoms.class[atom] == BUSTER_LINK_CLASS_EH_FRAME);
        }
    }
    if (valid && shared)
    {
        const bool through_got = kind == BUSTER_LINK_FIXUP_CALL_GOT || kind == BUSTER_LINK_FIXUP_LOAD_GOT || kind == BUSTER_LINK_FIXUP_GOTPCREL || kind == BUSTER_LINK_FIXUP_GOTTPOFF ||
                                 kind == BUSTER_LINK_FIXUP_GOTPC32 || kind == BUSTER_LINK_FIXUP_GOT64 || kind == BUSTER_LINK_FIXUP_GOTPC64 || kind == BUSTER_LINK_FIXUP_PLTOFF64;
        const bool call = kind == BUSTER_LINK_FIXUP_CALL && (flags & BUSTER_LINK_SYMBOL_TYPE) == BUSTER_LINK_SYMBOL_FUNCTION;
        // A position-dependent executable reaches an imported function by its address through a canonical PLT
        // entry (#4950); the writer refuses the same shapes in a PIE, where no canonical entry is made.
        const bool canonical = (kind == BUSTER_LINK_FIXUP_PC32 || kind == BUSTER_LINK_FIXUP_PC64 || kind == BUSTER_LINK_FIXUP_ABS32 ||
                                kind == BUSTER_LINK_FIXUP_ABS32S) &&
                               (flags & BUSTER_LINK_SYMBOL_TYPE) == BUSTER_LINK_SYMBOL_FUNCTION;
        valid = through_got || kind == BUSTER_LINK_FIXUP_TLSGD || kind == BUSTER_LINK_FIXUP_ABS64 || call || canonical ||
                kind == BUSTER_LINK_FIXUP_GOTPC32_TLSDESC || kind == BUSTER_LINK_FIXUP_TLSDESC_CALL;
    }
    return valid;
}

// Group metadata is sparse and optional: the common producer pays no allocation or atom pass. The writer checks
// the unit count and nonempty membership after partitioning; here every referenced id and unit must already agree.
static bool link_groups_valid(const Link* link)
{
    const LinkGroups groups = link->groups;
    bool valid = groups.count == 0 ? groups.data == 0 && groups.atom_groups == 0 && groups.atom_count == 0 :
                 groups.count > 1 && groups.data != 0 && groups.atom_groups != 0 && groups.atom_count == link->atoms.count;
    if (valid && groups.count != 0)
    {
        valid = groups.atom_groups[0] == 0 && groups.data[0].name == 0 && groups.data[0].signature == 0 && groups.data[0].signature_atom == 0 && groups.data[0].unit == 0 && groups.data[0].flags == 0;
    }
    for (uint32_t g = 1; valid && g < groups.count; g += 1)
    {
        const LinkGroup group = groups.data[g];
        valid = group.name != 0 && group.name < link->names.count && group.signature < link->symbols.count && group.signature_atom < link->atoms.count &&
                (group.signature == 0 || group.signature_atom == 0) && (group.flags & ~BUSTER_LINK_GROUP_COMDAT) == 0 &&
                (group.signature_atom == 0 || link->atoms.unit[group.signature_atom] == group.unit);
        if (valid)
        {
            valid = link->names.length[group.name] != 0;
        }
        if (valid && group.signature != 0)
        {
            const SymbolId signature = group.signature;
            const AtomId atom = link->symbols.atom[signature];
            const NameId name = link->symbols.name[signature];
            valid = name != 0 && name < link->names.count && atom < link->atoms.count &&
                    link->names.length[name] == link->names.length[group.name] &&
                    memcmp(link->names.bytes[name], link->names.bytes[group.name], link->names.length[name]) == 0 &&
                    (atom == 0 || link->atoms.unit[atom] == group.unit) &&
                    (link->symbols.flags[signature] & BUSTER_LINK_SYMBOL_TYPE) != BUSTER_LINK_SYMBOL_COMMON;
        }
    }
    for (AtomId atom = 1; valid && groups.count != 0 && atom < link->atoms.count; atom += 1)
    {
        const uint32_t group = groups.atom_groups[atom];
        valid = group < groups.count && (group == 0 || link->atoms.unit[atom] == groups.data[group].unit);
    }
    return valid;
}

// The lanes whose value is one of those whose bits `set` holds (values of 64 or more are in none).
static __mmask8 link_check_in_set(__m512i values, uint64_t set)
{
    return _mm512_test_epi64_mask(_mm512_srlv_epi64(_mm512_set1_epi64((long long)set), values), _mm512_set1_epi64(1));
}

// Byte `index` of `column` in each of the `lanes`, zero-extended (0 in the others): each from the aligned 32-bit word
// that holds it, which is in the same page as the byte, so that no gather reads past a column's last page.
static __m512i link_check_gather_bytes(const uint8_t* column, __m512i index, __mmask8 lanes)
{
    const uintptr_t misalignment = (uintptr_t)column & 3;
    const int* words = (const int*)(uintptr_t)((uintptr_t)column - misalignment);
    const __m512i at = _mm512_add_epi64(index, _mm512_set1_epi64((long long)misalignment));
    const __m256i loaded = _mm512_mask_i64gather_epi32(_mm256_setzero_si256(), lanes, _mm512_srli_epi64(at, 2), words, 4);
    const __m512i shift = _mm512_slli_epi64(_mm512_and_si512(at, _mm512_set1_epi64(3)), 3);
    return _mm512_maskz_and_epi64(lanes, _mm512_srlv_epi64(_mm512_cvtepu32_epi64(loaded), shift), _mm512_set1_epi64(0xff));
}

// Element `index` of a 32-bit column in each of the `lanes`, zero-extended (0 in the others).
static __m512i link_check_gather_words(const uint32_t* column, __m512i index, __mmask8 lanes)
{
    return _mm512_cvtepu32_epi64(_mm512_mask_i64gather_epi32(_mm256_setzero_si256(), lanes, index, (const int*)column, 4));
}

// Facts that a fixup needs about its target. The low 32 bits hold the target atom's unit in full.
#define BUSTER_LINK_TARGET_LOCAL (1ull << 32)
#define BUSTER_LINK_TARGET_PLACED (1ull << 33)
#define BUSTER_LINK_TARGET_POOLED (1ull << 34)
#define BUSTER_LINK_TARGET_TLS (1ull << 35)
#define BUSTER_LINK_TARGET_SHARED (1ull << 36)
#define BUSTER_LINK_TARGET_FUNCTION (1ull << 37)

static __m512i link_check_target_facts(const uint32_t* atom_unit, __m512i atom, __m512i class, __m512i flags, __m512i source, __mmask8 placed)
{
    const uint64_t shared_sources = (1ull << BUSTER_LINK_SOURCE_RUNTIME_SHARED) | (1ull << BUSTER_LINK_SOURCE_FOREIGN_SHARED);
    const __mmask8 absolute = _mm512_cmpeq_epi64_mask(source, _mm512_set1_epi64(BUSTER_LINK_SOURCE_ABSOLUTE));
    const __mmask8 local = _mm512_testn_epi64_mask(flags, _mm512_set1_epi64(BUSTER_LINK_SYMBOL_BINDING)) & (__mmask8)~absolute;
    const __m512i unit = link_check_gather_words(atom_unit, atom, placed & local);
    const __mmask8 pooled = placed & local & _mm512_cmpeq_epi64_mask(class, _mm512_set1_epi64(BUSTER_LINK_CLASS_STRINGS)) & _mm512_testn_epi64_mask(unit, unit);
    const __m512i type = _mm512_and_si512(flags, _mm512_set1_epi64(BUSTER_LINK_SYMBOL_TYPE));
    const __mmask8 tls = _mm512_cmpeq_epi64_mask(type, _mm512_set1_epi64(BUSTER_LINK_SYMBOL_TLS));
    const __mmask8 function = _mm512_cmpeq_epi64_mask(type, _mm512_set1_epi64(BUSTER_LINK_SYMBOL_FUNCTION));
    const __mmask8 shared = link_check_in_set(source, shared_sources);
    return unit | _mm512_maskz_set1_epi64(local, BUSTER_LINK_TARGET_LOCAL) |
           _mm512_maskz_set1_epi64(placed, BUSTER_LINK_TARGET_PLACED) | _mm512_maskz_set1_epi64(pooled, BUSTER_LINK_TARGET_POOLED) |
           _mm512_maskz_set1_epi64(tls, BUSTER_LINK_TARGET_TLS) | _mm512_maskz_set1_epi64(shared, BUSTER_LINK_TARGET_SHARED) |
           _mm512_maskz_set1_epi64(function, BUSTER_LINK_TARGET_FUNCTION);
}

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

// The width of each kind's field, a byte each, for a permute by kind (kinds past the table's are refused before
// their widths matter).
static __m256i link_fixup_widths(void)
{
    uint8_t table[32] = { 0 };
    _Static_assert(BUSTER_LINK_FIXUP_KINDS <= sizeof(table), "fixup widths fit in one byte permute");
    for (uint32_t kind = 1; kind < BUSTER_LINK_FIXUP_KINDS; kind += 1)
    {
        table[kind] = link_fixup_kinds[kind].width;
    }
    return _mm256_loadu_si256((const __m256i*)table);
}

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

// link_check's record rules for the fixups [begin, end) of `atom` (link_check_fixup_batches's), without their targets'.
static BUSTER_MAYBE_UNUSED bool link_fixup_fields_valid(const Link* link, AtomId atom, FixupId begin, uint64_t end)
{
    const LinkCheckColumns columns = link_check_columns(link);
    return link_check_fixup_batches(&columns, atom, begin, end, NULL, false, false) == LINK_ERROR_NONE;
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

// Mark the fixups [begin, end) in `owned` a word at a time, atomically when other lanes can claim bits in the same
// word (`shared`): false if one was marked already, by another atom that owns the same fixup.
static bool link_check_own_fixups(uint64_t* owned, FixupId begin, uint64_t end, bool shared)
{
    bool valid = true;
    for (uint64_t first = begin; valid && first < end;)
    {
        const uint32_t bit = (uint32_t)(first % 64);
        const uint32_t bits = end - first < 64 - bit ? (uint32_t)(end - first) : 64 - bit;
        const uint64_t mask = _bzhi_u64(UINT64_MAX, bits) << bit;
        uint64_t* word = owned + first / 64;
        const uint64_t before = shared ? __atomic_fetch_or(word, mask, __ATOMIC_RELAXED) : *word;
        if (!shared)
        {
            *word = before | mask;
        }
        valid = (before & mask) == 0;
        first += bits;
    }
    return valid;
}

// Whether the atom's fixups are one contiguous range of the table, which it has bytes for, that passes the record
// rules (link_fixup_fields_valid) and that no other atom owns (link_check_own_fixups, which marks it).
static BUSTER_MAYBE_UNUSED bool link_check_fixups(const Link* link, AtomId atom, uint64_t* owned, bool shared)
{
    const FixupId begin = link->atoms.fixup_begin[atom];
    const uint32_t count = link->atoms.fixup_count[atom];
    const uint64_t end = (uint64_t)begin + count;
    bool valid = count == 0 || (begin != 0 && end <= link->fixups.count && link->atoms.bytes[atom] != 0 && link_fixup_fields_valid(link, atom, begin, end));
    valid = valid && link_check_own_fixups(owned, begin, end, shared);
    return valid;
}

// The first error of a batch whose lanes failed as `id`, `binding` and `record` say, by its first failing lane, and
// that lane's first failing rule in link_check's order (an id, then a binding, then a record); LINK_ERROR_NONE if none.
static LinkError link_check_first(__mmask8 id, __mmask8 binding, __mmask8 record)
{
    const uint32_t failed = (uint32_t)(id | binding | record);
    const uint32_t lane = failed != 0 ? (uint32_t)__builtin_ctz(failed) : 0;
    return failed == 0                    ? LINK_ERROR_NONE :
           ((id >> lane) & 1) != 0        ? LINK_ERROR_ID :
           ((binding >> lane) & 1) != 0   ? LINK_ERROR_BINDING :
                                            LINK_ERROR_RECORD;
}

typedef struct LinkCheckedRange LinkCheckedRange;
struct LinkCheckedRange
{
    AtomId atom_begin;
    AtomId atom_end;
    FixupId fixup_begin;
    FixupId fixup_end;
    SymbolId symbol_begin;
    SymbolId symbol_end;
};

// link_check's symbols in [begin, end), eight at a time (link_check_symbol's rules): the first error, by symbol. Reuse
// the loaded columns to publish target facts when several fixups can share them.
static LinkError link_check_symbols_range(const Link* link, uint64_t* targets, const LinkCheckedRange* ranges, uint32_t range_count, uint64_t begin, uint64_t end)
{
    const LinkSymbols* symbols = &link->symbols;
    const LinkAtoms* atoms = &link->atoms;
    const __m512i name_count = _mm512_set1_epi64(link->names.count);
    const __m512i atom_count = _mm512_set1_epi64(atoms->count);
    const __m512i zero = _mm512_setzero_si512();
    const uint64_t in_atom_sources = (1ull << BUSTER_LINK_SOURCE_PROGRAM) | (1ull << BUSTER_LINK_SOURCE_RUNTIME_ARCHIVE) | (1ull << BUSTER_LINK_SOURCE_FOREIGN_OBJECT);
    const uint64_t tls_classes = (1ull << BUSTER_LINK_CLASS_TDATA) | (1ull << BUSTER_LINK_CLASS_TBSS);
    LinkError result = LINK_ERROR_NONE;
    uint32_t range = 0;
    for (uint64_t first = begin; result == LINK_ERROR_NONE && first < end; first += BUSTER_LINK_CHECK_BATCH)
    {
        __mmask8 lanes = link_check_lanes_below(end - first);
        const __m128i bindings = _mm_maskz_loadu_epi8(lanes, symbols->flags + first);
        if (range < range_count && targets == NULL)
        {
            while (range < range_count && ranges[range].symbol_end <= first)
            {
                range += 1;
            }
            // No later archive definition or application reference merges into a local symbol. Its
            // validated name, atom, type and extent move together in a block join. Check all globals.
            if (range < range_count && first >= ranges[range].symbol_begin && first + BUSTER_LINK_CHECK_BATCH <= ranges[range].symbol_end)
            {
                lanes &= _mm_test_epi8_mask(bindings, _mm_set1_epi8(BUSTER_LINK_SYMBOL_BINDING));
                if (lanes == 0)
                {
                    continue;
                }
            }
        }
        const __m512i names = _mm512_cvtepu32_epi64(_mm256_maskz_loadu_epi32(lanes, symbols->name + first));
        const __m512i atom = _mm512_cvtepu32_epi64(_mm256_maskz_loadu_epi32(lanes, symbols->atom + first));
        const __m512i source = _mm512_cvtepu8_epi64(_mm_maskz_loadu_epi8(lanes, symbols->source + first));
        const __m512i flags = _mm512_cvtepu8_epi64(bindings);
        const __m512i value = _mm512_maskz_loadu_epi64(lanes, symbols->value + first);
        const __m512i size = _mm512_maskz_loadu_epi64(lanes, symbols->size + first);
        const __mmask8 id = _mm512_mask_cmpge_epu64_mask(lanes, names, name_count) | _mm512_mask_cmpge_epu64_mask(lanes, atom, atom_count) |
                            _mm512_mask_cmpge_epu64_mask(lanes, source, _mm512_set1_epi64(BUSTER_LINK_SOURCE_COUNT));
        const __mmask8 in_atom_source = link_check_in_set(source, in_atom_sources);
        const __mmask8 absolute = _mm512_cmpeq_epi64_mask(source, _mm512_set1_epi64(BUSTER_LINK_SOURCE_ABSOLUTE));
        const __mmask8 local = _mm512_testn_epi64_mask(flags, _mm512_set1_epi64(BUSTER_LINK_SYMBOL_BINDING));
        const __mmask8 in_atom = _mm512_test_epi64_mask(atom, atom);
        const __mmask8 program = _mm512_cmpeq_epi64_mask(source, _mm512_set1_epi64(BUSTER_LINK_SOURCE_PROGRAM));
        const __mmask8 binding = lanes & (__mmask8) ~id &
                                 (__mmask8)((program & (__mmask8)~in_atom) | ((__mmask8)~in_atom_source & in_atom) | (local & (__mmask8)~in_atom_source & (__mmask8)~absolute));
        // A symbol in an atom fits in it, and is TLS exactly when the atom is (link_symbol_fits).
        const __mmask8 placed = lanes & (__mmask8) ~id & in_atom;
        const __m512i atom_size = _mm512_mask_i64gather_epi64(zero, placed, atom, (const long long*)atoms->size, 8);
        const __m512i class = link_check_gather_bytes(atoms->class, atom, placed);
        const __m512i type = _mm512_and_si512(flags, _mm512_set1_epi64(BUSTER_LINK_SYMBOL_TYPE));
        const __mmask8 tls = _mm512_cmpeq_epi64_mask(type, _mm512_set1_epi64(BUSTER_LINK_SYMBOL_TLS));
        const __mmask8 fits = _mm512_cmple_epu64_mask(value, atom_size) & _mm512_cmple_epu64_mask(size, _mm512_sub_epi64(atom_size, value)) &
                              (__mmask8) ~(tls ^ link_check_in_set(class, tls_classes));
        // An absolute symbol is in no atom (a binding error otherwise), and neither TLS nor an IFUNC (link_absolute_fits).
        const __mmask8 ifunc = _mm512_cmpeq_epi64_mask(type, _mm512_set1_epi64(BUSTER_LINK_SYMBOL_IFUNC));
        const __mmask8 record = lanes & (__mmask8) ~id & (__mmask8) ~binding & (__mmask8)((placed & (__mmask8)~fits) | (absolute & (__mmask8)(tls | ifunc)));
        result = link_check_first(id, binding, record);
        if (targets != NULL && result == LINK_ERROR_NONE)
        {
            _mm512_mask_storeu_epi64(targets + first, lanes, link_check_target_facts(atoms->unit, atom, class, flags, source, placed));
        }
    }
    return result;
}

static LinkError link_check_symbols(const Link* link, uint64_t* targets, const LinkCheckedRange* ranges, uint32_t range_count)
{
    return link_check_symbols_range(link, targets, ranges, range_count, 1, link->symbols.count);
}

static BUSTER_MAYBE_UNUSED LinkError link_check_symbols_and_mark_special(const Link* link, uint32_t* special_bits, uint32_t* shared_func_bits, uint64_t qword_begin,
                                                                             uint64_t qword_end, uint32_t global_sym_begin, bool* out_globals_nonlocal,
                                                                             SymbolId* out_min_local_special, SymbolId* out_max_local_special,
                                                                             SymbolId* out_min_global_special, SymbolId* out_max_global_special)
{
    const LinkSymbols* symbols = &link->symbols;
    const LinkAtoms* atoms = &link->atoms;
    const __m512i name_count = _mm512_set1_epi64(link->names.count);
    const __m512i atom_count = _mm512_set1_epi64(atoms->count);
    const __m512i zero = _mm512_setzero_si512();
    const uint64_t in_atom_sources = (1ull << BUSTER_LINK_SOURCE_PROGRAM) | (1ull << BUSTER_LINK_SOURCE_RUNTIME_ARCHIVE) | (1ull << BUSTER_LINK_SOURCE_FOREIGN_OBJECT);
    const uint64_t shared_sources = (1ull << BUSTER_LINK_SOURCE_RUNTIME_SHARED) | (1ull << BUSTER_LINK_SOURCE_FOREIGN_SHARED);
    const uint64_t tls_classes = (1ull << BUSTER_LINK_CLASS_TDATA) | (1ull << BUSTER_LINK_CLASS_TBSS);
    LinkError result = LINK_ERROR_NONE;
    bool globals_nonlocal = out_globals_nonlocal != 0 ? *out_globals_nonlocal : true;
    SymbolId min_local_special = UINT32_MAX;
    SymbolId max_local_special = 0;
    SymbolId min_global_special = UINT32_MAX;
    SymbolId max_global_special = 0;
    for (uint64_t q = qword_begin; result == LINK_ERROR_NONE && q < qword_end; q += 1)
    {
        const uint64_t q_first = q * 64;
        const uint64_t sym_end = q_first + 64 < symbols->count ? q_first + 64 : symbols->count;
        uint64_t spec_qw = 0;
        uint64_t sf_qw = 0;
        for (uint64_t at = q_first, b = 0; result == LINK_ERROR_NONE && at < sym_end; at += BUSTER_LINK_CHECK_BATCH, b += 1)
        {
            __mmask8 lanes = link_check_lanes_below(sym_end - at);
            if (at == 0)
            {
                lanes &= 0xfe;
            }
            if (lanes != 0)
            {
                const __m128i bindings = _mm_maskz_loadu_epi8(lanes, symbols->flags + at);
                const __m512i names = _mm512_cvtepu32_epi64(_mm256_maskz_loadu_epi32(lanes, symbols->name + at));
                const __m512i atom = _mm512_cvtepu32_epi64(_mm256_maskz_loadu_epi32(lanes, symbols->atom + at));
                const __m512i source = _mm512_cvtepu8_epi64(_mm_maskz_loadu_epi8(lanes, symbols->source + at));
                const __m512i flags = _mm512_cvtepu8_epi64(bindings);
                const __m512i value = _mm512_maskz_loadu_epi64(lanes, symbols->value + at);
                const __m512i size = _mm512_maskz_loadu_epi64(lanes, symbols->size + at);
                const __mmask8 id = _mm512_mask_cmpge_epu64_mask(lanes, names, name_count) | _mm512_mask_cmpge_epu64_mask(lanes, atom, atom_count) |
                                    _mm512_mask_cmpge_epu64_mask(lanes, source, _mm512_set1_epi64(BUSTER_LINK_SOURCE_COUNT));
                const __mmask8 in_atom_source = link_check_in_set(source, in_atom_sources);
                const __mmask8 absolute = _mm512_cmpeq_epi64_mask(source, _mm512_set1_epi64(BUSTER_LINK_SOURCE_ABSOLUTE));
                const __mmask8 local = _mm512_testn_epi64_mask(flags, _mm512_set1_epi64(BUSTER_LINK_SYMBOL_BINDING));
                const __mmask8 in_atom = _mm512_test_epi64_mask(atom, atom);
                const __mmask8 program = _mm512_cmpeq_epi64_mask(source, _mm512_set1_epi64(BUSTER_LINK_SOURCE_PROGRAM));
                const __mmask8 binding = lanes & (__mmask8)~id &
                                         (__mmask8)((program & (__mmask8)~in_atom) | ((__mmask8)~in_atom_source & in_atom) | (local & (__mmask8)~in_atom_source & (__mmask8)~absolute));
                const __mmask8 placed = lanes & (__mmask8)~id & in_atom;
                const __m512i atom_size = _mm512_mask_i64gather_epi64(zero, placed, atom, (const long long*)atoms->size, 8);
                const __m512i class = link_check_gather_bytes(atoms->class, atom, placed);
                const __m512i type = _mm512_and_si512(flags, _mm512_set1_epi64(BUSTER_LINK_SYMBOL_TYPE));
                const __mmask8 tls = _mm512_cmpeq_epi64_mask(type, _mm512_set1_epi64(BUSTER_LINK_SYMBOL_TLS));
                const __mmask8 fits = _mm512_cmple_epu64_mask(value, atom_size) & _mm512_cmple_epu64_mask(size, _mm512_sub_epi64(atom_size, value)) &
                                      (__mmask8)~(tls ^ link_check_in_set(class, tls_classes));
                const __mmask8 ifunc = _mm512_cmpeq_epi64_mask(type, _mm512_set1_epi64(BUSTER_LINK_SYMBOL_IFUNC));
                const __mmask8 record = lanes & (__mmask8)~id & (__mmask8)~binding & (__mmask8)((placed & (__mmask8)~fits) | (absolute & (__mmask8)(tls | ifunc)));
                result = link_check_first(id, binding, record);
                const __mmask8 is_shared = lanes & link_check_in_set(source, shared_sources);
                const __mmask8 spec = (lanes & tls) | is_shared;
                const __mmask8 sf = is_shared & _mm512_cmpeq_epi64_mask(type, _mm512_set1_epi64(BUSTER_LINK_SYMBOL_FUNCTION));
                spec_qw |= ((uint64_t)(uint8_t)spec) << (b * 8);
                sf_qw |= ((uint64_t)(uint8_t)sf) << (b * 8);
                if (spec != 0)
                {
                    const uint32_t spec_u = (uint32_t)spec;
                    const SymbolId first_sym = (SymbolId)(at + (uint32_t)__builtin_ctz(spec_u));
                    const SymbolId last_sym = (SymbolId)(at + 31u - (uint32_t)__builtin_clz(spec_u));
                    if (last_sym < global_sym_begin)
                    {
                        if (first_sym < min_local_special)
                        {
                            min_local_special = first_sym;
                        }
                        if (last_sym > max_local_special)
                        {
                            max_local_special = last_sym;
                        }
                    }
                    else if (first_sym >= global_sym_begin)
                    {
                        if (first_sym < min_global_special)
                        {
                            min_global_special = first_sym;
                        }
                        if (last_sym > max_global_special)
                        {
                            max_global_special = last_sym;
                        }
                    }
                    else
                    {
                        const uint32_t split_mask = _bzhi_u32(0xff, (unsigned)(global_sym_begin - at));
                        const uint32_t local_spec = spec_u & split_mask;
                        const uint32_t global_spec = spec_u & ~split_mask;
                        if (local_spec != 0)
                        {
                            const SymbolId l_first = (SymbolId)(at + (uint32_t)__builtin_ctz(local_spec));
                            const SymbolId l_last = (SymbolId)(at + 31u - (uint32_t)__builtin_clz(local_spec));
                            if (l_first < min_local_special)
                            {
                                min_local_special = l_first;
                            }
                            if (l_last > max_local_special)
                            {
                                max_local_special = l_last;
                            }
                        }
                        if (global_spec != 0)
                        {
                            const SymbolId g_first = (SymbolId)(at + (uint32_t)__builtin_ctz(global_spec));
                            const SymbolId g_last = (SymbolId)(at + 31u - (uint32_t)__builtin_clz(global_spec));
                            if (g_first < min_global_special)
                            {
                                min_global_special = g_first;
                            }
                            if (g_last > max_global_special)
                            {
                                max_global_special = g_last;
                            }
                        }
                    }
                }
                if (globals_nonlocal && at + BUSTER_LINK_CHECK_BATCH > global_sym_begin)
                {
                    const __mmask8 gm = at >= global_sym_begin ? lanes : (lanes & (__mmask8)~_bzhi_u32(0xff, (unsigned)(global_sym_begin - at)));
                    if ((gm & local & (__mmask8)~absolute) != 0)
                    {
                        globals_nonlocal = false;
                    }
                }
            }
        }
        memcpy(special_bits + q * 2, &spec_qw, sizeof(spec_qw));
        if (shared_func_bits != 0)
        {
            memcpy(shared_func_bits + q * 2, &sf_qw, sizeof(sf_qw));
        }
    }
    if (out_globals_nonlocal != 0)
    {
        *out_globals_nonlocal = globals_nonlocal;
    }
    if (out_min_local_special != 0)
    {
        *out_min_local_special = min_local_special;
    }
    if (out_max_local_special != 0)
    {
        *out_max_local_special = max_local_special;
    }
    if (out_min_global_special != 0)
    {
        *out_min_global_special = min_global_special;
    }
    if (out_max_global_special != 0)
    {
        *out_max_global_special = max_global_special;
    }
    return result;
}

// link_check's priorities, eight at a time: by atom in id order, each an init or fini array's. The first error.
static LinkError link_check_priorities(const Link* link)
{
    const LinkPriorities* priorities = &link->priorities;
    const __m512i atom_count = _mm512_set1_epi64(link->atoms.count);
    const uint64_t arrays = (1ull << BUSTER_LINK_CLASS_INIT_ARRAY) | (1ull << BUSTER_LINK_CLASS_FINI_ARRAY);
    LinkError result = LINK_ERROR_NONE;
    for (uint64_t first = 1; result == LINK_ERROR_NONE && first < priorities->count; first += BUSTER_LINK_CHECK_BATCH)
    {
        const __mmask8 lanes = link_check_lanes_below(priorities->count - first);
        const __m512i atom = _mm512_cvtepu32_epi64(_mm256_maskz_loadu_epi32(lanes, priorities->atom + first));
        // Entry 0's atom is before entry 1's, which has none to follow.
        const __mmask8 following = (__mmask8)(lanes & (first == 1 ? 0xfe : 0xff));
        const __m512i previous = _mm512_cvtepu32_epi64(_mm256_maskz_loadu_epi32(following, priorities->atom + first - 1));
        const __mmask8 id = _mm512_mask_testn_epi64_mask(lanes, atom, atom) | _mm512_mask_cmpge_epu64_mask(lanes, atom, atom_count);
        const __mmask8 valid = lanes & (__mmask8)~id;
        const __m512i class = link_check_gather_bytes(link->atoms.class, atom, valid);
        const __mmask8 record = valid & (__mmask8)((__mmask8)~link_check_in_set(class, arrays) | _mm512_mask_cmpge_epu64_mask(following, previous, atom));
        result = link_check_first(id, 0, record);
    }
    return result;
}

// link_check's fixups of `atom`: whether they are one range of the table, which the atom has bytes for, that passes
// the record rules and that no earlier atom's range holds (link_check_own_fixups, which marks it), a record error
// otherwise; and whether each may refer to its target, a binding error otherwise. One pass over the range checks both
// (link_check_fixup_range); the range is marked unless it has a record error, as link_check_fixups marks it.
static inline __attribute__((always_inline)) LinkError link_check_atom_fixups_mode(const LinkCheckColumns* columns, AtomId atom, uint64_t* owned, const uint64_t* targets, bool atomic)
{
    const FixupId begin = columns->fixup_begin[atom];
    const uint32_t count = columns->fixup_count[atom];
    const uint64_t end = (uint64_t)begin + count;
    const bool in_table = count == 0 || (begin != 0 && end <= columns->fixups && columns->atom_bytes[atom] != 0);
    LinkError result = in_table ? link_check_fixup_range(columns, atom, begin, end, targets, true) : LINK_ERROR_RECORD;
    if (result != LINK_ERROR_RECORD && !link_check_own_fixups(owned, begin, end, atomic))
    {
        result = LINK_ERROR_RECORD;
    }
    return result;
}

static inline __attribute__((always_inline)) LinkError link_check_atom_fixups(const LinkCheckColumns* columns, AtomId atom, uint64_t* owned, const uint64_t* targets)
{
    return link_check_atom_fixups_mode(columns, atom, owned, targets, false);
}

// A checked relocatable packet owns all the fixups in this interval. All its fields
// were validated before serialization; the binder verifies that its global targets
// still have the required binding after the complete program has joined.

static LinkError link_check_with_ranges(Link* link, const LinkCheckedRange* ranges, uint32_t range_count)
{
    Scratch scratch = scratch_begin(0);
    uint64_t* owned = BUSTER_ARENA_PUSH_ARRAY(scratch.arena, uint64_t, link->fixups.count / 64 + 1);
    uint32_t remaining = link->fixups.count;
    for (uint32_t i = 0; i < range_count; i += 1)
    {
        remaining -= ranges[i].fixup_end - ranges[i].fixup_begin;
    }
    uint64_t* targets = owned != NULL && remaining > link->symbols.count ? BUSTER_ARENA_PUSH_ARRAY(scratch.arena, uint64_t, link->symbols.count) : NULL;
    LinkError result = link_groups_valid(link) ? LINK_ERROR_NONE : LINK_ERROR_RECORD;
    result = result == LINK_ERROR_NONE ? link_check_symbols(link, targets, ranges, range_count) : result;
    result = result == LINK_ERROR_NONE ? link_check_priorities(link) : result;

    if (owned == 0)
    {
        result = result == LINK_ERROR_NONE ? LINK_ERROR_FULL : result;
    }
    else
    {
        memset(owned, 0, (link->fixups.count / 64 + 1) * sizeof(*owned));
    }
    // The atoms with fixups, 16 at a time (#3393): an atom without one passes link_check_atom_fixups as it is, and the
    // unit's data's atoms, its literals', mostly have none.
    const LinkCheckColumns columns = link_check_columns(link);
    uint64_t fixups = 0;
    uint32_t range = 0;
    for (AtomId first = 1; result == LINK_ERROR_NONE && first < columns.atoms;)
    {
        if (range < range_count && first == ranges[range].atom_begin)
        {
            const LinkCheckedRange checked = ranges[range++];
            for (uint64_t f = checked.fixup_begin; f < checked.fixup_end;)
            {
                const uint32_t bit = (uint32_t)(f % 64);
                const uint32_t count = (uint32_t)(checked.fixup_end - f < 64 - bit ? checked.fixup_end - f : 64 - bit);
                const uint64_t mask = _bzhi_u64(UINT64_MAX, count) << bit;
                if ((owned[f / 64] & mask) != 0)
                {
                    result = LINK_ERROR_RECORD;
                }
                owned[f / 64] |= mask;
                f += count;
            }
            fixups += checked.fixup_end - checked.fixup_begin;
            first = checked.atom_end;
            continue;
        }
        const uint32_t limit = range < range_count ? ranges[range].atom_begin : columns.atoms;
        const uint32_t count = limit - first < 16 ? limit - first : 16;
        const __mmask16 lanes = (__mmask16)_bzhi_u32(0xffff, count);
        const __m512i counts = _mm512_maskz_loadu_epi32(lanes, columns.fixup_count + first);
        fixups += (uint64_t)_mm512_reduce_add_epi64(_mm512_cvtepu32_epi64(_mm512_castsi512_si256(counts))) +
                  (uint64_t)_mm512_reduce_add_epi64(_mm512_cvtepu32_epi64(_mm512_extracti64x4_epi64(counts, 1)));
        for (uint32_t fixed = _mm512_test_epi32_mask(counts, counts); result == LINK_ERROR_NONE && fixed != 0; fixed &= fixed - 1)
        {
            result = link_check_atom_fixups(&columns, first + (AtomId)__builtin_ctz(fixed), owned, targets);
        }
        first += count;
    }
    // Fixups in no atom's range.
    if (result == LINK_ERROR_NONE && fixups + 1 != link->fixups.count)
    {
        result = LINK_ERROR_RECORD;
    }
    scratch_end(scratch);
    if (result != LINK_ERROR_NONE)
    {
        link_fail(link, result);
    }
    return result;
}

static LinkError link_check(Link* link)
{
    return link_check_with_ranges(link, NULL, 0);
}

// Whether symbol `symbol` passes link_check's rules for a symbol.
static BUSTER_MAYBE_UNUSED bool link_check_symbol(const Link* link, SymbolId symbol)
{
    const LinkSymbols* symbols = &link->symbols;
    const uint8_t source = symbols->source[symbol];
    const AtomId atom = symbols->atom[symbol];
    const bool in_atom_source = source == BUSTER_LINK_SOURCE_PROGRAM || source == BUSTER_LINK_SOURCE_RUNTIME_ARCHIVE || source == BUSTER_LINK_SOURCE_FOREIGN_OBJECT;
    const bool absolute = source == BUSTER_LINK_SOURCE_ABSOLUTE;
    const bool local = (symbols->flags[symbol] & BUSTER_LINK_SYMBOL_BINDING) == BUSTER_LINK_SYMBOL_LOCAL;
    bool result = symbols->name[symbol] < link->names.count && atom < link->atoms.count && source < BUSTER_LINK_SOURCE_COUNT;
    result = result && !((source == BUSTER_LINK_SOURCE_PROGRAM && atom == 0) || (!in_atom_source && atom != 0) || (local && !in_atom_source && !absolute));
    result = result && !((atom != 0 && !link_symbol_fits(link, atom, symbols->value[symbol], symbols->size[symbol], symbols->flags[symbol])) ||
                         (absolute && !link_absolute_fits(atom, symbols->flags[symbol])));
    return result;
}

#define BUSTER_LINK_CHECK_ATOM_BLOCK 64

// What link_check_lanes's lanes share: the fixups' ownership marks, cached symbol target facts, each lane's count of
// fixups in its atoms, and whether any lane found a problem.
typedef struct LinkCheckLanes LinkCheckLanes;
struct LinkCheckLanes
{
    uint64_t* owned;
    uint64_t* targets;
    uint64_t fixups[BUSTER_LANE_MAX_COUNT];
    bool symbol_failed[BUSTER_LANE_MAX_COUNT];
    bool failed[BUSTER_LANE_MAX_COUNT];
};

static LinkError link_check_lanes(Link* link)
{
    const uint32_t lane = lane_index();
    const uint32_t lanes = lane_count();
    const uint64_t words = link->fixups.count / 64 + 1;
    Scratch scratch = scratch_begin(0);
    LinkCheckLanes* shared = 0;
    if (lane == 0)
    {
        shared = BUSTER_ARENA_PUSH_ARRAY(scratch.arena, LinkCheckLanes, 1);
        uint64_t* owned = shared != 0 ? BUSTER_ARENA_PUSH_ARRAY(scratch.arena, uint64_t, words) : 0;
        uint64_t* targets = owned != 0 && link->symbols.count != 0 && link->fixups.count > link->symbols.count ? BUSTER_ARENA_PUSH_ARRAY(scratch.arena, uint64_t, link->symbols.count) : 0;
        shared = owned != 0 ? shared : 0;
        if (shared != 0)
        {
            *shared = (LinkCheckLanes){
                .owned = owned,
                .targets = targets,
            };
            if (targets != 0)
            {
                targets[0] = 0;
            }
        }
    }
    shared = (LinkCheckLanes*)(uintptr_t)lane_broadcast((uint64_t)(uintptr_t)shared, 0);
    bool failed = shared == 0;
    if (shared != 0)
    {
        const Range64 marks = lane_range(words);
        memset(shared->owned + marks.begin, 0, (marks.end - marks.begin) * sizeof(uint64_t));
        const uint64_t sym_count = link->symbols.count > 1 ? link->symbols.count - 1 : 0;
        const Range64 sr = lane_range(sym_count);
        if (sr.begin < sr.end)
        {
            failed = link_check_symbols_range(link, shared->targets, 0, 0, 1 + sr.begin, 1 + sr.end) != LINK_ERROR_NONE;
        }
        shared->symbol_failed[lane] = failed;
    }
    lane_sync();
    bool pass1_failed = shared == 0;
    for (uint32_t l = 0; shared != 0 && l < lanes; l += 1)
    {
        pass1_failed = pass1_failed || shared->symbol_failed[l];
    }
    if (shared != 0 && !pass1_failed)
    {
        const LinkAtoms* atoms = &link->atoms;
        const LinkCheckColumns columns = link_check_columns(link);
        uint64_t* owned = shared->owned;
        const uint64_t* targets = shared->targets;
        const uint64_t atom_total = atoms->count > 1 ? atoms->count - 1 : 0;
        const uint64_t block_count = (atom_total + BUSTER_LINK_CHECK_ATOM_BLOCK - 1) / BUSTER_LINK_CHECK_ATOM_BLOCK;
        uint64_t fixups = 0;
        for (uint64_t block = block_count != 0 ? lane_take(block_count) : 0; block < block_count; block = lane_take(block_count))
        {
            const uint64_t block_end_rel = (block + 1) * BUSTER_LINK_CHECK_ATOM_BLOCK;
            const AtomId block_begin = (AtomId)(1 + block * BUSTER_LINK_CHECK_ATOM_BLOCK);
            const AtomId block_end = (AtomId)(1 + (block_end_rel < atom_total ? block_end_rel : atom_total));
            for (AtomId first = block_begin; !failed && first < block_end; first += 16)
            {
                const uint32_t count = (uint32_t)(block_end - first < 16 ? block_end - first : 16);
                const __mmask16 mask = (__mmask16)_bzhi_u32(0xffff, count);
                const __m512i counts = _mm512_maskz_loadu_epi32(mask, columns.fixup_count + first);
                fixups += (uint64_t)_mm512_reduce_add_epi64(_mm512_cvtepu32_epi64(_mm512_castsi512_si256(counts))) +
                          (uint64_t)_mm512_reduce_add_epi64(_mm512_cvtepu32_epi64(_mm512_extracti64x4_epi64(counts, 1)));
                for (uint32_t fixed = _mm512_test_epi32_mask(counts, counts); !failed && fixed != 0; fixed &= fixed - 1)
                {
                    failed = link_check_atom_fixups_mode(&columns, first + (AtomId)__builtin_ctz(fixed), owned, targets, true) != LINK_ERROR_NONE;
                }
            }
        }
        shared->fixups[lane] = fixups;
        shared->failed[lane] = failed;
    }
    lane_sync();
    LinkError result = LINK_ERROR_NONE;
    if (lane == 0)
    {
        // The priorities, few, and the fixups in no atom's range; then, with a problem anywhere, or without the lanes'
        // marks, link_check's own answer: the first problem in its order, or none.
        uint64_t fixups = 0;
        bool any = shared == 0 || pass1_failed;
        for (uint32_t other = 0; shared != 0 && other < lanes; other += 1)
        {
            fixups += shared->fixups[other];
            any = any || shared->failed[other];
        }
        const LinkPriorities* priorities = &link->priorities;
        for (uint32_t entry = 1; !any && entry < priorities->count; entry += 1)
        {
            const AtomId atom = priorities->atom[entry];
            any = atom == 0 || atom >= link->atoms.count || !link_class_is_array(link->atoms.class[atom]) || (entry > 1 && priorities->atom[entry - 1] >= atom);
        }
        any = any || fixups + 1 != link->fixups.count;
        result = any ? link_check(link) : LINK_ERROR_NONE;
    }
    result = (LinkError)lane_broadcast((uint64_t)result, 0);
    scratch_end(scratch);
    return result;
}
