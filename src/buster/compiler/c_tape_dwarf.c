// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The tape path's debug information (#3743, -g): DWARF 5, written while the unit compiles. Included by c_tape_types.c
// in the unit that has BUSTER_TAPE_DWARF set (c_tape_g.c); the other unit, which every compile without -g runs, has
// none of this and none of the hooks that call it.
//
// The shape is the generator's own: one pass, a thing written when it is known, nothing kept that the object doesn't
// need, and no change to a byte of the code (the object's sections that are loaded are the ones the other unit writes).
//
//   .debug_line   One sequence for all of .text: the generator writes code in the order of the tokens, so the
//                 addresses only rise, and one relocation gives the sequence its start. A row is a line and the
//                 address where its code begins (tape_dwarf_row): at a statement's start, at a call written on
//                 another line than its statement, at a loop's condition or third expression where the code for it is
//                 made, at a function's closing brace. A statement that makes no code has no row. The generator only
//                 notes a row's place and address; the opcodes are made of a few thousand rows at a time, eight
//                 rows a step without a branch (tape_dwarf_rows_encode).
//   .debug_info   The unit's entry; then the types, each written the first time something names it, with what it
//                 names before it, so that a reference is a known offset when it is written; then everything else in
//                 the order it was compiled: a function's entry when its body starts, its parameters, each local where
//                 it is declared, a block's entry when the first object is declared in it (a block that declares
//                 nothing has none, as clang's has none) and its end where its scope ends. The one thing waited for is
//                 a record that isn't complete yet, or is being written: the fields that name it are a chain threaded
//                 through themselves, as a forward jump's fields are, patched when its entry is written.
//   .debug_addr   An address for each function, block, label and static object, by index: the object's only
//                 relocations for debug information but four (the unit's abbreviations, its line program, this table,
//                 and the sequence's start).
//
// A type as the source spelled it (TapeCC's handles keep neither a typedef's name, an enum, nor a qualifier but a
// base type's const) is a "dtype": a handle, or with BUSTER_TAPE_DTYPE_SUGAR an index into TapeDwarf.sugars, the
// typedefs, the enums, and the qualified and pointer types over them. The declaration readers (c_tape_types.c) carry
// one beside each handle; where they carry none it is the handle itself, and the entry is the canonical type's.
//
// Layout:
//   TapeDwarf, tape_dwarf_init                     the state
//   tape_dwarf_uleb, _sleb, _name                  the encodings
//   tape_dwarf_row, tape_dwarf_rows_end            the line program
//   tape_dwarf_typedef, _pointer, _qualified, _enum_*   sugar
//   tape_dwarf_type                                a type's entry, written with what it names where it is new
//   tape_dwarf_function_begin, _parameter, _local, _label, _scope_end, _function_end   a function's entries
//   tape_dwarf_finish                              the unit's objects, the tables, the sections

#ifndef BUSTER_C_TAPE_DWARF_C
#define BUSTER_C_TAPE_DWARF_C

#define BUSTER_TAPE_DTYPE_SUGAR 0x80000000u

// A token's place: its file (an index into Tape.files) above its line.
static inline uint64_t tape_dwarf_place(const TapeCC* cc, uint32_t pos)
{
    return ((uint64_t)cc->line_files[pos] << 32) | cc->lines[pos];
}

// The abbreviations, by code.
enum
{
    TAPE_DW_UNIT = 1,
    TAPE_DW_BASE,
    TAPE_DW_UNSPECIFIED,
    TAPE_DW_POINTER,
    TAPE_DW_POINTER_VOID,
    TAPE_DW_CONST,
    TAPE_DW_CONST_VOID,
    TAPE_DW_VOLATILE,
    TAPE_DW_VOLATILE_VOID,
    TAPE_DW_RESTRICT,
    TAPE_DW_TYPEDEF,
    TAPE_DW_TYPEDEF_VOID,
    TAPE_DW_STRUCT,
    TAPE_DW_STRUCT_ANONYMOUS,
    TAPE_DW_UNION,
    TAPE_DW_UNION_ANONYMOUS,
    TAPE_DW_STRUCT_DECLARED,
    TAPE_DW_UNION_DECLARED,
    TAPE_DW_MEMBER,
    TAPE_DW_MEMBER_BITS,
    TAPE_DW_MEMBER_ANONYMOUS,
    TAPE_DW_ENUM,
    TAPE_DW_ENUM_ANONYMOUS,
    TAPE_DW_ENUMERATOR,
    TAPE_DW_ENUMERATOR_UNSIGNED,
    TAPE_DW_ARRAY,
    TAPE_DW_VECTOR,
    TAPE_DW_SUBRANGE,
    TAPE_DW_SUBRANGE_OPEN,
    TAPE_DW_SUBROUTINE,
    TAPE_DW_SUBROUTINE_VOID,
    TAPE_DW_SUBROUTINE_PARAMETER,
    TAPE_DW_UNSPECIFIED_PARAMETERS,
    TAPE_DW_SUBPROGRAM,
    TAPE_DW_SUBPROGRAM_VOID,
    TAPE_DW_PARAMETER,
    TAPE_DW_PARAMETER_UNNAMED,
    TAPE_DW_VARIABLE,
    TAPE_DW_OBJECT,
    TAPE_DW_BLOCK,
    TAPE_DW_LABEL,
    // The forms without children of the entries that may have none (a reader warns of an entry that says it has
    // children and has none): each is its form with children plus TAPE_DW_CHILDLESS.
    TAPE_DW_CHILDLESS_FIRST,
    TAPE_DW_UNIT_CHILDLESS = TAPE_DW_CHILDLESS_FIRST,
    TAPE_DW_STRUCT_CHILDLESS,
    TAPE_DW_STRUCT_ANONYMOUS_CHILDLESS,
    TAPE_DW_UNION_CHILDLESS,
    TAPE_DW_UNION_ANONYMOUS_CHILDLESS,
    TAPE_DW_SUBROUTINE_CHILDLESS,
    TAPE_DW_SUBROUTINE_VOID_CHILDLESS,
    TAPE_DW_SUBPROGRAM_CHILDLESS,
    TAPE_DW_SUBPROGRAM_VOID_CHILDLESS,
    TAPE_DW_STRUCT_BUILTIN,
    TAPE_DW_MEMBER_BUILTIN,
    TAPE_DW_TYPEDEF_BUILTIN
};

// An entry's code where it turns out to have no children.
static inline uint8_t tape_dwarf_childless(uint32_t code)
{
    static const uint8_t forms[TAPE_DW_CHILDLESS_FIRST] = {
        [TAPE_DW_UNIT] = TAPE_DW_UNIT_CHILDLESS,
        [TAPE_DW_STRUCT] = TAPE_DW_STRUCT_CHILDLESS,
        [TAPE_DW_STRUCT_ANONYMOUS] = TAPE_DW_STRUCT_ANONYMOUS_CHILDLESS,
        [TAPE_DW_UNION] = TAPE_DW_UNION_CHILDLESS,
        [TAPE_DW_UNION_ANONYMOUS] = TAPE_DW_UNION_ANONYMOUS_CHILDLESS,
        [TAPE_DW_SUBROUTINE] = TAPE_DW_SUBROUTINE_CHILDLESS,
        [TAPE_DW_SUBROUTINE_VOID] = TAPE_DW_SUBROUTINE_VOID_CHILDLESS,
        [TAPE_DW_SUBPROGRAM] = TAPE_DW_SUBPROGRAM_CHILDLESS,
        [TAPE_DW_SUBPROGRAM_VOID] = TAPE_DW_SUBPROGRAM_VOID_CHILDLESS,
    };
    return forms[code];
}

// Each: its code, its tag, whether it has children, then attribute and form pairs to a pair of zeros. (DWARF 5,
// sections 7.5.3 to 7.5.5; the forms: 0x08 string, 0x0b data1, 0x05 data2, 0x06 data4, 0x0f udata, 0x0d sdata,
// 0x13 ref4, 0x17 sec_offset, 0x18 exprloc, 0x19 flag_present, 0x0c flag, 0x1b addrx.)
static const uint8_t tape_dwarf_abbreviations[] = {
    // compile_unit: producer, language, name, comp_dir, stmt_list, addr_base, low_pc, high_pc (the base before the first
    // address that needs it, which GNU readelf reads in order, #4738)
    TAPE_DW_UNIT, 0x11, 1, 0x25, 0x08, 0x13, 0x05, 0x03, 0x08, 0x1b, 0x08, 0x10, 0x17, 0x73, 0x17, 0x11, 0x1b, 0x12, 0x06, 0, 0,
    // base_type: name, encoding, byte_size
    TAPE_DW_BASE, 0x24, 0, 0x03, 0x08, 0x3e, 0x0b, 0x0b, 0x0b, 0, 0,
    // unspecified_type: name
    TAPE_DW_UNSPECIFIED, 0x3b, 0, 0x03, 0x08, 0, 0,
    // pointer_type: type; and to void
    TAPE_DW_POINTER, 0x0f, 0, 0x49, 0x13, 0, 0,
    TAPE_DW_POINTER_VOID, 0x0f, 0, 0, 0,
    // const_type, volatile_type, restrict_type: type; and of void
    TAPE_DW_CONST, 0x26, 0, 0x49, 0x13, 0, 0,
    TAPE_DW_CONST_VOID, 0x26, 0, 0, 0,
    TAPE_DW_VOLATILE, 0x35, 0, 0x49, 0x13, 0, 0,
    TAPE_DW_VOLATILE_VOID, 0x35, 0, 0, 0,
    TAPE_DW_RESTRICT, 0x37, 0, 0x49, 0x13, 0, 0,
    // typedef: name, decl_file, decl_line, type; and of void
    TAPE_DW_TYPEDEF, 0x16, 0, 0x03, 0x08, 0x3a, 0x0f, 0x3b, 0x0f, 0x49, 0x13, 0, 0,
    TAPE_DW_TYPEDEF_VOID, 0x16, 0, 0x03, 0x08, 0x3a, 0x0f, 0x3b, 0x0f, 0, 0,
    // structure_type, union_type: [name,] byte_size, decl_file, decl_line; children
    TAPE_DW_STRUCT, 0x13, 1, 0x03, 0x08, 0x0b, 0x0f, 0x3a, 0x0f, 0x3b, 0x0f, 0, 0,
    TAPE_DW_STRUCT_ANONYMOUS, 0x13, 1, 0x0b, 0x0f, 0x3a, 0x0f, 0x3b, 0x0f, 0, 0,
    TAPE_DW_UNION, 0x17, 1, 0x03, 0x08, 0x0b, 0x0f, 0x3a, 0x0f, 0x3b, 0x0f, 0, 0,
    TAPE_DW_UNION_ANONYMOUS, 0x17, 1, 0x0b, 0x0f, 0x3a, 0x0f, 0x3b, 0x0f, 0, 0,
    // a record the unit never completes: name, declaration
    TAPE_DW_STRUCT_DECLARED, 0x13, 0, 0x03, 0x08, 0x3c, 0x19, 0, 0,
    TAPE_DW_UNION_DECLARED, 0x17, 0, 0x03, 0x08, 0x3c, 0x19, 0, 0,
    // member: name, decl_file, decl_line, type, data_member_location
    TAPE_DW_MEMBER, 0x0d, 0, 0x03, 0x08, 0x3a, 0x0f, 0x3b, 0x0f, 0x49, 0x13, 0x38, 0x0f, 0, 0,
    // a bit-field: name, decl_file, decl_line, type, bit_size, data_bit_offset
    TAPE_DW_MEMBER_BITS, 0x0d, 0, 0x03, 0x08, 0x3a, 0x0f, 0x3b, 0x0f, 0x49, 0x13, 0x0d, 0x0f, 0x6b, 0x0f, 0, 0,
    // an anonymous record's member: type, data_member_location
    TAPE_DW_MEMBER_ANONYMOUS, 0x0d, 0, 0x49, 0x13, 0x38, 0x0f, 0, 0,
    // enumeration_type: [name,] type, byte_size, decl_file, decl_line; children
    TAPE_DW_ENUM, 0x04, 1, 0x03, 0x08, 0x49, 0x13, 0x0b, 0x0b, 0x3a, 0x0f, 0x3b, 0x0f, 0, 0,
    TAPE_DW_ENUM_ANONYMOUS, 0x04, 1, 0x49, 0x13, 0x0b, 0x0b, 0x3a, 0x0f, 0x3b, 0x0f, 0, 0,
    // enumerator: name, const_value (signed; unsigned)
    TAPE_DW_ENUMERATOR, 0x28, 0, 0x03, 0x08, 0x1c, 0x0d, 0, 0,
    TAPE_DW_ENUMERATOR_UNSIGNED, 0x28, 0, 0x03, 0x08, 0x1c, 0x0f, 0, 0,
    // array_type: type; children. A vector: type, GNU_vector
    TAPE_DW_ARRAY, 0x01, 1, 0x49, 0x13, 0, 0,
    TAPE_DW_VECTOR, 0x01, 1, 0x49, 0x13, 0x87, 0x42, 0x19, 0, 0,
    // subrange_type: type, count; and without a count
    TAPE_DW_SUBRANGE, 0x21, 0, 0x49, 0x13, 0x37, 0x0f, 0, 0,
    TAPE_DW_SUBRANGE_OPEN, 0x21, 0, 0x49, 0x13, 0, 0,
    // subroutine_type: [type,] prototyped; children
    TAPE_DW_SUBROUTINE, 0x15, 1, 0x49, 0x13, 0x27, 0x0c, 0, 0,
    TAPE_DW_SUBROUTINE_VOID, 0x15, 1, 0x27, 0x0c, 0, 0,
    // a subroutine type's parameter: type
    TAPE_DW_SUBROUTINE_PARAMETER, 0x05, 0, 0x49, 0x13, 0, 0,
    TAPE_DW_UNSPECIFIED_PARAMETERS, 0x18, 0, 0, 0,
    // subprogram: name, decl_file, decl_line, [type,] low_pc, high_pc, frame_base, external, prototyped; children
    TAPE_DW_SUBPROGRAM, 0x2e, 1, 0x03, 0x08, 0x3a, 0x0f, 0x3b, 0x0f, 0x49, 0x13, 0x11, 0x1b, 0x12, 0x06, 0x40, 0x18, 0x3f, 0x0c, 0x27, 0x0c, 0, 0,
    TAPE_DW_SUBPROGRAM_VOID, 0x2e, 1, 0x03, 0x08, 0x3a, 0x0f, 0x3b, 0x0f, 0x11, 0x1b, 0x12, 0x06, 0x40, 0x18, 0x3f, 0x0c, 0x27, 0x0c, 0, 0,
    // formal_parameter: [name, decl_file, decl_line,] type, location
    TAPE_DW_PARAMETER, 0x05, 0, 0x03, 0x08, 0x3a, 0x0f, 0x3b, 0x0f, 0x49, 0x13, 0x02, 0x18, 0, 0,
    TAPE_DW_PARAMETER_UNNAMED, 0x05, 0, 0x49, 0x13, 0x02, 0x18, 0, 0,
    // variable: name, decl_file, decl_line, type, location; a file scope's: and external
    TAPE_DW_VARIABLE, 0x34, 0, 0x03, 0x08, 0x3a, 0x0f, 0x3b, 0x0f, 0x49, 0x13, 0x02, 0x18, 0, 0,
    TAPE_DW_OBJECT, 0x34, 0, 0x03, 0x08, 0x3a, 0x0f, 0x3b, 0x0f, 0x49, 0x13, 0x3f, 0x0c, 0x02, 0x18, 0, 0,
    // lexical_block: low_pc, high_pc; children
    TAPE_DW_BLOCK, 0x0b, 1, 0x11, 0x1b, 0x12, 0x06, 0, 0,
    // label: name, decl_file, decl_line, low_pc
    TAPE_DW_LABEL, 0x0a, 0, 0x03, 0x08, 0x3a, 0x0f, 0x3b, 0x0f, 0x11, 0x1b, 0, 0,
    // The same entries as above, without children.
    TAPE_DW_UNIT_CHILDLESS, 0x11, 0, 0x25, 0x08, 0x13, 0x05, 0x03, 0x08, 0x1b, 0x08, 0x10, 0x17, 0x73, 0x17, 0x11, 0x1b, 0x12, 0x06, 0, 0,
    TAPE_DW_STRUCT_CHILDLESS, 0x13, 0, 0x03, 0x08, 0x0b, 0x0f, 0x3a, 0x0f, 0x3b, 0x0f, 0, 0,
    TAPE_DW_STRUCT_ANONYMOUS_CHILDLESS, 0x13, 0, 0x0b, 0x0f, 0x3a, 0x0f, 0x3b, 0x0f, 0, 0,
    TAPE_DW_UNION_CHILDLESS, 0x17, 0, 0x03, 0x08, 0x0b, 0x0f, 0x3a, 0x0f, 0x3b, 0x0f, 0, 0,
    TAPE_DW_UNION_ANONYMOUS_CHILDLESS, 0x17, 0, 0x0b, 0x0f, 0x3a, 0x0f, 0x3b, 0x0f, 0, 0,
    TAPE_DW_SUBROUTINE_CHILDLESS, 0x15, 0, 0x49, 0x13, 0x27, 0x0c, 0, 0,
    TAPE_DW_SUBROUTINE_VOID_CHILDLESS, 0x15, 0, 0x27, 0x0c, 0, 0,
    TAPE_DW_SUBPROGRAM_CHILDLESS, 0x2e, 0, 0x03, 0x08, 0x3a, 0x0f, 0x3b, 0x0f, 0x49, 0x13, 0x11, 0x1b, 0x12, 0x06, 0x40, 0x18, 0x3f, 0x0c, 0x27, 0x0c, 0, 0,
    TAPE_DW_SUBPROGRAM_VOID_CHILDLESS, 0x2e, 0, 0x03, 0x08, 0x3a, 0x0f, 0x3b, 0x0f, 0x11, 0x1b, 0x12, 0x06, 0x40, 0x18, 0x3f, 0x0c, 0x27, 0x0c, 0, 0,
    // A record and a member the compiler declares itself (__builtin_va_list's): name, byte_size; name, type, data_member_location
    TAPE_DW_STRUCT_BUILTIN, 0x13, 1, 0x03, 0x08, 0x0b, 0x0f, 0, 0,
    TAPE_DW_MEMBER_BUILTIN, 0x0d, 0, 0x03, 0x08, 0x49, 0x13, 0x38, 0x0f, 0, 0,
    // A typedef's name declared on no line (__builtin_va_list, __int128_t, __uint128_t): name, type
    TAPE_DW_TYPEDEF_BUILTIN, 0x16, 0, 0x03, 0x08, 0x49, 0x13, 0, 0,
    0,
};

