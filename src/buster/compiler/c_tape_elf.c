// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The tape path's object (#3743): the sections, symbols and relocations the generator fills as it compiles, and the
// ELF64 relocatable file written from them. Included by c_tape_cc.c.
//
// Layout:
//   TapeSection, TapeObjSym, TapeReloc    what the generator records
//   TapeCompiled                          the whole object in memory
//   tape_object_*                         the generator's calls: a symbol, a relocation, bytes in a section
//   tape_object_write                     the file: one pass over the symbols, one over the relocations, one writev
//
// Symbols keep the generator's indices while the unit compiles; the file wants the local ones first, so the writer
// numbers them once and translates the relocations as it copies them out. A call of a static function defined later
// is a fixup, resolved in place at the end: it never reaches the file.

#ifndef BUSTER_C_TAPE_ELF_C
#define BUSTER_C_TAPE_ELF_C

#include "buster/compiler/c_tape_base.c"
#include "buster/compiler/c_tape_stream.h"
#include "buster/compiler/c_tape_wall.h"

#include <elf.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <sys/uio.h>
#include <unistd.h>

typedef enum TapeSection
{
    TAPE_SECTION_UNDEFINED,
    TAPE_SECTION_TEXT,
    TAPE_SECTION_RODATA,       // constant data without relocations
    TAPE_SECTION_STRINGS,      // .rodata.str1.1: the string literals, each with its NUL
    TAPE_SECTION_DATA,
    TAPE_SECTION_RELRO,        // .data.rel.ro: constant data with relocations
    TAPE_SECTION_BSS,
    TAPE_SECTION_TDATA,        // thread-local objects (TapeCompiled.tls): initialized, without relocations
    TAPE_SECTION_TBSS,         // and of zeros
    TAPE_SECTION_COUNT
} TapeSection;

// The sections a unit names itself (#4252): a section attribute's, and the arrays of its constructors and destructors.
// Each is a generator section past the fixed ones, with bytes, relocations and a symbol of its own as theirs have; the
// file has it, and its relocations' section where it has any, after every section a unit without one has, so that
// those keep their numbers.
#define BUSTER_TAPE_EXTRA_SECTIONS 15u
#define BUSTER_TAPE_SECTIONS_MAX (TAPE_SECTION_COUNT + BUSTER_TAPE_EXTRA_SECTIONS)
#define BUSTER_TAPE_EXTRA_MAX (UINT64_C(1) << 26)

typedef struct TapeExtraSection TapeExtraSection;
struct TapeExtraSection
{
    uint32_t name;             // in TapeCompiled.names
    uint32_t relocation_name;  // its relocations' section's: ".rela" and the name
    uint32_t type;             // SHT_PROGBITS, SHT_NOBITS, SHT_INIT_ARRAY or SHT_FINI_ARRAY
    uint32_t flags;            // SHF_*
    uint32_t objects;          // what its objects are: BUSTER_TAPE_EXTRA_* (0: none, a constructors' array)
};

// What a named section's objects are, for clang's error where one section holds const objects and others (a section
// type conflict, which the declared types decide and not the sections' flags): UNKNOWN is an object whose constness
// the generator doesn't hold (an array of pointers, const themselves or not), which shares its section with none.
#define BUSTER_TAPE_EXTRA_CONST   1u
#define BUSTER_TAPE_EXTRA_MUTABLE 2u
#define BUSTER_TAPE_EXTRA_UNKNOWN 3u
#define BUSTER_TAPE_EXTRA_CODE    4u   // functions' (tape_cc_function_move, #4252)

// A common symbol's (-fcommon, #4251): no section of the object's, SHN_COMMON, its alignment as its value. Past every
// section's index, the named ones' too (#4252), it names no section's bytes, relocations or symbol (DWARF's addresses
// take the symbol itself).
#define BUSTER_TAPE_SECTION_COMMON BUSTER_TAPE_SECTIONS_MAX
_Static_assert(BUSTER_TAPE_SECTION_COMMON <= UINT8_MAX, "a symbol's section is a byte");

typedef struct TapeSectionBytes TapeSectionBytes;
struct TapeSectionBytes
{
    uint8_t* bytes;            // NULL for .bss
    uint64_t used;
    uint64_t capacity;
};

#define BUSTER_TAPE_SYM_DEFINED    0x01u
#define BUSTER_TAPE_SYM_REFERENCED 0x02u
#define BUSTER_TAPE_SYM_STATIC     0x04u
#define BUSTER_TAPE_SYM_FUNCTION   0x08u
#define BUSTER_TAPE_SYM_WEAK       0x10u
#define BUSTER_TAPE_SYM_HIDDEN     0x20u
#define BUSTER_TAPE_SYM_TENTATIVE  0x40u // a file-scope object without an initializer yet: .bss at the unit's end;
                                         // on a function's, a C99 inline definition's name or body until the unit's end
                                         // (tape_cc_inline_definition)
#define BUSTER_TAPE_SYM_SECTION    0x80u // a section's own symbol

// TapeObjSym.extra_flags: additional attributes from any of the symbol's declarations.
#define BUSTER_TAPE_SYM_PROTECTED     0x01u
#define BUSTER_TAPE_SYM_NAMED_SECTION 0x02u
#define BUSTER_TAPE_SYM_VISIBLE       0x04u // a declaration had a visibility attribute (default's too, #3820)
#define BUSTER_TAPE_SYM_TRANSPARENT_UNION 0x08u // a function declared with a transparent union's typedef's parameter,
#define BUSTER_TAPE_SYM_TRANSPARENT_PLAIN 0x10u // and with its first member's type (tape_cc_transparent_spelling, #3820)
#define BUSTER_TAPE_SYM_TARGET        0x20u // a target attribute on the function or an earlier declaration
#define BUSTER_TAPE_SYM_ARRAY_ALIGN   0x40u // the array object's alignment came from one of its declarations
#define BUSTER_TAPE_SYM_INLINE_ONLY   0x40u // on a function's symbol, ARRAY_ALIGN's bit: each file-scope declaration so far
                                            // had `inline` and no storage class (tape_cc_declared_first, #4252)
#define BUSTER_TAPE_SYM_INLINE_BODY   BUSTER_TAPE_SYM_INLINE_ONLY // on an inline definition's body symbol (a STATIC
                                            // function, tape_cc_inline_definition): the ELF writer omits it, as an
                                            // inline-only definition has no emitted copy (#4850)
#define BUSTER_TAPE_SYM_INCOMPLETE    0x80u // a tentative definition of an array without its size: a later declaration
                                            // must complete it (musl's towctrans.c, #3820)

// What a function's calls are to the full pipeline's checks (TapeCompiled.sym_calls, #3820): one of a noreturn function
// ends what follows it; one of a const or pure function has no effect; a warn_unused_result one's value must be used.
// The three are an expression's shapes' bits (TapeCC.last, c_tape_values.c), a pure call's taking the effect away.
#define BUSTER_TAPE_CALL_PURE     0x01u
#define BUSTER_TAPE_CALL_NORETURN 0x02u
#define BUSTER_TAPE_CALL_MUST_USE 0x04u
// A printf's or a scanf's, its format checked at each call (TapeCC.format_syms, tape_cc_format_check).
#define BUSTER_TAPE_CALL_FORMAT   0x08u
// A deprecated or unavailable function's: a call is clang's -Wdeprecated-declarations, or its error (#3820).
#define BUSTER_TAPE_CALL_DEPRECATED 0x10u
// The library's abs, labs, llabs, fabs, fabsf or fabsl (-Wabsolute-value, #3820), or one of the fortified
// memory/string functions (memcpy, memmove, mempcpy, memset, strcpy, stpcpy, strcat, strncpy, stpncpy, strncat;
// -Wfortify-source, #4293): both share bit 0x20 so tape_cc_call skips the cold fortify/memset/abs checks on
// every ordinary call.
#define BUSTER_TAPE_CALL_ABS      0x20u
#define BUSTER_TAPE_CALL_FORTIFY  BUSTER_TAPE_CALL_ABS
// A function one declaration of which spelled a transparent union's parameter and another its first member's type:
// clang's parameter is that type alone, so a call is asked of its arguments again (tape_cc_plain_check, #3820).
#define BUSTER_TAPE_CALL_PLAIN    0x40u
// The driver was asked whether the function is one of the library's builtins that are const or pure (`abs`, `isalpha`).
#define BUSTER_TAPE_CALL_ASKED    0x80u

// The labeled symbols a unit lists (TapeCompiled.labeled): more, and its end looks for them among all its symbols.
#define BUSTER_TAPE_LABELED_MAX 64u

typedef struct TapeObjSym TapeObjSym;
struct TapeObjSym
{
    uint64_t value;            // its offset in its section
    uint32_t size;
    uint32_t ident;            // its name's identifier, or 0 where `name` spells it
    uint32_t name;             // offset in TapeCompiled.names of a name no identifier spells (an asm label, a local static's)
    uint32_t type;             // the generator's type handle
    uint32_t align;            // a tentative object's alignment, or an array declaration's explicit alignment
    uint8_t section;           // TapeSection
    uint8_t flags;             // BUSTER_TAPE_SYM_*
    uint8_t tls;               // a thread-local object's (STT_TLS), defined here or not
    uint8_t extra_flags;       // BUSTER_TAPE_SYM_PROTECTED and BUSTER_TAPE_SYM_NAMED_SECTION
};

_Static_assert(sizeof(TapeObjSym) == 32u, "an object symbol is half a cache line");

typedef struct TapeReloc TapeReloc;
struct TapeReloc
{
    uint32_t offset;           // in the section it patches
    uint32_t sym;              // TapeObjSym index
    int32_t addend;
    uint32_t type;             // R_X86_64_*
};

// A function of clang's preserve_most convention (#4252): the registers its prologue saves past System V's callee-saved
// ones (BUSTER_TAPE_PRESERVE_*), their slots' rbp-relative start (each register's in the mask's order, 8 bytes each),
// and where the stores end, from the function's start: its FDE says each is saved from there (tape_elf_fde_rare).
#define BUSTER_TAPE_PRESERVE_RAX 0x01u
#define BUSTER_TAPE_PRESERVE_RCX 0x02u
#define BUSTER_TAPE_PRESERVE_RDX 0x04u
#define BUSTER_TAPE_PRESERVE_RSI 0x08u
#define BUSTER_TAPE_PRESERVE_RDI 0x10u
#define BUSTER_TAPE_PRESERVE_R8 0x20u
#define BUSTER_TAPE_PRESERVE_R9 0x40u
#define BUSTER_TAPE_PRESERVE_R10 0x80u
#define BUSTER_TAPE_PRESERVED_MAX 256u
typedef struct TapePreserved TapePreserved;
struct TapePreserved
{
    uint32_t function;         // its index in TapeCompiled.functions
    uint32_t mask;
    int32_t slot;
    uint32_t end;
    uint32_t naked;            // 1: a naked function's (#4252), whose FDE has no rule
};

// A function whose code went to a named section (tape_cc_function_move, #4252): its index in TapeCompiled.functions
// (whose range there is empty), the section and its place there, which its FDE names (tape_elf_fde_rare).
#define BUSTER_TAPE_MOVED_MAX 65536u
typedef struct TapeMoved TapeMoved;
struct TapeMoved
{
    uint32_t function;
    uint32_t section;
    uint32_t at;
};

typedef struct TapeFunctionRange TapeFunctionRange;
struct TapeFunctionRange
{
    uint32_t start;
    uint32_t length;
    uint32_t homes;            // the callee-saved registers its prologue pushes after rbp (#3820)
    uint32_t sym;              // its symbol (TapeObjSym index)
    uint32_t returns;          // its first epilogue in TapeCompiled.returns, and how many (#4734)
    uint32_t return_count;
};

#if BUSTER_TAPE_DWARF
// An address of .debug_addr: a symbol and an offset from it.
typedef struct TapeDebugAddress TapeDebugAddress;
struct TapeDebugAddress
{
    uint32_t sym;              // TapeObjSym index
    uint32_t offset;
};

// The unit's debug information as the file takes it (c_tape_dwarf.c makes it at the unit's end): each section's bytes
// in the pieces they were written in, and the fields a linker fills.
typedef struct TapeDebugSections TapeDebugSections;
struct TapeDebugSections
{
    const uint8_t* abbreviations;
    uint32_t abbreviations_size;
    const uint8_t* info[4];        // the unit's header and entry, the types, everything else, the unit's end
    uint32_t info_sizes[4];
    uint32_t info_statements;      // where .debug_info's offsets into .debug_line and .debug_addr are
    uint32_t info_addresses;
    const uint8_t* line[2];        // the line program's header, with the sequence's start; its opcodes
    uint32_t line_sizes[2];
    uint32_t line_address;         // where the sequence's address is
    const uint8_t* addresses;      // .debug_addr: its header, a zero slot an address
    uint32_t addresses_size;
    const TapeDebugAddress* address_relocs; // each slot's symbol and offset: a section's own, or an object's (placed by the file's layout)
    uint32_t address_count;
    const TapeReloc* thread_relocs;  // the thread-local objects' offsets: fields of .debug_info's third piece
    uint32_t thread_count;
};
#endif

typedef struct TapeCompiled TapeCompiled;
struct TapeCompiled
{
    TapeSectionBytes sections[BUSTER_TAPE_SECTIONS_MAX];
    uint32_t section_align[BUSTER_TAPE_SECTIONS_MAX];
    uint32_t section_syms[BUSTER_TAPE_SECTIONS_MAX]; // each section's own symbol (TapeObjSym index)
    TapeExtraSection extras[BUSTER_TAPE_EXTRA_SECTIONS]; // the sections past TAPE_SECTION_COUNT
    uint32_t extra_count;
    bool compact;              // the tables are the small unit's (tape_object_init)

    TapeObjSym* syms;          // index 0 is no symbol
    uint32_t sym_count;
    uint32_t sym_capacity;
    // A function symbol's attributes its calls ask (BUSTER_TAPE_CALL_*, #3820), beside each symbol.
    uint8_t* sym_calls;

    TapeReloc* relocs[BUSTER_TAPE_SECTIONS_MAX];
    uint32_t reloc_counts[BUSTER_TAPE_SECTIONS_MAX];
    uint32_t reloc_capacity;

    TapeReloc* fixups;         // rel32 fields in .text that call a static function: {offset, sym, addend: the caller's
                               // index in functions}; type 1 for one dropped (code clang doesn't emit, #4590)
    uint32_t fixup_count;
    uint32_t fixup_capacity;

    TapeFunctionRange* functions; // for .eh_frame: every function's code range
    uint32_t function_count;
    uint32_t function_capacity;
    // Every epilogue of the functions, in the order of the code (#4734): the low half the offset in .text of its
    // restores (`leave` comes after the homes' restores the function keeps), the high half the bytes after `leave` that
    // run on the caller's frame (`ret`'s one, a musttail jump's). .eh_frame gives each its own row.
    uint64_t* returns;
    uint32_t return_count;
    uint32_t return_capacity;
    TapePreserved* preserved;  // preserve_most's functions, in their functions' order (#4252): from the arena at the
    uint32_t preserved_count;  // first, BUSTER_TAPE_PRESERVED_MAX of them
    TapeMoved* moved;          // the functions in named sections, in their order (#4252), as preserved's
    uint32_t moved_count;

    TapeReloc* aliases;        // alias attributes: {offset: the alias's symbol, addend: the name it gives (in names),
                               // type: 0, or BUSTER_TAPE_ALIAS_TYPE_WEAKREF for a weakref's (tape_object_weakrefs)}
    uint32_t alias_count;
    uint32_t alias_capacity;
    uint32_t labels;           // asm labels on symbols with linkage: nonzero sends the unit's end to tape_cc_labels
    uint32_t labeled[BUSTER_TAPE_LABELED_MAX]; // their symbols, while there are no more (tape_object_label_record)
    uint32_t* joins;           // tape_cc_labels's: pairs of a symbol joined to another by its name and the one kept
    uint32_t join_count;
    uint32_t weakrefs;         // the aliases' weakref entries: nonzero sends the unit's end to tape_object_weakrefs
    const TapeReloc* wide_relocs; // relocations whose addends pass 32 bits (#3820): {offset: the relocation's index in
    uint32_t wide_reloc_count;    // its section's, sym: the section, addend: the addend's high half}

    uint8_t* scratch;          // BUSTER_TAPE_SCRATCH_MAX bytes after .text's span
    uint8_t* names;            // NUL-terminated names no identifier spells
    uint32_t names_used;
    uint32_t names_capacity;

    const TapeIdents* identifiers; // Tape.names: the unit's identifiers (c_tape.c poisons `idents`)
    TapeArena* arena;
    bool strings_unmerged;       // a literal with an embedded NUL is in .rodata.str1.1: the section carries no merge
                                 // flags in this object, as a merging linker would split it there (#4849)
    bool unwind_tables;
    bool common;               // CTapeRequest.common: the tentative objects that stay so are common symbols
    bool function_sections;    // CTapeRequest.function_sections (#4251): each function's code in its own
                               // .text.<name> section of the file, split at the unit's end (tape_object_split)
    bool data_sections;        // CTapeRequest.data_sections (#4251): each named object's bytes in its own
                               // .data.<name>/.bss.<name>/.rodata.<name> section likewise
    uint8_t default_visibility; // CTapeRequest.default_visibility, of the definitions without one of their own
    uint8_t cf_protection;     // CTapeRequest.cf_protection: endbr64 begins every function, and the object has
                               // .note.gnu.property
    uint32_t entry_bytes;      // what each function has before its push rbp: endbr64, -fpatchable-function-entry's nops
    // CTapeRequest's patchable_count, patchable_offset and patchable_section (#4251): a function's patch area is at its
    // start less the offset, and the section has its address.
    uint32_t patchable_count;
    uint32_t patchable_offset;
    const char* patchable_section;
    const char* bail;          // the object's own reason for giving up, or NULL
    const char* file_name;     // the STT_FILE symbol's, clang's: the source's last component, "-" for standard input (#4738)
    struct TapeElfImage* image; // the file, laid out by tape_object_finish
    bool tls;                  // the unit names a thread-local object: its symbols are STT_TLS, and the file has
                               // .tdata and .tbss after the sections every object has
#if BUSTER_TAPE_DWARF
    const TapeDebugSections* debug; // -g's sections, or NULL
#endif
#if BUSTER_TAPE_STREAM
    struct TapeStream* stream; // the stream sink's columns (c_tape_stream_sink.c), made at the first function
#endif
};

