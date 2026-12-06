// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The tape path's shared base (#3743): what its front (c_tape_front.c) and its generator (c_tape_cc.c) agree on.
// Included by c_tape.c alone; everything here is private to that unit.
//
// The design in one paragraph. A unit is compiled as a stream of small windows of final tokens, the tape: the front
// lexes a few kilobytes of source with AVX-512, interns its identifiers, runs the directives and expands the macros,
// and leaves kinds[] (a byte a token) and data[] (a word a token) that stay in the core's own caches; the generator
// reads them once, in order, and writes x86-64 code as it goes. Nothing is kept between the two but the window, so a
// token costs no memory traffic beyond the source's bytes in and the object's bytes out.
//
// Layout:
//   TapeKind, tape_kind_spellings        the token kinds, shared by both sides
//   TapeArena, tape_arena_*              one reservation, base pages, carved into the tables every side grows
//   TapeIdents, tape_intern              identifiers: 32-byte slots that hold the name's first 16 bytes, dense ids
//   TapeNumber, TapeString               the constants a token's word can't hold
//   Tape, tape_refill (declared)         the window and the one call the generator makes for more tokens

#ifndef BUSTER_C_TAPE_BASE_C
#define BUSTER_C_TAPE_BASE_C

#include <fcntl.h>
#include <immintrin.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

// The path is compiled twice (#3743): c_tape.c's unit, which every compile without -g runs, and c_tape_g.c's, with
// BUSTER_TAPE_DWARF set, which writes the unit's debug information as it compiles. What only -g needs is under that
// macro in the path's files, so that the first unit's code is what it was before the second existed: a hook that is
// compiled away costs nothing, where a test of a flag at every statement would cost every compile.
#ifndef BUSTER_TAPE_DWARF
#define BUSTER_TAPE_DWARF 0
#endif

// ---------------------------------------------------------------------------------------------------------------------
// Token kinds. A kind is a byte; the generator's tables are indexed by it, so the order below is part of the contract:
// the binary operators are contiguous, the compound assignments follow TAPE_ASSIGN in the binary operators' order
// (TAPE_STAR_ASSIGN - TAPE_STAR == TAPE_PIPE_ASSIGN - TAPE_PIPE), and the keywords are contiguous from TAPE_KW_FIRST.

typedef enum TapeKind
{
    TAPE_END = 0,          // past a window's last token: tape_refill has more, or leaves TAPE_EOF
    TAPE_EOF,              // the unit's end
    TAPE_IDENT,            // data: the identifier's id (TapeIdents)
    TAPE_INT,              // data: the value of a constant of type int that fits 31 bits (decimal, octal, hex, character)
    TAPE_NUMBER,           // data: index into Tape.numbers, every other arithmetic constant
    TAPE_STRING,           // data: index into Tape.strings, one string literal (adjacent ones are separate tokens)

    TAPE_LPAREN,
    TAPE_RPAREN,
    TAPE_LBRACKET,
    TAPE_RBRACKET,
    TAPE_LBRACE,
    TAPE_RBRACE,
    TAPE_SEMI,
    TAPE_COMMA,
    TAPE_COLON,
    TAPE_QUESTION,
    TAPE_DOT,
    TAPE_ARROW,
    TAPE_ELLIPSIS,
    TAPE_TILDE,
    TAPE_BANG,
    TAPE_INC,
    TAPE_DEC,

    TAPE_STAR,             // the binary operators, from here to TAPE_PIPEPIPE
    TAPE_SLASH,
    TAPE_PERCENT,
    TAPE_PLUS,
    TAPE_MINUS,
    TAPE_SHL,
    TAPE_SHR,
    TAPE_AMP,
    TAPE_CARET,
    TAPE_PIPE,
    TAPE_LT,
    TAPE_GT,
    TAPE_LE,
    TAPE_GE,
    TAPE_EQ,
    TAPE_NE,
    TAPE_AMPAMP,
    TAPE_PIPEPIPE,

    TAPE_ASSIGN,
    TAPE_STAR_ASSIGN,      // the compound assignments, in the order of TAPE_STAR to TAPE_PIPE
    TAPE_SLASH_ASSIGN,
    TAPE_PERCENT_ASSIGN,
    TAPE_PLUS_ASSIGN,
    TAPE_MINUS_ASSIGN,
    TAPE_SHL_ASSIGN,
    TAPE_SHR_ASSIGN,
    TAPE_AMP_ASSIGN,
    TAPE_CARET_ASSIGN,
    TAPE_PIPE_ASSIGN,

    TAPE_KW_FIRST,
    TAPE_KW_VOID = TAPE_KW_FIRST, // type specifiers
    TAPE_KW_CHAR,
    TAPE_KW_SHORT,
    TAPE_KW_INT,
    TAPE_KW_LONG,
    TAPE_KW_FLOAT,
    TAPE_KW_DOUBLE,
    TAPE_KW_SIGNED,
    TAPE_KW_UNSIGNED,
    TAPE_KW_BOOL,
    TAPE_KW_COMPLEX,
    TAPE_KW_INT128,        // __int128 (__int128_t and __uint128_t are typedef names the generator declares)
    TAPE_KW_FLOAT128,      // __float128, _Float16 and __bf16, which the generator refuses alike (glibc's headers make
                           // _Float32, _Float64, _Float128, _Float32x and _Float64x typedef names for clang: identifiers)
    TAPE_KW_STRUCT,
    TAPE_KW_UNION,
    TAPE_KW_ENUM,
    TAPE_KW_TYPEOF,
    TAPE_KW_AUTO_TYPE,
    TAPE_KW_CONST,         // qualifiers
    TAPE_KW_VOLATILE,
    TAPE_KW_RESTRICT,
    TAPE_KW_ATOMIC,
    TAPE_KW_TYPEDEF,       // storage classes and function specifiers
    TAPE_KW_EXTERN,
    TAPE_KW_STATIC,
    TAPE_KW_AUTO,
    TAPE_KW_REGISTER,
    TAPE_KW_INLINE,
    TAPE_KW_NORETURN,
    TAPE_KW_THREAD_LOCAL,
    TAPE_KW_ALIGNAS,
    TAPE_KW_ATTRIBUTE,     // __attribute__ and __attribute
    TAPE_KW_EXTENSION,     // __extension__
    TAPE_KW_ASM,
    TAPE_KW_STATIC_ASSERT,
    TAPE_KW_IF,            // statements
    TAPE_KW_ELSE,
    TAPE_KW_WHILE,
    TAPE_KW_DO,
    TAPE_KW_FOR,
    TAPE_KW_SWITCH,
    TAPE_KW_CASE,
    TAPE_KW_DEFAULT,
    TAPE_KW_BREAK,
    TAPE_KW_CONTINUE,
    TAPE_KW_RETURN,
    TAPE_KW_GOTO,
    TAPE_KW_LABEL,         // __label__
    TAPE_KW_SIZEOF,        // expressions
    TAPE_KW_ALIGNOF,
    TAPE_KW_GENERIC,
    TAPE_KW_VA_ARG,        // __builtin_va_arg
    TAPE_KW_OFFSETOF,      // __builtin_offsetof
    TAPE_KW_TYPES_COMPATIBLE, // __builtin_types_compatible_p
    TAPE_KW_CHOOSE_EXPR,   // __builtin_choose_expr
    TAPE_KW_LAST = TAPE_KW_CHOOSE_EXPR,
    TAPE_PRAGMA_PACK,      // #pragma pack, at file scope: data the alignment records' members are packed to from here
                           // on, 1, or 0 for their own (the front's pragma stack, front_pragma_pack)
    TAPE_PRAGMA_LOOP,      // #pragma clang loop: data its hints (tape_loop_hints_combine); a loop must follow (#3820)
    TAPE_RAW_BYTES,        // data: index into Tape.raw_bytes; comma-terminated 0x00..0xff byte-array run (#3743)
    TAPE_RAW_FUNC,         // data: index into Tape.raw_funcs; deferred system-header static inline nodebug fn (#3743)

    TAPE_KIND_COUNT,
    // Kinds from here to 255 are the front's own (a macro's name, `#`, `##`, a placemarker); the generator never sees one.
    TAPE_FRONT_FIRST = 128
} TapeKind;