typedef enum TapeSugarKind
{
    TAPE_SUGAR_TYPEDEF = 1,    // name, place; target: what it names
    TAPE_SUGAR_POINTER,        // target: what it points to
    TAPE_SUGAR_QUALIFIED,      // qualifiers; target: what they qualify
    TAPE_SUGAR_ENUM            // target: its TapeDwarfEnum
} TapeSugarKind;


typedef struct TapeSugar TapeSugar;
struct TapeSugar
{
    uint64_t place;
    uint32_t target;
    uint32_t name;
    uint8_t kind;              // TapeSugarKind
    uint8_t qualifiers;
    uint8_t pad[2];
    uint32_t pointer;          // the dtype that is a pointer to this one, once something declared one (0: none yet)
};

typedef struct TapeDwarfEnum TapeDwarfEnum;
struct TapeDwarfEnum
{
    uint64_t place;
    uint32_t tag;              // its identifier, or 0
    uint32_t type;             // the integer type its values have
    uint32_t first;            // its enumerators (TapeDwarf.enumerators)
    uint32_t count;
    uint32_t sugar;            // its dtype
    uint32_t used;             // an enumerator of it was named in an expression: its entry is written whoever names the type
    uint32_t owner;            // the record whose member's declaration defined it without a tag (its type's index), or 0
    uint32_t pad;
};

typedef struct TapeDwarfEnumerator TapeDwarfEnumerator;
struct TapeDwarfEnumerator
{
    int64_t value;
    uint32_t ident;
    uint32_t pad;
};

// A type whose entry is being written, with the next of the types it names to look at.
typedef struct TapeDwarfFrame TapeDwarfFrame;
struct TapeDwarfFrame
{
    uint32_t dtype;
    uint32_t next;             // the next of what it names to look at; or BUSTER_TAPE_DWARF_FRAME_OWNER
};

// A frame's `next` once the type, a record's child, asked for its record's entry to be written (tape_dwarf_type_new).
#define BUSTER_TAPE_DWARF_FRAME_OWNER UINT32_MAX

#define BUSTER_TAPE_DWARF_ROWS_MAX (UINT64_C(1) << 28)
#define BUSTER_TAPE_DWARF_TYPES_MAX (UINT64_C(1) << 28)
#define BUSTER_TAPE_DWARF_ENTRIES_MAX (UINT64_C(1) << 29)
#define BUSTER_TAPE_DWARF_MARGIN (UINT64_C(1) << 20)      // what one function or one type's entries may write past a check
#define BUSTER_TAPE_DWARF_ADDRESSES_MAX (UINT32_C(1) << 22)
#define BUSTER_TAPE_DWARF_SUGARS_MAX (UINT32_C(1) << 22)
#define BUSTER_TAPE_DWARF_SUGAR_SLOTS_FIRST (UINT32_C(1) << 10)
#define BUSTER_TAPE_DWARF_ENUMS_MAX (UINT32_C(1) << 20)
#define BUSTER_TAPE_DWARF_ENUMERATORS_MAX (UINT32_C(1) << 22)
#define BUSTER_TAPE_DWARF_FRAMES_MAX (UINT32_C(1) << 16)
#define BUSTER_TAPE_DWARF_WAITING_MAX (UINT32_C(1) << 20)
#define BUSTER_TAPE_DWARF_ROW_BATCH 1024u // rows held before they are encoded (16 bytes a row at most: far less than the margin)
#define BUSTER_TAPE_DWARF_THREAD_OBJECTS_MAX (UINT32_C(1) << 16)
#define BUSTER_TAPE_DWARF_SCOPES 1024u
#define BUSTER_TAPE_DWARF_HEAD_MAX 16384u
// What c_tape_cc.c's tables hold (it checks these against its own): a function's parameters' names, and the tokens of
// the bodies set aside.
#define BUSTER_TAPE_DWARF_PARAM_PLACES 256u
#define BUSTER_TAPE_DWARF_NO_LINES ((UINT64_C(1) << 25) + 256u)
// And how deep its records' bodies open inside one another.
#define BUSTER_TAPE_DWARF_NEST 16u

// A type's entry's state (TapeDwarf.handle_dies, .sugar_dies): 0 where nothing named it yet, its offset in the unit
// once it is written, or with BUSTER_TAPE_DIE_WAITS the chain of the fields that wait for it (the newest one's offset
// in the types, plus one, each field holding the one before it), with BUSTER_TAPE_DIE_OPEN while it is being written.
#define BUSTER_TAPE_DIE_WAITS 0x80000000u
#define BUSTER_TAPE_DIE_OPEN 0x40000000u
#define BUSTER_TAPE_DIE_CHAIN 0x3fffffffu

// A function's first row's place has this bit: the row after it is the body's first, whatever its line.
#define BUSTER_TAPE_PLACE_PROLOGUE (UINT64_C(1) << 63)
// A record's place has this one where a member's declaration of it defined a record or an enum without a tag: that
// type's entry is the record's child, after the member's that names it first (TapeDwarf.owners).
#define BUSTER_TAPE_PLACE_OWNS (UINT64_C(1) << 62)

typedef struct TapeDwarf TapeDwarf;
struct TapeDwarf
{
    // The line program: its opcodes so far, and the rows they don't hold yet (encoded a batch at a time).
    uint8_t* rows;
    uint8_t* row;
    uint64_t* row_places;      // the rows not yet encoded, after the one they go on from ([0]: the last row encoded,
    uint32_t* row_addresses;   // or the line program's first state): each row's place and where its code starts
    uint32_t row_count;        // how many, [0] not counted
    uint64_t last_place;       // the last row's place as it was asked for: the next row is one that differs
    bool rows_ended;           // the sequence has its end
    bool silent;               // a body without debug information is being compiled: no rows, no entries
    bool full;                 // a table filled: the unit leaves at its end

    // .debug_info: the unit's own entry (made at the start, so that the types' offsets are known), the types, the rest.
    uint8_t* head;
    uint32_t head_size;
    uint32_t head_statements;  // where the head's fields that other sections' offsets go into are
    uint32_t head_addresses;
    uint32_t head_high;
    uint8_t* types;
    uint8_t* type;
    uint8_t* entries;
    uint8_t* entry;

    // Types.
    uint32_t* handle_rows;     // by type: the row of handle_dies its handles' entries are in, or 0 while none is named
    uint32_t* handle_dies;     // rows of sixteen, one a handle of the row's type (most types' handles are never named:
    uint32_t handle_row_count; // a row a type would be many times the pages)
    uint32_t* sugar_dies;      // by sugar
    TapeSugar* sugars;         // index 0 is none
    uint32_t sugar_count;
    uint32_t* sugar_slots;     // the sugars by what they are: a power of two of them, half full at most; the table
    uint32_t* sugar_slots_other; // doubles into its other span
    uint32_t sugar_slot_mask;
    TapeDwarfEnum* enums;      // index 0 is none
    uint32_t enum_count;
    TapeDwarfEnumerator* enumerators;
    uint32_t enumerator_count;
    uint32_t* tag_enums;       // by identifier: the enum its tag names, or 0
    uint64_t* tag_enum_bits;   // a bit an identifier: its tag has named an enum (the others' tag_enums are not looked at)
    uint32_t* ident_enums;     // by identifier: the enum it is an enumerator of, or 0
    uint32_t* inners;          // by type: an array's element or a function's result as spelled, or 0 for the handle's
    uint32_t* params;          // by parameter (TapeCC.params): the same
    uint64_t* type_places;     // by type: where a record was defined, with BUSTER_TAPE_PLACE_OWNS
    uint64_t* member_places;   // by member (TapeCC.members)
    uint32_t* owners;          // by type: the record whose member's declaration defined this record without a tag (its
                               // type's index), or 0. Such a type's entry is that record's child, as clang's is: a
                               // reader may take a record's members from its entry's whole subtree, an anonymous
                               // member's among them (the RAD Debugger's converter does)
    TapeDwarfFrame* frames;    // the types being written, outermost first
    uint32_t* waiting;         // the records some field waits for
    uint32_t waiting_count;

    // The last specifiers read (tape_dwarf_spec): a declarator's base, where its caller passes the handle alone. And
    // what the plain declarator's reader takes and gives without a parameter of its own: its base as spelled, its
    // type as spelled and its name's place.
    uint32_t spec_type;
    uint32_t spec_dtype;
    uint32_t declarator_base;
    uint32_t declarator_dtype;
    uint64_t declarator_place;
    uint32_t type_name_dtype;  // the last type name read, as spelled (tape_cc_type_name)
    uint32_t enum_open;        // the enum whose enumerators are being read

    // Addresses. And the thread-local objects' offsets in the thread's block, fields in the entries themselves.
    TapeDebugAddress* addresses;
    uint32_t address_count;
    TapeReloc* thread_offsets;
    uint32_t thread_offset_count;

    // The function being compiled.
    uint32_t function_high;    // where its high_pc is, in the entries, plus one (0: no function's entry is open)
    uint32_t function_entry;   // where its entry starts
    uint64_t function_place;   // where its name was declared (the declaration's reader leaves it)
    uint64_t* param_places;    // its parameters' names' places (BUSTER_TAPE_PARAM_NAMES of them)
    uint32_t scope_blocks[BUSTER_TAPE_DWARF_SCOPES]; // by scope depth: where its open block's high_pc is, plus one, or 0
    uint32_t open_blocks;      // how many of them are open

    // The unit's objects, by symbol: where each was defined, and its type as spelled.
    uint64_t* sym_places;
    uint32_t* sym_dtypes;

    // A set-aside body's tokens have no place: what TapeCC.lines and .line_files point at while one is compiled.
    uint32_t* no_lines;
    uint16_t* no_files;

    // What a push on the full stack of open statements writes (tape_cc_control_push), which nothing reads.
    TapeControl control_overflow;

    // The line table's files: the ones a row or an entry names, in the order of their first naming. By the tape's
    // file: its number plus one, or 0 while nothing names it; and by number, the tape's file.
    uint32_t* file_numbers;
    uint16_t* file_order;
    uint32_t file_count;
};

// ---------------------------------------------------------------------------------------------------------------------
// Encodings. Each writes past its value by less than 64 bytes: the buffers have that room.

// An unsigned LEB128 of a value below 2^56, without a branch: its seven-bit groups spread to bytes, the continuation
// bit set in all but the last.
static inline uint8_t* tape_dwarf_uleb(uint8_t* p, uint64_t value)
{
    const uint32_t bits = 64u - (uint32_t)_lzcnt_u64(value | 1u);
    const uint32_t length = (bits + 6u) / 7u;
    const uint64_t groups = _pdep_u64(value, UINT64_C(0x7f7f7f7f7f7f7f7f)) | (UINT64_C(0x8080808080808080) & ((UINT64_C(1) << (8u * length - 8u)) - 1u));
    memcpy(p, &groups, 8);
    return p + length;
}

// A signed LEB128 of a value within 55 bits.
static inline uint8_t* tape_dwarf_sleb(uint8_t* p, int64_t value)
{
    // The bits that say the value: one more than its magnitude's, for the sign.
    const uint32_t bits = 65u - (uint32_t)_lzcnt_u64((uint64_t)(value ^ (value >> 63)) | 1u) - (value == 0 || value == -1 ? 1u : 0u);
    const uint32_t length = (bits + 6u) / 7u;
    const uint64_t groups = _pdep_u64((uint64_t)value, UINT64_C(0x7f7f7f7f7f7f7f7f)) | (UINT64_C(0x8080808080808080) & ((UINT64_C(1) << (8u * length - 8u)) - 1u));
    const uint64_t kept = length >= 8u ? groups : groups & ((UINT64_C(1) << (8u * length)) - 1u);
    memcpy(p, &kept, 8);
    return p + length;
}

// An identifier's name with its NUL. (Copied 32 bytes a step: the names' bytes are readable past any name's end.)
static inline uint8_t* tape_dwarf_name(const TapeCC* cc, uint8_t* p, uint32_t ident)
{
    const TapeIdents* const names = cc->tape->names;
    const uint8_t* const text = (const uint8_t*)tape_ident_text(names, ident);
    const uint32_t length = tape_ident_length(names, ident);
    for (uint32_t i = 0; i <= length; i += 32)
    {
        _mm256_storeu_si256((__m256i*)(p + i), _mm256_loadu_si256((const __m256i*)(text + i)));
    }
    return p + length + 1u;
}

static inline uint8_t* tape_dwarf_text(uint8_t* p, const char* text)
{
    const size_t length = strlen(text) + 1u;
    memcpy(p, text, length);
    return p + length;
}