#define BUSTER_TAPE_TEXT_MAX (UINT64_C(1) << 30)
#define BUSTER_TAPE_DATA_MAX (UINT64_C(1) << 28)
#define BUSTER_TAPE_SYMS_MAX (UINT32_C(1) << 22)
#define BUSTER_TAPE_RELOCS_MAX (UINT32_C(1) << 22)
#define BUSTER_TAPE_FUNCTIONS_MAX (UINT32_C(1) << 22)
#define BUSTER_TAPE_RETURNS_MAX (UINT32_C(1) << 23)
#define BUSTER_TAPE_NAMES_MAX (UINT32_C(1) << 26)
#define BUSTER_TAPE_ALIASES_MAX (UINT32_C(1) << 14)
// Where code that must not reach the object is written (an operand of sizeof, a constant's dead arm): right after
// .text's span, so that its offsets from .text's start still fit 32 bits.
#define BUSTER_TAPE_SCRATCH_MAX (UINT64_C(1) << 24)

static bool tape_object_init(TapeCompiled* compiled, TapeArena* arena, const TapeIdents* identifiers, bool unwind_tables, uint32_t compact_tokens)
{
    memset(compiled, 0, sizeof(*compiled));
    compiled->arena = arena;
    compiled->identifiers = identifiers;
    compiled->unwind_tables = unwind_tables;
    bool ok = true;
    TapeLaneSpans* const ls = arena->spans;
    const bool compact = ls == NULL && compact_tokens != 0 && arena->small_base != NULL;
    compiled->compact = compact;
    const uint32_t sym_cap = compact ? compact_tokens + 64u : BUSTER_TAPE_SYMS_MAX;
    const uint32_t reloc_cap = compact ? compact_tokens * 2u + 64u : BUSTER_TAPE_RELOCS_MAX;
    const uint32_t func_cap = compact ? compact_tokens / 2u + 64u : BUSTER_TAPE_FUNCTIONS_MAX;
    // (A return takes two tokens at least, and a function's end one epilogue.)
    const uint32_t return_cap = compact ? compact_tokens / 2u + func_cap : BUSTER_TAPE_RETURNS_MAX;
    const uint32_t names_cap = compact ? 16384u : BUSTER_TAPE_NAMES_MAX;
    const uint32_t alias_cap = compact ? 128u : BUSTER_TAPE_ALIASES_MAX;
    for (uint32_t s = TAPE_SECTION_TEXT; s < TAPE_SECTION_COUNT && ok; s += 1)
    {
        const uint64_t capacity = s == TAPE_SECTION_TEXT ? BUSTER_TAPE_TEXT_MAX : BUSTER_TAPE_DATA_MAX;
        compiled->sections[s].capacity = capacity;
        compiled->section_align[s] = s == TAPE_SECTION_STRINGS ? 1u : 16u;
        if (s != TAPE_SECTION_BSS && s != TAPE_SECTION_TBSS)
        {
            // (The code is written from start to end: of huge pages in a large unit.)
            compiled->sections[s].bytes = ls != NULL ? ls->section_bytes[s]
                                                     : (uint8_t*)(s == TAPE_SECTION_TEXT ? tape_arena_span_huge(arena, capacity)
                                                                                         : (s == TAPE_SECTION_RODATA || s == TAPE_SECTION_DATA || s == TAPE_SECTION_RELRO ? tape_arena_span_aligned(arena, capacity) : tape_arena_span(arena, capacity)));
            if (s == TAPE_SECTION_TEXT)
            {
                compiled->scratch = ls != NULL ? ls->scratch : (uint8_t*)tape_arena_span(arena, BUSTER_TAPE_SCRATCH_MAX);
                ok = compiled->scratch != NULL;
            }
            compiled->relocs[s] = ls != NULL ? (TapeReloc*)ls->relocs[s]
                : (compact && s != TAPE_SECTION_TDATA
                   ? (TapeReloc*)tape_arena_bump(arena, (uint64_t)reloc_cap * sizeof(TapeReloc), 64u)
                   : (TapeReloc*)tape_arena_span(arena, (uint64_t)BUSTER_TAPE_RELOCS_MAX * sizeof(TapeReloc)));
            ok = ok && compiled->sections[s].bytes != NULL && compiled->relocs[s] != NULL;
        }
    }
    compiled->reloc_capacity = reloc_cap;
    compiled->syms = ls != NULL ? (TapeObjSym*)ls->syms
                   : (compact ? (TapeObjSym*)tape_arena_bump(arena, (uint64_t)sym_cap * sizeof(TapeObjSym), 64u)
                              : (TapeObjSym*)tape_arena_span(arena, (uint64_t)BUSTER_TAPE_SYMS_MAX * sizeof(TapeObjSym)));
    compiled->sym_calls = ls != NULL ? ls->sym_calls
                        : (compact ? (uint8_t*)tape_arena_bump(arena, sym_cap, 64u)
                                   : (uint8_t*)tape_arena_span(arena, BUSTER_TAPE_SYMS_MAX));
    compiled->sym_capacity = sym_cap;
    compiled->sym_count = 1;
    compiled->fixups = ls != NULL ? (TapeReloc*)ls->fixups
                     : (compact ? (TapeReloc*)tape_arena_bump(arena, (uint64_t)reloc_cap * sizeof(TapeReloc), 64u)
                                : (TapeReloc*)tape_arena_span(arena, (uint64_t)BUSTER_TAPE_RELOCS_MAX * sizeof(TapeReloc)));
    compiled->fixup_capacity = reloc_cap;
    compiled->functions = ls != NULL ? (TapeFunctionRange*)ls->functions
                        : (compact ? (TapeFunctionRange*)tape_arena_bump(arena, (uint64_t)func_cap * sizeof(TapeFunctionRange), 64u)
                                   : (TapeFunctionRange*)tape_arena_span(arena, (uint64_t)BUSTER_TAPE_FUNCTIONS_MAX * sizeof(TapeFunctionRange)));
    compiled->function_capacity = func_cap;
    compiled->returns = ls != NULL ? (uint64_t*)ls->returns
                      : (compact ? (uint64_t*)tape_arena_bump(arena, (uint64_t)return_cap * sizeof(uint64_t), 64u)
                                 : (uint64_t*)tape_arena_span(arena, (uint64_t)BUSTER_TAPE_RETURNS_MAX * sizeof(uint64_t)));
    compiled->return_capacity = return_cap;
    compiled->names = ls != NULL ? ls->obj_names
                    : (compact ? (uint8_t*)tape_arena_bump(arena, names_cap, 64u)
                               : (uint8_t*)tape_arena_span(arena, BUSTER_TAPE_NAMES_MAX));
    compiled->names_capacity = names_cap;
    compiled->names_used = 1;
    compiled->aliases = ls != NULL ? (TapeReloc*)ls->aliases
                      : (compact ? (TapeReloc*)tape_arena_bump(arena, (uint64_t)alias_cap * sizeof(TapeReloc), 64u)
                                 : (TapeReloc*)tape_arena_span(arena, (uint64_t)BUSTER_TAPE_ALIASES_MAX * sizeof(TapeReloc)));
    compiled->alias_capacity = alias_cap;
    ok = ok && compiled->syms != NULL && compiled->sym_calls != NULL && compiled->fixups != NULL && compiled->functions != NULL && compiled->returns != NULL && compiled->names != NULL && compiled->aliases != NULL;
    if (ok)
    {
        // The sections' own symbols, which the relocations of literals and of functions' addresses name. (A thread-local
        // object is named by its own symbol: its sections have none, and a unit without one has no sign of them.)
        for (uint32_t s = TAPE_SECTION_TEXT; s < TAPE_SECTION_TDATA; s += 1)
        {
            const uint32_t index = compiled->sym_count;
            compiled->syms[index] = (TapeObjSym){ .section = (uint8_t)s, .flags = BUSTER_TAPE_SYM_DEFINED | BUSTER_TAPE_SYM_STATIC | BUSTER_TAPE_SYM_SECTION };
            compiled->section_syms[s] = index;
            compiled->sym_count = index + 1u;
        }
    }
    return ok;
}

// A new symbol's index, or 0 when the table is full.
static uint32_t tape_object_symbol(TapeCompiled* compiled, uint32_t ident, uint32_t type, uint8_t flags)
{
    uint32_t index = 0;
    if (compiled->sym_count < compiled->sym_capacity)
    {
        index = compiled->sym_count;
        compiled->syms[index] = (TapeObjSym){ .ident = ident, .type = type, .flags = flags };
        compiled->sym_count = index + 1u;
    }
    return index;
}

// A name no identifier spells, copied: its offset in the names (0 when they are full).
static uint32_t tape_object_name(TapeCompiled* compiled, const char* text, uint32_t length)
{
    uint32_t offset = 0;
    if ((uint64_t)compiled->names_used + length + 1u <= compiled->names_capacity)
    {
        offset = compiled->names_used;
        memcpy(compiled->names + offset, text, length);
        compiled->names[offset + length] = 0;
        compiled->names_used = offset + length + 1u;
    }
    return offset;
}

// The section a unit names (#4252): the one of that name, type and flags, made at its first use with its symbol, its
// bytes (none for SHT_NOBITS) and its relocations' room; 0 with compiled->bail set where the name's other use has
// another type, other flags or other objects (clang's error for a section of two kinds), or there are too many.
static __attribute__((noinline, cold)) uint32_t tape_object_extra_section(TapeCompiled* compiled, const char* name, uint32_t length, uint32_t type, uint32_t flags, uint32_t objects)
{
    uint32_t section = 0;
    for (uint32_t i = 0; i < compiled->extra_count && section == 0; i += 1)
    {
        const char* const other = (const char*)compiled->names + compiled->extras[i].name;
        if (strlen(other) == length && memcmp(other, name, length) == 0)
        {
            section = TAPE_SECTION_COUNT + i;
            if (compiled->extras[i].type != type || compiled->extras[i].flags != flags || compiled->extras[i].objects != objects || objects == BUSTER_TAPE_EXTRA_UNKNOWN)
            {
                // A section an asm template made (objects none) takes its first C object's kind, as clang's
                // section does; the reverse (an asm append to a C object's section) is the caller's lookup (#4247).
                if (compiled->extras[i].objects == 0 && objects != BUSTER_TAPE_EXTRA_UNKNOWN && compiled->extras[i].type == type && compiled->extras[i].flags == flags)
                {
                    compiled->extras[i].objects = objects;
                }
                else
                {
                    compiled->bail = "a named section used for objects of two kinds (zeros and data, const and not)";
                }
            }
        }
    }
    if (section == 0)
    {
        const uint32_t extra = compiled->extra_count;
        TapeArena* const arena = compiled->arena;
        const uint32_t name_at = extra < BUSTER_TAPE_EXTRA_SECTIONS ? tape_object_name(compiled, name, length) : 0u;
        uint32_t relocation_at = 0;
        if (name_at != 0 && (uint64_t)compiled->names_used + length + 6u <= compiled->names_capacity)
        {
            relocation_at = compiled->names_used;
            memcpy(compiled->names + relocation_at, ".rela", 5);
            memcpy(compiled->names + relocation_at + 5u, name, length);
            compiled->names[relocation_at + 5u + length] = 0;
            compiled->names_used = relocation_at + length + 6u;
        }
        uint8_t* const bytes = relocation_at != 0 && type != SHT_NOBITS ? (uint8_t*)tape_arena_span(arena, BUSTER_TAPE_EXTRA_MAX) : NULL;
        TapeReloc* const relocs = relocation_at == 0 || type == SHT_NOBITS ? NULL
                                  : compiled->compact ? (TapeReloc*)tape_arena_bump(arena, (uint64_t)compiled->reloc_capacity * sizeof(TapeReloc), 64u)
                                                      : (TapeReloc*)tape_arena_span(arena, (uint64_t)compiled->reloc_capacity * sizeof(TapeReloc));
        const uint32_t symbol = relocation_at != 0 && compiled->sym_count < compiled->sym_capacity ? compiled->sym_count : 0u;
        if (symbol == 0 || (type != SHT_NOBITS && (bytes == NULL || relocs == NULL)))
        {
            compiled->bail = "a named section the object has no room for";
        }
        else
        {
            section = TAPE_SECTION_COUNT + extra;
            compiled->extras[extra] = (TapeExtraSection){ .name = name_at, .relocation_name = relocation_at, .type = type, .flags = flags, .objects = objects };
            compiled->sections[section] = (TapeSectionBytes){ .bytes = bytes, .capacity = BUSTER_TAPE_EXTRA_MAX };
            compiled->section_align[section] = 1;
            compiled->relocs[section] = relocs;
            compiled->syms[symbol] = (TapeObjSym){ .section = (uint8_t)section, .flags = BUSTER_TAPE_SYM_DEFINED | BUSTER_TAPE_SYM_STATIC | BUSTER_TAPE_SYM_SECTION };
            compiled->section_syms[section] = symbol;
            compiled->sym_count = symbol + 1u;
            compiled->extra_count = extra + 1u;
        }
    }
    return section;
}

static inline void tape_object_reloc(TapeCompiled* compiled, uint32_t section, uint64_t offset, uint32_t sym, int64_t addend, uint32_t type)
{
    // A reference to a string literal (#4849): through a local symbol of its own at its start in the mergeable
    // strings section, as clang's .L.str is, never the section symbol at an offset (merging moves offsets). The
    // symbol is made at its first reference (a literal no code names gets none); an unmerged unit keeps the
    // section symbol, whose offsets merging won't move.
    if (!compiled->strings_unmerged && sym == compiled->section_syms[TAPE_SECTION_STRINGS] && (type == R_X86_64_PC32 || type == R_X86_64_64))
    {
        const TapeSectionBytes* const strings = compiled->sections + TAPE_SECTION_STRINGS;
        const int64_t bias = type == R_X86_64_PC32 ? 4 : 0;
        const int64_t target = addend + bias;
        if (target >= 0 && (uint64_t)target < strings->used)
        {
            uint64_t start = (uint64_t)target;
            while (start > 0 && strings->bytes[start - 1u] != 0)
            {
                start -= 1u;
            }
            uint32_t literal = 0;
            for (uint32_t i = 1; i < compiled->sym_count && literal == 0; i += 1)
            {
                const TapeObjSym* const candidate = compiled->syms + i;
                literal = candidate->section == TAPE_SECTION_STRINGS && (candidate->flags & BUSTER_TAPE_SYM_SECTION) == 0 && candidate->value == start ? i : 0;
            }
            if (literal == 0)
            {
                literal = tape_object_symbol(compiled, 0, 0, BUSTER_TAPE_SYM_STATIC | BUSTER_TAPE_SYM_DEFINED);
                if (literal == 0)
                {
                    compiled->bail = "the symbol table is full";
                    return;
                }
                uint64_t end = start;
                while (end < strings->used && strings->bytes[end] != 0)
                {
                    end += 1u;
                }
                compiled->syms[literal].section = (uint8_t)TAPE_SECTION_STRINGS;
                compiled->syms[literal].value = start;
                compiled->syms[literal].size = (uint32_t)(end + 1u - start);
                // Named, uniquely and in the open: the -S writer prints no unnamed or `.L` local, and the assembler
                // keeps an ordinary local's name in its symbol table, where merging reads its value (#4849).
                char literal_name[32];
                const int length = snprintf(literal_name, sizeof(literal_name), "buster_literal_%u", literal);
                compiled->syms[literal].name = tape_object_name(compiled, literal_name, length > 0 ? (uint32_t)length : 0u);
            }
            sym = literal;
            addend = target - bias - (int64_t)start;
        }
    }
    const uint32_t count = compiled->reloc_counts[section];
    if (count < compiled->reloc_capacity)
    {
        compiled->relocs[section][count] = (TapeReloc){ .offset = (uint32_t)offset, .sym = sym, .addend = (int32_t)addend, .type = type };
        compiled->reloc_counts[section] = count + 1u;
        compiled->syms[sym].flags |= BUSTER_TAPE_SYM_REFERENCED;
    }
    else
    {
        compiled->bail = "the relocation table is full";
    }
}

static inline void tape_object_fixup(TapeCompiled* compiled, uint64_t offset, uint32_t sym)
{
    if (compiled->fixup_count < compiled->fixup_capacity)
    {
        // (Its addend: the index the function being compiled will have, its caller's, #4590.)
        compiled->fixups[compiled->fixup_count] = (TapeReloc){ .offset = (uint32_t)offset, .sym = sym, .addend = (int32_t)compiled->function_count };
        compiled->fixup_count += 1;
        compiled->syms[sym].flags |= BUSTER_TAPE_SYM_REFERENCED;
    }
    else
    {
        compiled->bail = "the fixup table is full";
    }
}

// Room for `size` bytes at `align` in a data section: their offset (the bytes are zero), or UINT64_MAX when it is full.
static uint64_t tape_object_try_reserve(TapeCompiled* compiled, uint32_t section, uint64_t size, uint32_t align)
{
    TapeSectionBytes* const bytes = compiled->sections + section;
    const uint64_t at = (bytes->used + align - 1u) & ~(uint64_t)(align - 1u);
    uint64_t result = UINT64_MAX;
    if (size <= bytes->capacity && at <= bytes->capacity - size)
    {
        bytes->used = at + size;
        result = at;
        if (align > compiled->section_align[section])
        {
            compiled->section_align[section] = align;
        }
    }
    return result;
}

static uint64_t tape_object_reserve(TapeCompiled* compiled, uint32_t section, uint64_t size, uint32_t align)
{
    const uint64_t at = tape_object_try_reserve(compiled, section, size, align);
    if (at == UINT64_MAX)
    {
        compiled->bail = "a section is full";
    }
    return at;
}

// ---------------------------------------------------------------------------------------------------------------------
// The file.

typedef struct TapeElfSection TapeElfSection;
struct TapeElfSection
{
    const char* name;
    uint32_t type;
    uint64_t flags;
    uint32_t align;
    uint32_t entry_size;
};