_Static_assert(TAPE_KIND_COUNT <= TAPE_FRONT_FIRST, "the public kinds fit below the front's own");

// #pragma clang loop's hints, three bits for each of its seven categories (vectorize, interleave, unroll,
// unroll_and_jam, distribute, vectorize_predicate, pipeline): bit 3c a state given (enable, disable, ...), 3c + 1 a
// count, 3c + 2 the state disable. Two sets of one loop's hints joined: clang's error where a category's state or count
// comes twice (duplicate directives), or a state and a count together where the category is unroll's or
// unroll_and_jam's or the state is disable (incompatible directives). `refused` says so (#3820).
#define BUSTER_TAPE_LOOP_STATES 0x49249u
static inline uint32_t tape_loop_hints_combine(uint32_t a, uint32_t b, bool* refused)
{
    const uint32_t joined = a | b;
    const uint32_t states = joined & BUSTER_TAPE_LOOP_STATES;
    const uint32_t counts = (joined >> 1) & BUSTER_TAPE_LOOP_STATES;
    const uint32_t disabled = (joined >> 2) & BUSTER_TAPE_LOOP_STATES;
    const uint32_t unrolls = (1u << 6) | (1u << 9);
    const bool twice = (a & b & (BUSTER_TAPE_LOOP_STATES | (BUSTER_TAPE_LOOP_STATES << 1))) != 0;
    *refused = *refused || twice || (states & counts & (unrolls | disabled)) != 0;
    return joined;
}
_Static_assert(TAPE_STAR_ASSIGN - TAPE_STAR == TAPE_PIPE_ASSIGN - TAPE_PIPE, "the compound assignments follow the binary operators' order");

// A kind's spelling, for dumps and tests (a keyword's first spelling; a class's name in angle brackets).
static const char* const tape_kind_spellings[TAPE_KIND_COUNT] = {
    [TAPE_END] = "<end>",
    [TAPE_EOF] = "<eof>",
    [TAPE_IDENT] = "<identifier>",
    [TAPE_INT] = "<int>",
    [TAPE_NUMBER] = "<number>",
    [TAPE_STRING] = "<string>",
    [TAPE_LPAREN] = "(",
    [TAPE_RPAREN] = ")",
    [TAPE_LBRACKET] = "[",
    [TAPE_RBRACKET] = "]",
    [TAPE_LBRACE] = "{",
    [TAPE_RBRACE] = "}",
    [TAPE_SEMI] = ";",
    [TAPE_COMMA] = ",",
    [TAPE_COLON] = ":",
    [TAPE_QUESTION] = "?",
    [TAPE_DOT] = ".",
    [TAPE_ARROW] = "->",
    [TAPE_ELLIPSIS] = "...",
    [TAPE_TILDE] = "~",
    [TAPE_BANG] = "!",
    [TAPE_INC] = "++",
    [TAPE_DEC] = "--",
    [TAPE_STAR] = "*",
    [TAPE_SLASH] = "/",
    [TAPE_PERCENT] = "%",
    [TAPE_PLUS] = "+",
    [TAPE_MINUS] = "-",
    [TAPE_SHL] = "<<",
    [TAPE_SHR] = ">>",
    [TAPE_AMP] = "&",
    [TAPE_CARET] = "^",
    [TAPE_PIPE] = "|",
    [TAPE_LT] = "<",
    [TAPE_GT] = ">",
    [TAPE_LE] = "<=",
    [TAPE_GE] = ">=",
    [TAPE_EQ] = "==",
    [TAPE_NE] = "!=",
    [TAPE_AMPAMP] = "&&",
    [TAPE_PIPEPIPE] = "||",
    [TAPE_ASSIGN] = "=",
    [TAPE_STAR_ASSIGN] = "*=",
    [TAPE_SLASH_ASSIGN] = "/=",
    [TAPE_PERCENT_ASSIGN] = "%=",
    [TAPE_PLUS_ASSIGN] = "+=",
    [TAPE_MINUS_ASSIGN] = "-=",
    [TAPE_SHL_ASSIGN] = "<<=",
    [TAPE_SHR_ASSIGN] = ">>=",
    [TAPE_AMP_ASSIGN] = "&=",
    [TAPE_CARET_ASSIGN] = "^=",
    [TAPE_PIPE_ASSIGN] = "|=",
    [TAPE_KW_VOID] = "void",
    [TAPE_KW_CHAR] = "char",
    [TAPE_KW_SHORT] = "short",
    [TAPE_KW_INT] = "int",
    [TAPE_KW_LONG] = "long",
    [TAPE_KW_FLOAT] = "float",
    [TAPE_KW_DOUBLE] = "double",
    [TAPE_KW_SIGNED] = "signed",
    [TAPE_KW_UNSIGNED] = "unsigned",
    [TAPE_KW_BOOL] = "_Bool",
    [TAPE_KW_COMPLEX] = "_Complex",
    [TAPE_KW_INT128] = "__int128",
    [TAPE_KW_FLOAT128] = "__float128",
    [TAPE_KW_STRUCT] = "struct",
    [TAPE_KW_UNION] = "union",
    [TAPE_KW_ENUM] = "enum",
    [TAPE_KW_TYPEOF] = "__typeof__",
    [TAPE_KW_AUTO_TYPE] = "__auto_type",
    [TAPE_KW_CONST] = "const",
    [TAPE_KW_VOLATILE] = "volatile",
    [TAPE_KW_RESTRICT] = "restrict",
    [TAPE_KW_ATOMIC] = "_Atomic",
    [TAPE_KW_TYPEDEF] = "typedef",
    [TAPE_KW_EXTERN] = "extern",
    [TAPE_KW_STATIC] = "static",
    [TAPE_KW_AUTO] = "auto",
    [TAPE_KW_REGISTER] = "register",
    [TAPE_KW_INLINE] = "inline",
    [TAPE_KW_NORETURN] = "_Noreturn",
    [TAPE_KW_THREAD_LOCAL] = "_Thread_local",
    [TAPE_KW_ALIGNAS] = "_Alignas",
    [TAPE_KW_ATTRIBUTE] = "__attribute__",
    [TAPE_KW_EXTENSION] = "__extension__",
    [TAPE_KW_ASM] = "__asm__",
    [TAPE_KW_STATIC_ASSERT] = "_Static_assert",
    [TAPE_KW_IF] = "if",
    [TAPE_KW_ELSE] = "else",
    [TAPE_KW_WHILE] = "while",
    [TAPE_KW_DO] = "do",
    [TAPE_KW_FOR] = "for",
    [TAPE_KW_SWITCH] = "switch",
    [TAPE_KW_CASE] = "case",
    [TAPE_KW_DEFAULT] = "default",
    [TAPE_KW_BREAK] = "break",
    [TAPE_KW_CONTINUE] = "continue",
    [TAPE_KW_RETURN] = "return",
    [TAPE_KW_GOTO] = "goto",
    [TAPE_KW_LABEL] = "__label__",
    [TAPE_KW_SIZEOF] = "sizeof",
    [TAPE_KW_ALIGNOF] = "_Alignof",
    [TAPE_KW_GENERIC] = "_Generic",
    [TAPE_KW_VA_ARG] = "__builtin_va_arg",
    [TAPE_KW_OFFSETOF] = "__builtin_offsetof",
    [TAPE_KW_TYPES_COMPATIBLE] = "__builtin_types_compatible_p",
    [TAPE_KW_CHOOSE_EXPR] = "__builtin_choose_expr",
    [TAPE_PRAGMA_PACK] = "#pragma pack",
    [TAPE_PRAGMA_LOOP] = "#pragma clang loop",
    [TAPE_RAW_BYTES] = "<raw-bytes>",
    [TAPE_RAW_FUNC] = "<raw-func>",
};