// A file's number in the line table: the unit's own is file 0 (tape_dwarf_init names it), the others follow as
// they are first named. (A unit's headers are many more than the files its rows and entries are in.)
static __attribute__((noinline)) uint32_t tape_dwarf_file_new(TapeDwarf* dw, uint32_t file)
{
    const uint32_t number = dw->file_count;
    dw->file_order[number] = (uint16_t)file;
    dw->file_numbers[file] = number + 1u;
    dw->file_count = number + 1u;
    return number;
}

static inline uint32_t tape_dwarf_file(TapeDwarf* dw, uint32_t file)
{
    const uint32_t numbered = dw->file_numbers[file];
    return __builtin_expect(numbered != 0, 1) ? numbered - 1u : tape_dwarf_file_new(dw, file);
}

// A place's file and line as an entry has them (where nothing is known both are 0: the unit's own file, no line).
// A file is sixteen bits of a place: what is above them is a mark (BUSTER_TAPE_PLACE_OWNS), not the entry's.
static inline uint8_t* tape_dwarf_declared(TapeDwarf* dw, uint8_t* p, uint64_t place)
{
    p = tape_dwarf_uleb(p, tape_dwarf_file(dw, (uint16_t)(place >> 32)));
    return tape_dwarf_uleb(p, (uint32_t)place);
}

// An address's index in the table: `symbol` and an offset from it.
static uint32_t tape_dwarf_address(TapeCC* cc, uint32_t symbol, uint32_t offset)
{
    TapeDwarf* const dw = cc->dwarf;
    uint32_t index = 0;
    if (dw->address_count < BUSTER_TAPE_DWARF_ADDRESSES_MAX)
    {
        index = dw->address_count;
        dw->addresses[index] = (TapeDebugAddress){ .sym = symbol, .offset = offset };
        dw->address_count = index + 1u;
    }
    else
    {
        dw->full = true;
    }
    return index;
}

static inline uint32_t tape_dwarf_code_address(TapeCC* cc, uint32_t offset)
{
    return tape_dwarf_address(cc, cc->compiled->section_syms[TAPE_SECTION_TEXT], offset);
}

// A static object's location, in the entries: its address by index. A thread-local one's is its offset in the
// thread's block, made an address: the offset is a field of the entry itself that a linker fills, as clang writes it
// (gdb reads no DW_OP_constx, so the offset can't be one of the indexed addresses).
static uint8_t* tape_dwarf_static_location(TapeCC* cc, uint8_t* p, uint32_t symbol, bool thread)
{
    TapeDwarf* const dw = cc->dwarf;
    if (!thread)
    {
        uint8_t* const q = tape_dwarf_uleb(p + 2, tape_dwarf_address(cc, symbol, 0));
        p[0] = (uint8_t)(q - (p + 1));
        p[1] = 0xa1; // DW_OP_addrx
        p = q;
    }
    else
    {
        p[0] = 10;
        p[1] = 0x0e;  // DW_OP_const8u
        memset(p + 2, 0, 8);
        p[10] = 0xe0; // DW_OP_GNU_push_tls_address
        if (dw->thread_offset_count < BUSTER_TAPE_DWARF_THREAD_OBJECTS_MAX)
        {
            dw->thread_offsets[dw->thread_offset_count] = (TapeReloc){ .offset = (uint32_t)(p + 2 - dw->entries), .sym = symbol, .addend = 0, .type = R_X86_64_DTPOFF64 };
            dw->thread_offset_count += 1;
        }
        else
        {
            dw->full = true;
        }
        p += 11;
    }
    return p;
}

// ---------------------------------------------------------------------------------------------------------------------
// The line program. Its header's numbers (tape_dwarf_finish writes it): a line's change from -5 to 8 and an address's
// of up to 16 bytes are one opcode.

#define BUSTER_TAPE_LINE_BASE (-5)
#define BUSTER_TAPE_LINE_RANGE 14
#define BUSTER_TAPE_LINE_OPCODES 13
#define BUSTER_TAPE_LINE_CONST_ADVANCE ((255u - BUSTER_TAPE_LINE_OPCODES) / BUSTER_TAPE_LINE_RANGE)

// One row's opcodes: its line and its address from the row before it (`before`, at `before_address`), which was a
// function's first if its place says so.
static uint8_t* tape_dwarf_row_encode(TapeDwarf* dw, uint8_t* p, uint64_t before, uint64_t place, uint32_t before_address, uint32_t address)
{
    if (((place ^ before) & ~BUSTER_TAPE_PLACE_PROLOGUE) >> 32 != 0)
    {
        p[0] = 4; // DW_LNS_set_file
        p = tape_dwarf_uleb(p + 1, tape_dwarf_file(dw, (uint32_t)((place & ~BUSTER_TAPE_PLACE_PROLOGUE) >> 32)));
    }
    p[0] = 10; // DW_LNS_set_prologue_end
    p += before >> 63;
    int64_t line = (int64_t)(uint32_t)place - (int64_t)(uint32_t)before;
    uint32_t advance = address - before_address;
    if (line < BUSTER_TAPE_LINE_BASE || line >= BUSTER_TAPE_LINE_BASE + BUSTER_TAPE_LINE_RANGE)
    {
        p[0] = 3; // DW_LNS_advance_line
        p = tape_dwarf_sleb(p + 1, line);
        line = 0;
    }
    const uint32_t max_special_advance = (255u - BUSTER_TAPE_LINE_OPCODES - (uint32_t)(line - BUSTER_TAPE_LINE_BASE)) / BUSTER_TAPE_LINE_RANGE;
    if (advance > max_special_advance && advance <= BUSTER_TAPE_LINE_CONST_ADVANCE + max_special_advance)
    {
        *p++ = 8; // DW_LNS_const_add_pc: the address advance of special opcode 255
        advance -= BUSTER_TAPE_LINE_CONST_ADVANCE;
    }
    else if (advance > max_special_advance)
    {
        p[0] = 2; // DW_LNS_advance_pc
        p = tape_dwarf_uleb(p + 1, advance);
        advance = 0;
    }
    p[0] = (uint8_t)(BUSTER_TAPE_LINE_OPCODES + (uint32_t)(line - BUSTER_TAPE_LINE_BASE) + BUSTER_TAPE_LINE_RANGE * advance);
    return p + 1;
}

// The first `count` rows not yet encoded, encoded: eight rows a step, each a lane of eight bytes that holds every
// piece a row may have (set_prologue_end; advance_line and its one or two bytes; advance_pc and its one or two bytes;
// the special opcode), and the pieces the rows do have compressed together. A step with a row the lanes don't hold
// (another file's, or a line or an address further than two bytes say) is encoded row by row. The last of them
// becomes the row the next ones go on from.
static void tape_dwarf_rows_encode(TapeDwarf* dw, uint32_t count)
{
    _Static_assert(BUSTER_TAPE_LINE_BASE == -5 && BUSTER_TAPE_LINE_RANGE == 14 && BUSTER_TAPE_LINE_OPCODES == 13, "the lanes' arithmetic is these numbers'");
    const uint64_t* const places = dw->row_places;
    const uint32_t* const addresses = dw->row_addresses;
    uint8_t* p = dw->row;
    // (The encoded program's span has a batch's room past its limit: tape_dwarf_rows_flush leaves at the limit.)
    const __m512i low_half = _mm512_set1_epi64(0xffffffffll);
    const __m512i file_bits = _mm512_set1_epi64(0x7fffffff00000000ll);
    const uint32_t last_special = 255u - BUSTER_TAPE_LINE_OPCODES;
    const uint32_t constant_delta = BUSTER_TAPE_LINE_CONST_ADVANCE * BUSTER_TAPE_LINE_RANGE;
    // What a lane's bytes are picked from: the line's change in bits 0..13, the address's in 16..29, the opcode in 32..39.
    const __m512i picks = _mm512_set1_epi64(0x2017100007000000ll);
    const __m512i picked = _mm512_set1_epi64((long long)0xff7f7f007f7f0000ull);
    const __m512i fixed = _mm512_set1_epi64(0x000000020000030all);
    for (uint32_t i = 1; i <= count; i += 8)
    {
        // (The rows left, eight at most: _bzhi_u32 reads its count's low byte alone.)
        const uint32_t left = count - i + 1u;
        const __mmask8 rows = (__mmask8)_bzhi_u32(0xffu, left < 8u ? left : 8u);
        const __m512i place = _mm512_loadu_si512(places + i);
        const __m512i before = _mm512_loadu_si512(places + i - 1u);
        const __m512i advance = _mm512_sub_epi64(_mm512_cvtepu32_epi64(_mm256_loadu_si256((const __m256i*)(addresses + i))), _mm512_cvtepu32_epi64(_mm256_loadu_si256((const __m256i*)(addresses + i - 1u))));
        const __m512i line = _mm512_sub_epi64(_mm512_and_si512(place, low_half), _mm512_and_si512(before, low_half));
        // A line within the special opcode's range, and then the opcode's sum: past 255, the address goes before it.
        const __m512i from_base = _mm512_add_epi64(line, _mm512_set1_epi64(-BUSTER_TAPE_LINE_BASE));
        const __mmask8 far_line = _mm512_cmpge_epu64_mask(from_base, _mm512_set1_epi64(BUSTER_TAPE_LINE_RANGE));
        const __m512i kept = _mm512_mask_mov_epi64(from_base, far_line, _mm512_set1_epi64(-BUSTER_TAPE_LINE_BASE));
        const __m512i sum = _mm512_add_epi64(kept, _mm512_mullo_epi64(advance, _mm512_set1_epi64(BUSTER_TAPE_LINE_RANGE)));
        const __mmask8 far_address = _mm512_cmpgt_epu64_mask(sum, _mm512_set1_epi64(last_special));
        // A constant advance takes one byte. The following special opcode carries the rest if its sum fits.
        const __mmask8 explicit_address = _mm512_cmpgt_epu64_mask(sum, _mm512_set1_epi64(last_special + constant_delta));
        const __mmask8 constant_address = far_address & ~explicit_address;
        const __m512i residual = _mm512_mask_sub_epi64(sum, constant_address, sum, _mm512_set1_epi64(constant_delta));
        const __m512i opcode = _mm512_add_epi64(_mm512_mask_mov_epi64(residual, explicit_address, kept), _mm512_set1_epi64(BUSTER_TAPE_LINE_OPCODES));
        const __mmask8 two_line = far_line & _mm512_cmpge_epu64_mask(_mm512_add_epi64(line, _mm512_set1_epi64(64)), _mm512_set1_epi64(128));
        const __mmask8 two_address = explicit_address & _mm512_cmpge_epu64_mask(advance, _mm512_set1_epi64(128));
        const __mmask8 beyond = rows & (_mm512_test_epi64_mask(_mm512_xor_si512(place, before), file_bits) | (far_line & _mm512_cmpge_epu64_mask(_mm512_add_epi64(line, _mm512_set1_epi64(8192)), _mm512_set1_epi64(16384))) |
                                        _mm512_cmpge_epu64_mask(advance, _mm512_set1_epi64(16384)));
        if (__builtin_expect(beyond != 0, 0))
        {
            for (uint32_t k = i; k <= count && k < i + 8u; k += 1)
            {
                p = tape_dwarf_row_encode(dw, p, places[k - 1u], places[k], addresses[k - 1u], addresses[k]);
            }
        }
        else
        {
            // Byte 5 normally holds the first ULEB byte after advance_pc. For a constant advance it holds
            // DW_LNS_const_add_pc itself and byte 4 (advance_pc) is omitted.
            const __m512i operand = _mm512_mask_mov_epi64(advance, constant_address, _mm512_set1_epi64(8));
            const __m512i fields = _mm512_or_si512(_mm512_or_si512(_mm512_and_si512(line, _mm512_set1_epi64(0x3fff)), _mm512_slli_epi64(_mm512_and_si512(operand, _mm512_set1_epi64(0x3fff)), 16)), _mm512_slli_epi64(opcode, 32));
            __m512i lanes = _mm512_or_si512(_mm512_and_si512(_mm512_multishift_epi64_epi8(picks, fields), picked), fixed);
            lanes = _mm512_mask_or_epi64(lanes, two_line, lanes, _mm512_set1_epi64(0x80ll << 16));
            lanes = _mm512_mask_or_epi64(lanes, two_address, lanes, _mm512_set1_epi64(0x80ll << 40));
            // Which of a lane's bytes the row has: each one's top bit.
            __m512i has = _mm512_maskz_set1_epi64(rows, (long long)(0x80ull << 56));
            has = _mm512_mask_or_epi64(has, rows & _mm512_movepi64_mask(before), has, _mm512_set1_epi64(0x80));
            has = _mm512_mask_or_epi64(has, rows & far_line, has, _mm512_set1_epi64(0x8080ll << 8));
            has = _mm512_mask_or_epi64(has, rows & two_line, has, _mm512_set1_epi64(0x80ll << 24));
            has = _mm512_mask_or_epi64(has, rows & explicit_address, has, _mm512_set1_epi64(0x80ll << 32));
            has = _mm512_mask_or_epi64(has, rows & far_address, has, _mm512_set1_epi64(0x80ll << 40));
            has = _mm512_mask_or_epi64(has, rows & two_address, has, _mm512_set1_epi64(0x80ll << 48));
            const __mmask64 bytes = _mm512_movepi8_mask(has);
            _mm512_storeu_si512(p, _mm512_maskz_compress_epi8(bytes, lanes));
            p += (uint32_t)_mm_popcnt_u64(bytes);
        }
    }
    dw->row = p;
    dw->row_places[0] = places[count];
    dw->row_addresses[0] = addresses[count];
}

// The batch is full, or the sequence ends (`all`): its rows encoded, but the last one where more may come, which a
// row without code may still replace.
static __attribute__((noinline)) void tape_dwarf_rows_flush(TapeDwarf* dw, bool all)
{
    const uint32_t count = dw->row_count;
    const uint32_t encoded = all || count == 0 ? count : count - 1u;
    if ((uint64_t)(dw->row - dw->rows) > BUSTER_TAPE_DWARF_ROWS_MAX - BUSTER_TAPE_DWARF_MARGIN)
    {
        // The program's span is full: the unit leaves the path at its end, and the rows go nowhere.
        dw->full = true;
        dw->row = dw->rows;
    }
    tape_dwarf_rows_encode(dw, encoded);
    if (encoded != count)
    {
        dw->row_places[1] = dw->row_places[count];
        dw->row_addresses[1] = dw->row_addresses[count];
    }
    dw->row_count = count - encoded;
}

// A row: the code from here on belongs to the token at `place`. A row that got no code is not kept: this one takes
// its place (and is a function's first after its prologue if that one was: the row before it says so), unless the
// row before that one has this place already, which then goes on.
static inline void tape_dwarf_row_add(TapeCC* cc, uint64_t place)
{
    TapeDwarf* const dw = cc->dwarf;
    const uint32_t address = tape_cc_here(cc);
    uint32_t count = dw->row_count;
    count -= (uint32_t)((dw->row_addresses[count] == address) & (count != 0));
    dw->row_addresses[count + 1u] = address;
    dw->row_places[count + 1u] = place;
    count += (uint32_t)(dw->row_places[count] != place);
    dw->row_count = count;
    dw->last_place = place;
    if (__builtin_expect(count == BUSTER_TAPE_DWARF_ROW_BATCH, 0))
    {
        tape_dwarf_rows_flush(dw, false);
    }
}