// The file's sections in order: each data section, then its relocations.
enum
{
    TAPE_ELF_NULL,
    TAPE_ELF_TEXT,
    TAPE_ELF_RELA_TEXT,
    TAPE_ELF_RODATA,
    TAPE_ELF_RELA_RODATA,
    TAPE_ELF_STRINGS,
    TAPE_ELF_DATA,
    TAPE_ELF_RELA_DATA,
    TAPE_ELF_RELRO,
    TAPE_ELF_RELA_RELRO,
    TAPE_ELF_BSS,
    TAPE_ELF_EH_FRAME,
    TAPE_ELF_RELA_EH_FRAME,
    TAPE_ELF_NOTE_STACK,
    TAPE_ELF_COMMENT,
    TAPE_ELF_SYMTAB,
    TAPE_ELF_STRTAB,
    TAPE_ELF_SHSTRTAB,
#if BUSTER_TAPE_DWARF
    // -g's, after everything a compile without it writes, so that those sections keep their numbers.
    TAPE_ELF_DEBUG_ABBREV,
    TAPE_ELF_DEBUG_INFO,
    TAPE_ELF_RELA_DEBUG_INFO,
    TAPE_ELF_DEBUG_LINE,
    TAPE_ELF_RELA_DEBUG_LINE,
    TAPE_ELF_DEBUG_ADDR,
    TAPE_ELF_RELA_DEBUG_ADDR,
#endif
    TAPE_ELF_SECTIONS,         // the sections every object has; a unit with thread-local objects has two more
    TAPE_ELF_TDATA = TAPE_ELF_SECTIONS,
    TAPE_ELF_TBSS,
    TAPE_ELF_SECTIONS_TLS,
    // -fcf-protection's note (#4251), after the thread-local sections, which an object without thread-local objects
    // then has as inactive (SHT_NULL) headers.
    TAPE_ELF_NOTE_PROPERTY = TAPE_ELF_SECTIONS_TLS,
    TAPE_ELF_SECTIONS_NOTE,
    // -fpatchable-function-entry's (#4251): each function's patch area's address, a section linked to .text, after the
    // note (inactive where the unit has none).
    TAPE_ELF_PATCH = TAPE_ELF_SECTIONS_NOTE,
    TAPE_ELF_RELA_PATCH,
    TAPE_ELF_SECTIONS_PATCH
};

static const TapeElfSection tape_elf_sections[TAPE_ELF_SECTIONS_PATCH] = {
    [TAPE_ELF_NULL] = { "", SHT_NULL, 0, 0, 0 },
    [TAPE_ELF_TEXT] = { ".text", SHT_PROGBITS, SHF_ALLOC | SHF_EXECINSTR, 16, 0 },
    [TAPE_ELF_RELA_TEXT] = { ".rela.text", SHT_RELA, SHF_INFO_LINK, 8, 24 },
    [TAPE_ELF_RODATA] = { ".rodata", SHT_PROGBITS, SHF_ALLOC, 16, 0 },
    [TAPE_ELF_RELA_RODATA] = { ".rela.rodata", SHT_RELA, SHF_INFO_LINK, 8, 24 },
    // SHF_MERGE|SHF_STRINGS (#4849), as full pipeline and clang write it: identical literals (and suffixes) merge
    // across objects at link time. A unit with a literal holding an embedded NUL writes this section unmerged
    // (tape_cc_store_literal marks it), as a merging linker would split that literal there.
    [TAPE_ELF_STRINGS] = { ".rodata.str1.1", SHT_PROGBITS, SHF_ALLOC | SHF_MERGE | SHF_STRINGS, 1, 1 },
    [TAPE_ELF_DATA] = { ".data", SHT_PROGBITS, SHF_ALLOC | SHF_WRITE, 16, 0 },
    [TAPE_ELF_RELA_DATA] = { ".rela.data", SHT_RELA, SHF_INFO_LINK, 8, 24 },
    [TAPE_ELF_RELRO] = { ".data.rel.ro", SHT_PROGBITS, SHF_ALLOC | SHF_WRITE, 16, 0 },
    [TAPE_ELF_RELA_RELRO] = { ".rela.data.rel.ro", SHT_RELA, SHF_INFO_LINK, 8, 24 },
    [TAPE_ELF_BSS] = { ".bss", SHT_NOBITS, SHF_ALLOC | SHF_WRITE, 16, 0 },
    [TAPE_ELF_EH_FRAME] = { ".eh_frame", SHT_X86_64_UNWIND, SHF_ALLOC, 8, 0 },
    [TAPE_ELF_RELA_EH_FRAME] = { ".rela.eh_frame", SHT_RELA, SHF_INFO_LINK, 8, 24 },
    [TAPE_ELF_NOTE_STACK] = { ".note.GNU-stack", SHT_PROGBITS, 0, 1, 0 },
    [TAPE_ELF_COMMENT] = { ".comment", SHT_PROGBITS, SHF_MERGE | SHF_STRINGS, 1, 1 },
    [TAPE_ELF_SYMTAB] = { ".symtab", SHT_SYMTAB, 0, 8, 24 },
    [TAPE_ELF_STRTAB] = { ".strtab", SHT_STRTAB, 0, 1, 0 },
    [TAPE_ELF_SHSTRTAB] = { ".shstrtab", SHT_STRTAB, 0, 1, 0 },
#if BUSTER_TAPE_DWARF
    [TAPE_ELF_DEBUG_ABBREV] = { ".debug_abbrev", SHT_PROGBITS, 0, 1, 0 },
    [TAPE_ELF_DEBUG_INFO] = { ".debug_info", SHT_PROGBITS, 0, 1, 0 },
    [TAPE_ELF_RELA_DEBUG_INFO] = { ".rela.debug_info", SHT_RELA, SHF_INFO_LINK, 8, 24 },
    [TAPE_ELF_DEBUG_LINE] = { ".debug_line", SHT_PROGBITS, 0, 1, 0 },
    [TAPE_ELF_RELA_DEBUG_LINE] = { ".rela.debug_line", SHT_RELA, SHF_INFO_LINK, 8, 24 },
    [TAPE_ELF_DEBUG_ADDR] = { ".debug_addr", SHT_PROGBITS, 0, 1, 0 },
    [TAPE_ELF_RELA_DEBUG_ADDR] = { ".rela.debug_addr", SHT_RELA, SHF_INFO_LINK, 8, 24 },
#endif
    [TAPE_ELF_TDATA] = { ".tdata", SHT_PROGBITS, SHF_ALLOC | SHF_WRITE | SHF_TLS, 16, 0 },
    [TAPE_ELF_TBSS] = { ".tbss", SHT_NOBITS, SHF_ALLOC | SHF_WRITE | SHF_TLS, 16, 0 },
    [TAPE_ELF_NOTE_PROPERTY] = { ".note.gnu.property", SHT_NOTE, SHF_ALLOC, 8, 0 },
    [TAPE_ELF_PATCH] = { "__patchable_function_entries", SHT_PROGBITS, SHF_ALLOC | SHF_WRITE | SHF_LINK_ORDER, 8, 0 },
    [TAPE_ELF_RELA_PATCH] = { ".rela__patchable_function_entries", SHT_RELA, SHF_INFO_LINK, 8, 24 },
};

// A generator section's place in the file.
// (The named sections' places are the unit's own, tape_object_finish's; past them a common symbol's, whose index the
// symbols' fix-up after the loop writes.)
static const uint8_t tape_elf_of_section[BUSTER_TAPE_SECTION_COMMON + 1] = {
    [TAPE_SECTION_UNDEFINED] = TAPE_ELF_NULL,
    [TAPE_SECTION_TEXT] = TAPE_ELF_TEXT,
    [TAPE_SECTION_RODATA] = TAPE_ELF_RODATA,
    [TAPE_SECTION_STRINGS] = TAPE_ELF_STRINGS,
    [TAPE_SECTION_DATA] = TAPE_ELF_DATA,
    [TAPE_SECTION_RELRO] = TAPE_ELF_RELRO,
    [TAPE_SECTION_BSS] = TAPE_ELF_BSS,
    [TAPE_SECTION_TDATA] = TAPE_ELF_TDATA,
    [TAPE_SECTION_TBSS] = TAPE_ELF_TBSS,
    [BUSTER_TAPE_SECTION_COMMON] = TAPE_ELF_NULL,
};

static const uint8_t tape_elf_rela_of_section[TAPE_SECTION_COUNT] = {
    [TAPE_SECTION_TEXT] = TAPE_ELF_RELA_TEXT,
    [TAPE_SECTION_RODATA] = TAPE_ELF_RELA_RODATA,
    [TAPE_SECTION_DATA] = TAPE_ELF_RELA_DATA,
    [TAPE_SECTION_RELRO] = TAPE_ELF_RELA_RELRO,
};

// The CIE every function's FDE names: the return address at cfa-8, the CFA rsp+8 on entry; pointers pc-relative, 4 bytes.
static const uint8_t tape_elf_cie[24] = {
    0x14, 0, 0, 0, 0, 0, 0, 0, 1, 'z', 'R', 0, 1, 0x78, 16, 1, 0x1b, 0x0c, 7, 8, 0x90, 1, 0, 0,
};

// A function with homes (#3820): after their pushes (an advance past them) each register's slot, rbx's at cfa - 24 and
// r12's to r15's below it (DW_CFA_offset, the CIE's factor -8). Four or five of them take an FDE of 40 bytes.
#define BUSTER_TAPE_FDE_HOMES_BYTES 40u
// Pre-baked 64-byte FDE templates indexed by homes (0..5): emitted with one 512-bit store + 2 dword patches (#4597).
static const uint8_t tape_elf_fde_templates[6][64] __attribute__((aligned(64))) = {
    [0] = { 28, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x41, 0x0e, 16, 0x86, 2, 0x43, 0x0d, 6, 0 },
    [1] = { 28, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x41, 0x0e, 16, 0x86, 2, 0x43, 0x0d, 6, 0x41, 0x83, 3 },
    [2] = { 28, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x41, 0x0e, 16, 0x86, 2, 0x43, 0x0d, 6, 0x43, 0x83, 3, 0x8c, 4 },
    [3] = { 28, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x41, 0x0e, 16, 0x86, 2, 0x43, 0x0d, 6, 0x45, 0x83, 3, 0x8c, 4, 0x8d, 5 },
    [4] = { 36, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x41, 0x0e, 16, 0x86, 2, 0x43, 0x0d, 6, 0x47, 0x83, 3, 0x8c, 4, 0x8d, 5, 0x8e, 6 },
    [5] = { 36, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x41, 0x0e, 16, 0x86, 2, 0x43, 0x0d, 6, 0x49, 0x83, 3, 0x8c, 4, 0x8d, 5, 0x8e, 6, 0x8f, 7 },
};

// The bytes of each template's rows (homes 0..5), and of the pushes of the homes' registers its last advance passes.
static const uint8_t tape_elf_fde_prologue_bytes[6] = { 8, 11, 13, 15, 17, 19 };
static const uint8_t tape_elf_fde_push_bytes[6] = { 0, 1, 3, 5, 7, 9 };

// An epilogue's rows take at most an advance of 5 bytes, DW_CFA_remember_state, DW_CFA_def_cfa rsp+8, DW_CFA_restore rbp,
// an advance of one byte and DW_CFA_restore_state (#4734).
#define BUSTER_TAPE_FDE_RETURN_BYTES 12u

// DW_CFA_advance_loc in its shortest form (the CIE's code alignment factor is 1) at `p`, and where it ends.
static inline uint8_t* tape_elf_fde_advance(uint8_t* p, uint32_t delta)
{
    uint8_t* end = p + 1u;
    if (delta < 64u)
    {
        p[0] = (uint8_t)(0x40u | delta);
    }
    else if (delta < 256u)
    {
        p[0] = 0x02;
        p[1] = (uint8_t)delta;
        end = p + 2u;
    }
    else if (delta < 65536u)
    {
        p[0] = 0x03;
        const uint16_t wide = (uint16_t)delta;
        memcpy(p + 1u, &wide, 2u);
        end = p + 3u;
    }
    else
    {
        p[0] = 0x04;
        memcpy(p + 1u, &delta, 4u);
        end = p + 5u;
    }
    return end;
}

// A function's epilogues' rows after its prologue's (#4734): from the end of each `leave` the CFA is rsp+8 and rbp the
// caller's, for its `ret` (or a musttail call's jump). One that isn't the function's last bytes is bracketed by
// DW_CFA_remember_state and DW_CFA_restore_state, so the code after it is described by the prologue's rows again, as
// clang's are. `location` is where the prologue's rows end, from the function's start. Where the rows end.
static uint8_t* tape_elf_fde_returns(uint8_t* p, const uint64_t* returns, uint32_t count, uint32_t start, uint32_t length, uint32_t homes, uint32_t location)
{
    uint8_t* q = p;
    uint32_t here = location;
    for (uint32_t r = 0; r < count; r += 1u)
    {
        const uint32_t leave_end = (uint32_t)returns[r] - start + 4u * homes + 1u;
        const uint32_t span = (uint32_t)(returns[r] >> 32);
        const bool last = leave_end + span == length;
        q = tape_elf_fde_advance(q, leave_end - here);
        q[0] = 0x0a;
        q[1] = 0x0c;
        q[2] = 7;
        q[3] = 8;
        q[4] = 0xc6;
        q[5] = (uint8_t)(0x40u | span);
        q[6] = 0x0b;
        // (The last's needs no state to come back to: its rows are the four after the remember, moved over it.)
        uint32_t moved;
        memcpy(&moved, q + (uint32_t)last, 4u);
        memcpy(q, &moved, 4u);
        q += 7u - 3u * (uint32_t)last;
        here = leave_end + span * (uint32_t)!last;
    }
    return q;
}

// A preserve_most function's FDE (#4252): its homes' template, then DW_CFA_advance_loc1 to where its prologue's stores
// end (TapePreserved.end) and a DW_CFA_offset of each register it saves at its slot (rbp + slot is cfa - 16 + slot),
// padded with DW_CFA_nop to 8 bytes: 56 at most (five homes' 36 bytes of rules, 2 of the advance, 16 of eight
// registers').
#define BUSTER_TAPE_FDE_PRESERVED_BYTES 56u
static const uint8_t tape_elf_preserve_dwarf[8] = { 0, 2, 1, 4, 5, 8, 9, 10 }; // rax, rcx, rdx, rsi, rdi, r8, r9, r10

// Every FDE of a unit with preserve_most's functions or functions in named sections (#4252), from `eh_frame`'s first
// after the CIE, each at its function's size, with each function's first advance past what is before its push rbp
// (TapeCompiled.entry_bytes) as the plain loop's pass makes it, and a moved function's start its section's symbol
// (`number` the symbols' places in the file) and its place there; a section-split function's its own section and
// symbol (`text_split`, #4251). Cold: no other unit runs it. The end, from the section's start.
static __attribute__((noinline, cold)) uint32_t tape_elf_fde_rare(const TapeCompiled* compiled, uint8_t* eh_frame, Elf64_Rela* eh_relas, uint64_t text_rel_info, uint32_t function_count,
                                                                  const uint32_t* number, bool text_split)
{
    const TapeFunctionRange* const funcs = compiled->functions;
    uint32_t at = (uint32_t)sizeof(tape_elf_cie);
    uint32_t next = 0;
    uint32_t moved = 0;
    for (uint32_t i = 0; i < function_count; i += 1u)
    {
        uint8_t* const fde = eh_frame + at;
        const uint32_t homes = funcs[i].homes;
        uint32_t bytes = 0;   // the FDE's padded size, from where its rows end below
        memcpy(fde, tape_elf_fde_templates[homes], 64);
        const uint32_t cie_pointer = at + 4u;
        const uint32_t flen = funcs[i].length;
        memcpy(fde + 4u, &cie_pointer, 4u);
        memcpy(fde + 12u, &flen, 4u);
        if (compiled->entry_bytes != 0)
        {
            fde[17] = (uint8_t)(0x40u | (1u + compiled->entry_bytes));
        }
        uint32_t end = 17u + tape_elf_fde_prologue_bytes[homes];
        uint32_t location = compiled->entry_bytes + 4u + tape_elf_fde_push_bytes[homes];
        bool naked = false;
        if (next < compiled->preserved_count && compiled->preserved[next].function == i && compiled->preserved[next].naked != 0)
        {
            // A naked function's (#4252): clang's has no rule, its CFA the CIE's rsp + 8 throughout: no prologue's rules
            // and no epilogue's rows (DW_CFA_nop's to the FDE's end).
            end = 17u;
            naked = true;
            next += 1u;
        }
        else if (next < compiled->preserved_count && compiled->preserved[next].function == i)
        {
            const TapePreserved* const preserved = compiled->preserved + next;
            // Where the template's rules end, and the place they speak of: past push rbp, mov rbp, rsp and the homes'
            // pushes (1 byte rbx's, 2 each other's).
            uint32_t rule = homes == 0u ? 25u : 26u + 2u * homes;
            const uint32_t place = compiled->entry_bytes + 4u + (homes == 0u ? 0u : 2u * homes - 1u);
            fde[rule] = 0x02;
            fde[rule + 1u] = (uint8_t)(preserved->end - place);
            rule += 2u;
            int32_t slot = preserved->slot;
            for (uint32_t r = 0; r < 8u; r += 1u)
            {
                if (((preserved->mask >> r) & 1u) != 0)
                {
                    fde[rule] = (uint8_t)(0x80u | tape_elf_preserve_dwarf[r]);
                    fde[rule + 1u] = (uint8_t)((16 - slot) / 8);
                    rule += 2u;
                    slot += 8;
                }
            }
            end = rule;
            location = preserved->end;
            next += 1u;
        }
        if (funcs[i].return_count != 0 && !naked)
        {
            // Its epilogues' rows after the prologue's (and the preserved registers'), as the plain loop's are (#4734).
            uint8_t* p = tape_elf_fde_returns(fde + end, compiled->returns + funcs[i].returns, funcs[i].return_count, funcs[i].start, flen, homes, location);
            end = (uint32_t)(p - fde);
        }
        bytes = (end + 7u) & ~7u;
        memset(fde + end, 0, bytes - end);
        const uint32_t length = bytes - 4u;
        memcpy(fde, &length, 4u);
        eh_relas[i].r_offset = at + 8u;
        eh_relas[i].r_info = text_rel_info;
        eh_relas[i].r_addend = funcs[i].start;
        if (moved < compiled->moved_count && compiled->moved[moved].function == i)
        {
            const TapeMoved* const record = compiled->moved + moved;
            eh_relas[i].r_info = ELF64_R_INFO((uint64_t)number[compiled->section_syms[record->section]], R_X86_64_PC32);
            eh_relas[i].r_addend = record->at;
            const uint32_t length = compiled->syms[funcs[i].sym].size;
            memcpy(fde + 12u, &length, 4u);
            moved += 1u;
        }
        else if (text_split)
        {
            // -ffunction-sections (#4251): the FDE names its function's own section and symbol, at its start.
            eh_relas[i].r_info = ELF64_R_INFO((uint64_t)number[funcs[i].sym], R_X86_64_PC32);
            eh_relas[i].r_addend = 0;
        }
        at += bytes;
    }
    return at;
}

// The vectors a file's layout may take: its header, its section headers with their padding, and a piece and its
// padding a section (-g's .debug_info and .debug_line are of four and of two pieces).
#if BUSTER_TAPE_DWARF
#define BUSTER_TAPE_ELF_VECTORS (2 + TAPE_ELF_SECTIONS_PATCH * 2 + 4)
#else
#define BUSTER_TAPE_ELF_VECTORS (2 + TAPE_ELF_SECTIONS_PATCH * 2)
#endif