// Every spelling of every keyword, in GNU C17: the identifier table starts with them, each slot's kind the keyword's.
// `asm` and `typeof` are GNU's (a strict -std=cNN leaves them identifiers: BUSTER_TAPE_KEYWORD_GNU), and the C23
// spellings are keywords from C23 (BUSTER_TAPE_KEYWORD_C23).
#define BUSTER_TAPE_KEYWORD_GNU 1u
#define BUSTER_TAPE_KEYWORD_C23 2u

typedef struct TapeKeyword TapeKeyword;
struct TapeKeyword
{
    const char* text;
    uint8_t kind;
    uint8_t when;
};

static const TapeKeyword tape_keywords[] = {
    { "void", TAPE_KW_VOID, 0 },
    { "char", TAPE_KW_CHAR, 0 },
    { "short", TAPE_KW_SHORT, 0 },
    { "int", TAPE_KW_INT, 0 },
    { "long", TAPE_KW_LONG, 0 },
    { "float", TAPE_KW_FLOAT, 0 },
    { "double", TAPE_KW_DOUBLE, 0 },
    { "signed", TAPE_KW_SIGNED, 0 },
    { "__signed", TAPE_KW_SIGNED, 0 },
    { "__signed__", TAPE_KW_SIGNED, 0 },
    { "unsigned", TAPE_KW_UNSIGNED, 0 },
    { "_Bool", TAPE_KW_BOOL, 0 },
    { "bool", TAPE_KW_BOOL, BUSTER_TAPE_KEYWORD_C23 },
    { "_Complex", TAPE_KW_COMPLEX, 0 },
    { "__complex__", TAPE_KW_COMPLEX, 0 },
    { "__int128", TAPE_KW_INT128, 0 },
    { "__float128", TAPE_KW_FLOAT128, 0 },
    { "_Float16", TAPE_KW_FLOAT128, 0 },
    { "__bf16", TAPE_KW_FLOAT128, 0 },
    { "struct", TAPE_KW_STRUCT, 0 },
    { "union", TAPE_KW_UNION, 0 },
    { "enum", TAPE_KW_ENUM, 0 },
    { "typeof", TAPE_KW_TYPEOF, BUSTER_TAPE_KEYWORD_GNU },
    { "__typeof", TAPE_KW_TYPEOF, 0 },
    { "__typeof__", TAPE_KW_TYPEOF, 0 },
    { "__auto_type", TAPE_KW_AUTO_TYPE, 0 },
    { "const", TAPE_KW_CONST, 0 },
    { "__const", TAPE_KW_CONST, 0 },
    { "__const__", TAPE_KW_CONST, 0 },
    { "volatile", TAPE_KW_VOLATILE, 0 },
    { "__volatile", TAPE_KW_VOLATILE, 0 },
    { "__volatile__", TAPE_KW_VOLATILE, 0 },
    { "restrict", TAPE_KW_RESTRICT, 0 },
    { "__restrict", TAPE_KW_RESTRICT, 0 },
    { "__restrict__", TAPE_KW_RESTRICT, 0 },
    { "_Atomic", TAPE_KW_ATOMIC, 0 },
    { "typedef", TAPE_KW_TYPEDEF, 0 },
    { "extern", TAPE_KW_EXTERN, 0 },
    { "static", TAPE_KW_STATIC, 0 },
    { "auto", TAPE_KW_AUTO, 0 },
    { "register", TAPE_KW_REGISTER, 0 },
    { "inline", TAPE_KW_INLINE, 0 },
    { "__inline", TAPE_KW_INLINE, 0 },
    { "__inline__", TAPE_KW_INLINE, 0 },
    { "_Noreturn", TAPE_KW_NORETURN, 0 },
    { "_Thread_local", TAPE_KW_THREAD_LOCAL, 0 },
    { "__thread", TAPE_KW_THREAD_LOCAL, 0 },
    { "thread_local", TAPE_KW_THREAD_LOCAL, BUSTER_TAPE_KEYWORD_C23 },
    { "_Alignas", TAPE_KW_ALIGNAS, 0 },
    { "alignas", TAPE_KW_ALIGNAS, BUSTER_TAPE_KEYWORD_C23 },
    { "__attribute__", TAPE_KW_ATTRIBUTE, 0 },
    { "__attribute", TAPE_KW_ATTRIBUTE, 0 },
    { "__extension__", TAPE_KW_EXTENSION, 0 },
    { "asm", TAPE_KW_ASM, BUSTER_TAPE_KEYWORD_GNU },
    { "__asm", TAPE_KW_ASM, 0 },
    { "__asm__", TAPE_KW_ASM, 0 },
    { "_Static_assert", TAPE_KW_STATIC_ASSERT, 0 },
    { "static_assert", TAPE_KW_STATIC_ASSERT, BUSTER_TAPE_KEYWORD_C23 },
    { "if", TAPE_KW_IF, 0 },
    { "else", TAPE_KW_ELSE, 0 },
    { "while", TAPE_KW_WHILE, 0 },
    { "do", TAPE_KW_DO, 0 },
    { "for", TAPE_KW_FOR, 0 },
    { "switch", TAPE_KW_SWITCH, 0 },
    { "case", TAPE_KW_CASE, 0 },
    { "default", TAPE_KW_DEFAULT, 0 },
    { "break", TAPE_KW_BREAK, 0 },
    { "continue", TAPE_KW_CONTINUE, 0 },
    { "return", TAPE_KW_RETURN, 0 },
    { "goto", TAPE_KW_GOTO, 0 },
    { "__label__", TAPE_KW_LABEL, 0 },
    { "sizeof", TAPE_KW_SIZEOF, 0 },
    { "_Alignof", TAPE_KW_ALIGNOF, 0 },
    { "__alignof", TAPE_KW_ALIGNOF, 0 },
    { "__alignof__", TAPE_KW_ALIGNOF, 0 },
    { "alignof", TAPE_KW_ALIGNOF, BUSTER_TAPE_KEYWORD_C23 },
    { "_Generic", TAPE_KW_GENERIC, 0 },
    { "__builtin_va_arg", TAPE_KW_VA_ARG, 0 },
    { "__builtin_offsetof", TAPE_KW_OFFSETOF, 0 },
    { "__builtin_types_compatible_p", TAPE_KW_TYPES_COMPATIBLE, 0 },
    { "__builtin_choose_expr", TAPE_KW_CHOOSE_EXPR, 0 },
};