// A row's hook: the code written from here on belongs to the token at `place`. (A set-aside body's tokens are all at
// place 0, which tape_dwarf_rows_end leaves as the last row's: they get no rows. Code that isn't kept gets none.)
static inline void tape_dwarf_row(TapeCC* cc, uint64_t place)
{
    if (place != cc->dwarf->last_place && cc->dead == 0)
    {
        tape_dwarf_row_add(cc, place);
    }
}

// The row of the token the generator is at.
static inline void tape_dwarf_row_here(TapeCC* cc)
{
    tape_dwarf_row(cc, tape_dwarf_place(cc, cc->pos));
}

// The sequence's end, at .text's (the end of what has debug information: a set-aside body compiled after it has none).
static void tape_dwarf_rows_end(TapeCC* cc)
{
    TapeDwarf* const dw = cc->dwarf;
    if (!dw->rows_ended)
    {
        tape_dwarf_rows_flush(dw, true);
        if (dw->row != dw->rows)
        {
            uint8_t* p = dw->row;
            p[0] = 2; // DW_LNS_advance_pc
            p = tape_dwarf_uleb(p + 1, tape_cc_here(cc) - dw->row_addresses[0]);
            p[0] = 0; // DW_LNE_end_sequence
            p[1] = 1;
            p[2] = 1;
            dw->row = p + 3;
        }
        dw->rows_ended = true;
        dw->last_place = 0;
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// Sugar: the types the handles don't tell apart.

static inline uint32_t tape_dwarf_sugar_hash(uint32_t kind, uint32_t qualifiers, uint32_t target, uint32_t name)
{
    return (uint32_t)_mm_crc32_u64(_mm_crc32_u64(kind | (qualifiers << 8), target), name);
}

static __attribute__((noinline)) void tape_dwarf_sugar_grow(TapeDwarf* dw)
{
    const uint32_t capacity = (dw->sugar_slot_mask + 1u) * 2u;
    uint32_t* const slots = dw->sugar_slots_other;
    memset(slots, 0, (uint64_t)capacity * 4u);
    for (uint32_t i = 1; i < dw->sugar_count; i += 1)
    {
        const TapeSugar* const sugar = dw->sugars + i;
        if (sugar->kind != TAPE_SUGAR_ENUM)
        {
            uint32_t at = tape_dwarf_sugar_hash(sugar->kind, sugar->qualifiers, sugar->target, sugar->name) & (capacity - 1u);
            while (slots[at] != 0)
            {
                at = (at + 1u) & (capacity - 1u);
            }
            slots[at] = i;
        }
    }
    dw->sugar_slots_other = dw->sugar_slots;
    dw->sugar_slots = slots;
    dw->sugar_slot_mask = capacity - 1u;
}

// The sugar that is this kind of these, made where it is new: its dtype. Where the table is full, the target itself,
// and the unit leaves the path at its end.
static uint32_t tape_dwarf_sugar(TapeCC* cc, uint32_t kind, uint32_t qualifiers, uint32_t target, uint32_t name, uint64_t place)
{
    TapeDwarf* const dw = cc->dwarf;
    uint32_t at = tape_dwarf_sugar_hash(kind, qualifiers, target, name) & dw->sugar_slot_mask;
    uint32_t found = 0;
    while (dw->sugar_slots[at] != 0 && found == 0)
    {
        const TapeSugar* const sugar = dw->sugars + dw->sugar_slots[at];
        found = sugar->kind == kind && sugar->qualifiers == qualifiers && sugar->target == target && sugar->name == name ? dw->sugar_slots[at] : 0u;
        at = found != 0 ? at : (at + 1u) & dw->sugar_slot_mask;
    }
    uint32_t result = target;
    if (found != 0)
    {
        result = found | BUSTER_TAPE_DTYPE_SUGAR;
    }
    else if (dw->sugar_count < BUSTER_TAPE_DWARF_SUGARS_MAX)
    {
        const uint32_t index = dw->sugar_count;
        dw->sugars[index] = (TapeSugar){ .place = place, .target = target, .name = name, .kind = (uint8_t)kind, .qualifiers = (uint8_t)qualifiers };
        dw->sugar_count = index + 1u;
        dw->sugar_slots[at] = index;
        if (index * 2u > dw->sugar_slot_mask && dw->sugar_slot_mask + 1u < BUSTER_TAPE_DWARF_SUGARS_MAX)
        {
            tape_dwarf_sugar_grow(dw);
        }
        result = index | BUSTER_TAPE_DTYPE_SUGAR;
    }
    else
    {
        dw->full = true;
    }
    return result;
}

// A typedef's name for `dtype`, declared at `place`.
static inline uint32_t tape_dwarf_typedef(TapeCC* cc, uint32_t name, uint32_t dtype, uint64_t place)
{
    return tape_dwarf_sugar(cc, TAPE_SUGAR_TYPEDEF, 0, dtype, name, place);
}

// `dtype` with qualifiers: a base type's const is the handle's own bit; anything else is sugar.
static uint32_t tape_dwarf_qualified(TapeCC* cc, uint32_t dtype, uint32_t qualifiers)
{
    uint32_t result = dtype;
    uint32_t left = dtype != BUSTER_TAPE_T_VOID ? qualifiers : qualifiers & ~BUSTER_TAPE_QUALIFIER_RESTRICT;
    if ((dtype & (BUSTER_TAPE_DTYPE_SUGAR | BUSTER_TAPE_TYPE_DEPTH)) == 0 && (left & BUSTER_TAPE_QUALIFIER_CONST) != 0)
    {
        result |= BUSTER_TAPE_TYPE_CONST;
        left &= ~BUSTER_TAPE_QUALIFIER_CONST;
    }
    return left != 0 ? tape_dwarf_sugar(cc, TAPE_SUGAR_QUALIFIED, left, result, 0, 0) : result;
}

// A pointer to `dtype`: a handle's is the handle's next depth; sugar's, or a pointer past the handles' depth, is sugar.
// (Most pointers a unit declares are to a typedef's name: the sugar remembers its pointer, so that the second one
// declared is a load.)
static inline uint32_t tape_dwarf_pointer(TapeCC* cc, uint32_t dtype)
{
    uint32_t result;
    if ((dtype & BUSTER_TAPE_DTYPE_SUGAR) != 0)
    {
        TapeDwarf* const dw = cc->dwarf;
        result = dw->sugars[dtype & ~BUSTER_TAPE_DTYPE_SUGAR].pointer;
        if (__builtin_expect(result == 0, 0))
        {
            result = tape_dwarf_sugar(cc, TAPE_SUGAR_POINTER, 0, dtype, 0, 0);
            // (Where the table is full the result is the target itself: nothing to remember.)
            dw->sugars[dtype & ~BUSTER_TAPE_DTYPE_SUGAR].pointer = result != dtype ? result : 0u;
        }
    }
    else
    {
        result = (dtype & BUSTER_TAPE_TYPE_DEPTH) != BUSTER_TAPE_TYPE_DEPTH ? dtype + 1u : tape_dwarf_sugar(cc, TAPE_SUGAR_POINTER, 0, dtype, 0, 0);
    }
    return result;
}

// Keep the small DIE-state rows. Qualifiers other than the base's const use the existing DWARF sugar entries.
static __attribute__((noinline)) uint32_t tape_dwarf_qualified_handle(TapeCC* cc, uint32_t type)
{
    uint32_t dtype = type & ~BUSTER_TAPE_TYPE_DECORATION;
    const uint32_t depth = type & BUSTER_TAPE_TYPE_DEPTH;
    for (uint32_t i = 0; i <= depth; i += 1)
    {
        const uint32_t qualifiers = tape_cc_own_qualifiers((type & ~BUSTER_TAPE_TYPE_DEPTH) | i);
        if (i != 0)
        {
            dtype = tape_dwarf_pointer(cc, dtype);
        }
        if (qualifiers != 0)
        {
            dtype = tape_dwarf_qualified(cc, dtype, qualifiers);
        }
    }
    return dtype;
}

static inline uint32_t tape_dwarf_handle_dtype(TapeCC* cc, uint32_t dtype)
{
    const uint32_t qualifiers = BUSTER_TAPE_TYPE_QUALIFIERS & ~BUSTER_TAPE_TYPE_CONST;
    return __builtin_expect((dtype & qualifiers) != 0 && (dtype & BUSTER_TAPE_DTYPE_SUGAR) == 0, 0) ? tape_dwarf_qualified_handle(cc, dtype) : dtype;
}

// What a parameter declared as an array or a function is: a pointer to the element or to the function. `adjusted` is
// the handle its reader made of it. A typedef's name for such a type is not kept: the parameter is a pointer, as the
// handle says.
static uint32_t tape_dwarf_adjusted(TapeCC* cc, uint32_t dtype, uint32_t adjusted)
{
    const TapeDwarf* const dw = cc->dwarf;
    uint32_t result = adjusted;
    if ((dtype & (BUSTER_TAPE_DTYPE_SUGAR | BUSTER_TAPE_TYPE_DEPTH)) == 0 && cc->types[dtype >> BUSTER_TAPE_TYPE_SHIFT].kind == TAPE_TYPE_ARRAY && dw->inners[dtype >> BUSTER_TAPE_TYPE_SHIFT] != 0)
    {
        result = tape_dwarf_pointer(cc, dw->inners[dtype >> BUSTER_TAPE_TYPE_SHIFT]);
    }
    return result;
}

// The enum a tag names, where it names one. (Most tags name records: a bit says which identifiers' tags have named
// an enum, so that binding the others touches nothing of the table.)
static inline uint32_t tape_dwarf_tag_enum(const TapeDwarf* dw, uint32_t ident)
{
    return ((dw->tag_enum_bits[ident >> 6] >> (ident & 63u)) & 1u) != 0 ? dw->tag_enums[ident] : 0u;
}

static inline void tape_dwarf_tag_enum_set(TapeDwarf* dw, uint32_t ident, uint32_t sugar)
{
    if (sugar != 0 || ((dw->tag_enum_bits[ident >> 6] >> (ident & 63u)) & 1u) != 0)
    {
        dw->tag_enum_bits[ident >> 6] |= UINT64_C(1) << (ident & 63u);
        dw->tag_enums[ident] = sugar;
    }
}

// An enum's definition begins: its record, which its enumerators join (tape_dwarf_enumerator) until tape_dwarf_enum_end.
static uint32_t tape_dwarf_enum_begin(TapeCC* cc, uint32_t tag, uint64_t place)
{
    TapeDwarf* const dw = cc->dwarf;
    uint32_t index = 0;
    if (dw->enum_count < BUSTER_TAPE_DWARF_ENUMS_MAX && dw->sugar_count < BUSTER_TAPE_DWARF_SUGARS_MAX)
    {
        index = dw->enum_count;
        const uint32_t sugar = dw->sugar_count;
        dw->sugars[sugar] = (TapeSugar){ .target = index, .kind = TAPE_SUGAR_ENUM };
        dw->sugar_count = sugar + 1u;
        dw->enums[index] = (TapeDwarfEnum){ .place = place, .tag = tag, .type = BUSTER_TAPE_T_UINT, .first = dw->enumerator_count, .sugar = sugar | BUSTER_TAPE_DTYPE_SUGAR };
        dw->enum_count = index + 1u;
    }
    return index;
}

static inline void tape_dwarf_enumerator(TapeCC* cc, uint32_t index, uint32_t ident, int64_t value)
{
    TapeDwarf* const dw = cc->dwarf;
    if (index != 0 && dw->enumerator_count < BUSTER_TAPE_DWARF_ENUMERATORS_MAX)
    {
        dw->enumerators[dw->enumerator_count] = (TapeDwarfEnumerator){ .value = value, .ident = ident };
        dw->enumerator_count += 1;
        dw->ident_enums[ident] = index;
    }
}

// The enum's dtype, its values' type known.
static inline uint32_t tape_dwarf_enum_end(TapeCC* cc, uint32_t index, uint32_t type)
{
    TapeDwarf* const dw = cc->dwarf;
    uint32_t result = type;
    if (index != 0)
    {
        dw->enums[index].type = type;
        dw->enums[index].count = dw->enumerator_count - dw->enums[index].first;
        result = dw->enums[index].sugar;
    }
    return result;
}

// An identifier bound to a constant was named in an expression: if it is an enumerator, its enum is one to write.
static inline void tape_dwarf_enumerator_used(TapeCC* cc, uint32_t ident)
{
    TapeDwarf* const dw = cc->dwarf;
    const uint32_t index = dw->ident_enums[ident];
    if (index != 0)
    {
        dw->enums[index].used = 1;
    }
}

// The specifiers' dtype, once their handle is known: what a typedef's name or an enum gave (`sugar`), or the handle.
static inline uint32_t tape_dwarf_spec(TapeCC* cc, uint32_t type, uint32_t sugar, uint32_t qualifiers)
{
    TapeDwarf* const dw = cc->dwarf;
    const uint32_t dtype = sugar != 0 ? tape_dwarf_qualified(cc, sugar, qualifiers) : tape_dwarf_handle_dtype(cc, type);
    dw->spec_type = type;
    dw->spec_dtype = dtype;
    return dtype;
}

// ---------------------------------------------------------------------------------------------------------------------
// Types' entries.

// A dtype's entry's state, to read: 0 where nothing named it yet.
static inline uint32_t tape_dwarf_die_state(const TapeDwarf* dw, uint32_t dtype)
{
    uint32_t state;
    if ((dtype & BUSTER_TAPE_DTYPE_SUGAR) != 0)
    {
        state = dw->sugar_dies[dtype & ~BUSTER_TAPE_DTYPE_SUGAR];
    }
    else
    {
        // (Row 0 is no type's: its slots stay 0.)
        state = dw->handle_dies[dw->handle_rows[dtype >> BUSTER_TAPE_TYPE_SHIFT] * 16u + (dtype & 15u)];
    }
    return state;
}

// The state itself, to write: a handle's type gets its row here.
static inline uint32_t* tape_dwarf_die(TapeDwarf* dw, uint32_t dtype)
{
    uint32_t* die;
    if ((dtype & BUSTER_TAPE_DTYPE_SUGAR) != 0)
    {
        die = dw->sugar_dies + (dtype & ~BUSTER_TAPE_DTYPE_SUGAR);
    }
    else
    {
        uint32_t row = dw->handle_rows[dtype >> BUSTER_TAPE_TYPE_SHIFT];
        if (row == 0)
        {
            dw->handle_row_count += 1;
            row = dw->handle_row_count;
            dw->handle_rows[dtype >> BUSTER_TAPE_TYPE_SHIFT] = row;
        }
        die = dw->handle_dies + row * 16u + (dtype & 15u);
    }
    return die;
}

// Whether a dtype is a record's own: the one kind of entry a reference may wait for.
static inline bool tape_dwarf_is_record(const TapeCC* cc, uint32_t dtype)
{
    const uint32_t kind = cc->types[(dtype & ~BUSTER_TAPE_DTYPE_SUGAR) >> BUSTER_TAPE_TYPE_SHIFT].kind;
    return (dtype & (BUSTER_TAPE_DTYPE_SUGAR | BUSTER_TAPE_TYPE_DEPTH | BUSTER_TAPE_TYPE_CONST)) == 0 && (kind == TAPE_TYPE_STRUCT || kind == TAPE_TYPE_UNION);
}

// The dtype a record's member has: what its declaration spelled (TapeMember.pad), or its handle's (a bit-field's
// declared type).
static inline uint32_t tape_dwarf_member_type(const TapeCC* cc, const TapeMember* member)
{
    const bool bits = (member->type & BUSTER_TAPE_TYPE_DEPTH) == 0 && cc->types[member->type >> BUSTER_TAPE_TYPE_SHIFT].kind == TAPE_TYPE_BITFIELD;
    return member->pad != 0 ? member->pad : (bits ? cc->types[member->type >> BUSTER_TAPE_TYPE_SHIFT].inner : member->type);
}

// The record a dtype's entry is a child of: the one whose member's declaration defined it, for a record or an enum
// without a tag (the record's type's index); 0 for every other type, whose entry is the unit's child.
static inline uint32_t tape_dwarf_owner(const TapeCC* cc, uint32_t dtype)
{
    const TapeDwarf* const dw = cc->dwarf;
    uint32_t owner = 0;
    if ((dtype & BUSTER_TAPE_DTYPE_SUGAR) != 0)
    {
        const TapeSugar* const sugar = dw->sugars + (dtype & ~BUSTER_TAPE_DTYPE_SUGAR);
        owner = sugar->kind == TAPE_SUGAR_ENUM ? dw->enums[sugar->target].owner : 0u;
    }
    else if ((dtype & (BUSTER_TAPE_TYPE_DEPTH | BUSTER_TAPE_TYPE_CONST)) == 0)
    {
        const uint32_t base = dtype >> BUSTER_TAPE_TYPE_SHIFT;
        const TapeType* const type = cc->types + base;
        owner = (type->kind == TAPE_TYPE_STRUCT || type->kind == TAPE_TYPE_UNION) && type->tag == 0 ? dw->owners[base] : 0u;
    }
    return owner;
}

// A record or an enum without a tag was defined by a member's declaration of the record `owner`: that is noted for
// the type (`slot` is its owner's), and for the record, whose entry is the one that looks at its members' types.
static inline void tape_dwarf_owned(TapeDwarf* dw, uint32_t owner, uint32_t* slot)
{
    *slot = owner;
    dw->type_places[owner] |= BUSTER_TAPE_PLACE_OWNS;
}

// What a member's declaration defined, where it defined a type: the record or the enum under the pointers, arrays,
// functions and qualifiers its declarator and its specifiers put around it.
static uint32_t tape_dwarf_member_root(const TapeCC* cc, uint32_t dtype)
{
    const TapeDwarf* const dw = cc->dwarf;
    uint32_t root = dtype;
    bool more = true;
    while (more)
    {
        if ((root & BUSTER_TAPE_DTYPE_SUGAR) != 0)
        {
            const TapeSugar* const sugar = dw->sugars + (root & ~BUSTER_TAPE_DTYPE_SUGAR);
            more = sugar->kind == TAPE_SUGAR_POINTER || sugar->kind == TAPE_SUGAR_QUALIFIED;
            root = more ? sugar->target : root;
        }
        else if ((root & (BUSTER_TAPE_TYPE_DEPTH | BUSTER_TAPE_TYPE_CONST)) != 0)
        {
            root &= ~(BUSTER_TAPE_TYPE_DEPTH | BUSTER_TAPE_TYPE_CONST);
        }
        else
        {
            const uint32_t base = root >> BUSTER_TAPE_TYPE_SHIFT;
            const TapeType* const type = cc->types + base;
            more = type->kind == TAPE_TYPE_ARRAY || type->kind == TAPE_TYPE_VECTOR || type->kind == TAPE_TYPE_FUNCTION;
            root = more ? (dw->inners[base] != 0 ? dw->inners[base] : type->inner) : root;
        }
    }
    return root;
}

// How many types a dtype's entry names, and each of them. (An array's and a vector's second is their bound's type.)
static uint32_t tape_dwarf_named_count(const TapeCC* cc, uint32_t dtype)
{
    uint32_t count = 1;
    if ((dtype & (BUSTER_TAPE_DTYPE_SUGAR | BUSTER_TAPE_TYPE_DEPTH | BUSTER_TAPE_TYPE_CONST)) == 0)
    {
        const uint32_t base = dtype >> BUSTER_TAPE_TYPE_SHIFT;
        const TapeType* const type = cc->types + base;
        switch (type->kind)
        {
            case TAPE_TYPE_STRUCT:
            case TAPE_TYPE_UNION:
                count = base == TAPE_BASIC_VA_TAG ? 2u : ((type->flags & BUSTER_TAPE_TYPE_COMPLETE) != 0 ? type->count : 0u);
                break;
            case TAPE_TYPE_ARRAY:
            case TAPE_TYPE_VECTOR:
                count = 2;
                break;
            case TAPE_TYPE_FUNCTION:
                count = 1u + type->count;
                break;
            case TAPE_TYPE_BITFIELD:
                count = 1;
                break;
            default:
                count = 0;
                break;
        }
    }
    return count;
}

static uint32_t tape_dwarf_named(TapeCC* cc, uint32_t dtype, uint32_t index)
{
    const TapeDwarf* const dw = cc->dwarf;
    uint32_t named = BUSTER_TAPE_T_VOID;
    if ((dtype & BUSTER_TAPE_DTYPE_SUGAR) != 0)
    {
        const TapeSugar* const sugar = dw->sugars + (dtype & ~BUSTER_TAPE_DTYPE_SUGAR);
        named = sugar->kind == TAPE_SUGAR_ENUM ? dw->enums[sugar->target].type : sugar->target;
    }
    else if ((dtype & BUSTER_TAPE_TYPE_DEPTH) != 0)
    {
        named = dtype - 1u;
    }
    else if ((dtype & BUSTER_TAPE_TYPE_CONST) != 0)
    {
        named = dtype & ~BUSTER_TAPE_TYPE_CONST;
    }
    else
    {
        const uint32_t base = dtype >> BUSTER_TAPE_TYPE_SHIFT;
        const TapeType* const type = cc->types + base;
        switch (type->kind)
        {
            case TAPE_TYPE_STRUCT:
            case TAPE_TYPE_UNION:
                // (__builtin_va_list's record: two counters and two pointers.)
                named = base == TAPE_BASIC_VA_TAG ? (index == 0 ? BUSTER_TAPE_T_UINT : BUSTER_TAPE_T_VOID + 1u) : tape_dwarf_member_type(cc, cc->members + type->first + index);
                break;
            case TAPE_TYPE_ARRAY:
            case TAPE_TYPE_VECTOR:
                named = index == 0 ? (dw->inners[base] != 0 ? dw->inners[base] : type->inner) : BUSTER_TAPE_T_ULONG;
                break;
            case TAPE_TYPE_FUNCTION:
                named = index == 0 ? (dw->inners[base] != 0 ? dw->inners[base] : type->inner)
                                   : (dw->params[type->first + index - 1u] != 0 ? dw->params[type->first + index - 1u] : cc->params[type->first + index - 1u]);
                break;
            case TAPE_TYPE_BITFIELD:
                named = type->inner;
                break;
            default:
                break;
        }
    }
    return tape_dwarf_handle_dtype(cc, named);
}

// A reference to `dtype`'s entry, at `p` in the types: its offset, or, for a record not written yet, a link of the
// chain that waits for it.
static uint8_t* tape_dwarf_reference(TapeCC* cc, uint8_t* p, uint32_t dtype)
{
    dtype = tape_dwarf_handle_dtype(cc, dtype);
    TapeDwarf* const dw = cc->dwarf;
    uint32_t* const die = tape_dwarf_die(dw, dtype);
    uint32_t value = *die;
    if (value == 0 || (value & BUSTER_TAPE_DIE_WAITS) != 0)
    {
        if (value == 0)
        {
            if (dw->waiting_count < BUSTER_TAPE_DWARF_WAITING_MAX)
            {
                dw->waiting[dw->waiting_count] = dtype;
                dw->waiting_count += 1;
            }
            else
            {
                dw->full = true;
            }
        }
        *die = BUSTER_TAPE_DIE_WAITS | (value & BUSTER_TAPE_DIE_OPEN) | ((uint32_t)(p - dw->types) + 1u);
        value &= BUSTER_TAPE_DIE_CHAIN;
    }
    memcpy(p, &value, 4);
    return p + 4;
}

// An entry that is one reference, or none where what it names is void: `with` or `without`.
static uint8_t* tape_dwarf_one(TapeCC* cc, uint8_t* p, uint32_t with, uint32_t without, uint32_t named)
{
    p[0] = (uint8_t)(named != BUSTER_TAPE_T_VOID ? with : without);
    return named != BUSTER_TAPE_T_VOID ? tape_dwarf_reference(cc, p + 1, named) : p + 1;
}

static const struct
{
    const char* name;
    uint8_t encoding;          // DW_ATE_*
} tape_dwarf_basics[TAPE_BASIC_COUNT] = {
    [TAPE_BASIC_BOOL] = { "_Bool", 0x02 },
    [TAPE_BASIC_CHAR] = { "char", 0x06 },
    [TAPE_BASIC_SCHAR] = { "signed char", 0x06 },
    [TAPE_BASIC_UCHAR] = { "unsigned char", 0x08 },
    [TAPE_BASIC_SHORT] = { "short", 0x05 },
    [TAPE_BASIC_USHORT] = { "unsigned short", 0x07 },
    [TAPE_BASIC_INT] = { "int", 0x05 },
    [TAPE_BASIC_UINT] = { "unsigned int", 0x07 },
    [TAPE_BASIC_LONG] = { "long", 0x05 },
    [TAPE_BASIC_ULONG] = { "unsigned long", 0x07 },
    [TAPE_BASIC_LLONG] = { "long long", 0x05 },
    [TAPE_BASIC_ULLONG] = { "unsigned long long", 0x07 },
    [TAPE_BASIC_FLOAT] = { "float", 0x04 },
    [TAPE_BASIC_DOUBLE] = { "double", 0x04 },
    [TAPE_BASIC_LDOUBLE] = { "long double", 0x04 },
    [TAPE_BASIC_INT128] = { "__int128", 0x05 },
    [TAPE_BASIC_UINT128] = { "unsigned __int128", 0x07 },
    [TAPE_BASIC_FLOAT128] = { "__float128", 0x04 },
    [TAPE_BASIC_CFLOAT] = { "complex float", 0x03 },
    [TAPE_BASIC_CDOUBLE] = { "complex double", 0x03 },
    [TAPE_BASIC_CLDOUBLE] = { "complex long double", 0x03 },
};

// A dtype's entry starts at `offset` of the unit: the fields that waited for it get that, and its state is that.
static void tape_dwarf_die_set(TapeDwarf* dw, uint32_t dtype, uint32_t offset)
{
    uint32_t* const die = tape_dwarf_die(dw, dtype);
    uint32_t waiting = (*die & BUSTER_TAPE_DIE_WAITS) != 0 ? *die & BUSTER_TAPE_DIE_CHAIN : 0u;
    // (Where the types filled, their bytes were written over, the chains' fields among them: the unit leaves.)
    while (waiting != 0 && !dw->full)
    {
        uint32_t before;
        memcpy(&before, dw->types + (waiting - 1u), 4);
        memcpy(dw->types + (waiting - 1u), &offset, 4);
        waiting = before;
    }
    *die = offset;
}

// An enum's entry and its enumerators'.
static uint8_t* tape_dwarf_enum_write(TapeCC* cc, uint8_t* p, const TapeDwarfEnum* e)
{
    TapeDwarf* const dw = cc->dwarf;
    const bool is_unsigned = !tape_class_in(tape_cc_class(cc, e->type), BUSTER_TAPE_CLASSES_SIGNED);
    p[0] = (uint8_t)(e->tag != 0 ? TAPE_DW_ENUM : TAPE_DW_ENUM_ANONYMOUS);
    p = e->tag != 0 ? tape_dwarf_name(cc, p + 1, e->tag) : p + 1;
    p = tape_dwarf_reference(cc, p, e->type);
    p[0] = (uint8_t)tape_cc_size(cc, e->type);
    p = tape_dwarf_declared(dw, p + 1, e->place);
    for (uint32_t i = 0; i < e->count; i += 1)
    {
        const TapeDwarfEnumerator* const enumerator = dw->enumerators + e->first + i;
        p[0] = (uint8_t)(is_unsigned ? TAPE_DW_ENUMERATOR_UNSIGNED : TAPE_DW_ENUMERATOR);
        p = tape_dwarf_name(cc, p + 1, enumerator->ident);
        // (A value past 55 bits is written the long way: ten bytes. An unsigned enum's past INT64_MAX, #4252, is one.)
        const bool small = is_unsigned ? (uint64_t)enumerator->value < (UINT64_C(1) << 54) : enumerator->value > -(INT64_C(1) << 54) && enumerator->value < (INT64_C(1) << 54);
        if (small)
        {
            p = is_unsigned ? tape_dwarf_uleb(p, (uint64_t)enumerator->value) : tape_dwarf_sleb(p, enumerator->value);
        }
        else
        {
            uint64_t left = (uint64_t)enumerator->value;
            for (uint32_t k = 0; k < 9; k += 1)
            {
                p[k] = (uint8_t)(left | 0x80u);
                left >>= 7;
            }
            p[9] = (uint8_t)(is_unsigned ? left : (enumerator->value < 0 ? 0x7fu : 0u));
            p += 10;
        }
        if (__builtin_expect((uint64_t)(p - dw->types) > BUSTER_TAPE_DWARF_TYPES_MAX - BUSTER_TAPE_DWARF_MARGIN, 0))
        {
            dw->full = true;
            p = dw->type;
        }
    }
    p[0] = 0;
    return p + 1;
}

// A complete record's entry, to its members.
static uint8_t* tape_dwarf_record_head(TapeCC* cc, uint8_t* p, uint32_t base)
{
    TapeDwarf* const dw = cc->dwarf;
    const TapeType* const type = cc->types + base;
    const bool is_union = type->kind == TAPE_TYPE_UNION;
    const uint32_t code = type->tag != 0 ? (is_union ? TAPE_DW_UNION : TAPE_DW_STRUCT) : (is_union ? TAPE_DW_UNION_ANONYMOUS : TAPE_DW_STRUCT_ANONYMOUS);
    p[0] = (uint8_t)(type->count != 0 ? code : tape_dwarf_childless(code));
    p = type->tag != 0 ? tape_dwarf_name(cc, p + 1, type->tag) : p + 1;
    p = tape_dwarf_uleb(p, type->size);
    return tape_dwarf_declared(dw, p, dw->type_places[base]);
}

// A complete record's entry with its members'. A record or an enum that a member's declaration defined without a
// tag is the record's child, after that member: its entry is written here, and its own such types' inside it (the
// records open at once are a stack: a body's depth is the type reader's limit).
static uint8_t* tape_dwarf_record_write(TapeCC* cc, uint8_t* p, uint32_t base)
{
    TapeDwarf* const dw = cc->dwarf;
    struct
    {
        uint32_t base;
        uint32_t next;         // the next of its members to write
        bool owns;             // a member's declaration of it defined a type without a tag
    } open[BUSTER_TAPE_DWARF_NEST];
    uint32_t depth = 1;
    open[0].base = base;
    open[0].next = 0;
    open[0].owns = (dw->type_places[base] & BUSTER_TAPE_PLACE_OWNS) != 0;
    p = tape_dwarf_record_head(cc, p, base);
    while (depth != 0)
    {
        const uint32_t record = open[depth - 1u].base;
        const TapeType* const type = cc->types + record;
        const uint32_t i = open[depth - 1u].next;
        if (i < type->count)
        {
            const TapeMember* const member = cc->members + type->first + i;
            const uint32_t named = tape_dwarf_member_type(cc, member);
            const bool bits = (member->type & BUSTER_TAPE_TYPE_DEPTH) == 0 && cc->types[member->type >> BUSTER_TAPE_TYPE_SHIFT].kind == TAPE_TYPE_BITFIELD;
            open[depth - 1u].next = i + 1u;
            if (member->name == 0)
            {
                p[0] = TAPE_DW_MEMBER_ANONYMOUS;
                p = tape_dwarf_reference(cc, p + 1, named);
                p = tape_dwarf_uleb(p, member->offset);
            }
            else
            {
                p[0] = (uint8_t)(bits ? TAPE_DW_MEMBER_BITS : TAPE_DW_MEMBER);
                p = tape_dwarf_name(cc, p + 1, member->name);
                p = tape_dwarf_declared(dw, p, dw->member_places[type->first + i]);
                p = tape_dwarf_reference(cc, p, named);
                if (bits)
                {
                    const TapeType* const field = cc->types + (member->type >> BUSTER_TAPE_TYPE_SHIFT);
                    p = tape_dwarf_uleb(p, field->bit_width);
                    p = tape_dwarf_uleb(p, (uint64_t)member->offset * 8u + field->bit_offset);
                }
                else
                {
                    p = tape_dwarf_uleb(p, member->offset);
                }
            }
            if (__builtin_expect(open[depth - 1u].owns, 0))
            {
                // What the member's declaration defined, where this record's body defined it and this is the first
                // member to name it, unless something made its entry the unit's child already (tape_dwarf_type_new).
                const uint32_t root = tape_dwarf_member_root(cc, named);
                const uint32_t state = tape_dwarf_die_state(dw, root);
                if ((state == 0 || (state & BUSTER_TAPE_DIE_WAITS) != 0) && tape_dwarf_owner(cc, root) == record)
                {
                    const uint32_t offset = dw->head_size + (uint32_t)(p - dw->types);
                    if ((root & BUSTER_TAPE_DTYPE_SUGAR) != 0)
                    {
                        tape_dwarf_die_set(dw, root, offset);
                        p = tape_dwarf_enum_write(cc, p, dw->enums + dw->sugars[root & ~BUSTER_TAPE_DTYPE_SUGAR].target);
                    }
                    else if (depth < BUSTER_TAPE_DWARF_NEST && (cc->types[root >> BUSTER_TAPE_TYPE_SHIFT].flags & BUSTER_TAPE_TYPE_COMPLETE) != 0)
                    {
                        tape_dwarf_die_set(dw, root, offset);
                        p = tape_dwarf_record_head(cc, p, root >> BUSTER_TAPE_TYPE_SHIFT);
                        open[depth].base = root >> BUSTER_TAPE_TYPE_SHIFT;
                        open[depth].next = 0;
                        open[depth].owns = (dw->type_places[root >> BUSTER_TAPE_TYPE_SHIFT] & BUSTER_TAPE_PLACE_OWNS) != 0;
                        depth += 1;
                    }
                }
            }
        }
        else
        {
            p[0] = 0;
            p += type->count != 0;
            depth -= 1;
        }
        if (__builtin_expect((uint64_t)(p - dw->types) > BUSTER_TAPE_DWARF_TYPES_MAX - BUSTER_TAPE_DWARF_MARGIN, 0))
        {
            dw->full = true;
            p = dw->type;
        }
    }
    return p;
}

// `dtype`'s entry written at the types' end: everything it names is written, or is a record that waits.
static void tape_dwarf_type_write(TapeCC* cc, uint32_t dtype)
{
    TapeDwarf* const dw = cc->dwarf;
    uint8_t* p = dw->type;
    uint32_t offset = dw->head_size + (uint32_t)(p - dw->types);
    if ((dtype & BUSTER_TAPE_DTYPE_SUGAR) != 0)
    {
        const TapeSugar* const sugar = dw->sugars + (dtype & ~BUSTER_TAPE_DTYPE_SUGAR);
        switch (sugar->kind)
        {
            case TAPE_SUGAR_TYPEDEF:
                if (sugar->place == 0 && sugar->target != BUSTER_TAPE_T_VOID)
                {
                    // (Declared on no line: one of the compiler's own, or a body's without debug information.)
                    p[0] = TAPE_DW_TYPEDEF_BUILTIN;
                    p = tape_dwarf_name(cc, p + 1, sugar->name);
                }
                else
                {
                    p[0] = (uint8_t)(sugar->target != BUSTER_TAPE_T_VOID ? TAPE_DW_TYPEDEF : TAPE_DW_TYPEDEF_VOID);
                    p = tape_dwarf_name(cc, p + 1, sugar->name);
                    p = tape_dwarf_declared(dw, p, sugar->place);
                }
                p = sugar->target != BUSTER_TAPE_T_VOID ? tape_dwarf_reference(cc, p, sugar->target) : p;
                break;
            case TAPE_SUGAR_POINTER:
                p = tape_dwarf_one(cc, p, TAPE_DW_POINTER, TAPE_DW_POINTER_VOID, sugar->target);
                break;
            case TAPE_SUGAR_QUALIFIED:
            {
                // One entry a qualifier, each naming the next, restrict first and const last (const is the outermost, as
                // clang nests them): the last is this dtype's, the ones before it nobody's.
                uint32_t left = sugar->qualifiers;
                bool first = true;
                while (left != 0)
                {
                    const uint32_t qualifier = UINT32_C(0x80000000) >> _lzcnt_u32(left);
                    left &= ~qualifier;
                    const uint32_t here = dw->head_size + (uint32_t)(p - dw->types);
                    if (first)
                    {
                        p = tape_dwarf_one(cc, p, qualifier == BUSTER_TAPE_QUALIFIER_CONST ? TAPE_DW_CONST : qualifier == BUSTER_TAPE_QUALIFIER_VOLATILE ? TAPE_DW_VOLATILE : TAPE_DW_RESTRICT,
                                           qualifier == BUSTER_TAPE_QUALIFIER_CONST ? TAPE_DW_CONST_VOID : TAPE_DW_VOLATILE_VOID, sugar->target);
                        first = false;
                    }
                    else
                    {
                        p[0] = (uint8_t)(qualifier == BUSTER_TAPE_QUALIFIER_CONST ? TAPE_DW_CONST : qualifier == BUSTER_TAPE_QUALIFIER_VOLATILE ? TAPE_DW_VOLATILE : TAPE_DW_RESTRICT);
                        memcpy(p + 1, &offset, 4);
                        p += 5;
                    }
                    // The dtype's entry is the outermost qualifier's.
                    offset = here;
                }
                break;
            }
            default:
                p = tape_dwarf_enum_write(cc, p, dw->enums + sugar->target);
                break;
        }
    }
    else if ((dtype & BUSTER_TAPE_TYPE_DEPTH) != 0)
    {
        p = tape_dwarf_one(cc, p, TAPE_DW_POINTER, TAPE_DW_POINTER_VOID, dtype - 1u);
    }
    else if ((dtype & BUSTER_TAPE_TYPE_CONST) != 0)
    {
        p = tape_dwarf_one(cc, p, TAPE_DW_CONST, TAPE_DW_CONST_VOID, dtype & ~BUSTER_TAPE_TYPE_CONST);
    }
    else
    {
        const uint32_t base = dtype >> BUSTER_TAPE_TYPE_SHIFT;
        const TapeType* const type = cc->types + base;
        switch (type->kind)
        {
            case TAPE_TYPE_STRUCT:
            case TAPE_TYPE_UNION:
            {
                const bool is_union = type->kind == TAPE_TYPE_UNION;
                if (base == TAPE_BASIC_VA_TAG)
                {
                    static const struct
                    {
                        const char* name;
                        uint8_t offset;
                        uint8_t pointer;
                    } fields[4] = { { "gp_offset", 0, 0 }, { "fp_offset", 4, 0 }, { "overflow_arg_area", 8, 1 }, { "reg_save_area", 16, 1 } };
                    p[0] = TAPE_DW_STRUCT_BUILTIN;
                    p = tape_dwarf_text(p + 1, "__va_list_tag");
                    p = tape_dwarf_uleb(p, 24);
                    for (uint32_t i = 0; i < 4; i += 1)
                    {
                        p[0] = TAPE_DW_MEMBER_BUILTIN;
                        p = tape_dwarf_text(p + 1, fields[i].name);
                        p = tape_dwarf_reference(cc, p, fields[i].pointer != 0 ? BUSTER_TAPE_T_VOID + 1u : BUSTER_TAPE_T_UINT);
                        p = tape_dwarf_uleb(p, fields[i].offset);
                    }
                    p[0] = 0;
                    p += 1;
                }
                else if ((type->flags & BUSTER_TAPE_TYPE_COMPLETE) == 0)
                {
                    // Never completed (the unit's end, or an object of it named before its definition): a declaration.
                    // One without a tag can't be named again: an empty record.
                    p[0] = (uint8_t)(type->tag != 0 ? (is_union ? TAPE_DW_UNION_DECLARED : TAPE_DW_STRUCT_DECLARED) : (is_union ? TAPE_DW_UNION_ANONYMOUS_CHILDLESS : TAPE_DW_STRUCT_ANONYMOUS_CHILDLESS));
                    p = type->tag != 0 ? tape_dwarf_name(cc, p + 1, type->tag) : tape_dwarf_declared(dw, tape_dwarf_uleb(p + 1, 0), 0);
                }
                else
                {
                    p = tape_dwarf_record_write(cc, p, base);
                }
                break;
            }
            case TAPE_TYPE_ARRAY:
            case TAPE_TYPE_VECTOR:
            {
                const bool vector = type->kind == TAPE_TYPE_VECTOR;
                const uint32_t element = dw->inners[base] != 0 ? dw->inners[base] : type->inner;
                const uint32_t element_size = vector ? tape_cc_size(cc, type->inner) : 0u;
                const uint64_t count = vector ? (element_size != 0 ? type->size / element_size : 0u) : type->count;
                p[0] = (uint8_t)(vector ? TAPE_DW_VECTOR : TAPE_DW_ARRAY);
                p = tape_dwarf_reference(cc, p + 1, element);
                // (A variable length array's bound is known at run time alone: open too, #4244.)
                const bool open = !vector && ((type->flags & BUSTER_TAPE_TYPE_FLEXIBLE) != 0 || (type->marks & BUSTER_TAPE_MARK_VARIABLE) != 0);
                p[0] = (uint8_t)(open ? TAPE_DW_SUBRANGE_OPEN : TAPE_DW_SUBRANGE);
                p = tape_dwarf_reference(cc, p + 1, BUSTER_TAPE_T_ULONG);
                p = open ? p : tape_dwarf_uleb(p, count);
                p[0] = 0;
                p += 1;
                break;
            }
            case TAPE_TYPE_FUNCTION:
            {
                const uint32_t result = dw->inners[base] != 0 ? dw->inners[base] : type->inner;
                const bool children = type->count != 0 || (type->flags & BUSTER_TAPE_TYPE_VARIADIC) != 0;
                const uint32_t code = result != BUSTER_TAPE_T_VOID ? TAPE_DW_SUBROUTINE : TAPE_DW_SUBROUTINE_VOID;
                p[0] = (uint8_t)(children ? code : tape_dwarf_childless(code));
                p = result != BUSTER_TAPE_T_VOID ? tape_dwarf_reference(cc, p + 1, result) : p + 1;
                p[0] = (uint8_t)((type->flags & BUSTER_TAPE_TYPE_OLD_STYLE) == 0);
                p += 1;
                for (uint32_t i = 0; i < type->count; i += 1)
                {
                    const uint32_t parameter = dw->params[type->first + i] != 0 ? dw->params[type->first + i] : cc->params[type->first + i];
                    p[0] = TAPE_DW_SUBROUTINE_PARAMETER;
                    p = tape_dwarf_reference(cc, p + 1, parameter);
                }
                p[0] = TAPE_DW_UNSPECIFIED_PARAMETERS;
                p += (type->flags & BUSTER_TAPE_TYPE_VARIADIC) != 0;
                p[0] = 0;
                p += children;
                break;
            }
            case TAPE_TYPE_BITFIELD:
            {
                // (Named only through its member, which names the declared type; never reached.)
                p = tape_dwarf_one(cc, p, TAPE_DW_CONST, TAPE_DW_CONST_VOID, type->inner);
                break;
            }
            default:
            {
                if (base < TAPE_BASIC_COUNT && tape_dwarf_basics[base].name != NULL)
                {
                    const bool plain_char = base == TAPE_BASIC_CHAR;
                    p[0] = TAPE_DW_BASE;
                    p = tape_dwarf_text(p + 1, tape_dwarf_basics[base].name);
                    p[0] = plain_char && cc->unsigned_char ? 0x08 : tape_dwarf_basics[base].encoding;
                    p[1] = (uint8_t)type->size;
                    p += 2;
                }
                else
                {
                    // A type the path declares and can't compute with (_Complex, __float128): its name alone.
                    p[0] = TAPE_DW_UNSPECIFIED;
                    p = tape_dwarf_text(p + 1, "<unsupported>");
                }
                break;
            }
        }
    }
    dw->type = p;
    if (__builtin_expect((uint64_t)(p - dw->types) > BUSTER_TAPE_DWARF_TYPES_MAX - BUSTER_TAPE_DWARF_MARGIN, 0))
    {
        dw->full = true;
        dw->type = dw->types;
    }
    // The fields that waited for it. (An entry its record's entry holds has its state already: this one's is its
    // record's, or the one a record's child got written as the unit's.)
    tape_dwarf_die_set(dw, dtype, offset);
}

// `dtype`'s entry and everything it names that has none yet, the named ones first. A record being written or not
// complete isn't waited for: the fields that name it are its chain.
//
// A type that is a record's child (tape_dwarf_owner) is not written when what it names is: its record's entry,
// which is being written, will hold it, and the fields that name it meanwhile are its chain. Where nothing is
// writing that record's entry, that one is written now, this one in it. And where the record's entry can't hold it
// (the record was written before anything named this type, an enum no member has; or the record's body is still
// open) its entry is the unit's child.
static __attribute__((noinline)) uint32_t tape_dwarf_type_new(TapeCC* cc, uint32_t dtype)
{
    TapeDwarf* const dw = cc->dwarf;
    TapeDwarfFrame* const frames = dw->frames;
    uint32_t depth = 1;
    frames[0] = (TapeDwarfFrame){ .dtype = dtype };
    if (tape_dwarf_is_record(cc, dtype))
    {
        *tape_dwarf_die(dw, dtype) |= BUSTER_TAPE_DIE_WAITS | BUSTER_TAPE_DIE_OPEN;
    }
    while (depth != 0)
    {
        TapeDwarfFrame* const frame = frames + (depth - 1u);
        const uint32_t count = tape_dwarf_named_count(cc, frame->dtype);
        bool descended = false;
        // (A frame that asked for its record's entry has BUSTER_TAPE_DWARF_FRAME_OWNER for its next: past any count.)
        while (frame->next < count && !descended)
        {
            const uint32_t named = tape_dwarf_named(cc, frame->dtype, frame->next);
            frame->next += 1;
            const uint32_t state = named != BUSTER_TAPE_T_VOID ? tape_dwarf_die_state(dw, named) : 1u;
            const bool written = state != 0 && (state & BUSTER_TAPE_DIE_WAITS) == 0;
            const bool record = !written && tape_dwarf_is_record(cc, named);
            const bool waits = record && ((state & BUSTER_TAPE_DIE_OPEN) != 0 || (cc->types[named >> BUSTER_TAPE_TYPE_SHIFT].flags & BUSTER_TAPE_TYPE_COMPLETE) == 0);
            if (!written && !waits)
            {
                if (depth >= BUSTER_TAPE_DWARF_FRAMES_MAX)
                {
                    dw->full = true;
                }
                else
                {
                    frames[depth] = (TapeDwarfFrame){ .dtype = named };
                    depth += 1;
                    descended = true;
                    if (record)
                    {
                        *tape_dwarf_die(dw, named) |= BUSTER_TAPE_DIE_WAITS | BUSTER_TAPE_DIE_OPEN;
                    }
                }
            }
        }
        if (!descended)
        {
            // (Written already: a pointer or an array reached again under itself, through a record that waited; or
            // a record's child, in its record's entry.)
            const uint32_t own = tape_dwarf_die_state(dw, frame->dtype);
            bool write = own == 0 || (own & BUSTER_TAPE_DIE_WAITS) != 0;
            bool done = true;
            const uint32_t owner = write ? tape_dwarf_owner(cc, frame->dtype) : 0u;
            if (owner != 0)
            {
                const uint32_t owner_dtype = owner << BUSTER_TAPE_TYPE_SHIFT;
                const uint32_t owner_state = tape_dwarf_die_state(dw, owner_dtype);
                const bool owner_written = owner_state != 0 && (owner_state & BUSTER_TAPE_DIE_WAITS) == 0;
                if ((owner_state & BUSTER_TAPE_DIE_OPEN) != 0)
                {
                    write = false;
                }
                else if (!owner_written && frame->next != BUSTER_TAPE_DWARF_FRAME_OWNER && (cc->types[owner].flags & BUSTER_TAPE_TYPE_COMPLETE) != 0 && depth < BUSTER_TAPE_DWARF_FRAMES_MAX)
                {
                    frame->next = BUSTER_TAPE_DWARF_FRAME_OWNER;
                    frames[depth] = (TapeDwarfFrame){ .dtype = owner_dtype };
                    depth += 1;
                    *tape_dwarf_die(dw, owner_dtype) |= BUSTER_TAPE_DIE_WAITS | BUSTER_TAPE_DIE_OPEN;
                    write = false;
                    done = false;
                }
            }
            if (write)
            {
                tape_dwarf_type_write(cc, frame->dtype);
            }
            depth -= done;
        }
    }
    return tape_dwarf_die_state(dw, dtype);
}

// The offset of `dtype`'s entry in the unit, written now where nothing named it before; 0 for void.
static inline uint32_t tape_dwarf_type(TapeCC* cc, uint32_t dtype)
{
    dtype = tape_dwarf_handle_dtype(cc, dtype);
    uint32_t offset = 0;
    if (dtype != BUSTER_TAPE_T_VOID)
    {
        offset = tape_dwarf_die_state(cc->dwarf, dtype);
        if (__builtin_expect(offset == 0 || (offset & BUSTER_TAPE_DIE_WAITS) != 0, 0))
        {
            offset = tape_dwarf_type_new(cc, dtype);
        }
    }
    return offset;
}

// A cast names a type (the last type name read): its entry is written, as clang keeps the type of a cast it makes
// code for or evaluates in an initializer, so that a debugger knows a type the unit only casts to. (Not one in an
// operand that is not evaluated, sizeof's; a constant expression is read as dead code too, and is evaluated.)
static inline void tape_dwarf_cast(TapeCC* cc)
{
    TapeDwarf* const dw = cc->dwarf;
    if (!dw->silent && (cc->dead == 0 || cc->constant != 0))
    {
        (void)tape_dwarf_type(cc, dw->type_name_dtype);
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// A function's entries.

static inline bool tape_dwarf_entries_room(TapeDwarf* dw)
{
    const bool room = (uint64_t)(dw->entry - dw->entries) <= BUSTER_TAPE_DWARF_ENTRIES_MAX - BUSTER_TAPE_DWARF_MARGIN;
    if (!room)
    {
        dw->full = true;
        dw->entry = dw->entries;
    }
    return room;
}

// A function's body starts (the current token is its `{`): its entry, and its first row.
static void tape_dwarf_function_begin(TapeCC* cc, uint32_t sym, uint32_t type, uint32_t name)
{
    TapeDwarf* const dw = cc->dwarf;
    if (!dw->silent && tape_dwarf_entries_room(dw))
    {
        const uint32_t base = type >> BUSTER_TAPE_TYPE_SHIFT;
        const TapeType* const function = cc->types + base;
        const uint32_t result = tape_dwarf_type(cc, dw->inners[base] != 0 ? dw->inners[base] : function->inner);
        const uint32_t start = tape_cc_here(cc);
        uint8_t* p = dw->entry;
        dw->function_entry = (uint32_t)(p - dw->entries);
        p[0] = (uint8_t)(result != 0 ? TAPE_DW_SUBPROGRAM : TAPE_DW_SUBPROGRAM_VOID);
        p = tape_dwarf_name(cc, p + 1, name);
        p = tape_dwarf_declared(dw, p, dw->function_place);
        memcpy(p, &result, 4);
        p += result != 0 ? 4 : 0;
        p = tape_dwarf_uleb(p, tape_dwarf_code_address(cc, start));
        // (The field holds the function's start until its end is known.)
        memcpy(p, &start, 4);
        dw->function_high = (uint32_t)(p - dw->entries) + 1u;
        p[4] = 1;    // frame_base: one byte,
        p[5] = 0x56; // DW_OP_reg6 (rbp)
        p[6] = (uint8_t)((cc->compiled->syms[sym].flags & BUSTER_TAPE_SYM_STATIC) == 0);
        p[7] = (uint8_t)((function->flags & BUSTER_TAPE_TYPE_OLD_STYLE) == 0);
        dw->entry = p + 8;
        // The prologue's row: the brace's line. The row after it, whatever its line, is where the body starts.
        tape_dwarf_row_add(cc, tape_dwarf_place(cc, cc->pos) | BUSTER_TAPE_PLACE_PROLOGUE);
    }
}

// A location in the frame: DW_OP_fbreg and its offset from rbp, with a DW_OP_deref for an object reached through a
// slot that holds its address.
static inline uint8_t* tape_dwarf_frame_location(uint8_t* p, int32_t disp, bool through)
{
    uint8_t* const q = tape_dwarf_sleb(p + 2, disp);
    p[1] = 0x91; // DW_OP_fbreg
    q[0] = 0x06; // DW_OP_deref
    p[0] = (uint8_t)((uint32_t)(q - (p + 1)) + (through ? 1u : 0u));
    return q + (through ? 1 : 0);
}

// A local's or a parameter's location: its home's register (#3820: DW_OP_reg3 for rbx, DW_OP_reg12 to 15 for r12 to
// r15, the DWARF numbers those registers have), or its place in the frame.
static inline uint8_t* tape_dwarf_object_location(uint8_t* p, const TapeValue* binding)
{
    uint8_t* result;
    if (binding->reg != TAPE_RBP)
    {
        p[0] = 1;
        p[1] = (uint8_t)(0x50u + binding->reg);
        result = p + 2;
    }
    else
    {
        result = tape_dwarf_frame_location(p, binding->disp, false);
    }
    return result;
}

// The function's parameter `index`, bound as `binding` (in the frame, or where the caller pushed it).
static void tape_dwarf_parameter(TapeCC* cc, const TapeType* function, uint32_t index, uint32_t name, const TapeValue* binding)
{
    TapeDwarf* const dw = cc->dwarf;
    if (!dw->silent && dw->function_high != 0)
    {
        const uint32_t dtype = dw->params[function->first + index] != 0 ? dw->params[function->first + index] : cc->params[function->first + index];
        const uint32_t type = tape_dwarf_type(cc, dtype);
        if (type != 0)
        {
            uint8_t* p = dw->entry;
            p[0] = (uint8_t)(name != 0 ? TAPE_DW_PARAMETER : TAPE_DW_PARAMETER_UNNAMED);
            if (name != 0)
            {
                p = tape_dwarf_name(cc, p + 1, name);
                p = tape_dwarf_declared(dw, p, index < BUSTER_TAPE_DWARF_PARAM_PLACES ? dw->param_places[index] : 0u);
            }
            else
            {
                p += 1;
            }
            memcpy(p, &type, 4);
            dw->entry = tape_dwarf_object_location(p + 4, binding);
        }
    }
}

// The parameters are done: a variadic function's rest.
static void tape_dwarf_parameters_end(TapeCC* cc, const TapeType* function)
{
    TapeDwarf* const dw = cc->dwarf;
    if (!dw->silent && dw->function_high != 0 && (function->flags & BUSTER_TAPE_TYPE_VARIADIC) != 0)
    {
        dw->entry[0] = TAPE_DW_UNSPECIFIED_PARAMETERS;
        dw->entry += 1;
    }
}

// The innermost scope's block, opened where the scope declares its first object: from here to the scope's end.
static __attribute__((noinline)) void tape_dwarf_block_open(TapeCC* cc, uint32_t depth)
{
    TapeDwarf* const dw = cc->dwarf;
    const uint32_t start = tape_cc_here(cc);
    uint8_t* p = dw->entry;
    p[0] = TAPE_DW_BLOCK;
    p = tape_dwarf_uleb(p + 1, tape_dwarf_code_address(cc, start));
    memcpy(p, &start, 4);
    dw->scope_blocks[depth] = (uint32_t)(p - dw->entries) + 1u;
    dw->open_blocks += 1;
    dw->entry = p + 4;
}

static __attribute__((noinline)) void tape_dwarf_block_close(TapeCC* cc, uint32_t depth)
{
    TapeDwarf* const dw = cc->dwarf;
    uint8_t* const field = dw->entries + (dw->scope_blocks[depth] - 1u);
    uint32_t start;
    memcpy(&start, field, 4);
    // (A block whose scope made no code after its first declaration still needs a byte to be a range.)
    const uint32_t length = tape_cc_here(cc) - start;
    memcpy(field, &length, 4);
    dw->entry[0] = 0;
    dw->entry += 1;
    dw->scope_blocks[depth] = 0;
    dw->open_blocks -= 1;
}

// A scope ends (before TapeCC.scope_depth goes down): its block, if it has one.
static inline void tape_dwarf_scope_end(TapeCC* cc)
{
    const uint32_t depth = cc->scope_depth;
    if (depth < BUSTER_TAPE_DWARF_SCOPES && cc->dwarf->scope_blocks[depth] != 0)
    {
        tape_dwarf_block_close(cc, depth);
    }
}

// An object declared in a function, bound as `binding`: in the frame, through a slot of it, or a static one.
static void tape_dwarf_local(TapeCC* cc, uint32_t name, uint32_t dtype, uint64_t place, const TapeValue* binding)
{
    TapeDwarf* const dw = cc->dwarf;
    if (!dw->silent && dw->function_high != 0 && cc->dead == 0)
    {
        const uint32_t depth = cc->scope_depth;
        const uint32_t type = tape_dwarf_type(cc, dtype);
        if (depth > 1u && depth < BUSTER_TAPE_DWARF_SCOPES && dw->scope_blocks[depth] == 0)
        {
            tape_dwarf_block_open(cc, depth);
        }
        if (type != 0)
        {
            uint8_t* p = dw->entry;
            p[0] = TAPE_DW_VARIABLE;
            p = tape_dwarf_name(cc, p + 1, name);
            p = tape_dwarf_declared(dw, p, place);
            memcpy(p, &type, 4);
            p += 4;
            if (binding->kind == TAPE_VALUE_LOCAL)
            {
                p = tape_dwarf_object_location(p, binding);
            }
            else if (binding->kind == TAPE_VALUE_IND_SLOT)
            {
                p = tape_dwarf_frame_location(p, (int32_t)binding->sym, true);
            }
            else
            {
                p = tape_dwarf_static_location(cc, p, binding->sym, binding->kind == TAPE_VALUE_TLS);
            }
            dw->entry = p;
        }
    }
}

// A label defined here.
static void tape_dwarf_label(TapeCC* cc, uint32_t name, uint64_t place)
{
    TapeDwarf* const dw = cc->dwarf;
    if (!dw->silent && dw->function_high != 0)
    {
        uint8_t* p = dw->entry;
        p[0] = TAPE_DW_LABEL;
        p = tape_dwarf_name(cc, p + 1, name);
        p = tape_dwarf_declared(dw, p, place);
        dw->entry = tape_dwarf_uleb(p, tape_dwarf_code_address(cc, tape_cc_here(cc)));
    }
}

// The function's end: its blocks' (a function that left the path may have some open), its entry's.
static void tape_dwarf_function_end(TapeCC* cc)
{
    TapeDwarf* const dw = cc->dwarf;
    if (!dw->silent && dw->function_high != 0)
    {
        for (uint32_t depth = BUSTER_TAPE_DWARF_SCOPES; depth != 0 && dw->open_blocks != 0; depth -= 1)
        {
            if (dw->scope_blocks[depth - 1u] != 0)
            {
                tape_dwarf_block_close(cc, depth - 1u);
            }
        }
        uint8_t* const field = dw->entries + (dw->function_high - 1u);
        uint32_t start;
        memcpy(&start, field, 4);
        const uint32_t length = tape_cc_here(cc) - start;
        memcpy(field, &length, 4);
        if (dw->entry == field + 8)
        {
            // No parameter, no local, no label: the entry's form without children.
            dw->entries[dw->function_entry] = tape_dwarf_childless(dw->entries[dw->function_entry]);
        }
        else
        {
            dw->entry[0] = 0;
            dw->entry += 1;
        }
        dw->function_high = 0;
    }
}

// An object with linkage or a file scope's static one is defined (or tentatively so) by a declaration at `place`:
// its entry is written at the unit's end, when its type and its place in a section are final.
static inline void tape_dwarf_object(TapeCC* cc, uint32_t sym, uint32_t dtype, uint64_t place, bool initialized)
{
    TapeDwarf* const dw = cc->dwarf;
    if (initialized || dw->sym_places[sym] == 0)
    {
        dw->sym_places[sym] = place;
        dw->sym_dtypes[sym] = dtype;
    }
}

// An array without a size was given one by its initializer: the new type's element is spelled as the old one's.
static inline void tape_dwarf_array_sized(TapeCC* cc, uint32_t sized, uint32_t type)
{
    TapeDwarf* const dw = cc->dwarf;
    if (((sized | type) & BUSTER_TAPE_TYPE_DEPTH) == 0 && dw->inners[type >> BUSTER_TAPE_TYPE_SHIFT] != 0)
    {
        dw->inners[sized >> BUSTER_TAPE_TYPE_SHIFT] = dw->inners[type >> BUSTER_TAPE_TYPE_SHIFT];
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// The state, and the unit's end.

static bool tape_dwarf_init(TapeCC* cc, TapeArena* arena)
{
    TapeDwarf* const dw = (TapeDwarf*)tape_arena_span(arena, sizeof(TapeDwarf));
    bool ok = dw != NULL;
    if (ok)
    {
        cc->dwarf = dw;
        // (Written densely from their starts in a large unit: of huge pages there, as .text is.)
        dw->rows = (uint8_t*)tape_arena_span_huge(arena, BUSTER_TAPE_DWARF_ROWS_MAX);
        dw->row_places = (uint64_t*)tape_arena_span(arena, ((uint64_t)BUSTER_TAPE_DWARF_ROW_BATCH + 16u) * 8u);
        dw->row_addresses = (uint32_t*)tape_arena_span(arena, ((uint64_t)BUSTER_TAPE_DWARF_ROW_BATCH + 16u) * 4u);
        dw->entries = (uint8_t*)tape_arena_span_huge(arena, BUSTER_TAPE_DWARF_ENTRIES_MAX);
        dw->types = (uint8_t*)tape_arena_span(arena, BUSTER_TAPE_DWARF_TYPES_MAX);
        dw->head = (uint8_t*)tape_arena_span(arena, BUSTER_TAPE_DWARF_HEAD_MAX);
        dw->handle_rows = (uint32_t*)tape_arena_span(arena, (uint64_t)cc->type_capacity * 4u);
        dw->handle_dies = (uint32_t*)tape_arena_span(arena, ((uint64_t)cc->type_capacity + 1u) * 16u * 4u);
        dw->sugar_dies = (uint32_t*)tape_arena_span(arena, (uint64_t)BUSTER_TAPE_DWARF_SUGARS_MAX * 4u);
        dw->sugars = (TapeSugar*)tape_arena_span(arena, (uint64_t)BUSTER_TAPE_DWARF_SUGARS_MAX * sizeof(TapeSugar));
        dw->sugar_slots = (uint32_t*)tape_arena_span(arena, (uint64_t)BUSTER_TAPE_DWARF_SUGARS_MAX * 2u * 4u);
        dw->sugar_slots_other = (uint32_t*)tape_arena_span(arena, (uint64_t)BUSTER_TAPE_DWARF_SUGARS_MAX * 2u * 4u);
        dw->enums = (TapeDwarfEnum*)tape_arena_span(arena, (uint64_t)BUSTER_TAPE_DWARF_ENUMS_MAX * sizeof(TapeDwarfEnum));
        dw->enumerators = (TapeDwarfEnumerator*)tape_arena_span(arena, (uint64_t)BUSTER_TAPE_DWARF_ENUMERATORS_MAX * sizeof(TapeDwarfEnumerator));
        dw->tag_enums = (uint32_t*)tape_arena_span(arena, (uint64_t)cc->ident_capacity * 4u);
        dw->tag_enum_bits = (uint64_t*)tape_arena_span(arena, ((uint64_t)cc->ident_capacity / 64u + 1u) * 8u);
        dw->ident_enums = (uint32_t*)tape_arena_span(arena, (uint64_t)cc->ident_capacity * 4u);
        dw->inners = (uint32_t*)tape_arena_span(arena, (uint64_t)cc->type_capacity * 4u);
        dw->params = (uint32_t*)tape_arena_span(arena, (uint64_t)cc->param_capacity * 4u);
        dw->type_places = (uint64_t*)tape_arena_span(arena, (uint64_t)cc->type_capacity * 8u);
        dw->member_places = (uint64_t*)tape_arena_span(arena, (uint64_t)cc->member_capacity * 8u);
        dw->owners = (uint32_t*)tape_arena_span(arena, (uint64_t)cc->type_capacity * 4u);
        dw->frames = (TapeDwarfFrame*)tape_arena_span(arena, (uint64_t)BUSTER_TAPE_DWARF_FRAMES_MAX * sizeof(TapeDwarfFrame));
        dw->waiting = (uint32_t*)tape_arena_span(arena, (uint64_t)BUSTER_TAPE_DWARF_WAITING_MAX * 4u);
        dw->addresses = (TapeDebugAddress*)tape_arena_span(arena, (uint64_t)BUSTER_TAPE_DWARF_ADDRESSES_MAX * sizeof(TapeDebugAddress));
        dw->thread_offsets = (TapeReloc*)tape_arena_span(arena, (uint64_t)BUSTER_TAPE_DWARF_THREAD_OBJECTS_MAX * sizeof(TapeReloc));
        dw->param_places = (uint64_t*)tape_arena_span(arena, BUSTER_TAPE_DWARF_PARAM_PLACES * 8u);
        dw->sym_places = (uint64_t*)tape_arena_span(arena, (uint64_t)BUSTER_TAPE_SYMS_MAX * 8u);
        dw->sym_dtypes = (uint32_t*)tape_arena_span(arena, (uint64_t)BUSTER_TAPE_SYMS_MAX * 4u);
        dw->no_lines = (uint32_t*)tape_arena_span(arena, BUSTER_TAPE_DWARF_NO_LINES * 4u);
        dw->no_files = (uint16_t*)tape_arena_span(arena, BUSTER_TAPE_DWARF_NO_LINES * 2u);
        dw->file_numbers = (uint32_t*)tape_arena_span(arena, (uint64_t)BUSTER_TAPE_SOURCE_FILES_MAX * 4u);
        dw->file_order = (uint16_t*)tape_arena_span(arena, (uint64_t)BUSTER_TAPE_SOURCE_FILES_MAX * 2u);
        cc->replay_lines = (uint32_t*)tape_arena_span(arena, ((uint64_t)cc->replay_capacity + BUSTER_TAPE_WINDOW_PAD) * 4u);
        cc->replay_files = (uint16_t*)tape_arena_span(arena, ((uint64_t)cc->replay_capacity + BUSTER_TAPE_WINDOW_PAD) * 2u);
        ok = dw->rows != NULL && dw->row_places != NULL && dw->row_addresses != NULL && dw->entries != NULL && dw->types != NULL && dw->head != NULL && dw->handle_rows != NULL && dw->handle_dies != NULL && dw->sugar_dies != NULL && dw->sugars != NULL && dw->sugar_slots != NULL &&
             dw->sugar_slots_other != NULL && dw->enums != NULL && dw->enumerators != NULL && dw->tag_enums != NULL && dw->tag_enum_bits != NULL && dw->ident_enums != NULL && dw->inners != NULL && dw->params != NULL &&
             dw->type_places != NULL && dw->member_places != NULL && dw->owners != NULL && dw->frames != NULL && dw->waiting != NULL && dw->addresses != NULL && dw->thread_offsets != NULL && dw->param_places != NULL && dw->sym_places != NULL &&
             dw->sym_dtypes != NULL && dw->no_lines != NULL && dw->no_files != NULL && dw->file_numbers != NULL && dw->file_order != NULL && cc->replay_lines != NULL &&
             cc->replay_files != NULL;
    }
    if (ok)
    {
        dw->row = dw->rows;
        dw->type = dw->types;
        dw->entry = dw->entries;
        dw->row_places[0] = 1; // the unit's own file, line 1, at .text's start: the line program's first state
        dw->row_addresses[0] = 0;
        (void)tape_dwarf_file_new(dw, 0);
        dw->sugar_count = 1;
        dw->enum_count = 1;
        dw->sugar_slot_mask = BUSTER_TAPE_DWARF_SUGAR_SLOTS_FIRST - 1u;
        // The first address is .text's start: the unit's low_pc.
        (void)tape_dwarf_code_address(cc, 0);

        // The unit's header and its own entry: their size is where the types start.
        char directory[4096];
        const char* const input = cc->request != NULL && cc->request->input_path != NULL ? tape_request_main_name(cc->request) : "";
        const size_t input_length = strlen(input);
        ok = getcwd(directory, sizeof(directory)) != NULL && input_length + strlen(directory) + 64u < BUSTER_TAPE_DWARF_HEAD_MAX;
        if (ok)
        {
            uint8_t* p = dw->head;
            memset(p, 0, 4);  // unit_length: at the end
            p[4] = 5;         // version
            p[5] = 0;
            p[6] = 1;         // DW_UT_compile
            p[7] = 8;         // address_size
            memset(p + 8, 0, 4); // debug_abbrev_offset: a relocation
            p[12] = TAPE_DW_UNIT;
            p = tape_dwarf_text(p + 13, "buster");
            p[0] = 0x1d; // DW_LANG_C11
            p[1] = 0;
            p = tape_dwarf_text(p + 2, input);
            p = tape_dwarf_text(p, directory);
            dw->head_statements = (uint32_t)(p - dw->head);
            memset(p, 0, 4);  // stmt_list: a relocation
            dw->head_addresses = (uint32_t)(p + 4 - dw->head);
            memset(p + 4, 0, 4); // addr_base: a relocation
            p[8] = 0;         // low_pc: the first address
            dw->head_high = (uint32_t)(p + 9 - dw->head);
            memset(p + 9, 0, 4); // high_pc: at the end
            dw->head_size = (uint32_t)(p + 13 - dw->head);
        }
    }
    return ok;
}

// The unit's end, before the object is laid out: the sequence's end, the unit's objects, the enums whose enumerators
// were named and the records some field still waits for; then the sections as the file takes them
// (TapeCompiled.debug). False where a table filled: the unit leaves the path.
static bool tape_dwarf_finish(TapeCC* cc)
{
    TapeDwarf* const dw = cc->dwarf;
    TapeCompiled* const compiled = cc->compiled;
    const Tape* const tape = cc->tape;
    tape_dwarf_rows_end(cc);

    // The objects the unit defines: each where its last defining declaration was, with its type as that spelled it.
    for (uint32_t i = 1; i < compiled->sym_count && tape_dwarf_entries_room(dw); i += 1)
    {
        const TapeObjSym* const sym = compiled->syms + i;
        if ((sym->flags & (BUSTER_TAPE_SYM_SECTION | BUSTER_TAPE_SYM_FUNCTION)) == 0 && (sym->flags & (BUSTER_TAPE_SYM_DEFINED | BUSTER_TAPE_SYM_TENTATIVE)) != 0 && sym->ident != 0 && dw->sym_places[i] != 0)
        {
            // (A handle says no more than the symbol's own type, which an initializer may have completed.)
            const uint32_t dtype = (dw->sym_dtypes[i] & BUSTER_TAPE_DTYPE_SUGAR) != 0 ? dw->sym_dtypes[i] : sym->type;
            const uint32_t type = tape_dwarf_type(cc, dtype);
            if (type != 0)
            {
                uint8_t* p = dw->entry;
                p[0] = TAPE_DW_OBJECT;
                p = tape_dwarf_name(cc, p + 1, sym->ident);
                p = tape_dwarf_declared(dw, p, dw->sym_places[i]);
                memcpy(p, &type, 4);
                p[4] = (uint8_t)((sym->flags & BUSTER_TAPE_SYM_STATIC) == 0);
                dw->entry = tape_dwarf_static_location(cc, p + 5, i, sym->tls != 0);
            }
        }
    }
    for (uint32_t i = 1; i < dw->enum_count; i += 1)
    {
        if (dw->enums[i].used != 0)
        {
            (void)tape_dwarf_type(cc, dw->enums[i].sugar);
        }
    }
    // (Writing one may name others: the list grows as it is read.)
    for (uint32_t i = 0; i < dw->waiting_count; i += 1)
    {
        (void)tape_dwarf_type(cc, dw->waiting[i]);
    }

    // The line program's header: the directory, the files some row or entry named (the first is the unit's own), and
    // the sequence's start: its address, a relocation, and its file (the first, where the program's state starts at
    // the second).
    const char* const input = (const char*)dw->head + 13u + 7u + 2u;
    const char* const directory = input + strlen(input) + 1u;
    uint64_t head_bound = 128u + strlen(directory) + 16u;
    for (uint32_t i = 0; i < dw->file_count; i += 1)
    {
        head_bound += (uint64_t)tape->files[dw->file_order[i]].length + 2u;
    }
    uint8_t* const line_head = (uint8_t*)tape_arena_span(compiled->arena, head_bound);
    const uint32_t address_bytes = 8u + dw->address_count * 8u;
    uint8_t* const addresses = (uint8_t*)tape_arena_span(compiled->arena, address_bytes);
    TapeDebugSections* const out = (TapeDebugSections*)tape_arena_span(compiled->arena, sizeof(TapeDebugSections));
    const uint64_t program_size = (uint64_t)(dw->row - dw->rows);
    // (A unit that defines nothing has no children, and its entry the form that says so.)
    const bool children = dw->type != dw->types || dw->entry != dw->entries;
    const uint64_t info_size = (uint64_t)dw->head_size + (uint64_t)(dw->type - dw->types) + (uint64_t)(dw->entry - dw->entries) + (children ? 1u : 0u);
    const bool ok = !dw->full && line_head != NULL && addresses != NULL && out != NULL && info_size < (UINT64_C(1) << 31) && program_size + head_bound < (UINT64_C(1) << 31);
    if (ok)
    {
        static const uint8_t lengths[BUSTER_TAPE_LINE_OPCODES - 1] = { 0, 1, 1, 1, 1, 0, 0, 0, 1, 0, 0, 1 };
        static const uint8_t unit_end[1] = { 0 };
        uint8_t* p = line_head;
        p[4] = 5;   // version
        p[5] = 0;
        p[6] = 8;   // address_size
        p[7] = 0;   // segment_selector_size
        p[12] = 1;  // minimum_instruction_length
        p[13] = 1;  // maximum_operations_per_instruction
        p[14] = 1;  // default_is_stmt
        p[15] = (uint8_t)BUSTER_TAPE_LINE_BASE;
        p[16] = BUSTER_TAPE_LINE_RANGE;
        p[17] = BUSTER_TAPE_LINE_OPCODES;
        memcpy(p + 18, lengths, sizeof(lengths));
        p += 18 + sizeof(lengths);
        p[0] = 1;    // a directory is one field:
        p[1] = 1;    // DW_LNCT_path,
        p[2] = 0x08; // a string
        p[3] = 1;    // one directory: the compilation's
        p = tape_dwarf_text(p + 4, directory);
        p[0] = 2;    // a file is two fields:
        p[1] = 1;    // DW_LNCT_path,
        p[2] = 0x08; // a string;
        p[3] = 2;    // DW_LNCT_directory_index,
        p[4] = 0x0f; // an unsigned LEB128
        p = tape_dwarf_uleb(p + 5, dw->file_count);
        for (uint32_t i = 0; i < dw->file_count; i += 1)
        {
            const TapeSourceFile* const file = tape->files + dw->file_order[i];
            memcpy(p, tape->file_names + file->name, (size_t)file->length + 1u);
            p += file->length + 1u;
            p[0] = 0;
            p += 1;
        }
        const uint32_t header_length = (uint32_t)(p - (line_head + 12));
        memcpy(line_head + 8, &header_length, 4);
        p[0] = 0;    // DW_LNE_set_address: an extended opcode of nine bytes,
        p[1] = 9;
        p[2] = 2;
        memset(p + 3, 0, 8);
        p[11] = 4;   // DW_LNS_set_file: the unit's own
        p[12] = 0;
        const uint32_t line_address = (uint32_t)(p + 3 - line_head);
        const uint32_t line_head_size = line_address + 10u;
        const uint32_t line_length = line_head_size + (uint32_t)program_size - 4u;
        memcpy(line_head, &line_length, 4);

        // .debug_addr: its header; the slots stay zero, as a relocation's field does.
        const uint32_t addresses_length = address_bytes - 4u;
        memcpy(addresses, &addresses_length, 4);
        addresses[4] = 5;
        addresses[5] = 0;
        addresses[6] = 8;
        addresses[7] = 0;

        // The unit's length and its code's.
        const uint32_t unit_length = (uint32_t)info_size - 4u;
        const uint32_t text_size = (uint32_t)compiled->sections[TAPE_SECTION_TEXT].used;
        memcpy(dw->head, &unit_length, 4);
        memcpy(dw->head + dw->head_high, &text_size, 4);
        dw->head[12] = (uint8_t)(children ? TAPE_DW_UNIT : TAPE_DW_UNIT_CHILDLESS);

        *out = (TapeDebugSections){
            .abbreviations = tape_dwarf_abbreviations,
            .abbreviations_size = sizeof(tape_dwarf_abbreviations),
            .info = { dw->head, dw->types, dw->entries, unit_end },
            .info_sizes = { dw->head_size, (uint32_t)(dw->type - dw->types), (uint32_t)(dw->entry - dw->entries), children ? 1u : 0u },
            .info_statements = dw->head_statements,
            .info_addresses = dw->head_addresses,
            .line = { line_head, dw->rows },
            .line_sizes = { line_head_size, (uint32_t)program_size },
            .line_address = line_address,
            .addresses = addresses,
            .addresses_size = address_bytes,
            .address_relocs = dw->addresses,
            .address_count = dw->address_count,
            .thread_relocs = dw->thread_offsets,
            .thread_count = dw->thread_offset_count,
        };
        compiled->debug = out;
    }
    return ok;
}

#endif