// The file as tape_object_finish lays it out: its header, its section headers and the vectors that name every byte
// of it in order.
typedef struct TapeElfImage TapeElfImage;
struct TapeElfImage
{
    Elf64_Ehdr header;
    Elf64_Shdr headers[TAPE_ELF_SECTIONS_PATCH];
    // -fcf-protection's .note.gnu.property (#4251): one NT_GNU_PROPERTY_TYPE_0 note of GNU_PROPERTY_X86_FEATURE_1_AND.
    uint8_t note[32];
#if BUSTER_TAPE_DWARF
    char shstrtab[512];
#else
    char shstrtab[512];
#endif
    struct iovec vectors[BUSTER_TAPE_ELF_VECTORS];
    struct iovec* vector_list; // `vectors`, or a longer list of its own where the unit names sections (#4252)
    uint32_t vector_count;
    uint64_t file_size;
};

static bool tape_elf_write_all(int fd, struct iovec* vectors, uint32_t count)
{
    bool ok = true;
    uint32_t at = 0;
    while (ok && at < count)
    {
        const uint32_t batch = count - at < 512u ? count - at : 512u;
        ssize_t written = writev(fd, vectors + at, (int)batch);
        if (written < 0)
        {
            ok = errno == EINTR;
            written = 0;
        }
        // Skip what was written: whole vectors, then the start of a partial one.
        while (written > 0 && at < count)
        {
            if ((size_t)written >= vectors[at].iov_len)
            {
                written -= (ssize_t)vectors[at].iov_len;
                at += 1;
            }
            else
            {
                vectors[at].iov_base = (uint8_t*)vectors[at].iov_base + written;
                vectors[at].iov_len -= (size_t)written;
                written = 0;
            }
        }
        while (at < count && vectors[at].iov_len == 0)
        {
            at += 1;
        }
    }
    return ok;
}

#define BUSTER_TAPE_ALIAS_TYPE_WEAKREF 1u

// The name of a symbol as the object spells it: an asm label's or a local static's, else its identifier's.
static const char* tape_object_symbol_name(const TapeCompiled* compiled, const TapeObjSym* sym)
{
    return sym->name != 0 ? (const char*)compiled->names + sym->name : sym->ident != 0 ? tape_ident_text(compiled->identifiers, sym->ident) : "";
}

static bool tape_object_is_weakref(const TapeCompiled* compiled, uint32_t sym)
{
    bool found = false;
    for (uint32_t i = 0; i < compiled->alias_count; i += 1)
    {
        found = found || (compiled->aliases[i].type == BUSTER_TAPE_ALIAS_TYPE_WEAKREF && compiled->aliases[i].offset == sym);
    }
    return found;
}

// The weakrefs' symbols (#4245, tape_cc_weakref), before the tentative objects are placed: each one the unit referred
// to stands for the symbol of its name, which is, as clang's object has it, the one the unit defines under that name;
// else an undefined one the unit refers to by a declaration of its own (bound globally: clang's weak binding is only
// for a name that nothing but weakrefs refer to); else the first weakref of that name, written as a weak undefined
// symbol. The answer maps each weakref's symbol to the one it stands for (0: itself), and a weakref that stands for
// another is taken out of the symbol table (its referenced mark cleared): its relocations name the other's. A weakref
// of a function that stands for an object, or the other way, leaves, as clang's alias of one does.
static __attribute__((noinline, cold)) uint32_t* tape_object_weakrefs(TapeCompiled* compiled)
{
    TapeObjSym* const syms = compiled->syms;
    const uint32_t sym_count = compiled->sym_count;
    uint32_t* const forward = (uint32_t*)tape_arena_bump(compiled->arena, (uint64_t)sym_count * sizeof(uint32_t), 64u);
    if (forward == NULL)
    {
        compiled->bail = "the object's tables don't fit";
    }
    else
    {
        memset(forward, 0, (size_t)sym_count * sizeof(uint32_t));
        for (uint32_t i = 0; i < compiled->alias_count && compiled->bail == NULL; i += 1)
        {
            const TapeReloc entry = compiled->aliases[i];
            TapeObjSym* const weakref = syms + entry.offset;
            if (entry.type == BUSTER_TAPE_ALIAS_TYPE_WEAKREF && (weakref->flags & BUSTER_TAPE_SYM_REFERENCED) != 0)
            {
                const char* const wanted = (const char*)compiled->names + (uint32_t)entry.addend;
                uint32_t defined = 0;
                uint32_t direct = 0;
                uint32_t first = 0;
                for (uint32_t k = 1; k < sym_count; k += 1)
                {
                    const TapeObjSym* const sym = syms + k;
                    const bool named = (sym->flags & BUSTER_TAPE_SYM_SECTION) == 0 && strcmp(tape_object_symbol_name(compiled, sym), wanted) == 0;
                    if (named && defined == 0 && (sym->flags & BUSTER_TAPE_SYM_DEFINED) != 0 && k != entry.offset)
                    {
                        defined = k;
                    }
                    else if (named && (sym->flags & BUSTER_TAPE_SYM_REFERENCED) != 0 && (sym->flags & BUSTER_TAPE_SYM_DEFINED) == 0)
                    {
                        const bool other = tape_object_is_weakref(compiled, k);
                        direct = direct == 0 && !other ? k : direct;
                        first = first == 0 && other ? k : first;
                    }
                }
                const uint32_t target = defined != 0 ? defined : direct != 0 ? direct : first != entry.offset ? first : 0u;
                if (target != 0 && (((syms[target].flags ^ weakref->flags) & BUSTER_TAPE_SYM_FUNCTION) != 0 || syms[target].tls != 0))
                {
                    compiled->bail = "a weakref of a function by an object, or of an object by a function, or of a thread-local";
                }
                else if (target != 0)
                {
                    forward[entry.offset] = target;
                    weakref->flags = (uint8_t)(weakref->flags & ~BUSTER_TAPE_SYM_REFERENCED);
                }
            }
        }
        // A call through a weakref that stands for a static function the unit defines is a direct call: resolved in
        // place, with no relocation, as clang's (and as an assembler resolves the -S text's call of a local symbol).
        TapeReloc* const relocs = compiled->relocs[TAPE_SECTION_TEXT];
        uint8_t* const text = compiled->sections[TAPE_SECTION_TEXT].bytes;
        const uint32_t count = compiled->reloc_counts[TAPE_SECTION_TEXT];
        uint32_t kept = 0;
        for (uint32_t i = 0; i < count && compiled->bail == NULL; i += 1)
        {
            const TapeReloc reloc = relocs[i];
            const uint32_t target = forward[reloc.sym];
            const uint8_t local = BUSTER_TAPE_SYM_DEFINED | BUSTER_TAPE_SYM_STATIC | BUSTER_TAPE_SYM_FUNCTION;
            if (target != 0 && reloc.type == R_X86_64_PLT32 && (syms[target].flags & local) == local && syms[target].section == TAPE_SECTION_TEXT)
            {
                const int32_t rel = (int32_t)((int64_t)syms[target].value + reloc.addend - (int64_t)reloc.offset);
                memcpy(text + reloc.offset, &rel, 4);
            }
            else
            {
                relocs[kept] = reloc;
                kept += 1;
            }
        }
        compiled->reloc_counts[TAPE_SECTION_TEXT] = kept;
    }
    return forward;
}

// An asm label on the symbol: counted, and listed while the list has room (tape_cc_labels).
static inline void tape_object_label_record(TapeCompiled* compiled, uint32_t sym)
{
    if (compiled->labels < BUSTER_TAPE_LABELED_MAX)
    {
        compiled->labeled[compiled->labels] = sym;
    }
    compiled->labels += 1u;
}

// Of two symbols one name spells (tape_cc_labels), the one the object keeps: the defined one, else a tentative
// object, else the first. 0 where the two can't be one symbol: two definitions (clang's error), two tentative objects
// of different sizes or alignments (clang's has the first's), a function and an object (clang reads the function's
// bytes through the object's name), thread-local storage on one alone, linkage the kept one's doesn't cover (an
// internal symbol kept for an external declaration is clang's local symbol; the other way the path leaves), binding
// or visibility that differs, or an alias's name.
static uint32_t tape_object_label_keeper(const TapeCompiled* compiled, uint32_t a, uint32_t b)
{
    const TapeObjSym* const sa = compiled->syms + a;
    const TapeObjSym* const sb = compiled->syms + b;
    const uint8_t tentative_a = (uint8_t)((sa->flags & (BUSTER_TAPE_SYM_TENTATIVE | BUSTER_TAPE_SYM_DEFINED)) == BUSTER_TAPE_SYM_TENTATIVE);
    const uint8_t tentative_b = (uint8_t)((sb->flags & (BUSTER_TAPE_SYM_TENTATIVE | BUSTER_TAPE_SYM_DEFINED)) == BUSTER_TAPE_SYM_TENTATIVE);
    const bool defined_a = (sa->flags & BUSTER_TAPE_SYM_DEFINED) != 0;
    const bool defined_b = (sb->flags & BUSTER_TAPE_SYM_DEFINED) != 0;
    const uint32_t first = a < b ? a : b;
    const uint32_t kept = defined_b ? b : defined_a ? a : tentative_b > tentative_a ? b : tentative_a > tentative_b ? a : first;
    const TapeObjSym* const keep = compiled->syms + kept;
    const TapeObjSym* const other = compiled->syms + (kept == a ? b : a);
    bool aliased = false;
    for (uint32_t i = 0; i < compiled->alias_count; i += 1)
    {
        aliased = aliased || compiled->aliases[i].offset == a || compiled->aliases[i].offset == b;
    }
    const bool unequal = (tentative_a & tentative_b) != 0 && (sa->size != sb->size || sa->align != sb->align);
    const bool apart = (defined_a && defined_b) || unequal || ((sa->flags ^ sb->flags) & (BUSTER_TAPE_SYM_FUNCTION | BUSTER_TAPE_SYM_WEAK | BUSTER_TAPE_SYM_HIDDEN)) != 0 ||
                       ((sa->extra_flags ^ sb->extra_flags) & BUSTER_TAPE_SYM_PROTECTED) != 0 || sa->tls != sb->tls ||
                       ((other->flags & BUSTER_TAPE_SYM_STATIC) != 0 && (keep->flags & BUSTER_TAPE_SYM_STATIC) == 0) ||
                       ((keep->flags & BUSTER_TAPE_SYM_STATIC) != 0 && !(defined_a || defined_b)) || aliased;
    return apart ? 0u : kept;
}

// A call from .text of a static function that isn't .text's: one in a named section (#4252, tape_cc_function_move) is a
// relocation against its symbol; one never defined is the unit's error.
static __attribute__((noinline, cold)) void tape_object_fixup_elsewhere(TapeCompiled* compiled, const TapeReloc* fixup)
{
    const TapeObjSym* const sym = compiled->syms + fixup->sym;
    if ((sym->flags & BUSTER_TAPE_SYM_DEFINED) != 0 && sym->section >= TAPE_SECTION_COUNT && sym->section < TAPE_SECTION_COUNT + compiled->extra_count &&
        compiled->extras[sym->section - TAPE_SECTION_COUNT].objects == BUSTER_TAPE_EXTRA_CODE)
    {
        tape_object_reloc(compiled, TAPE_SECTION_TEXT, fixup->offset, fixup->sym, -4, R_X86_64_PLT32);
        // (The field holds nothing then, as an assembler's.)
        memset(compiled->sections[TAPE_SECTION_TEXT].bytes + fixup->offset, 0, 4);
    }
    else
    {
        compiled->bail = "a static function is used but never defined";
    }
}

// The unit's end where functions went to named sections (#4252, tape_cc_function_move): a PC-relative reference in a
// code section to a static function of that section is resolved in place and its relocation dropped, as an
// assembler resolves a local symbol's in its own section (the -S text the path prints assembles to these bytes).
static __attribute__((noinline, cold)) void tape_object_resolve_moved(TapeCompiled* compiled)
{
    for (uint32_t section = TAPE_SECTION_COUNT; section < TAPE_SECTION_COUNT + compiled->extra_count; section += 1)
    {
        if (compiled->extras[section - TAPE_SECTION_COUNT].objects == BUSTER_TAPE_EXTRA_CODE)
        {
            TapeReloc* const relocs = compiled->relocs[section];
            uint32_t kept = 0;
            for (uint32_t i = 0; i < compiled->reloc_counts[section]; i += 1)
            {
                const TapeReloc reloc = relocs[i];
                const TapeObjSym* const sym = compiled->syms + reloc.sym;
                const bool local = (sym->flags & (BUSTER_TAPE_SYM_STATIC | BUSTER_TAPE_SYM_DEFINED | BUSTER_TAPE_SYM_SECTION)) == (BUSTER_TAPE_SYM_STATIC | BUSTER_TAPE_SYM_DEFINED) &&
                                   sym->section == section && (reloc.type == R_X86_64_PC32 || reloc.type == R_X86_64_PLT32);
                if (local)
                {
                    const int32_t field = (int32_t)((int64_t)sym->value + reloc.addend - (int64_t)reloc.offset);
                    memcpy(compiled->sections[section].bytes + reloc.offset, &field, 4);
                }
                else
                {
                    relocs[kept] = reloc;
                    kept += 1;
                }
            }
            compiled->reloc_counts[section] = kept;
        }
    }
}

// -ffunction-sections and -fdata-sections (#4251), split at the unit's end: the generator wrote one .text and one
// of each data section, so the split slices each function range and each named object's bytes out of its generator
// section into a section of its own (.text.<name>, .data.<name>, .bss.<name>, .rodata.<name>,
// .data.rel.ro.<name>), partitions that section's relocations by the range each patches, and leaves the bytes no
// named object owns (padding, the constant pool, .bss holes) compacted in the section they were written in, as
// the file's section a relocation names by its section symbol and an offset still reaches them. A symbol's
// relocation keeps its addend (its place from the symbol, whose own place is now its section's start), and a
// relocation by a section symbol is retargeted at the symbol whose range holds its addend, or remapped into the
// compacted remainder. Calls of static functions, resolved in place as fixups while .text was one section, become
// PC32 relocations against the callee's symbol, which a link places a section at a time under --gc-sections.
// Shapes the split can't make -- debug information (whose addresses name .text and its objects by their places),
// a thread-local object under -fdata-sections, a weakref's resolved-in-place call, a wide relocation (its index
// into a generator section's relocations moves) -- bail, and the unit leaves for the full pipeline.
typedef struct TapeSplitRange TapeSplitRange;
struct TapeSplitRange
{
    uint64_t start;            // its place in the generator section, before the split
    uint64_t size;
    uint64_t moved;            // an unnamed range's place in the compacted section after the split
    uint32_t sym;              // a named range's owning symbol
    uint32_t section;          // a named range's split section (its index in TapeSplitPlan.sections)
};

typedef struct TapeSplitSection TapeSplitSection;
struct TapeSplitSection
{
    char* name;                // ".text.<name>" and the like, in the arena
    char* rela_name;           // ".rela" and the name, or NULL where it has no relocations
    const uint8_t* bytes;      // NULL for a NOBITS section
    uint64_t size;
    uint64_t gen_start;        // its bytes' place in its generator section, before the split
    uint32_t gen;              // its generator section (TapeSection)
    uint32_t type;             // SHT_PROGBITS or SHT_NOBITS
    uint32_t flags;            // SHF_*
    uint32_t align;
    TapeReloc* relocs;         // its relocations, offsets from its own start
    uint32_t reloc_count;
    uint32_t reloc_room;
    Elf64_Rela* out_relas;     // its relocations as the file has them
    uint64_t rela_offset;      // where those are in the file's tables
    uint32_t elf;              // its place among the file's sections
    uint32_t rela_elf;         // its relocations section's place, or 0 where it has none
};

typedef struct TapeSplitPlan TapeSplitPlan;
struct TapeSplitPlan
{
    TapeSplitSection* sections;
    uint32_t section_count;
    uint32_t* sym_elf;         // each symbol's split section's place in the file, or 0 for its generator section's
    TapeSplitRange* named[TAPE_SECTION_COUNT];
    uint32_t named_count[TAPE_SECTION_COUNT];
    TapeSplitRange* unnamed[TAPE_SECTION_COUNT];
    uint32_t unnamed_count[TAPE_SECTION_COUNT];
    uint64_t gen_used[TAPE_SECTION_COUNT]; // each split generator section's size before the split
    const uint8_t* gen_bytes[TAPE_SECTION_COUNT]; // each split generator section's bytes before compaction
    bool gen_active[TAPE_SECTION_COUNT];  // each generator section the split takes
};

// The range of generator section `gen` holding offset `at`, or NULL.
static const TapeSplitRange* tape_split_find(const TapeSplitRange* ranges, uint32_t count, uint64_t at)
{
    const TapeSplitRange* found = NULL;
    for (uint32_t i = 0; found == NULL && i < count; i += 1)
    {
        found = at >= ranges[i].start && at - ranges[i].start < ranges[i].size ? ranges + i : NULL;
    }
    return found;
}

// `text` with `prefix` before it, in the arena (NULL where it doesn't fit).
static char* tape_split_name(TapeArena* arena, const char* prefix, const char* text)
{
    const uint32_t prefix_bytes = (uint32_t)strlen(prefix);
    const uint32_t text_bytes = (uint32_t)strlen(text);
    char* const name = (char*)tape_arena_bump(arena, (uint64_t)prefix_bytes + text_bytes + 1u, 1u);
    char* result = NULL;
    if (name != NULL)
    {
        memcpy(name, prefix, prefix_bytes);
        memcpy(name + prefix_bytes, text, text_bytes + 1u);
        result = name;
    }
    return result;
}

// One relocation through a split generator section's own symbol retargeted: its addend is a place in that
// section, which the split took to the symbol whose range holds it (the place from that symbol) or to its moved
// place in the compacted remainder. False (with compiled->bail set) where it names no place the split kept.
static bool tape_split_retarget(TapeCompiled* compiled, TapeSplitPlan* plan, TapeReloc* reloc)
{
    bool ok = true;
    const TapeObjSym* const sym = compiled->syms + reloc->sym;
    const uint32_t gen = sym->section;
    if ((sym->flags & BUSTER_TAPE_SYM_SECTION) != 0 && gen < TAPE_SECTION_COUNT && plan->gen_active[gen])
    {
        const uint64_t at = (uint64_t)(uint32_t)reloc->addend;
        const TapeSplitRange* const range = tape_split_find(plan->named[gen], plan->named_count[gen], at);
        const TapeSplitRange* const rest = range == NULL ? tape_split_find(plan->unnamed[gen], plan->unnamed_count[gen], at) : NULL;
        if (range != NULL)
        {
            reloc->sym = range->sym;
            reloc->addend = (int32_t)(at - range->start);
        }
        else if (rest != NULL)
        {
            reloc->addend = (int32_t)(rest->moved + (at - rest->start));
        }
        else if (at == plan->gen_used[gen])
        {
            reloc->addend = (int32_t)compiled->sections[gen].used;
        }
        else
        {
            compiled->bail = "a relocation by a split section's symbol outside its ranges";
            ok = false;
        }
    }
    return ok;
}