#define BUSTER_TAPE_KEYWORD_SPELLINGS ((uint32_t)(sizeof(tape_keywords) / sizeof(tape_keywords[0])))

// ---------------------------------------------------------------------------------------------------------------------
// Memory. Fresh pages are the dearest thing a short compile buys from the kernel (a fault and a cleared page each), so
// the path's tables live in one reservation of address space that costs nothing until a page is written, and every
// table is laid out to be written densely from its start. A table takes a span of the reservation and never moves.
// On the 9700X a base page costs about 320 ns to fault in and a huge page 20 us, the price of 63 base pages
// (docs/tape-path.md): so a span is of base pages, where a huge page would be cleared whole for a table that uses a
// corner of it, unless its owner knows it will write a quarter of a megabyte or more and takes it with
// tape_arena_span_huge.

typedef struct TapeArena TapeArena;
struct TapeArena
{
    uint8_t* base;
    uint64_t size;
    uint64_t used;
    uint8_t* small_base;   // unused tail of front_heap's already-faulted 2 MB huge page for small-unit packing (#3743)
    uint64_t small_size;
    uint64_t small_used;
    bool huge;             // the unit is large enough (>= 256 KB) for core dense spans to be of huge pages
    uint8_t huge_way;      // how a span of huge pages is asked for (tape_huge_way)
};

// How a span is given huge pages. A span that asks (MADV_HUGEPAGE) makes each of its faults wait while the kernel
// tries to free a huge page when it has none at hand, and on a machine whose memory is in pieces that fails after
// the wait: the 9700X on 2026-11-30, 51 GB of its 64 in the page cache and one free 2 MB block, spent 10.6 M cycles
// in the kernel on a compile of sqlite3.c that has 5.1 M, and faulted the spans in as base pages after all. Where
// the system gives every mapping huge pages (`always`), a span that asks for nothing gets one when one is at hand
// and base pages at once when none is, so there the span is mapped afresh, without the reservation's
// MADV_NOHUGEPAGE, and asks for nothing. Elsewhere it asks: without that it would get none.
#define BUSTER_TAPE_HUGE_NONE 0u     // no huge pages
#define BUSTER_TAPE_HUGE_ASK 1u      // MADV_HUGEPAGE
#define BUSTER_TAPE_HUGE_PLAIN 2u    // a mapping of its own, as the system gives every mapping
#define BUSTER_TAPE_HUGE_UNPROBED 3u // probe /sys/kernel/mm/transparent_hugepage/enabled only if a huge span is requested

// A test's: the way every compile takes whatever the system's mode, or 0 for the system's. (The unit with debug
// information has no tests of its own to set it, and no second copy of the state: the system's mode there.)
#if BUSTER_TAPE_DWARF
static const uint8_t tape_huge_way_forced = BUSTER_TAPE_HUGE_NONE;
#else
static uint8_t tape_huge_way_forced;
#endif

static uint8_t tape_huge_way(void)
{
    uint8_t way = tape_huge_way_forced;
    if (way == BUSTER_TAPE_HUGE_NONE)
    {
        char text[16] = { 0 };
        const int fd = open("/sys/kernel/mm/transparent_hugepage/enabled", O_RDONLY | O_CLOEXEC);
        const ssize_t got = fd >= 0 ? read(fd, text, sizeof(text) - 1u) : -1;
        if (fd >= 0)
        {
            (void)close(fd);
        }
        way = got >= 8 && memcmp(text, "[always]", 8) == 0 ? BUSTER_TAPE_HUGE_PLAIN : BUSTER_TAPE_HUGE_ASK;
    }
    return way;
}

static inline uint8_t tape_arena_huge_way(TapeArena* arena)
{
    if (__builtin_expect(arena->huge_way == BUSTER_TAPE_HUGE_UNPROBED, 0))
    {
        arena->huge_way = tape_huge_way();
    }
    return arena->huge_way;
}

// The span at `start` (in a mapping the path made, not yet written) given huge pages the given way. False when the
// kernel refuses the span's own mapping: the span is not to be used then.
static bool tape_huge_span(void* start, uint64_t bytes, uint8_t way)
{
    bool ok = true;
    if (way == BUSTER_TAPE_HUGE_ASK)
    {
        (void)madvise(start, bytes, MADV_HUGEPAGE);
    }
    else if (way == BUSTER_TAPE_HUGE_PLAIN)
    {
        ok = mmap(start, bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE | MAP_FIXED, -1, 0) == start;
    }
    return ok;
}

#define BUSTER_TAPE_HUGE_PAGE (UINT64_C(1) << 21)

#define BUSTER_TAPE_PAGE UINT64_C(4096)