// The split of `compiled`'s sections into `plan`, its sections taking the file's places from `section_count` on:
// false with compiled->bail set where the split can't make the object. Runs after tentative objects are placed
// and aliases resolved, before the symbol table is numbered, so the numbering reads each symbol's split place
// and its place from its split section's start.
static bool tape_object_split(TapeCompiled* compiled, TapeSplitPlan* plan, uint32_t* section_count)
{
    TapeArena* const arena = compiled->arena;
    TapeObjSym* const syms = compiled->syms;
    const uint32_t sym_count = compiled->sym_count;
    const bool functions = compiled->function_sections;
    const bool data = compiled->data_sections;
#if BUSTER_TAPE_DWARF
    const bool debug = compiled->debug != NULL;
#else
    const bool debug = false;
#endif
    bool ok = true;
    if (debug)
    {
        compiled->bail = "debug information with function or data sections";
        ok = false;
    }
    if (ok && data && compiled->tls)
    {
        compiled->bail = "a thread-local object with data sections";
        ok = false;
    }
    if (ok && functions && compiled->weakrefs != 0)
    {
        compiled->bail = "a weakref with function sections";
        ok = false;
    }
    if (ok && compiled->wide_reloc_count != 0)
    {
        compiled->bail = "a wide relocation with function or data sections";
        ok = false;
    }
    plan->sym_elf = ok ? (uint32_t*)tape_arena_bump(arena, (uint64_t)sym_count * sizeof(uint32_t), 64u) : NULL;
    ok = ok && plan->sym_elf != NULL;
    if (!ok)
    {
        compiled->bail = "the object's tables don't fit";
    }
    // Each generator section the split takes: its named ranges (a function a range, an object the range its
    // allocation took), then the complement, compacted to the section's start with each range 16-byte aligned
    // as the pool's constants ask.
    static const struct
    {
        uint32_t gen;
        const char* prefix;
        uint32_t type;
        uint32_t flags;
    } data_gens[] = {
        { TAPE_SECTION_RODATA, ".rodata.", SHT_PROGBITS, SHF_ALLOC },
        { TAPE_SECTION_DATA, ".data.", SHT_PROGBITS, SHF_ALLOC | SHF_WRITE },
        { TAPE_SECTION_RELRO, ".data.rel.ro.", SHT_PROGBITS, SHF_ALLOC | SHF_WRITE },
        { TAPE_SECTION_BSS, ".bss.", SHT_NOBITS, SHF_ALLOC | SHF_WRITE },
    };
    const uint32_t gen_total = (functions ? 1u : 0u) + (data ? (uint32_t)(sizeof(data_gens) / sizeof(data_gens[0])) : 0u);
    for (uint32_t gi = 0; ok && gi < gen_total; gi += 1)
    {
        const bool text_gen = functions && gi == 0;
        const uint32_t gen = text_gen ? TAPE_SECTION_TEXT : data_gens[gi - (functions ? 1u : 0u)].gen;
        const uint64_t used = compiled->sections[gen].used;
        plan->gen_used[gen] = used;
        plan->gen_bytes[gen] = compiled->sections[gen].bytes;
        plan->gen_active[gen] = true;
        const uint32_t named_cap = text_gen ? compiled->function_count : sym_count;
        TapeSplitRange* const named = (TapeSplitRange*)tape_arena_bump(arena, (uint64_t)(named_cap != 0 ? named_cap : 1u) * sizeof(TapeSplitRange), 64u);
        uint32_t named_count = 0;
        if (text_gen)
        {
            for (uint32_t i = 0; ok && i < compiled->function_count; i += 1)
            {
                const TapeFunctionRange* const fn = compiled->functions + i;
                named[named_count++] = (TapeSplitRange){ .start = fn->start, .size = fn->length, .sym = fn->sym };
            }
        }
        else
        {
            for (uint32_t i = 1; ok && i < sym_count; i += 1)
            {
                const TapeObjSym* const sym = syms + i;
                const bool own = (sym->flags & (BUSTER_TAPE_SYM_SECTION | BUSTER_TAPE_SYM_DEFINED)) == BUSTER_TAPE_SYM_DEFINED && sym->section == gen && sym->size != 0;
                bool shared = false;
                for (uint32_t k = 0; own && !shared && k < named_count; k += 1)
                {
                    shared = named[k].start == sym->value;
                }
                if (own && !shared)
                {
                    named[named_count++] = (TapeSplitRange){ .start = sym->value, .size = sym->size, .sym = i };
                }
            }
        }
        ok = ok && named != NULL;
        // Insertion sort by start (the split is cold, and the ranges mostly arrive in order).
        for (uint32_t i = 1; ok && i < named_count; i += 1)
        {
            const TapeSplitRange range = named[i];
            uint32_t k = i;
            while (k != 0 && named[k - 1u].start > range.start)
            {
                named[k] = named[k - 1u];
                k -= 1u;
            }
            named[k] = range;
        }
        for (uint32_t i = 1; ok && i < named_count; i += 1)
        {
            ok = named[i - 1u].start + named[i - 1u].size <= named[i].start;
        }
        if (!ok)
        {
            compiled->bail = "overlapping ranges with function or data sections";
        }
        TapeSplitRange* const unnamed = (TapeSplitRange*)tape_arena_bump(arena, (uint64_t)(named_count + 1u) * sizeof(TapeSplitRange), 64u);
        uint32_t unnamed_count = 0;
        uint64_t moved = 0;
        uint64_t at = 0;
        for (uint32_t i = 0; ok && i <= named_count; i += 1)
        {
            const uint64_t end = i < named_count ? named[i].start : used;
            if (end > at)
            {
                moved = (moved + 15u) & ~UINT64_C(15);
                unnamed[unnamed_count++] = (TapeSplitRange){ .start = at, .size = end - at, .moved = moved };
                moved += end - at;
            }
            at = i < named_count ? named[i].start + named[i].size : used;
        }
        ok = ok && unnamed != NULL;
        plan->named[gen] = named;
        plan->named_count[gen] = named_count;
        plan->unnamed[gen] = unnamed;
        plan->unnamed_count[gen] = unnamed_count;
        if (ok && !text_gen)
        {
            // The compacted remainder: the unnamed ranges' bytes, in order, at their moved places.
            TapeSectionBytes* const section = compiled->sections + gen;
            const uint8_t* const before = plan->gen_bytes[gen];
            if (gen != TAPE_SECTION_BSS)
            {
                uint8_t* const compacted = (uint8_t*)tape_arena_span(arena, moved != 0 ? moved : 1u);
                ok = compacted != NULL;
                if (ok)
                {
                    memset(compacted, 0, (size_t)moved);
                    for (uint32_t i = 0; i < unnamed_count; i += 1)
                    {
                        memcpy(compacted + unnamed[i].moved, before + unnamed[i].start, (size_t)unnamed[i].size);
                    }
                    section->bytes = compacted;
                }
            }
            section->used = moved;
        }
        else if (ok)
        {
            compiled->sections[gen].used = 0;
        }
        if (!ok && compiled->bail == NULL)
        {
            compiled->bail = "the object's tables don't fit";
        }
    }
    // A split section a named range, in the ranges' order: the function's, then each object's.
    const uint32_t split_cap = (functions ? compiled->function_count : 0u) + (data ? sym_count : 0u);
    plan->sections = ok ? (TapeSplitSection*)tape_arena_bump(arena, (uint64_t)(split_cap != 0 ? split_cap : 1u) * sizeof(TapeSplitSection), 64u) : NULL;
    ok = ok && plan->sections != NULL;
    if (!ok && compiled->bail == NULL)
    {
        compiled->bail = "the object's tables don't fit";
    }
    for (uint32_t gi = 0; ok && gi < gen_total; gi += 1)
    {
        const bool text_gen = functions && gi == 0;
        const uint32_t gen = text_gen ? TAPE_SECTION_TEXT : data_gens[gi - (functions ? 1u : 0u)].gen;
        for (uint32_t i = 0; ok && i < plan->named_count[gen]; i += 1)
        {
            TapeSplitRange* const range = plan->named[gen] + i;
            const TapeObjSym* const sym = syms + range->sym;
            const char* const sym_name = tape_object_symbol_name(compiled, sym);
            const char* const prefix = text_gen ? ".text." : data_gens[gi - (functions ? 1u : 0u)].prefix;
            TapeSplitSection* const section = plan->sections + plan->section_count;
            *section = (TapeSplitSection){
                .name = tape_split_name(arena, prefix, sym_name),
                .bytes = gen == TAPE_SECTION_BSS ? NULL : plan->gen_bytes[gen] + range->start,
                .size = range->size,
                .gen_start = range->start,
                .gen = gen,
                .type = text_gen ? SHT_PROGBITS : data_gens[gi - (functions ? 1u : 0u)].type,
                .flags = text_gen ? (SHF_ALLOC | SHF_EXECINSTR) : data_gens[gi - (functions ? 1u : 0u)].flags,
                .align = compiled->section_align[gen] != 0 ? compiled->section_align[gen] : 1u,
            };
            ok = section->name != NULL;
            range->section = plan->section_count;
            plan->section_count += 1u;
        }
        if (!ok)
        {
            compiled->bail = "the object's tables don't fit";
        }
    }
    // Partition each split generator section's relocations by the range each patches (its offset from that
    // range's start in its split section, from its moved place in the compacted remainder), and TEXT's fixups --
    // calls of static functions, resolved in place above -- into PC32 relocations against the callee's symbol,
    // which a link places a section at a time now that they are sections apart.
    for (uint32_t gen = TAPE_SECTION_TEXT; ok && gen < TAPE_SECTION_COUNT; gen += 1)
    {
        if (!plan->gen_active[gen])
        {
            continue;
        }
        const bool text_gen = gen == TAPE_SECTION_TEXT;
        uint32_t base_count = 0;
        for (uint32_t i = 0; ok && i < compiled->reloc_counts[gen]; i += 1)
        {
            const TapeReloc* const reloc = compiled->relocs[gen] + i;
            const TapeSplitRange* const range = tape_split_find(plan->named[gen], plan->named_count[gen], reloc->offset);
            if (range != NULL)
            {
                plan->sections[range->section].reloc_count += 1u;
            }
            else if (!text_gen && tape_split_find(plan->unnamed[gen], plan->unnamed_count[gen], reloc->offset) != NULL)
            {
                base_count += 1u;
            }
            else
            {
                compiled->bail = "a relocation outside any named range with function or data sections";
                ok = false;
            }
        }
        if (ok && text_gen)
        {
            for (uint32_t i = 0; ok && i < compiled->fixup_count; i += 1)
            {
                const TapeReloc* const fixup = compiled->fixups + i;
                const TapeSplitRange* const range = fixup->type == 0 ? tape_split_find(plan->named[gen], plan->named_count[gen], fixup->offset) : NULL;
                if (fixup->type == 0 && range == NULL)
                {
                    compiled->bail = "a call of a static function outside any function with function sections";
                    ok = false;
                }
                else if (range != NULL)
                {
                    plan->sections[range->section].reloc_count += 1u;
                }
            }
        }
        TapeReloc* const base = ok ? (TapeReloc*)tape_arena_bump(arena, (uint64_t)(base_count != 0 ? base_count : 1u) * sizeof(TapeReloc), 64u) : NULL;
        ok = ok && base != NULL;
        for (uint32_t s = 0; ok && s < plan->section_count; s += 1)
        {
            TapeSplitSection* const section = plan->sections + s;
            if (section->gen == gen && section->reloc_count != 0)
            {
                section->relocs = (TapeReloc*)tape_arena_bump(arena, (uint64_t)section->reloc_count * sizeof(TapeReloc), 64u);
                section->reloc_room = section->reloc_count;
                section->reloc_count = 0;
                ok = section->relocs != NULL;
            }
        }
        if (!ok && compiled->bail == NULL)
        {
            compiled->bail = "the object's tables don't fit";
        }
        uint32_t kept = 0;
        for (uint32_t i = 0; ok && i < compiled->reloc_counts[gen]; i += 1)
        {
            TapeReloc reloc = compiled->relocs[gen][i];
            const TapeSplitRange* const range = tape_split_find(plan->named[gen], plan->named_count[gen], reloc.offset);
            if (range != NULL)
            {
                TapeSplitSection* const section = plan->sections + range->section;
                reloc.offset -= (uint32_t)range->start;
                section->relocs[section->reloc_count++] = reloc;
            }
            else
            {
                const TapeSplitRange* const rest = tape_split_find(plan->unnamed[gen], plan->unnamed_count[gen], reloc.offset);
                reloc.offset = (uint32_t)(rest->moved + (reloc.offset - rest->start));
                base[kept++] = reloc;
            }
        }
        if (ok && text_gen)
        {
            for (uint32_t i = 0; i < compiled->fixup_count; i += 1)
            {
                const TapeReloc* const fixup = compiled->fixups + i;
                if (fixup->type == 0)
                {
                    const TapeSplitRange* const range = tape_split_find(plan->named[gen], plan->named_count[gen], fixup->offset);
                    TapeSplitSection* const section = plan->sections + range->section;
                    section->relocs[section->reloc_count++] = (TapeReloc){
                        .offset = fixup->offset - (uint32_t)range->start,
                        .sym = fixup->sym,
                        .addend = -4,
                        .type = R_X86_64_PC32,
                    };
                }
            }
        }
        if (ok)
        {
            compiled->relocs[gen] = base;
            compiled->reloc_counts[gen] = kept;
        }
    }
    // A relocation by a split section's own symbol: its addend is a place in that section, retargeted at the
    // symbol whose range holds it (its place from that symbol), or remapped into the compacted remainder.
    const uint32_t generator_count = TAPE_SECTION_COUNT + compiled->extra_count;
    for (uint32_t gen = TAPE_SECTION_TEXT; ok && gen < generator_count; gen += 1)
    {
        for (uint32_t i = 0; ok && i < compiled->reloc_counts[gen]; i += 1)
        {
            ok = tape_split_retarget(compiled, plan, compiled->relocs[gen] + i);
        }
    }
    for (uint32_t s = 0; ok && s < plan->section_count; s += 1)
    {
        TapeSplitSection* const section = plan->sections + s;
        for (uint32_t i = 0; ok && i < section->reloc_count; i += 1)
        {
            ok = tape_split_retarget(compiled, plan, section->relocs + i);
        }
    }
    // Each split section's place in the file, then its relocations' where it has any.
    for (uint32_t s = 0; ok && s < plan->section_count; s += 1)
    {
        TapeSplitSection* const section = plan->sections + s;
        section->elf = *section_count;
        *section_count += 1u;
        if (section->reloc_count != 0)
        {
            section->rela_elf = *section_count;
            *section_count += 1u;
            section->rela_name = tape_split_name(arena, ".rela", section->name);
            ok = section->rela_name != NULL;
        }
        ok = ok && *section_count <= 0xffffu;
    }
    if (!ok && compiled->bail == NULL)
    {
        compiled->bail = "the object's sections don't fit";
    }
    // Each defined symbol in a split section takes its split place, its offset from its section's start (an
    // unnamed one's, its moved place in the compacted remainder).
    for (uint32_t i = 1; ok && i < sym_count; i += 1)
    {
        TapeObjSym* const sym = syms + i;
        const uint32_t gen = sym->section;
        const bool own = (sym->flags & (BUSTER_TAPE_SYM_SECTION | BUSTER_TAPE_SYM_DEFINED)) == BUSTER_TAPE_SYM_DEFINED && gen < TAPE_SECTION_COUNT && plan->gen_active[gen];
        if (!own)
        {
            continue;
        }
        const TapeSplitRange* const range = tape_split_find(plan->named[gen], plan->named_count[gen], sym->value);
        const TapeSplitRange* const rest = range == NULL ? tape_split_find(plan->unnamed[gen], plan->unnamed_count[gen], sym->value) : NULL;
        if (range != NULL)
        {
            plan->sym_elf[i] = plan->sections[range->section].elf;
            sym->value -= range->start;
        }
        else if (rest != NULL)
        {
            sym->value = rest->moved + (sym->value - rest->start);
        }
        else if (sym->value == plan->gen_used[gen])
        {
            sym->value = compiled->sections[gen].used;
        }
        else
        {
            compiled->bail = "a symbol outside the split ranges with function or data sections";
            ok = false;
        }
    }
    return ok;
}

// The unit's end: fixups resolved, tentative objects placed, the file's tables made and its layout fixed. False
// with compiled->bail set when the object can't be made.
static bool tape_object_finish(TapeCompiled* compiled)
{
    TapeArena* const arena = compiled->arena;
    const uint32_t sym_count = compiled->sym_count;
    TapeObjSym* const syms = compiled->syms;
    if (__builtin_expect(compiled->moved_count != 0, 0))
    {
        tape_object_resolve_moved(compiled);
    }
    // Each generator section's place in the file, and its relocations': the fixed ones', then the named ones' after
    // every section a unit without them has (the thread-local ones, -fcf-protection's note and
    // -fpatchable-function-entry's table where the unit has them, #4251).
    const uint32_t generator_count = TAPE_SECTION_COUNT + compiled->extra_count;
    const bool patched = compiled->patchable_count != 0 && compiled->function_count != 0;
    const uint32_t fixed_count = patched                     ? (uint32_t)TAPE_ELF_SECTIONS_PATCH :
                                 compiled->cf_protection != 0 ? (uint32_t)TAPE_ELF_SECTIONS_NOTE :
                                 compiled->tls               ? (uint32_t)TAPE_ELF_SECTIONS_TLS :
                                                               (uint32_t)TAPE_ELF_SECTIONS;
    uint32_t section_count = fixed_count;
    uint8_t elf_of[BUSTER_TAPE_SECTION_COMMON + 1];
    uint8_t elf_rela_of[BUSTER_TAPE_SECTIONS_MAX];
    memcpy(elf_of, tape_elf_of_section, sizeof(tape_elf_of_section));
    memcpy(elf_rela_of, tape_elf_rela_of_section, sizeof(tape_elf_rela_of_section));
    for (uint32_t s = TAPE_SECTION_COUNT; s < generator_count; s += 1)
    {
        elf_of[s] = (uint8_t)section_count;
        section_count += 1;
        elf_rela_of[s] = compiled->reloc_counts[s] != 0 ? (uint8_t)section_count : 0u;
        section_count += (uint32_t)(compiled->reloc_counts[s] != 0);
    }

    // Fixups: calls of static functions.
    uint8_t* const text = compiled->sections[TAPE_SECTION_TEXT].bytes;
    for (uint32_t i = 0; i < compiled->fixup_count && compiled->bail == NULL; i += 1)
    {
        // (A dropped call, clang doesn't emit, #4590: its code isn't reached, and its displacement is any.)
        const TapeReloc* const fixup = compiled->fixups + i;
        const TapeObjSym* const sym = syms + fixup->sym;
        const bool defined = (sym->flags & BUSTER_TAPE_SYM_DEFINED) != 0 && sym->section == TAPE_SECTION_TEXT;
        const int32_t rel = (int32_t)((int64_t)sym->value - ((int64_t)fixup->offset + 4));
        memcpy(text + fixup->offset, &rel, 4);
        if (__builtin_expect((uint32_t)(fixup->type == 0) & (uint32_t)!defined, 0))
        {
            tape_object_fixup_elsewhere(compiled, fixup);
        }
    }
    if (compiled->reloc_counts[TAPE_SECTION_TDATA] != 0 && compiled->bail == NULL)
    {
        compiled->bail = "a thread-local object initialized with an address";
    }

    // An alias's or a weakref's declaration is no tentative object, whatever its declaration's caller marked: clang's
    // `static long b __attribute__((alias("a")));` is a declaration (#4245).
    for (uint32_t i = 0; i < compiled->alias_count; i += 1)
    {
        TapeObjSym* const alias = syms + compiled->aliases[i].offset;
        alias->flags = (uint8_t)(alias->flags & ~BUSTER_TAPE_SYM_TENTATIVE);
    }
    uint32_t* const weakref_forward = __builtin_expect(compiled->weakrefs != 0, 0) && compiled->bail == NULL ? tape_object_weakrefs(compiled) : NULL;

    // Initialized zeros already occupy the start of .bss. Leave the original tentative-object budget after them,
    // rounded up to the largest alignment the tape accepts. NOBITS has no backing allocation.
    TapeSectionBytes* const bss = compiled->sections + TAPE_SECTION_BSS;
    bss->capacity = BUSTER_TAPE_DATA_MAX + ((bss->used + 4095u) & ~UINT64_C(4095));
    // Tentative objects that stayed so are .bss; with -fcommon (#4251) those of external linkage are common symbols, as
    // clang makes them, but a weak one's, a thread-local one's and one in a named section (the attributes common and
    // nocommon leave the unit before this).
    const bool commons = compiled->common;
    for (uint32_t i = 1; i < sym_count; i += 1)
    {
        TapeObjSym* const sym = syms + i;
        if ((sym->flags & (BUSTER_TAPE_SYM_TENTATIVE | BUSTER_TAPE_SYM_DEFINED)) == BUSTER_TAPE_SYM_TENTATIVE)
        {
            const uint32_t align = sym->align != 0 ? sym->align : 1u;
            const bool common = commons && (sym->flags & (BUSTER_TAPE_SYM_STATIC | BUSTER_TAPE_SYM_WEAK)) == 0 && sym->tls == 0 &&
                                (sym->extra_flags & BUSTER_TAPE_SYM_NAMED_SECTION) == 0;
            sym->value = common ? align : tape_object_reserve(compiled, TAPE_SECTION_BSS, sym->size, align);
            sym->section = common ? (uint8_t)BUSTER_TAPE_SECTION_COMMON : (uint8_t)TAPE_SECTION_BSS;
            sym->flags |= BUSTER_TAPE_SYM_DEFINED;
        }
    }

    // An alias is where the symbol it names is, with its size and its kind. The name is the object's (an asm label's
    // where the symbol has one), and the symbol must be one the unit defines.
    for (uint32_t i = 0; i < compiled->alias_count; i += 1)
    {
        if (compiled->aliases[i].type != 0)
        {
            // (A weakref's, resolved above.)
        }
        else
        {
            TapeObjSym* const alias = syms + compiled->aliases[i].offset;
            const char* const wanted = (const char*)compiled->names + (uint32_t)compiled->aliases[i].addend;
            const TapeObjSym* target = NULL;
            for (uint32_t k = 1; k < sym_count && target == NULL; k += 1)
            {
                const TapeObjSym* const sym = syms + k;
                if ((sym->flags & (BUSTER_TAPE_SYM_SECTION | BUSTER_TAPE_SYM_DEFINED)) == BUSTER_TAPE_SYM_DEFINED && sym != alias)
                {
                    const char* const name = sym->name != 0 ? (const char*)compiled->names + sym->name : sym->ident != 0 ? tape_ident_text(compiled->identifiers, sym->ident) : "";
                    target = strcmp(name, wanted) == 0 ? sym : NULL;
                }
            }
            if (target == NULL || (alias->flags & BUSTER_TAPE_SYM_DEFINED) != 0 || target->section == BUSTER_TAPE_SECTION_COMMON)
            {
                compiled->bail = "an alias of a name the unit doesn't define (a common symbol's among them), or a defined name's";
            }
            else if (((target->flags ^ alias->flags) & BUSTER_TAPE_SYM_FUNCTION) != 0)
            {
                // A function's alias of an object, or an object's of a function: clang's error (#4351).
                compiled->bail = "an alias of a function by an object, or of an object by a function";
            }
            else
            {
                alias->value = target->value;
                alias->size = target->size;
                alias->section = target->section;
                alias->flags = (uint8_t)((alias->flags & ~(BUSTER_TAPE_SYM_TENTATIVE | BUSTER_TAPE_SYM_FUNCTION)) | BUSTER_TAPE_SYM_DEFINED | (target->flags & BUSTER_TAPE_SYM_FUNCTION));
            }
        }
    }

    // -ffunction-sections/-fdata-sections (#4251): the split sections a function or a named object, before the
    // symbol table is numbered from their places. A bail here leaves the unit like any other.
    TapeSplitPlan split = { 0 };
    const bool splitting = (compiled->function_sections || compiled->data_sections) && compiled->bail == NULL &&
                           tape_object_split(compiled, &split, &section_count);

    // The symbol table: the null symbol, the local ones (the sections' first), then the others; only what the unit
    // defines or uses. `number` is each symbol's place in the file. The file's image, `number`, the symbol table,
    // relocations, .eh_frame, and the string table share one contiguous span (with the string table last, to the
    // span's end): small units pack into small_base, while large units (>= 256 KB total) take a single huge-page span
    // so ELF finalization incurs 1-2 huge-page faults instead of hundreds of 4 KB faults (#4597).
#if BUSTER_TAPE_DWARF
    // (Three more: the symbols of the debug sections a relocation names.)
    const uint64_t elf_sym_bytes = ((uint64_t)sym_count + 4u) * sizeof(Elf64_Sym);
    uint32_t debug_symbols[3] = { 0, 0, 0 };
#else
    const uint64_t elf_sym_bytes = ((uint64_t)sym_count + 1u) * sizeof(Elf64_Sym);
#endif
    const uint32_t function_count = compiled->unwind_tables ? compiled->function_count : 0;
    const uint64_t image_bytes = (sizeof(TapeElfImage) + 63u) & ~UINT64_C(63);
    const uint64_t number_bytes = ((uint64_t)sym_count * 4u + 63u) & ~UINT64_C(63);
    const uint64_t sym_table_bytes = (elf_sym_bytes + 63u) & ~UINT64_C(63);
    uint64_t rela_offsets[BUSTER_TAPE_SECTIONS_MAX] = { 0 };
    uint64_t cursor = image_bytes + number_bytes + sym_table_bytes;
    for (uint32_t s = TAPE_SECTION_TEXT; s < generator_count; s += 1)
    {
        const uint32_t rcount = compiled->reloc_counts[s];
        if (rcount != 0)
        {
            rela_offsets[s] = cursor;
            cursor += ((uint64_t)rcount * sizeof(Elf64_Rela) + 63u) & ~UINT64_C(63);
        }
    }
    for (uint32_t s = 0; splitting && s < split.section_count; s += 1)
    {
        TapeSplitSection* const section = split.sections + s;
        if (section->reloc_count != 0)
        {
            section->rela_offset = cursor;
            cursor += ((uint64_t)section->reloc_count * sizeof(Elf64_Rela) + 63u) & ~UINT64_C(63);
        }
    }
    const uint64_t eh_frame_offset = cursor;
    // (An FDE is its template's bytes and padding to 8, and at most BUSTER_TAPE_FDE_RETURN_BYTES an epilogue, #4734;
    // a preserve_most function's FDE takes up to BUSTER_TAPE_FDE_PRESERVED_BYTES, #4252.)
    const uint64_t eh_frame_alloc = function_count != 0 ? ((sizeof(tape_elf_cie) + (uint64_t)function_count * (BUSTER_TAPE_FDE_HOMES_BYTES + 8u) + (uint64_t)compiled->return_count * BUSTER_TAPE_FDE_RETURN_BYTES +
                                                            (uint64_t)compiled->preserved_count * (BUSTER_TAPE_FDE_PRESERVED_BYTES - BUSTER_TAPE_FDE_HOMES_BYTES) + 64u + 63u) & ~UINT64_C(63))
                                                        : 0u;
    cursor += eh_frame_alloc;
    const uint64_t eh_relas_offset = cursor;
    const uint64_t eh_relas_alloc = function_count != 0 ? (((uint64_t)function_count * sizeof(Elf64_Rela) + 63u) & ~UINT64_C(63)) : 0u;
    cursor += eh_relas_alloc;
    const uint64_t strtab_start = cursor;
    const uint64_t strtab_est = arena->huge ? (uint64_t)sym_count * 24u + 16384u : 16384u;
    const uint64_t small_need = strtab_start + strtab_est;
    bool strtab_in_small = arena->small_base != NULL && arena->small_size - arena->small_used >= small_need + 4096u;
    const uint64_t est_total = strtab_start + (uint64_t)sym_count * 20u;
    const bool finish_huge = !strtab_in_small && arena->spans == NULL && arena->huge_way != BUSTER_TAPE_HUGE_NONE && est_total >= (arena->huge ? (UINT64_C(1) << 19) : (UINT64_C(1) << 20));
    const uint64_t span_bytes = strtab_in_small ? small_need
                                                : finish_huge ? ((strtab_start + (UINT64_C(1) << 21) + BUSTER_TAPE_HUGE_PAGE - 1u) & ~(BUSTER_TAPE_HUGE_PAGE - 1u))
                                                              : ((strtab_start + 64u + 256u + BUSTER_TAPE_PAGE - 1u) & ~(BUSTER_TAPE_PAGE - 1u));
    uint8_t* tables = strtab_in_small ? (uint8_t*)tape_arena_bump(arena, span_bytes, 64u)
                                      : finish_huge ? (uint8_t*)tape_arena_span_aligned(arena, span_bytes)
                                                    : (uint8_t*)tape_arena_span(arena, span_bytes);
    if (finish_huge && tables != NULL && !tape_huge_span(tables, span_bytes, tape_arena_huge_way(arena)))
    {
        tables = NULL;
    }
    uint32_t* const number = tables != NULL ? (uint32_t*)(tables + image_bytes) : NULL;
    Elf64_Sym* const elf_syms = tables != NULL ? (Elf64_Sym*)(tables + image_bytes + number_bytes) : NULL;
    // The string table is the last arena allocation until both symbol passes finish. Extend it by whole pages
    // as emitted names fill it, including across the local/global boundary.
    uint64_t strtab_capacity = span_bytes - strtab_start;
    char* strtab = tables != NULL ? (char*)(tables + strtab_start) : NULL;
    uint32_t elf_sym_count = 1;
    uint32_t strtab_used = 1;
    uint32_t first_global = 1;
    if (number == NULL || elf_syms == NULL || strtab == NULL)
    {
        compiled->bail = "the object's tables don't fit";
    }
    else
    {
        strtab[0] = 0;
        memset(elf_syms, 0, sizeof(Elf64_Sym));
        // The source's STT_FILE, the first local (#4738), whose name the string table's room above has (a component
        // is at most 255 bytes).
        const size_t file_length = compiled->file_name != NULL ? strlen(compiled->file_name) : 0u;
        if (file_length != 0 && file_length < 256u)
        {
            Elf64_Sym* const out = elf_syms + 1;
            memset(out, 0, sizeof(*out));
            out->st_name = 1;
            out->st_info = (uint8_t)((STB_LOCAL << 4) | STT_FILE);
            out->st_shndx = SHN_ABS;
            memcpy(strtab + 1, compiled->file_name, file_length + 1u);
            strtab_used = 1u + (uint32_t)file_length + 1u;
            elf_sym_count = 2;
        }
        for (uint32_t pass = 0; pass < 2 && compiled->bail == NULL; pass += 1)
        {
            for (uint32_t i = 1; i < sym_count; i += 1)
            {
                const TapeObjSym* const sym = syms + i;
                const bool local = (sym->flags & BUSTER_TAPE_SYM_STATIC) != 0;
                // An inline definition's body (#4850) is no symbol of the object, as clang's and the full
                // pipeline's aren't: a plain or recursive one's is also undefined by then (its references dropped
                // with its unreachable code), and an always_inline one's calls still reach its bytes by fixup.
                const bool wanted = (sym->flags & (BUSTER_TAPE_SYM_SECTION | BUSTER_TAPE_SYM_DEFINED | BUSTER_TAPE_SYM_REFERENCED)) != 0 &&
                                    !(local && (sym->flags & BUSTER_TAPE_SYM_FUNCTION) != 0 && (sym->extra_flags & BUSTER_TAPE_SYM_INLINE_BODY) != 0);
                if (wanted && local == (pass == 0))
                {
                    Elf64_Sym* const out = elf_syms + elf_sym_count;
                    memset(out, 0, sizeof(*out));
                    const bool defined = (sym->flags & BUSTER_TAPE_SYM_DEFINED) != 0;
                    uint8_t type = STT_NOTYPE;
                    if ((sym->flags & BUSTER_TAPE_SYM_SECTION) != 0)
                    {
                        type = STT_SECTION;
                    }
                    else
                    {
                        const char* name;
                        uint32_t length;
                        if (sym->name == 0 && sym->ident != 0)
                        {
                            name = tape_ident_text(compiled->identifiers, sym->ident);
                            length = tape_ident_length(compiled->identifiers, sym->ident);
                        }
                        else
                        {
                            name = (const char*)compiled->names + sym->name;
                            length = (uint32_t)strlen(name);
                        }
                        const uint64_t end = (uint64_t)strtab_used + length + 1u;
                        if (__builtin_expect(end > strtab_capacity, 0))
                        {
                            if (strtab_in_small)
                            {
                                const uint64_t grown = (end + BUSTER_TAPE_PAGE - 1u) & ~(BUSTER_TAPE_PAGE - 1u);
                                char* const moved = end <= UINT32_MAX ? (char*)tape_arena_span(arena, grown) : NULL;
                                if (moved == NULL)
                                {
                                    compiled->bail = "the object's tables don't fit";
                                    break;
                                }
                                memcpy(moved, strtab, strtab_used);
                                strtab = moved;
                                strtab_in_small = false;
                                strtab_capacity = grown < UINT32_MAX ? grown : UINT32_MAX;
                            }
                            else
                            {
                                // (The table ends at a page's boundary: the pages after it extend it.)
                                const uint64_t extra = (end - strtab_capacity + BUSTER_TAPE_PAGE - 1u) & ~(BUSTER_TAPE_PAGE - 1u);
                                if (end > UINT32_MAX || tape_arena_span(arena, extra) == NULL)
                                {
                                    compiled->bail = "the object's tables don't fit";
                                    break;
                                }
                                strtab_capacity = strtab_capacity + extra < UINT32_MAX ? strtab_capacity + extra : UINT32_MAX;
                            }
                        }
                        out->st_name = strtab_used;
                        memcpy(strtab + strtab_used, name, length + 1u);
                        strtab_used = (uint32_t)end;
                        if (defined)
                        {
                            // (An object's in .text is a label an asm template defines, c_tape_asm.c's, of no type as clang's.)
                            type = (sym->flags & BUSTER_TAPE_SYM_FUNCTION) != 0 ? STT_FUNC : sym->section == TAPE_SECTION_TEXT ? STT_NOTYPE : STT_OBJECT;
                        }
                    }
                    const uint8_t bind = local ? STB_LOCAL : ((sym->flags & BUSTER_TAPE_SYM_WEAK) != 0 ? STB_WEAK : STB_GLOBAL);
                    out->st_info = (uint8_t)((bind << 4) | type);
                    // (A local's visibility is its binding's, DEFAULT, whatever the declaration said: clang's, #4738.)
                    out->st_other = local ? STV_DEFAULT : (sym->flags & BUSTER_TAPE_SYM_HIDDEN) != 0 ? STV_HIDDEN : (sym->extra_flags & BUSTER_TAPE_SYM_PROTECTED) != 0 ? STV_PROTECTED : STV_DEFAULT;
                    out->st_shndx = defined ? (splitting && split.sym_elf[i] != 0 ? (uint16_t)split.sym_elf[i] : elf_of[sym->section]) : SHN_UNDEF;
                    out->st_value = defined ? sym->value : 0;
                    out->st_size = defined ? sym->size : 0;
                    number[i] = elf_sym_count;
                    elf_sym_count += 1;
                }
            }
            if (pass == 0)
            {
#if BUSTER_TAPE_DWARF
                // The last local symbols: .debug_abbrev's, .debug_line's and .debug_addr's.
                static const uint16_t named[3] = { TAPE_ELF_DEBUG_ABBREV, TAPE_ELF_DEBUG_LINE, TAPE_ELF_DEBUG_ADDR };
                for (uint32_t k = 0; k < 3 && compiled->debug != NULL; k += 1)
                {
                    Elf64_Sym* const out = elf_syms + elf_sym_count;
                    memset(out, 0, sizeof(*out));
                    out->st_info = (uint8_t)((STB_LOCAL << 4) | STT_SECTION);
                    out->st_shndx = named[k];
                    debug_symbols[k] = elf_sym_count;
                    elf_sym_count += 1;
                }
#endif
                first_global = elf_sym_count;
            }
        }
        if (__builtin_expect(compiled->default_visibility != 0 || compiled->common, 0) && compiled->bail == NULL)
        {
            // -fvisibility= and -fcommon (#4251), after the loop as the thread-local symbols are, which leaves the plain
            // unit's loop as it was: a definition of external linkage without a visibility of its own takes the command
            // line's (a declaration keeps the default), and a common symbol is SHN_COMMON.
            for (uint32_t i = 1; i < sym_count; i += 1)
            {
                const TapeObjSym* const sym = syms + i;
                const bool local = (sym->flags & BUSTER_TAPE_SYM_STATIC) != 0;
                const bool defined = (sym->flags & BUSTER_TAPE_SYM_DEFINED) != 0;
                if (defined && !local)
                {
                    Elf64_Sym* const out = elf_syms + number[i];
                    const uint8_t implied = (sym->flags & (BUSTER_TAPE_SYM_SECTION | BUSTER_TAPE_SYM_HIDDEN)) == 0 &&
                                                    (sym->extra_flags & (BUSTER_TAPE_SYM_VISIBLE | BUSTER_TAPE_SYM_PROTECTED)) == 0 ?
                                                compiled->default_visibility :
                                                0u;
                    out->st_other = implied == 1u ? STV_HIDDEN : implied == 2u ? STV_PROTECTED : out->st_other;
                    out->st_shndx = sym->section == BUSTER_TAPE_SECTION_COMMON ? SHN_COMMON : out->st_shndx;
                }
            }
        }
        if (compiled->tls && compiled->bail == NULL)
        {
            // Thread-local objects' symbols, defined or not, are STT_TLS.
            for (uint32_t i = 1; i < sym_count; i += 1)
            {
                if (syms[i].tls != 0 && (syms[i].flags & (BUSTER_TAPE_SYM_DEFINED | BUSTER_TAPE_SYM_REFERENCED)) != 0)
                {
                    Elf64_Sym* const out = elf_syms + number[i];
                    out->st_info = (uint8_t)((out->st_info & 0xf0u) | STT_TLS);
                }
            }
        }
        for (uint32_t i = 0; i < compiled->join_count; i += 1)
        {
            // A symbol joined to another by an asm label is that one in its relocations (tape_cc_labels).
            number[compiled->joins[2u * i]] = number[compiled->joins[2u * i + 1u]];
        }
        if (weakref_forward != NULL && compiled->bail == NULL)
        {
            // A weakref that stands for another symbol is that symbol in its relocations (tape_object_weakrefs).
            for (uint32_t i = 1; i < sym_count; i += 1)
            {
                number[i] = weakref_forward[i] != 0 ? number[weakref_forward[i]] : number[i];
            }
        }
    }

    // The relocations, as the file has them: 8-wide AVX-512 TapeReloc -> Elf64_Rela AoS packing (3 full 64B stores
    // per 8 relocs, parallel L1D symbol-number loads with zero vpgatherdd microcode, #4597).
    Elf64_Rela* relas[BUSTER_TAPE_SECTIONS_MAX] = { NULL };
    uint32_t rela_counts[BUSTER_TAPE_SECTIONS_MAX] = { 0 };
    const __m512i idx_off = _mm512_setr_epi32(0, 4, 8, 12, 16, 20, 24, 28, 0, 0, 0, 0, 0, 0, 0, 0);
    const __m512i idx_add = _mm512_setr_epi32(2, 6, 10, 14, 18, 22, 26, 30, 0, 0, 0, 0, 0, 0, 0, 0);
    const __m512i idx_typ = _mm512_setr_epi32(3, 7, 11, 15, 19, 23, 27, 31, 0, 0, 0, 0, 0, 0, 0, 0);
    const __m512i idx_info = _mm512_setr_epi32(0, 8, 1, 9, 2, 10, 3, 11, 4, 12, 5, 13, 6, 14, 7, 15);
    const __m512i p0_of = _mm512_setr_epi64(0, 8, 0, 1, 9, 0, 2, 10);
    const __m512i p0_a = _mm512_setr_epi64(0, 0, 0, 0, 0, 1, 0, 0);
    const __m512i p1_of = _mm512_setr_epi64(0, 3, 11, 0, 4, 12, 0, 5);
    const __m512i p1_a = _mm512_setr_epi64(2, 0, 0, 3, 0, 0, 4, 0);
    const __m512i p2_of = _mm512_setr_epi64(13, 0, 6, 14, 0, 7, 15, 0);
    const __m512i p2_a = _mm512_setr_epi64(0, 5, 0, 0, 6, 0, 0, 7);
    for (uint32_t s = TAPE_SECTION_TEXT; s < generator_count && compiled->bail == NULL; s += 1)
    {
        const uint32_t count = compiled->reloc_counts[s];
        if (count != 0)
        {
            Elf64_Rela* const out = (Elf64_Rela*)(tables + rela_offsets[s]);
            const TapeReloc* const in = compiled->relocs[s];
            uint32_t i = 0;
            for (; i + 8u <= count; i += 8u)
            {
                const __m512i v0 = _mm512_loadu_si512((const void*)(in + i));
                const __m512i v1 = _mm512_loadu_si512((const void*)(in + i + 4u));
                const __m512i v_off64 = _mm512_cvtepu32_epi64(_mm512_castsi512_si256(_mm512_permutex2var_epi32(v0, idx_off, v1)));
                const __m512i v_add64 = _mm512_cvtepi32_epi64(_mm512_castsi512_si256(_mm512_permutex2var_epi32(v0, idx_add, v1)));
                const __m256i v_typ32 = _mm512_castsi512_si256(_mm512_permutex2var_epi32(v0, idx_typ, v1));
                const __m256i v_num32 = _mm256_setr_epi32(
                    (int32_t)number[in[i + 0u].sym], (int32_t)number[in[i + 1u].sym],
                    (int32_t)number[in[i + 2u].sym], (int32_t)number[in[i + 3u].sym],
                    (int32_t)number[in[i + 4u].sym], (int32_t)number[in[i + 5u].sym],
                    (int32_t)number[in[i + 6u].sym], (int32_t)number[in[i + 7u].sym]);
                const __m512i v_info64 = _mm512_permutexvar_epi32(idx_info, _mm512_inserti64x4(_mm512_castsi256_si512(v_typ32), v_num32, 1));
                const __m512i out0 = _mm512_mask_permutexvar_epi64(_mm512_permutex2var_epi64(v_off64, p0_of, v_info64), 0x24u, p0_a, v_add64);
                const __m512i out1 = _mm512_mask_permutexvar_epi64(_mm512_permutex2var_epi64(v_off64, p1_of, v_info64), 0x49u, p1_a, v_add64);
                const __m512i out2 = _mm512_mask_permutexvar_epi64(_mm512_permutex2var_epi64(v_off64, p2_of, v_info64), 0x92u, p2_a, v_add64);
                uint8_t* const dst = (uint8_t*)(out + i);
                _mm512_storeu_si512((void*)dst, out0);
                _mm512_storeu_si512((void*)(dst + 64u), out1);
                _mm512_storeu_si512((void*)(dst + 128u), out2);
            }
            for (; i < count; i += 1u)
            {
                out[i].r_offset = in[i].offset;
                out[i].r_info = ELF64_R_INFO((uint64_t)number[in[i].sym], in[i].type);
                out[i].r_addend = in[i].addend;
            }
            relas[s] = out;
            rela_counts[s] = count;
        }
    }
    // The split sections' relocations, plainly (the split is cold; the generator sections' packing above is the
    // hot unit's). Their counts were reserved their places after the generator sections'.
    for (uint32_t s = 0; splitting && s < split.section_count; s += 1)
    {
        TapeSplitSection* const section = split.sections + s;
        if (section->reloc_count != 0 && tables != NULL)
        {
            Elf64_Rela* const out = (Elf64_Rela*)(tables + section->rela_offset);
            for (uint32_t i = 0; i < section->reloc_count; i += 1)
            {
                out[i].r_offset = section->relocs[i].offset;
                out[i].r_info = ELF64_R_INFO((uint64_t)number[section->relocs[i].sym], section->relocs[i].type);
                out[i].r_addend = section->relocs[i].addend;
            }
            section->out_relas = out;
        }
    }
    for (uint32_t i = 0; i < compiled->wide_reloc_count && compiled->bail == NULL; i += 1)
    {
        // A static initializer's address whose offset passes 32 bits: the relocation's addend, its low half, gets its
        // high half.
        const TapeReloc* const wide = compiled->wide_relocs + i;
        Elf64_Rela* const rela = relas[wide->sym] + wide->offset;
        rela->r_addend = (int64_t)(((uint64_t)(uint32_t)wide->addend << 32) | (uint32_t)rela->r_addend);
    }

    // .eh_frame: the CIE, an FDE a function (one 64-byte template store + 2 dword patches per function, #4597), and
    // after the prologue's rows each epilogue's (#4734).
    uint8_t* eh_frame = NULL;
    uint64_t eh_frame_size = 0;
    Elf64_Rela* eh_relas = NULL;
    if (function_count != 0 && compiled->bail == NULL)
    {
        eh_frame = tables + eh_frame_offset;
        eh_relas = (Elf64_Rela*)(tables + eh_relas_offset);
        memcpy(eh_frame, tape_elf_cie, sizeof(tape_elf_cie));
        const uint64_t text_rel_info = ELF64_R_INFO((uint64_t)number[compiled->section_syms[TAPE_SECTION_TEXT]], R_X86_64_PC32);
        // -ffunction-sections (#4251): each FDE names its function's symbol in its own section, at its start.
        const bool text_split = splitting && compiled->function_sections;
        const TapeFunctionRange* const funcs = compiled->functions;
        const uint32_t entry = compiled->entry_bytes;
        uint32_t at = (uint32_t)sizeof(tape_elf_cie);
        // (A unit with preserve_most's functions, #4252: every FDE, theirs longer. Its loop's function count is 0 here.)
        const uint32_t plain_count = __builtin_expect((compiled->preserved_count | compiled->moved_count) != 0, 0) ? 0u : function_count;
        if (plain_count != function_count)
        {
            at = tape_elf_fde_rare(compiled, eh_frame, eh_relas, text_rel_info, function_count, number, text_split);
        }
        for (uint32_t i = 0; i < plain_count; i += 1u)
        {
            uint8_t* const fde = eh_frame + at;
            const uint32_t homes = funcs[i].homes;
            const uint32_t cie_pointer = at + 4u;
            const uint32_t flen = funcs[i].length;
            _mm512_storeu_si512((void*)fde, _mm512_load_si512((const void*)tape_elf_fde_templates[homes]));
            memcpy(fde + 4u, &cie_pointer, 4u);
            memcpy(fde + 12u, &flen, 4u);
            if (__builtin_expect(entry != 0, 0))
            {
                // The first advance passes what is before push rbp too, -fcf-protection=branch's endbr64 and
                // -fpatchable-function-entry's nops (#4251). entry_bytes is under 63, which DW_CFA_advance_loc's six
                // bits hold.
                fde[17u] = (uint8_t)(0x40u | (1u + entry));
            }
            eh_relas[i].r_offset = at + 8u;
            eh_relas[i].r_info = text_split ? ELF64_R_INFO((uint64_t)number[funcs[i].sym], R_X86_64_PC32) : text_rel_info;
            eh_relas[i].r_addend = text_split ? 0 : funcs[i].start;
            uint8_t* p = fde + 17u + tape_elf_fde_prologue_bytes[homes];
            if (funcs[i].return_count != 0)
            {
                p = tape_elf_fde_returns(p, compiled->returns + funcs[i].returns, funcs[i].return_count, funcs[i].start, flen, homes, entry + 4u + tape_elf_fde_push_bytes[homes]);
            }
            // The FDE padded with DW_CFA_nop to a multiple of 8, its length what follows the length's own field.
            const uint32_t used = (uint32_t)(p - fde);
            const uint32_t bytes = (used + 7u) & ~7u;
            memset(p, 0, 8u);
            const uint32_t length = bytes - 4u;
            memcpy(fde, &length, 4u);
            at += bytes;
        }
        eh_frame_size = at;
    }

#if BUSTER_TAPE_DWARF
    // -g's relocations: .debug_info's three offsets into other sections and its thread-local objects' offsets in the
    // thread's block (each its own symbol's), the line sequence's start, and each address. An object's address is its
    // section's symbol and its place there (a tentative one was placed above), so that it is this unit's definition
    // wherever a linker finds the name's.
    const TapeDebugSections* const debug = compiled->bail == NULL ? compiled->debug : NULL;
    Elf64_Rela* debug_info_relas = NULL;
    Elf64_Rela* debug_line_relas = NULL;
    Elf64_Rela* debug_addr_relas = NULL;
    if (debug != NULL)
    {
        debug_info_relas = (Elf64_Rela*)tape_arena_span(arena, (3u + (uint64_t)debug->thread_count) * sizeof(Elf64_Rela));
        debug_line_relas = (Elf64_Rela*)tape_arena_span(arena, sizeof(Elf64_Rela));
        debug_addr_relas = (Elf64_Rela*)tape_arena_span(arena, ((uint64_t)debug->address_count + 1u) * sizeof(Elf64_Rela));
        if (debug_info_relas == NULL || debug_line_relas == NULL || debug_addr_relas == NULL || number == NULL)
        {
            compiled->bail = "the object's tables don't fit";
        }
        else
        {
            debug_info_relas[0] = (Elf64_Rela){ .r_offset = 8, .r_info = ELF64_R_INFO((uint64_t)debug_symbols[0], R_X86_64_32), .r_addend = 0 };
            debug_info_relas[1] = (Elf64_Rela){ .r_offset = debug->info_statements, .r_info = ELF64_R_INFO((uint64_t)debug_symbols[1], R_X86_64_32), .r_addend = 0 };
            debug_info_relas[2] = (Elf64_Rela){ .r_offset = debug->info_addresses, .r_info = ELF64_R_INFO((uint64_t)debug_symbols[2], R_X86_64_32), .r_addend = 8 };
            for (uint32_t i = 0; i < debug->thread_count; i += 1)
            {
                const TapeReloc* const in = debug->thread_relocs + i;
                debug_info_relas[3u + i] = (Elf64_Rela){ .r_offset = (uint64_t)debug->info_sizes[0] + debug->info_sizes[1] + in->offset, .r_info = ELF64_R_INFO((uint64_t)number[in->sym], in->type), .r_addend = in->addend };
            }
            debug_line_relas[0] = (Elf64_Rela){ .r_offset = debug->line_address, .r_info = ELF64_R_INFO((uint64_t)number[compiled->section_syms[TAPE_SECTION_TEXT]], R_X86_64_64), .r_addend = 0 };
            for (uint32_t i = 0; i < debug->address_count; i += 1)
            {
                const TapeDebugAddress* const in = debug->address_relocs + i;
                const TapeObjSym* const sym = syms + in->sym;
                const bool own = (sym->flags & BUSTER_TAPE_SYM_SECTION) != 0 || (sym->flags & BUSTER_TAPE_SYM_DEFINED) == 0 || sym->section >= TAPE_SECTION_TDATA;
                debug_addr_relas[i].r_offset = 8u + (uint64_t)i * 8u;
                debug_addr_relas[i].r_info = ELF64_R_INFO((uint64_t)number[own ? in->sym : compiled->section_syms[sym->section]], R_X86_64_64);
                debug_addr_relas[i].r_addend = own ? (int64_t)in->offset : (int64_t)sym->value + in->offset;
            }
        }
    }
#endif

    // A unit that names sections has more of them than the image's tables hold: tables of its own then, and each named
    // section's record as the fixed ones have theirs.
    TapeElfSection named[BUSTER_TAPE_EXTRA_SECTIONS * 2u];
    // A split unit's named sections are its split ones (#4251), past the fixed ones and the named ones a unit
    // names itself: their records take a table of the file's own size then.
    TapeElfSection* named_secs = named;
    Elf64_Shdr* named_headers = NULL;
    char* named_shstrtab = NULL;
    struct iovec* named_vectors = NULL;
    uint64_t name_bytes = sizeof(((TapeElfImage*)NULL)->shstrtab);
    if ((compiled->extra_count != 0 || (splitting && split.section_count != 0)) && compiled->bail == NULL)
    {
        if (splitting && split.section_count != 0)
        {
            named_secs = (TapeElfSection*)tape_arena_bump(arena, (uint64_t)(section_count - fixed_count) * sizeof(TapeElfSection), 64u);
            name_bytes += 16384u;
            for (uint32_t s = 0; named_secs != NULL && s < split.section_count; s += 1)
            {
                const TapeSplitSection* const section = split.sections + s;
                named_secs[section->elf - fixed_count] = (TapeElfSection){ section->name, section->type, section->flags, section->align, 0 };
                if (section->rela_elf != 0)
                {
                    named_secs[section->rela_elf - fixed_count] = (TapeElfSection){ section->rela_name, SHT_RELA, SHF_INFO_LINK, 8, 24 };
                }
                name_bytes += strlen(section->name) + 1u + (section->rela_elf != 0 ? strlen(section->rela_name) + 1u : 0u);
            }
        }
        for (uint32_t i = 0; named_secs != NULL && i < compiled->extra_count; i += 1)
        {
            const TapeExtraSection* const extra = compiled->extras + i;
            const uint32_t s = TAPE_SECTION_COUNT + i;
            named_secs[elf_of[s] - fixed_count] = (TapeElfSection){ (const char*)compiled->names + extra->name, extra->type, extra->flags, 1, 0 };
            if (elf_rela_of[s] != 0)
            {
                named_secs[elf_rela_of[s] - fixed_count] = (TapeElfSection){ (const char*)compiled->names + extra->relocation_name, SHT_RELA, SHF_INFO_LINK, 8, 24 };
            }
            name_bytes += 2u * strlen((const char*)compiled->names + extra->name) + 8u;
        }
        named_headers = (Elf64_Shdr*)tape_arena_bump(arena, (uint64_t)section_count * sizeof(Elf64_Shdr), 64u);
        named_shstrtab = (char*)tape_arena_bump(arena, name_bytes, 64u);
        named_vectors = (struct iovec*)tape_arena_bump(arena, (2u + (uint64_t)section_count * 2u + 8u) * sizeof(struct iovec), 64u);
        if (named_secs == NULL || named_headers == NULL || named_shstrtab == NULL || named_vectors == NULL)
        {
            compiled->bail = "the object's tables don't fit";
        }
    }

    TapeElfImage* const image = compiled->bail == NULL ? (TapeElfImage*)tables : NULL;
    if (image != NULL)
    {
        // Lay the file out: one vector a section's bytes, padding between them where the next one's alignment asks.
        static const char comment[] = "\0buster tape";
        static const uint8_t padding[64] = { 0 };
        uint32_t shstrtab_used = 0;
        Elf64_Shdr* const headers = named_headers != NULL ? named_headers : image->headers;
        char* const shstrtab = named_shstrtab != NULL ? named_shstrtab : image->shstrtab;
        const uint64_t shstrtab_capacity = named_shstrtab != NULL ? name_bytes : sizeof(image->shstrtab);
        // The optional sections' headers below the last fixed one the object has are inactive where it hasn't them:
        // the thread-local ones, the CET note (#4251). (A named section's place may be one of theirs: e < fixed_count.)
        const uint64_t inactive = (compiled->tls ? 0u : (UINT64_C(1) << TAPE_ELF_TDATA) | (UINT64_C(1) << TAPE_ELF_TBSS)) |
                                  (compiled->cf_protection != 0 ? 0u : UINT64_C(1) << TAPE_ELF_NOTE_PROPERTY);
        const void* contents_stack[TAPE_ELF_SECTIONS_PATCH + BUSTER_TAPE_EXTRA_SECTIONS * 2u] = { NULL };
        uint64_t sizes_stack[TAPE_ELF_SECTIONS_PATCH + BUSTER_TAPE_EXTRA_SECTIONS * 2u] = { 0 };
        // A split unit's sections are its split ones (#4251), more than the image's tables hold: tables of their
        // own then, of the file's size.
        const void** contents = contents_stack;
        uint64_t* sizes = sizes_stack;
        void* contents_dyn = NULL;
        if (splitting && split.section_count != 0)
        {
            contents_dyn = tape_arena_bump(arena, (uint64_t)section_count * (sizeof(void*) + sizeof(uint64_t)), 64u);
            if (contents_dyn != NULL)
            {
                memset(contents_dyn, 0, (size_t)section_count * (sizeof(void*) + sizeof(uint64_t)));
                contents = (const void**)contents_dyn;
                sizes = (uint64_t*)((uint8_t*)contents_dyn + (size_t)section_count * sizeof(void*));
            }
            else
            {
                compiled->bail = "the object's tables don't fit";
            }
        }
        memset(headers, 0, named_headers != NULL ? (size_t)section_count * sizeof(Elf64_Shdr) : sizeof(image->headers));
        for (uint32_t s = TAPE_SECTION_TEXT; s < generator_count; s += 1)
        {
            const uint32_t e = elf_of[s];
            contents[e] = compiled->sections[s].bytes;
            sizes[e] = compiled->sections[s].used;
            if (elf_rela_of[s] != 0)
            {
                contents[elf_rela_of[s]] = relas[s];
                sizes[elf_rela_of[s]] = (uint64_t)rela_counts[s] * sizeof(Elf64_Rela);
            }
        }
        for (uint32_t s = 0; contents_dyn != NULL && s < split.section_count; s += 1)
        {
            const TapeSplitSection* const section = split.sections + s;
            contents[section->elf] = section->bytes;
            sizes[section->elf] = section->size;
            if (section->rela_elf != 0)
            {
                contents[section->rela_elf] = section->out_relas;
                sizes[section->rela_elf] = (uint64_t)section->reloc_count * sizeof(Elf64_Rela);
            }
        }
        contents[TAPE_ELF_EH_FRAME] = eh_frame;
        sizes[TAPE_ELF_EH_FRAME] = eh_frame_size;
        contents[TAPE_ELF_RELA_EH_FRAME] = eh_relas;
        sizes[TAPE_ELF_RELA_EH_FRAME] = (uint64_t)function_count * sizeof(Elf64_Rela);
        contents[TAPE_ELF_COMMENT] = comment;
        sizes[TAPE_ELF_COMMENT] = sizeof(comment);
        contents[TAPE_ELF_SYMTAB] = elf_syms;
        sizes[TAPE_ELF_SYMTAB] = (uint64_t)elf_sym_count * sizeof(Elf64_Sym);
        contents[TAPE_ELF_STRTAB] = strtab;
        sizes[TAPE_ELF_STRTAB] = strtab_used;
#if BUSTER_TAPE_DWARF
        if (debug != NULL)
        {
            contents[TAPE_ELF_DEBUG_ABBREV] = debug->abbreviations;
            sizes[TAPE_ELF_DEBUG_ABBREV] = debug->abbreviations_size;
            // (.debug_info's and .debug_line's bytes are in pieces: the layout below names each.)
            contents[TAPE_ELF_DEBUG_INFO] = debug->info[0];
            sizes[TAPE_ELF_DEBUG_INFO] = (uint64_t)debug->info_sizes[0] + debug->info_sizes[1] + debug->info_sizes[2] + debug->info_sizes[3];
            contents[TAPE_ELF_RELA_DEBUG_INFO] = debug_info_relas;
            sizes[TAPE_ELF_RELA_DEBUG_INFO] = (3u + (uint64_t)debug->thread_count) * sizeof(Elf64_Rela);
            contents[TAPE_ELF_DEBUG_LINE] = debug->line[0];
            sizes[TAPE_ELF_DEBUG_LINE] = (uint64_t)debug->line_sizes[0] + debug->line_sizes[1];
            contents[TAPE_ELF_RELA_DEBUG_LINE] = debug_line_relas;
            sizes[TAPE_ELF_RELA_DEBUG_LINE] = sizeof(Elf64_Rela);
            contents[TAPE_ELF_DEBUG_ADDR] = debug->addresses;
            sizes[TAPE_ELF_DEBUG_ADDR] = debug->addresses_size;
            contents[TAPE_ELF_RELA_DEBUG_ADDR] = debug_addr_relas;
            sizes[TAPE_ELF_RELA_DEBUG_ADDR] = (uint64_t)debug->address_count * sizeof(Elf64_Rela);
        }
#endif
        if (compiled->cf_protection != 0)
        {
            // namesz 4, descsz 16, NT_GNU_PROPERTY_TYPE_0, "GNU"; GNU_PROPERTY_X86_FEATURE_1_AND, 4 bytes: IBT (1) and
            // SHSTK (2) as -fcf-protection's bits are, then padding to 8.
            static const uint8_t property[24] = { 4, 0, 0, 0, 16, 0, 0, 0, 5, 0, 0, 0, 'G', 'N', 'U', 0, 2, 0, 0, 0xc0, 4, 0, 0, 0 };
            memcpy(image->note, property, sizeof(property));
            memset(image->note + 24, 0, 8);
            image->note[24] = compiled->cf_protection;
            contents[TAPE_ELF_NOTE_PROPERTY] = image->note;
            sizes[TAPE_ELF_NOTE_PROPERTY] = sizeof(image->note);
        }
        if (patched)
        {
            // An 8-byte address a function: its patch area's, .text's symbol and its offset.
            const uint32_t count = compiled->function_count;
            uint8_t* const entries = (uint8_t*)tape_arena_bump(arena, (uint64_t)count * 8u, 64u);
            Elf64_Rela* const entry_relas = (Elf64_Rela*)tape_arena_bump(arena, (uint64_t)count * sizeof(Elf64_Rela), 64u);
            if (entries == NULL || entry_relas == NULL)
            {
                compiled->bail = "the object's tables don't fit";
            }
            else
            {
                memset(entries, 0, (size_t)count * 8u);
                const uint32_t text_symbol = number[compiled->section_syms[TAPE_SECTION_TEXT]];
                // -ffunction-sections (#4251): each entry names its function's symbol in its own section.
                const bool text_split = splitting && compiled->function_sections;
                for (uint32_t i = 0; i < count; i += 1)
                {
                    entry_relas[i] = (Elf64_Rela){ .r_offset = 8u * (uint64_t)i,
                                                   .r_info = ELF64_R_INFO((uint64_t)(text_split ? number[compiled->functions[i].sym] : text_symbol), R_X86_64_64),
                                                   .r_addend = text_split ? -(int64_t)compiled->patchable_offset
                                                                          : (int64_t)compiled->functions[i].start - (int64_t)compiled->patchable_offset };
                }
                contents[TAPE_ELF_PATCH] = entries;
                sizes[TAPE_ELF_PATCH] = (uint64_t)count * 8u;
                contents[TAPE_ELF_RELA_PATCH] = entry_relas;
                sizes[TAPE_ELF_RELA_PATCH] = (uint64_t)count * sizeof(Elf64_Rela);
            }
        }
        for (uint32_t e = 0; e < section_count; e += 1)
        {
            if (e < fixed_count && ((inactive >> e) & 1u) != 0)
            {
                continue;
            }
            // (-fpatchable-function-entry's section by the name the option gives, and its relocations' ".rela" + it.)
            const bool patch_named = compiled->patchable_section != NULL && e < fixed_count && (e == TAPE_ELF_PATCH || e == TAPE_ELF_RELA_PATCH);
            const char* const prefix = patch_named && e == TAPE_ELF_RELA_PATCH ? ".rela" : "";
            const char* const name = patch_named ? compiled->patchable_section : e < fixed_count ? tape_elf_sections[e].name : named_secs[e - fixed_count].name;
            const uint32_t prefix_length = (uint32_t)strlen(prefix);
            const uint32_t length = (uint32_t)strlen(name);
            if (shstrtab_used + prefix_length + length + 1u > shstrtab_capacity)
            {
                compiled->bail = "a section's name too long for the object's tables";
                break;
            }
            headers[e].sh_name = shstrtab_used;
            memcpy(shstrtab + shstrtab_used, prefix, prefix_length);
            memcpy(shstrtab + shstrtab_used + prefix_length, name, length + 1u);
            shstrtab_used += prefix_length + length + 1u;
        }
        contents[TAPE_ELF_SHSTRTAB] = shstrtab;
        sizes[TAPE_ELF_SHSTRTAB] = shstrtab_used;

        struct iovec* const vectors = named_vectors != NULL ? named_vectors : image->vectors;
        image->vector_list = vectors;
        uint32_t vector_count = 0;
        Elf64_Ehdr* const header = &image->header;
        memset(header, 0, sizeof(*header));
        memcpy(header->e_ident, ELFMAG, SELFMAG);
        header->e_ident[EI_CLASS] = ELFCLASS64;
        header->e_ident[EI_DATA] = ELFDATA2LSB;
        header->e_ident[EI_VERSION] = EV_CURRENT;
        header->e_type = ET_REL;
        header->e_machine = EM_X86_64;
        header->e_version = EV_CURRENT;
        header->e_ehsize = sizeof(Elf64_Ehdr);
        header->e_shentsize = sizeof(Elf64_Shdr);
        header->e_shnum = (uint16_t)section_count;
        header->e_shstrndx = TAPE_ELF_SHSTRTAB;
        vectors[vector_count++] = (struct iovec){ .iov_base = header, .iov_len = sizeof(*header) };
        uint64_t offset = sizeof(*header);
        for (uint32_t e = 1; e < section_count; e += 1)
        {
            if (e < fixed_count && ((inactive >> e) & 1u) != 0)
            {
                continue;
            }
            const TapeElfSection* const section = e < fixed_count ? tape_elf_sections + e : named_secs + (e - fixed_count);
            uint32_t align = section->align;
            for (uint32_t s = TAPE_SECTION_TEXT; s < generator_count; s += 1)
            {
                // (A unit without thread-local objects has no sections for them: their places are its first named ones'.)
                const bool present = compiled->tls || s < TAPE_SECTION_TDATA || s >= TAPE_SECTION_COUNT;
                if (present && elf_of[s] == e && compiled->section_align[s] > align)
                {
                    align = compiled->section_align[s];
                }
            }
            const uint32_t file_align = align > 64u || section->type == SHT_NOBITS ? 1u : align;
            const uint64_t aligned = (offset + file_align - 1u) & ~(uint64_t)(file_align - 1u);
            if (aligned != offset)
            {
                vectors[vector_count++] = (struct iovec){ .iov_base = (void*)padding, .iov_len = (size_t)(aligned - offset) };
                offset = aligned;
            }
            headers[e].sh_type = section->type;
            headers[e].sh_flags = section->flags;
            headers[e].sh_offset = offset;
            headers[e].sh_size = sizes[e];
            headers[e].sh_addralign = align;
            headers[e].sh_entsize = section->entry_size;
            if (e == TAPE_ELF_STRINGS && compiled->strings_unmerged)
            {
                // An embedded-NUL literal (#4849): unmerged here only, as the full pipeline writes it.
                headers[e].sh_flags = SHF_ALLOC;
                headers[e].sh_entsize = 0;
            }
            if (section->type == SHT_RELA)
            {
                headers[e].sh_link = TAPE_ELF_SYMTAB;
                headers[e].sh_info = e - 1u;
            }
            else if (section->type == SHT_SYMTAB)
            {
                headers[e].sh_link = TAPE_ELF_STRTAB;
                headers[e].sh_info = first_global;
            }
            else if (e == TAPE_ELF_PATCH && e < fixed_count)
            {
                headers[e].sh_link = TAPE_ELF_TEXT;
            }
#if BUSTER_TAPE_DWARF
            if (debug != NULL && (e == TAPE_ELF_DEBUG_INFO || e == TAPE_ELF_DEBUG_LINE))
            {
                const uint32_t pieces = e == TAPE_ELF_DEBUG_INFO ? 4u : 2u;
                for (uint32_t k = 0; k < pieces; k += 1)
                {
                    const uint32_t piece = e == TAPE_ELF_DEBUG_INFO ? debug->info_sizes[k] : debug->line_sizes[k];
                    if (piece != 0)
                    {
                        vectors[vector_count++] = (struct iovec){ .iov_base = (void*)(e == TAPE_ELF_DEBUG_INFO ? debug->info[k] : debug->line[k]), .iov_len = piece };
                    }
                }
                offset += sizes[e];
            }
            else
#endif
            if (section->type != SHT_NOBITS && sizes[e] != 0)
            {
                vectors[vector_count++] = (struct iovec){ .iov_base = (void*)contents[e], .iov_len = (size_t)sizes[e] };
                offset += sizes[e];
            }
        }
        const uint64_t headers_at = (offset + 7u) & ~UINT64_C(7);
        if (headers_at != offset)
        {
            vectors[vector_count++] = (struct iovec){ .iov_base = (void*)padding, .iov_len = (size_t)(headers_at - offset) };
        }
        header->e_shoff = headers_at;
        vectors[vector_count++] = (struct iovec){ .iov_base = headers, .iov_len = (size_t)section_count * sizeof(Elf64_Shdr) };
        image->vector_count = vector_count;
        image->file_size = headers_at + (uint64_t)section_count * sizeof(Elf64_Shdr);
        // (A table that didn't fit above, -fpatchable-function-entry's, leaves the unit.)
        compiled->image = compiled->bail == NULL ? image : NULL;
    }
    return compiled->image != NULL;
}