static bool tape_arena_init(TapeArena* arena, uint64_t bytes)
{
    void* const base = mmap(NULL, bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    const bool ok = base != MAP_FAILED;
    arena->base = ok ? (uint8_t*)base : NULL;
    arena->size = ok ? bytes : 0;
    arena->used = 0;
    arena->small_base = NULL;
    arena->small_size = 0;
    arena->small_used = 0;
    arena->huge = false;
    arena->huge_way = BUSTER_TAPE_HUGE_NONE;
    if (ok)
    {
        (void)madvise(base, bytes, MADV_NOHUGEPAGE);
    }
    return ok;
}

static void tape_arena_destroy(TapeArena* arena)
{
    if (arena->base != NULL)
    {
        (void)munmap(arena->base, arena->size);
    }
    arena->base = NULL;
    arena->size = 0;
    arena->used = 0;
}

// A span of the reservation, page aligned (so that two tables never share a page), NULL when it is spent.
static void* tape_arena_span(TapeArena* arena, uint64_t bytes)
{
    const uint64_t start = (arena->used + BUSTER_TAPE_PAGE - 1u) & ~(BUSTER_TAPE_PAGE - 1u);
    const uint64_t rounded = (bytes + BUSTER_TAPE_PAGE - 1u) & ~(BUSTER_TAPE_PAGE - 1u);
    void* result = NULL;
    if (arena->base != NULL && start >= arena->used && rounded >= bytes && rounded <= arena->size - start)
    {
        result = arena->base + start;
        arena->used = start + rounded;
    }
    return result;
}

// A compact aligned allocation: carves from the already-faulted front_heap huge-page tail when active on small units
// (zero minor faults!), otherwise bumps inside the reservation.
static void* tape_arena_bump(TapeArena* arena, uint64_t bytes, uint64_t align)
{
    const uint64_t mask = align - 1u;
    void* result = NULL;
    if (arena->small_base != NULL)
    {
        const uint64_t s = (arena->small_used + mask) & ~mask;
        if (s >= arena->small_used && bytes <= arena->small_size - s)
        {
            result = arena->small_base + s;
            arena->small_used = s + bytes;
        }
    }
    if (result == NULL && arena->base != NULL)
    {
        const uint64_t start = (arena->used + mask) & ~mask;
        if (start >= arena->used && bytes <= arena->size - start)
        {
            result = arena->base + start;
            arena->used = start + bytes;
        }
    }
    return result;
}

// A span for a table its owner expects to write densely for 256 KB or more in a large unit: it starts at a huge
// page's boundary and, where the arena says the unit is large, is advised to be of huge pages before its first byte
// is written (a page that already has base pages under it stays so).
static void* tape_arena_span_huge(TapeArena* arena, uint64_t bytes)
{
    const uint64_t start = (uint64_t)(uintptr_t)arena->base + arena->used;
    const uint64_t padding = (BUSTER_TAPE_HUGE_PAGE - (start & (BUSTER_TAPE_HUGE_PAGE - 1u))) & (BUSTER_TAPE_HUGE_PAGE - 1u);
    const uint64_t rounded = (bytes + BUSTER_TAPE_HUGE_PAGE - 1u) & ~(BUSTER_TAPE_HUGE_PAGE - 1u);
    void* result = NULL;
    if (arena->base != NULL && rounded >= bytes && padding <= arena->size - arena->used && rounded <= arena->size - arena->used - padding)
    {
        result = arena->base + arena->used + padding;
        arena->used += padding + rounded;
        if (arena->huge && !tape_huge_span(result, rounded, tape_arena_huge_way(arena)))
        {
            result = NULL;
        }
    }
    return result;
}

// ---------------------------------------------------------------------------------------------------------------------
// Identifiers. Unified 32-byte half-cache-line TapeSlot table paired with 4-wide 512-bit VAESENC hashing (#3743):
//   Two slots share one 64-byte cache line (even/odd pair) so 12-instruction branchless probing handles BOTH short
//   and long names in one table without length-split branches, long_slots tables, or extra meta/ids indirection.

typedef struct TapeSlot TapeSlot;
struct TapeSlot
{
    uint8_t name[16];      // the name's first 16 bytes, zero padded
    uint32_t id;           // 0: an empty slot
    uint32_t data;         // lexer token word: id, or simple-macro replacement
    uint32_t text;         // whole name's offset in TapeIdents.bytes
    uint16_t length;       // at most BUSTER_TAPE_IDENT_LENGTH_MAX
    uint8_t kind;          // lexer TapeKind: TAPE_IDENT, keyword, or front macro
    uint8_t flags;         // BUSTER_FRONT_SLOT_*
};

typedef TapeSlot TapeIdentMeta;

#define BUSTER_TAPE_IDENT_LENGTH_MAX 4096u
_Static_assert(sizeof(TapeSlot) == 32u, "an identifier slot is half a cache line");

typedef struct TapeIdents TapeIdents;
struct TapeIdents
{
    TapeSlot* slots;       // capacity of them, a power of two; linear probing
    TapeSlot* other;       // the span the table grows into next
    uint32_t other_used;
    TapeSlot* spare;       // while the first table is the caller's block: the span the second growth takes
    uint32_t* slot_of;     // id -> its slot's index
    uint8_t* bytes;        // the names, each followed by a NUL
    uint32_t capacity;
    uint32_t mask;
    uint32_t count;        // ids are 1..count
    uint32_t limit;        // count at which the table grows (60% of capacity)
    uint32_t bytes_used;
    uint32_t bytes_capacity;
    uint32_t id_capacity;
    uint8_t grown_way;     // how a grown table of a huge page or more is given huge pages
};

#define BUSTER_TAPE_IDENT_SLOTS_MAX (UINT32_C(1) << 21)
#define BUSTER_TAPE_IDENT_GROWN (UINT32_C(1) << 16)
#define BUSTER_TAPE_IDENT_BYTES_MAX (UINT32_C(1) << 27)

static inline uint8_t tape_ident_kind(const TapeIdents* idents, uint32_t id)
{
    return idents->slots[idents->slot_of[id]].kind;
}

static inline uint32_t tape_ident_data(const TapeIdents* idents, uint32_t id)
{
    return idents->slots[idents->slot_of[id]].data;
}

static inline void tape_ident_set_token(TapeIdents* idents, uint32_t id, uint8_t kind, uint32_t data)
{
    TapeSlot* const slot = idents->slots + idents->slot_of[id];
    slot->kind = kind;
    slot->data = data;
}

// A name's first 32 bytes, zero past its end. The first 16 are its slot key.
static inline __m256i tape_ident_first32(const uint8_t* text, uint32_t length)
{
    return _mm256_maskz_loadu_epi8((__mmask32)_bzhi_u32(UINT32_MAX, length), text);
}

// Fold bytes 0..15 with bytes 16..31 by xor (for len <= 16 this is bytes 0..15 unchanged).
static inline __m128i tape_ident_fold(__m256i first32)
{
    return _mm_xor_si128(_mm256_castsi256_si128(first32), _mm256_extracti128_si256(first32, 1));
}

// The hash of a name's folded bytes (tape_ident_fold) and its length: 2-round hardware AESENC for strong avalanche
// and low probe-miss rates, paired with 4-wide 512-bit VAESENC batch hashing in front_lex_names_text (#3743).
static inline uint32_t tape_ident_hash(__m128i folded, uint32_t length)
{
    const __m128i k0 = _mm_set_epi32((int)0x9e3779b9u, (int)0x85ebca6bu, (int)0xc2b2ae35u, (int)length);
    const __m128i k1 = _mm_set_epi32((int)0x27d4eb2fu, (int)0x165667b1u, (int)0x94d049bbu, (int)0xbf58476du);
    const __m128i r1 = _mm_aesenc_si128(folded, k0);
    const __m128i r2 = _mm_aesenc_si128(r1, k1);
    return (uint32_t)_mm_cvtsi128_si32(r2);
}

static inline __m128i tape_ident_hash4(__m512i folded4, __m128i len4)
{
    const __m512i k0_base = _mm512_set4_epi32((int)0x9e3779b9u, (int)0x85ebca6bu, (int)0xc2b2ae35u, 0);
    const __m512i spread = _mm512_permutexvar_epi32(_mm512_setr_epi32(0, 0, 0, 0, 1, 0, 0, 0, 2, 0, 0, 0, 3, 0, 0, 0), _mm512_castsi128_si512(len4));
    const __m512i k0 = _mm512_mask_blend_epi32(0x1111u, k0_base, spread);
    const __m512i k1 = _mm512_set4_epi32((int)0x27d4eb2fu, (int)0x165667b1u, (int)0x94d049bbu, (int)0xbf58476du);
    const __m512i r2 = _mm512_aesenc_epi128(_mm512_aesenc_epi128(folded4, k0), k1);
    return _mm512_castsi512_si128(_mm512_permutexvar_epi32(_mm512_setr_epi32(0, 4, 8, 12, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0), r2));
}

#define BUSTER_TAPE_MADV_POPULATE_WRITE 23 // MADV_POPULATE_WRITE (Linux 5.14), which older headers don't name

static bool tape_idents_init(TapeIdents* idents, TapeArena* arena, uint32_t first_capacity, TapeSlot* first)
{
    uint32_t capacity = 1024;
    while (capacity < first_capacity && capacity < BUSTER_TAPE_IDENT_SLOTS_MAX)
    {
        capacity <<= 1;
    }
    memset(idents, 0, sizeof(*idents));
    TapeSlot* const span = (TapeSlot*)tape_arena_span_huge(arena, (uint64_t)BUSTER_TAPE_IDENT_SLOTS_MAX * sizeof(TapeSlot));
    idents->slots = first != NULL ? first : span;
    idents->spare = first != NULL ? span : NULL;
    idents->other = (TapeSlot*)tape_arena_span_huge(arena, (uint64_t)BUSTER_TAPE_IDENT_SLOTS_MAX * sizeof(TapeSlot));
    idents->slot_of = (uint32_t*)tape_arena_span(arena, (uint64_t)BUSTER_TAPE_IDENT_SLOTS_MAX * sizeof(uint32_t));
    idents->bytes = (uint8_t*)tape_arena_span(arena, BUSTER_TAPE_IDENT_BYTES_MAX);
    const bool ok = span != NULL && idents->other != NULL && idents->slot_of != NULL && idents->bytes != NULL;
    if (ok)
    {
        idents->capacity = capacity;
        idents->mask = capacity - 1u;
        idents->limit = capacity >= BUSTER_TAPE_IDENT_GROWN ? capacity / 2u : capacity / 5u * 3u;
        idents->bytes_capacity = BUSTER_TAPE_IDENT_BYTES_MAX;
        idents->id_capacity = BUSTER_TAPE_IDENT_SLOTS_MAX;
        idents->bytes_used = 16; // offset 0 is no name
        idents->grown_way = arena->huge ? BUSTER_TAPE_HUGE_NONE : arena->huge_way;
        if (capacity >= 4096u)
        {
            (void)madvise(idents->slots, (uint64_t)capacity * sizeof(TapeSlot), BUSTER_TAPE_MADV_POPULATE_WRITE);
        }
    }
    return ok;
}

static __attribute__((noinline, cold)) bool tape_idents_grow(TapeIdents* idents)
{
    const uint32_t old_capacity = idents->capacity;
    bool ok = old_capacity < BUSTER_TAPE_IDENT_SLOTS_MAX;
    const uint32_t target_min = idents->grown_way == BUSTER_TAPE_HUGE_NONE ? BUSTER_TAPE_IDENT_GROWN : (old_capacity < 8192u ? 16384u : BUSTER_TAPE_IDENT_GROWN);
    const uint32_t capacity = old_capacity < target_min ? target_min : old_capacity * 2u;
    TapeSlot* const slots = idents->other;
    uint32_t used = idents->other_used;
    if (ok && idents->grown_way != BUSTER_TAPE_HUGE_NONE && (uint64_t)capacity * sizeof(TapeSlot) >= BUSTER_TAPE_HUGE_PAGE)
    {
        if (idents->grown_way == BUSTER_TAPE_HUGE_UNPROBED)
        {
            idents->grown_way = tape_huge_way();
        }
        ok = tape_huge_span(slots, (uint64_t)capacity * sizeof(TapeSlot), idents->grown_way);
        used = idents->grown_way == BUSTER_TAPE_HUGE_PLAIN ? 0u : used;
    }
    if (ok)
    {
        const uint32_t mask = capacity - 1u;
        const TapeSlot* const old_slots = idents->slots;
        if (used != 0)
        {
            memset(slots, 0, (uint64_t)used * sizeof(TapeSlot));
        }
        (void)madvise(slots + used, (uint64_t)(capacity - used) * sizeof(TapeSlot), BUSTER_TAPE_MADV_POPULATE_WRITE);
        const __m512i id_words = _mm512_setr_epi32(4, 12, 20, 28, 36, 44, 52, 60, 68, 76, 84, 92, 100, 108, 116, 124);
        for (uint32_t base = 0; base < old_capacity; base += 16u)
        {
            const TapeSlot* const block = old_slots + base;
            const __m512i ids = _mm512_i32gather_epi32(id_words, (const void*)block, 4);
            const uint32_t occupied = (uint32_t)_mm512_test_epi32_mask(ids, ids);
            uint32_t hashes[16];
            for (uint32_t names = occupied; names != 0; names &= names - 1u)
            {
                const uint32_t k = _tzcnt_u32(names);
                const uint32_t length = block[k].length;
                const __mmask16 rest = (__mmask16)_bzhi_u32(0xffffu, length > 16u ? length - 16u : 0u);
                const __m128i folded = _mm_xor_si128(_mm_loadu_si128((const __m128i*)block[k].name), _mm_maskz_loadu_epi8(rest, idents->bytes + block[k].text + 16u));
                hashes[k] = tape_ident_hash(folded, length);
            }
            for (uint32_t names = occupied; names != 0; names &= names - 1u)
            {
                const uint32_t k = _tzcnt_u32(names);
                uint32_t at = hashes[k] & mask & ~1u;
                at += slots[at].id != 0;
                while (slots[at].id != 0)
                {
                    at = (at + 1u) & mask;
                }
                slots[at] = block[k];
                idents->slot_of[block[k].id] = at;
            }
        }
        idents->other = idents->spare != NULL ? idents->spare : idents->slots;
        idents->other_used = idents->spare != NULL ? 0u : old_capacity;
        idents->spare = NULL;
        idents->slots = slots;
        idents->capacity = capacity;
        idents->mask = mask;
        idents->limit = capacity >= BUSTER_TAPE_IDENT_GROWN ? capacity / 2u : capacity / 5u * 3u;
    }
    if (!ok && old_capacity < idents->id_capacity)
    {
        idents->id_capacity = old_capacity;
    }
    return ok;
}

static __attribute__((noinline)) uint32_t tape_ident_insert(TapeIdents* idents, uint32_t at, __m128i key, const uint8_t* text, uint32_t length)
{
    uint32_t id = 0;
    if (length <= BUSTER_TAPE_IDENT_LENGTH_MAX && idents->count + 1u < idents->id_capacity && (uint64_t)idents->bytes_used + length + 17u < idents->bytes_capacity)
    {
        id = idents->count + 1u;
        idents->count = id;
        TapeSlot* const slot = idents->slots + at;
        _mm_storeu_si128((__m128i*)slot->name, key);
        slot->id = id;
        slot->data = id;
        slot->length = (uint16_t)length;
        slot->text = idents->bytes_used;
        slot->kind = TAPE_IDENT;
        slot->flags = 0;
        idents->slot_of[id] = at;
        uint8_t* const to = idents->bytes + idents->bytes_used;
        if (length < 64u && (uint64_t)idents->bytes_used + 64u <= idents->bytes_capacity)
        {
            _mm512_storeu_si512(to, _mm512_maskz_loadu_epi8(_bzhi_u64(~UINT64_C(0), length), text));
        }
        else
        {
            memcpy(to, text, length);
            to[length] = 0;
        }
        idents->bytes_used += length + 1u;
        if (id >= idents->limit && !tape_idents_grow(idents))
        {
            idents->limit = UINT32_MAX;
        }
    }
    return id;
}

static inline TapeSlot* tape_intern_slot(TapeIdents* idents, const uint8_t* text, uint32_t length)
{
    const __m256i first32 = tape_ident_first32(text, length);
    const __m128i key = _mm256_castsi256_si128(first32);
    const uint32_t mask = idents->mask;
    uint32_t at = tape_ident_hash(tape_ident_fold(first32), length) & mask & ~1u;
    TapeSlot* const pair = idents->slots + at;
    const uint32_t d0 = (uint32_t)_mm_cmpneq_epi8_mask(key, _mm_loadu_si128((const __m128i*)pair[0].name)) | (pair[0].length ^ length);
    const uint32_t d1 = (uint32_t)_mm_cmpneq_epi8_mask(key, _mm_loadu_si128((const __m128i*)pair[1].name)) | (pair[1].length ^ length);
    TapeSlot* result = NULL;
    if (__builtin_expect(d0 == 0 && (length <= 16u || memcmp(idents->bytes + pair[0].text + 16u, text + 16u, length - 16u) == 0), 1))
    {
        result = pair;
    }
    else if (d1 == 0 && (length <= 16u || memcmp(idents->bytes + pair[1].text + 16u, text + 16u, length - 16u) == 0))
    {
        result = pair + 1u;
    }
    else if (pair[0].id == 0 || pair[1].id == 0)
    {
        const uint32_t empty_at = at + (pair[0].id != 0 ? 1u : 0u);
        const uint32_t id = tape_ident_insert(idents, empty_at, key, text, length);
        result = id != 0 ? idents->slots + idents->slot_of[id] : NULL;
    }
    else
    {
        at = (at + 2u) & mask;
        bool searching = true;
        while (searching)
        {
            TapeSlot* const slot = idents->slots + at;
            if (slot->id == 0)
            {
                const uint32_t id = tape_ident_insert(idents, at, key, text, length);
                result = id != 0 ? idents->slots + idents->slot_of[id] : NULL;
                searching = false;
            }
            else if (_mm_cmpneq_epi8_mask(key, _mm_loadu_si128((const __m128i*)slot->name)) == 0 && slot->length == length &&
                     (length <= 16u || memcmp(idents->bytes + slot->text + 16u, text + 16u, length - 16u) == 0))
            {
                result = slot;
                searching = false;
            }
            else
            {
                at = (at + 1u) & mask;
            }
        }
    }
    return result;
}

static inline uint32_t tape_intern_id(TapeIdents* idents, const uint8_t* text, uint32_t length)
{
    const TapeSlot* const slot = tape_intern_slot(idents, text, length);
    return slot != NULL ? slot->id : 0;
}

static uint32_t tape_ident_find(const TapeIdents* idents, const uint8_t* text, uint32_t length)
{
    uint32_t result = 0;
    if (length != 0 && length <= BUSTER_TAPE_IDENT_LENGTH_MAX)
    {
        const __m256i first32 = tape_ident_first32(text, length);
        const __m128i key = _mm256_castsi256_si128(first32);
        const uint32_t mask = idents->mask;
        uint32_t at = tape_ident_hash(tape_ident_fold(first32), length) & mask & ~1u;
        const TapeSlot* const pair = idents->slots + at;
        const uint32_t d0 = (uint32_t)_mm_cmpneq_epi8_mask(key, _mm_loadu_si128((const __m128i*)pair[0].name)) | (pair[0].length ^ length);
        const uint32_t d1 = (uint32_t)_mm_cmpneq_epi8_mask(key, _mm_loadu_si128((const __m128i*)pair[1].name)) | (pair[1].length ^ length);
        if (d0 == 0 && (length <= 16u || memcmp(idents->bytes + pair[0].text + 16u, text + 16u, length - 16u) == 0))
        {
            result = pair[0].id;
        }
        else if (d1 == 0 && (length <= 16u || memcmp(idents->bytes + pair[1].text + 16u, text + 16u, length - 16u) == 0))
        {
            result = pair[1].id;
        }
        else if (pair[0].id != 0 && pair[1].id != 0)
        {
            at = (at + 2u) & mask;
            bool searching = true;
            while (searching)
            {
                const TapeSlot* const slot = idents->slots + at;
                if (slot->id == 0)
                {
                    searching = false;
                }
                else if (_mm_cmpneq_epi8_mask(key, _mm_loadu_si128((const __m128i*)slot->name)) == 0 && slot->length == length &&
                         (length <= 16u || memcmp(idents->bytes + slot->text + 16u, text + 16u, length - 16u) == 0))
                {
                    result = slot->id;
                    searching = false;
                }
                else
                {
                    at = (at + 1u) & mask;
                }
            }
        }
    }
    return result;
}

static inline uint32_t tape_intern(TapeIdents* idents, const char* text, uint32_t length)
{
    uint32_t id = 0;
    if (length <= BUSTER_TAPE_IDENT_LENGTH_MAX)
    {
        const TapeSlot* const slot = tape_intern_slot(idents, (const uint8_t*)text, length);
        id = slot != NULL ? slot->id : 0;
    }
    return id;
}

static inline const char* tape_ident_text(const TapeIdents* idents, uint32_t id)
{
    return (const char*)(idents->bytes + idents->slots[idents->slot_of[id]].text);
}

static inline uint32_t tape_ident_length(const TapeIdents* idents, uint32_t id)
{
    return idents->slots[idents->slot_of[id]].length;
}

// The keywords, each spelling a slot with its kind. `gnu` has `asm` and `typeof`, `c23` the C23 spellings.
static bool tape_idents_keywords(TapeIdents* idents, bool gnu, bool c23)
{
    bool ok = true;
    for (uint32_t i = 0; i < BUSTER_TAPE_KEYWORD_SPELLINGS && ok; i += 1)
    {
        const TapeKeyword* const keyword = tape_keywords + i;
        const bool wanted = keyword->when == 0 || (keyword->when == BUSTER_TAPE_KEYWORD_GNU && gnu) || (keyword->when == BUSTER_TAPE_KEYWORD_C23 && c23) ||
                            (keyword->kind == TAPE_KW_TYPEOF && c23);
        if (wanted)
        {
            TapeSlot* const slot = tape_intern_slot(idents, (const uint8_t*)keyword->text, (uint32_t)strlen(keyword->text));
            ok = slot != NULL;
            if (ok)
            {
                slot->kind = keyword->kind;
                slot->data = slot->id;
            }
        }
    }
    return ok;
}

// ---------------------------------------------------------------------------------------------------------------------
// Constants a token's word can't hold.

typedef enum TapeNumberType
{
    TAPE_NUMBER_INT,
    TAPE_NUMBER_UINT,
    TAPE_NUMBER_LONG,
    TAPE_NUMBER_ULONG,
    TAPE_NUMBER_LLONG,
    TAPE_NUMBER_ULLONG,
    TAPE_NUMBER_FLOAT,     // bits: the float's, in the low 32
    TAPE_NUMBER_DOUBLE,    // bits: the double's
    TAPE_NUMBER_LDOUBLE,   // bits: the value as a double's (an infinity or a zero where a double doesn't hold it);
                           // text: its spelling without the suffix, a string of the tape's, for the consumer that
                           // compiles it to convert (the front doesn't: front_number_floating says why)
    TAPE_NUMBER_FLOAT16    // a _Float16 constant (f16): bits the value as a double's, which holds every _Float16 value
} TapeNumberType;

typedef struct TapeNumber TapeNumber;
struct TapeNumber
{
    uint64_t bits;
    uint32_t type;         // TapeNumberType
    uint32_t text;         // the front's: where the constant is spelled (a long double's: see TAPE_NUMBER_LDOUBLE)
};

// A string literal's bytes as the program sees them: escapes decoded, no terminating NUL (`bytes` has one after them,
// which the length doesn't count). `prefix` is 0 for a plain or u8 literal, 'L', 'u' or 'U' for the wide ones, whose
// bytes are their code units in the target's order (4, 2 and 4 bytes each).
typedef struct TapeString TapeString;
struct TapeString
{
    uint32_t offset;       // in Tape.string_bytes
    uint32_t length;
    uint8_t prefix;
    uint8_t pad[3];
};

// A run of comma-terminated 0x00..0xff byte literals parsed directly from raw bytes by AVX-512 (#3743).
typedef struct TapeRawBytes TapeRawBytes;
struct TapeRawBytes
{
    uint32_t offset;       // in Tape.raw_byte_buf
    uint32_t length;       // number of parsed bytes (each originally followed by ',')
    uint8_t max_byte;      // maximum byte value in the run (for signed char narrowing checks)
    uint8_t pad[3];
};

#define BUSTER_TAPE_RAW_BYTES_MAX (UINT32_C(1) << 16)
#define BUSTER_TAPE_RAW_BYTE_BUF_MAX (UINT32_C(1) << 28)

// A system-header static inline nodebug function deferred at raw-source level until referenced (#3743).
typedef struct TapeRawFunc TapeRawFunc;
struct TapeRawFunc
{
    uint32_t name_offset;    // byte offset of function name in Tape.front_text
    uint16_t name_length;    // byte length of function name
    uint16_t pad;
    uint32_t file_info;      // FrontFileInfo index in TapeFront.infos
    uint32_t start;          // byte offset of `static` in Tape.front_text
    uint32_t end;            // byte offset past closing `}` in Tape.front_text
    uint32_t macro_log_pos;  // TapeFront.macro_log_count when the definition was passed
};

typedef struct TapeRawFuncSlot TapeRawFuncSlot;
struct TapeRawFuncSlot
{
    uint32_t hash;
    uint32_t index;          // index in Tape.raw_funcs + 1 (0 = empty)
};

#define BUSTER_TAPE_RAW_FUNCS_MAX (UINT32_C(1) << 15)
#define BUSTER_TAPE_RAW_FUNC_SLOTS (UINT32_C(1) << 16)

// ---------------------------------------------------------------------------------------------------------------------
// The tape: a window of final tokens. kinds[0 .. count) and data[0 .. count) are the tokens; kinds[count] is TAPE_END,
// and so are the 63 bytes after it, so a reader may load a vector of kinds at any token. The generator reads forward
// and, at TAPE_END, calls tape_refill(tape, keep): the tokens from `keep` on move to the window's start (so the reader
// continues at index 0 if it kept from its position), new ones follow them, and the call returns the new count. At
// the unit's end the window's last token is TAPE_EOF, which stays the last token however often refill is called.
// A reader that needs to look ahead past the window's end refills with `keep` at the oldest token it still needs.
//
// The front may stop the unit: Tape.bail then names why (a static string), and the window ends with TAPE_EOF.

#define BUSTER_TAPE_WINDOW_PAD 64u

#if BUSTER_TAPE_DWARF
// A file some token of the unit came from: its name as the unit spelled it (a #line's name where one renamed it).
typedef struct TapeSourceFile TapeSourceFile;
struct TapeSourceFile
{
    uint32_t name;         // in Tape.file_names
    uint32_t length;
    uint8_t system;        // a system header's
};

#define BUSTER_TAPE_SOURCE_FILES_MAX (UINT32_C(1) << 16)
#define BUSTER_TAPE_SOURCE_NAMES_MAX (UINT32_C(1) << 26)
#endif

typedef struct Tape Tape;
struct Tape
{
    uint8_t* kinds;
    uint32_t* data;
    uint32_t count;
    uint32_t capacity;     // tokens the window's arrays hold (the padding beyond)

    TapeIdents idents;

    TapeNumber* numbers;
    uint32_t number_count;
    uint32_t number_capacity;

    TapeString* strings;
    uint32_t string_count;
    uint32_t string_capacity;
    uint8_t* string_bytes;
    uint32_t string_bytes_used;
    uint32_t string_bytes_capacity;

    TapeRawBytes* raw_bytes;
    uint32_t raw_bytes_count;
    uint32_t raw_bytes_capacity;
    uint8_t* raw_byte_buf;
    uint32_t raw_byte_buf_used;
    uint32_t raw_byte_buf_capacity;

    TapeRawFunc* raw_funcs;
    TapeRawFuncSlot* raw_func_table;
    uint32_t raw_funcs_count;
    uint32_t raw_funcs_capacity;
    const uint8_t* front_text; // TapeFront.text, for name comparison in raw_func_table

    const char* bail;      // why the unit left the path, or NULL
    uint64_t tokens;       // the tokens refills have delivered so far (a count for reports)

    TapeArena* arena;
    void* front;           // the front's own state
#if BUSTER_TAPE_DWARF
    // -g's: where each token of the window was written, beside kinds and data. A token's line is its presumed one (a
    // #line counts); a macro's expansion's tokens all have the line of the name that was expanded, as clang's debug
    // lines have. Its file is an index into `files`, the names the unit's tokens came from, in the order of first sight.
    uint32_t* lines;
    uint16_t* line_files;
    TapeSourceFile* files;
    uint32_t file_count;
    uint32_t file_capacity;
    uint8_t* file_names;   // the files' names, each followed by a NUL
    uint32_t file_names_used;
    uint32_t file_names_capacity;
#endif
};

// The front's: more tokens (see above). Defined by the front the unit is built with.
static uint32_t tape_refill(Tape* tape, uint32_t keep);

// On-demand lex+expand of one deferred raw system-header function at its original macro state (#3743).
static bool tape_front_lex_raw_func(Tape* tape, uint32_t rf_idx, uint8_t* out_kinds, uint32_t* out_data, uint32_t max_tokens, uint32_t* out_count);

#endif