// The finished object's bytes, the file tape_object_write writes, into `request`'s memory (CTapeRequest.object_memory,
// #3817's executables, whose link reads the object where it is): 0, or -1 without the memory.
static int tape_object_copy(const TapeCompiled* compiled, const CTapeRequest* request)
{
    const TapeElfImage* const image = compiled->image;
    uint8_t* const bytes = image != NULL ? request->object_memory(request->object_context, image->file_size) : NULL;
    uint64_t at = 0;
    for (uint32_t v = 0; bytes != NULL && v < image->vector_count; v += 1)
    {
        memcpy(bytes + at, image->vector_list[v].iov_base, image->vector_list[v].iov_len);
        at += image->vector_list[v].iov_len;
    }
    return bytes != NULL && at == image->file_size ? 0 : -1;
}

// The finished object written to `path` (standard output for "-") with one writev: 0, or -1 on an output error. The file
// is chosen by what lstat finds at the path, as the full pipeline's (executable_open):
//   - a regular file with one link that this process's user owns is written in place: opened without O_TRUNC and cut to
//     its length after the write (truncating an existing object first costs the file system the release of its blocks
//     before they are written again: 1.7 ms against 0.23 ms for 2 MB on the 9700X's btrfs);
//   - a file of another type (/dev/null, a FIFO) is written in order, as it is;
//   - nothing there is a new file of that name;
//   - anything else (another link of the file, #4735, another owner's, a symbolic link) is replaced: a new file beside
//     it, under a name of its own, renamed over it once it is written, so the other names keep the old object.
static int tape_object_write(const TapeCompiled* compiled, const char* path)
{
    int status = -1;
    const TapeElfImage* const image = compiled->image;
    if (image != NULL)
    {
        // (The write moves through its vectors: a copy of the image's, or a named sections' unit's own list, which
        // is written once.)
        struct iovec copied[BUSTER_TAPE_ELF_VECTORS];
        struct iovec* const vectors = image->vector_count <= BUSTER_TAPE_ELF_VECTORS ? copied : image->vector_list;
        if (vectors == copied)
        {
            memcpy(copied, image->vector_list, (size_t)image->vector_count * sizeof(struct iovec));
        }
        // "-" is standard output (#4251), which stays open, written from where it stands (and a file it names, cut there).
        const bool standard = strcmp(path, "-") == 0;
        struct stat found;
        const bool exists = !standard && lstat(path, &found) == 0;
        const bool absent = !standard && !exists && errno == ENOENT;
        const bool in_place = exists && S_ISREG(found.st_mode) && found.st_nlink == 1 && found.st_uid == geteuid();
        const bool special = exists && !S_ISREG(found.st_mode) && !S_ISLNK(found.st_mode) && !S_ISDIR(found.st_mode);
        const bool replaced = exists && !in_place && !special;
        char temporary[4096];
        int fd = -1;
        if (standard)
        {
            fd = STDOUT_FILENO;
        }
        else if (in_place || special)
        {
            fd = open(path, O_WRONLY | O_CLOEXEC | O_NOFOLLOW | O_NOCTTY);
        }
        else if (absent)
        {
            fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0666);
        }
        else if (replaced)
        {
            const char* const slash = strrchr(path, '/');
            const int directory = slash != NULL ? (int)(slash - path) + 1 : 0;
            for (uint32_t attempt = 0; fd < 0 && attempt < 16u; attempt += 1)
            {
                uint64_t random = 0;
                if (getrandom(&random, sizeof(random), GRND_NONBLOCK) != (ssize_t)sizeof(random))
                {
                    random = __rdtsc() + attempt;
                }
                const int length = snprintf(temporary, sizeof(temporary), "%.*s.buster-tape-%d-%016llx", directory, path, (int)getpid(), (unsigned long long)random);
                fd = length > 0 && (size_t)length < sizeof(temporary) ? open(temporary, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0666) : -1;
                attempt = fd < 0 && errno != EEXIST ? 16u : attempt;
            }
        }
        if (fd >= 0)
        {
            status = tape_elf_write_all(fd, vectors, image->vector_count) ? 0 : -1;
            struct stat st;
            if (status == 0 && in_place && fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && (uint64_t)st.st_size != image->file_size && ftruncate(fd, (off_t)image->file_size) != 0)
            {
                status = -1;
            }
            if (!standard && close(fd) != 0)
            {
                status = -1;
            }
            if (replaced && (status != 0 || rename(temporary, path) != 0))
            {
                status = -1;
                (void)unlink(temporary);
            }
        }
    }
    return status;
}

#endif
