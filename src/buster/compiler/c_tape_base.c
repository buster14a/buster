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
//   tape_pipe_refill (declared)          that call where the front runs on a thread of its own (c_tape_pipe.c)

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
// A third unit, c_tape_stream.c, sets BUSTER_TAPE_STREAM (#4191: the generator's stream sink, c_tape_stream.h).
// BUSTER_TAPE_VARIANT is any of the variants: a unit with no tests of its own, and so with no second copy of the state
// the first unit's tests set and read (a command that reached both copies would set one and compile by the other).
#ifndef BUSTER_TAPE_STREAM
#define BUSTER_TAPE_STREAM 0
#endif
// A fourth, c_tape_r.c, sets BUSTER_TAPE_REPORT (#4403, #3817's step 4): the reporting variant, which says the
// warnings it knows (c_tape_report.c) where the first unit leaves for them. Its front keeps each window token's place
// in the text; the first unit keeps none.
#ifndef BUSTER_TAPE_REPORT
#define BUSTER_TAPE_REPORT 0
#endif
// A fifth, c_tape_w.c, sets BUSTER_TAPE_WALL (#4250): the -Wall variant, which leaves a unit wherever a warning -Wall
// turns on could be printed (c_tape_wall.h has its hooks).
#ifndef BUSTER_TAPE_WALL
#define BUSTER_TAPE_WALL 0
#endif
// A sixth, c_tape_wr.c, sets both (#4647): the -Wall variant that reports, which says the warnings the -Wall variant
// leaves for that it knows (an unused parameter's) and those the reporting variant says. It keeps no lane's cache: it
// runs for the units the -Wall variant left, each read whole.
// A seventh, c_tape_rg.c, sets BUSTER_TAPE_REPORT and BUSTER_TAPE_DWARF (#4613): the reporting variant with debug
// information, for a -g unit the -g unit left for a warning the reporting variant says. It keeps no lane's cache
// (BUSTER_TAPE_CACHE is already 0 under BUSTER_TAPE_DWARF) and no pipe, as the reporting variant does.
#define BUSTER_TAPE_VARIANT (BUSTER_TAPE_DWARF || BUSTER_TAPE_STREAM || BUSTER_TAPE_REPORT || BUSTER_TAPE_WALL)
#define BUSTER_TAPE_CACHE (!BUSTER_TAPE_DWARF && !BUSTER_TAPE_STREAM && !(BUSTER_TAPE_REPORT && BUSTER_TAPE_WALL))

// ---------------------------------------------------------------------------------------------------------------------
// Token kinds. A kind is a byte; the generator's tables are indexed by it, so the order below is part of the contract:
// the binary operators are contiguous, the compound assignments follow TAPE_ASSIGN in the binary operators' order
// (TAPE_STAR_ASSIGN - TAPE_STAR == TAPE_PIPE_ASSIGN - TAPE_PIPE), and the keywords are contiguous from TAPE_KW_FIRST.

typedef enum TapeKind
{
    TAPE_END = 0,          // past a window's last token: tape_refill has more, or leaves TAPE_EOF
    TAPE_EOF,              // the unit's end
    TAPE_IDENT,            // data: the identifier's id (TapeIdents)
    TAPE_INT,              // data: the value of a constant of type int that fits 31 bits (decimal, octal, hex;
                           // not a hexadecimal, octal or binary one at a narrower type's edge: TAPE_INT_PATTERN;
                           // not a character constant's: TAPE_CHAR)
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
    TAPE_KW_FLOAT128,      // __float128 (glibc's headers make _Float128 and similar names typedefs for clang)
    TAPE_KW_SMALL_FLOAT,   // _Float16 and __bf16, which the generator does not lay out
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
    TAPE_KW_CONSTANT_P,    // __builtin_constant_p: its argument isn't code (TAPE_BUILTIN_CONSTANT_P, #4122)
    TAPE_KW_CONVERTVECTOR, // __builtin_convertvector: its second argument is a type (tape_cc_vector_convert, #4252)
    TAPE_KW_FUNC_NAME,     // __func__, __FUNCTION__ and __PRETTY_FUNCTION__: clang's keywords, no declaration's name (#3820)
    TAPE_KW_BIT_CAST,      // __builtin_bit_cast, clang's keyword: its call opens as a builtin's (tape_cc_bit_cast_open)
    TAPE_KW_RESERVED,      // a keyword of clang's the path doesn't take (C23's true and nullptr, _BitInt, __real__, ...):
                           // no token of the generator's starts with one, so a unit that holds one leaves (#4716)
    TAPE_KW_LAST = TAPE_KW_RESERVED,
    TAPE_PRAGMA_PACK,      // #pragma pack, at file scope: data the alignment records' members are packed to from here
                           // on, 1, or 0 for their own (the front's pragma stack, front_pragma_pack)
    TAPE_PRAGMA_LOOP,      // #pragma clang loop: data its hints (tape_loop_hints_combine); a loop must follow (#3820)
    TAPE_PRAGMA_WEAK,      // #pragma weak: data the name's identifier, or the alias's where TAPE_PRAGMA_WEAK_ALIAS follows (#4248)
    TAPE_PRAGMA_WEAK_ALIAS, // after TAPE_PRAGMA_WEAK, for #pragma weak ALIAS = TARGET: data the target's identifier
    TAPE_PRAGMA_FP,        // a floating-point pragma (STDC's, clang fp, float_control): data what it sets, BUSTER_TAPE_FP_*
                           // (front_pragma_fp, tape_cc_pragma_fp; #4248)
    TAPE_PRAGMA_NONNULL,   // #pragma clang assume_nonnull: data 1 for begin, 0 for end (front_pragma_nonnull; #4248)
    TAPE_PRAGMA_VISIBILITY, // #pragma GCC visibility: data the pushed BUSTER_TAPE_VISIBILITY_*, or 0 for a pop
                           // (front_pragma_visibility, tape_cc_pragma_visibility; #4248)
    TAPE_RAW_BYTES,        // data: index into Tape.raw_bytes; comma-terminated 0x00..0xff byte-array run (#3743)
    TAPE_RAW_FUNC,         // data: index into Tape.raw_funcs; deferred system-header static inline nodebug fn (#3743)
    TAPE_INT_PATTERN,      // data: the value, as TAPE_INT's, of a hexadecimal, octal or binary int at a narrower type's
                           // edge, 0x80 to 0xff or 0x8000 to 0xffff (BUSTER_TAPE_BIT_PATTERN_EDGE): a bit pattern, whose
                           // conversion to a signed type of its width clang keeps quiet (BUSTER_TAPE_NUMBER_BIT_PATTERN).
                           // Every reader of a TAPE_INT reads it as one (BUSTER_TAPE_KIND_INT); the mark rides with the
                           // token through macros, windows and pipes, as its kind (#4406)
    TAPE_CHAR,             // data: the value, as TAPE_INT's, of a character constant that fits an int ('a', L'a'):
                           // clang's -Wstring-plus-char tells it from that value's int (97), as a bit pattern's
                           // TAPE_INT_PATTERN is told (#4729). Every reader of a TAPE_INT reads it as one
                           // (BUSTER_TAPE_KIND_INT); the mark rides with the token through macros, windows and
                           // pipes, as its kind. A character constant a TAPE_NUMBER holds (a zero's is
                           // BUSTER_TAPE_NUMBER_NULL_CHAR) says so in its number (BUSTER_TAPE_NUMBER_CHAR)
    TAPE_CACHE_DECL_BEGIN, // Layer 6 per-lane cache: begin recording file-scope declaration delta (data: replay slot)
    TAPE_CACHE_DECL_END,   // Layer 6 per-lane cache: commit file-scope declaration delta (data: replay slot)
    TAPE_CACHE_DECL_REPLAY,// Layer 6 per-lane cache: replay cached file-scope declaration delta (data: replay slot)
    TAPE_PRAGMA_SECTION,   // #pragma clang section's text: data the section's name's string (Tape.strings) from 1, or 0 for
                           // none: the code of the functions defined from here on (front_pragma_section, #4252)

    TAPE_KIND_COUNT,
    // Kinds from here to 255 are the front's own (a macro's name, `#`, `##`, a placemarker); the generator never sees one.
    TAPE_FRONT_FIRST = 128
} TapeKind;

_Static_assert(TAPE_KIND_COUNT <= TAPE_FRONT_FIRST, "the public kinds fit below the front's own");

// Whether a kind is an int constant's, its value the token's data: a TAPE_INT, a TAPE_INT_PATTERN or a TAPE_CHAR.
#define BUSTER_TAPE_KIND_INT(kind) ((kind) == TAPE_INT || (kind) == TAPE_INT_PATTERN || (kind) == TAPE_CHAR)

// #pragma clang loop's hints, three bits for each of its eight categories (vectorize, interleave, unroll,
// unroll_and_jam, distribute, vectorize_predicate, pipeline, licm): bit 3c a state given (enable, disable, ...), 3c + 1 a
// count, 3c + 2 the state disable. Two sets of one loop's hints joined: clang's error where a category's state or count
// comes twice (duplicate directives), or a state and a count together where the category is unroll's or
// unroll_and_jam's or the state is disable (incompatible directives). `refused` says so (#3820).
#define BUSTER_TAPE_LOOP_STATES 0x249249u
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

// A TAPE_PRAGMA_FP token's data (#4248): what the pragma sets. The environment's access (FENV_ACCESS) and the exceptions'
// strictness (clang fp exceptions, float_control except) each with a bit that says it is set and one with its value;
// the evaluation method (clang fp eval_method: double or extended, neither for source) with a bit that says it is set;
// float_control's push and pop. A pragma of none of these (the complex range) is a token for its place alone;
// contraction's and precise's set BUSTER_TAPE_FP_CONTRACT with its value (below). The generator's state (tape_cc_fp_runtime, tape_cc_fp_eval) keeps the values' bits, in a byte.
// A TAPE_PRAGMA_VISIBILITY token's data (#4248): the visibility pushed (internal is hidden's in the object, as clang
// writes it), 0 for a pop.
#define BUSTER_TAPE_VISIBILITY_DEFAULT 1u
#define BUSTER_TAPE_VISIBILITY_HIDDEN 2u
#define BUSTER_TAPE_VISIBILITY_PROTECTED 3u

#define BUSTER_TAPE_FP_SET_ENV 0x01u
#define BUSTER_TAPE_FP_ENV 0x02u
#define BUSTER_TAPE_FP_SET_STRICT 0x04u
#define BUSTER_TAPE_FP_STRICT 0x08u
#define BUSTER_TAPE_FP_PUSH 0x10u
#define BUSTER_TAPE_FP_POP 0x20u
#define BUSTER_TAPE_FP_EVAL_DOUBLE 0x40u
#define BUSTER_TAPE_FP_EVAL_EXTENDED 0x80u
#define BUSTER_TAPE_FP_EVAL (BUSTER_TAPE_FP_EVAL_DOUBLE | BUSTER_TAPE_FP_EVAL_EXTENDED)
#define BUSTER_TAPE_FP_SET_EVAL 0x100u
// A pragma that sets contraction (#4451): STDC FP_CONTRACT, clang fp contract, float_control precise; its value (#4252)
// on, fast, or the unit's default (STDC's DEFAULT), and neither off. The generator's state keeps it in a block's scope
// (BUSTER_TAPE_FP_STATE_CONTRACT: 0 the unit's), as the others' values: at -O0 clang fuses where it is on alone
// (tape_cc_fma_contracts).
#define BUSTER_TAPE_FP_CONTRACT 0x200u
#define BUSTER_TAPE_FP_CONTRACT_ON 0x400u
#define BUSTER_TAPE_FP_CONTRACT_FAST 0x800u
#define BUSTER_TAPE_FP_CONTRACT_DEFAULT 0x1000u
#define BUSTER_TAPE_FP_STATE_CONTRACT 0x30u
#define BUSTER_TAPE_FP_STATE_OFF 0x10u
#define BUSTER_TAPE_FP_STATE_ON 0x20u
#define BUSTER_TAPE_FP_STATE_FAST 0x30u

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
    [TAPE_KW_SMALL_FLOAT] = "16-bit floating type",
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
    [TAPE_KW_CONSTANT_P] = "__builtin_constant_p",
    [TAPE_KW_CONVERTVECTOR] = "__builtin_convertvector",
    [TAPE_KW_FUNC_NAME] = "__func__",
    [TAPE_KW_BIT_CAST] = "__builtin_bit_cast",
    [TAPE_KW_RESERVED] = "a keyword the path doesn't take",
    [TAPE_PRAGMA_PACK] = "#pragma pack",
    [TAPE_PRAGMA_LOOP] = "#pragma clang loop",
    [TAPE_PRAGMA_WEAK] = "#pragma weak",
    [TAPE_PRAGMA_WEAK_ALIAS] = "#pragma weak's target",
    [TAPE_PRAGMA_FP] = "#pragma STDC FENV_ACCESS",
    [TAPE_PRAGMA_NONNULL] = "#pragma clang assume_nonnull",
    [TAPE_PRAGMA_VISIBILITY] = "#pragma GCC visibility",
    [TAPE_PRAGMA_SECTION] = "#pragma clang section",
    [TAPE_RAW_BYTES] = "<raw-bytes>",
    [TAPE_RAW_FUNC] = "<raw-func>",
    [TAPE_INT_PATTERN] = "<int>",
    [TAPE_CHAR] = "<int>",
    [TAPE_CACHE_DECL_BEGIN] = "<decl-begin>",
    [TAPE_CACHE_DECL_END] = "<decl-end>",
    [TAPE_CACHE_DECL_REPLAY] = "<decl-replay>",
};

// Every spelling of every keyword, in GNU C17: the identifier table starts with them, each slot's kind the keyword's.
// `asm` and `typeof` are GNU's (a strict -std=cNN leaves them identifiers: BUSTER_TAPE_KEYWORD_GNU), and the C23
// spellings are keywords from C23 (BUSTER_TAPE_KEYWORD_C23). Before C99 (#4251) `restrict` is an identifier
// (BUSTER_TAPE_KEYWORD_C99) and `inline` one but in GNU's modes (BUSTER_TAPE_KEYWORD_C99_GNU), as clang's table has
// them.
#define BUSTER_TAPE_KEYWORD_GNU 1u
#define BUSTER_TAPE_KEYWORD_C23 2u
#define BUSTER_TAPE_KEYWORD_C99 3u
#define BUSTER_TAPE_KEYWORD_C99_GNU 4u

typedef struct TapeKeyword TapeKeyword;
struct TapeKeyword
{
    const char* text;
    uint8_t length;
    uint8_t kind;
    uint8_t when;
};

#define BUSTER_TAPE_KW(s, k, w) { s, (uint8_t)(sizeof(s) - 1u), k, w }

static const TapeKeyword tape_keywords[] = {
    BUSTER_TAPE_KW("void", TAPE_KW_VOID, 0),
    BUSTER_TAPE_KW("char", TAPE_KW_CHAR, 0),
    BUSTER_TAPE_KW("short", TAPE_KW_SHORT, 0),
    BUSTER_TAPE_KW("int", TAPE_KW_INT, 0),
    BUSTER_TAPE_KW("long", TAPE_KW_LONG, 0),
    BUSTER_TAPE_KW("float", TAPE_KW_FLOAT, 0),
    BUSTER_TAPE_KW("double", TAPE_KW_DOUBLE, 0),
    BUSTER_TAPE_KW("signed", TAPE_KW_SIGNED, 0),
    BUSTER_TAPE_KW("__signed", TAPE_KW_SIGNED, 0),
    BUSTER_TAPE_KW("__signed__", TAPE_KW_SIGNED, 0),
    BUSTER_TAPE_KW("unsigned", TAPE_KW_UNSIGNED, 0),
    BUSTER_TAPE_KW("_Bool", TAPE_KW_BOOL, 0),
    BUSTER_TAPE_KW("bool", TAPE_KW_BOOL, BUSTER_TAPE_KEYWORD_C23),
    BUSTER_TAPE_KW("_Complex", TAPE_KW_COMPLEX, 0),
    BUSTER_TAPE_KW("__complex__", TAPE_KW_COMPLEX, 0),
    BUSTER_TAPE_KW("__complex", TAPE_KW_COMPLEX, 0),
    BUSTER_TAPE_KW("__int128", TAPE_KW_INT128, 0),
    BUSTER_TAPE_KW("__float128", TAPE_KW_FLOAT128, 0),
    BUSTER_TAPE_KW("_Float16", TAPE_KW_SMALL_FLOAT, 0),
    BUSTER_TAPE_KW("__bf16", TAPE_KW_SMALL_FLOAT, 0),
    BUSTER_TAPE_KW("struct", TAPE_KW_STRUCT, 0),
    BUSTER_TAPE_KW("union", TAPE_KW_UNION, 0),
    BUSTER_TAPE_KW("enum", TAPE_KW_ENUM, 0),
    BUSTER_TAPE_KW("typeof", TAPE_KW_TYPEOF, BUSTER_TAPE_KEYWORD_GNU),
    BUSTER_TAPE_KW("__typeof", TAPE_KW_TYPEOF, 0),
    BUSTER_TAPE_KW("__typeof__", TAPE_KW_TYPEOF, 0),
    BUSTER_TAPE_KW("__auto_type", TAPE_KW_AUTO_TYPE, 0),
    BUSTER_TAPE_KW("const", TAPE_KW_CONST, 0),
    BUSTER_TAPE_KW("__const", TAPE_KW_CONST, 0),
    BUSTER_TAPE_KW("__const__", TAPE_KW_CONST, 0),
    BUSTER_TAPE_KW("volatile", TAPE_KW_VOLATILE, 0),
    BUSTER_TAPE_KW("__volatile", TAPE_KW_VOLATILE, 0),
    BUSTER_TAPE_KW("__volatile__", TAPE_KW_VOLATILE, 0),
    BUSTER_TAPE_KW("restrict", TAPE_KW_RESTRICT, BUSTER_TAPE_KEYWORD_C99),
    BUSTER_TAPE_KW("__restrict", TAPE_KW_RESTRICT, 0),
    BUSTER_TAPE_KW("__restrict__", TAPE_KW_RESTRICT, 0),
    BUSTER_TAPE_KW("_Atomic", TAPE_KW_ATOMIC, 0),
    BUSTER_TAPE_KW("typedef", TAPE_KW_TYPEDEF, 0),
    BUSTER_TAPE_KW("extern", TAPE_KW_EXTERN, 0),
    BUSTER_TAPE_KW("static", TAPE_KW_STATIC, 0),
    BUSTER_TAPE_KW("auto", TAPE_KW_AUTO, 0),
    BUSTER_TAPE_KW("register", TAPE_KW_REGISTER, 0),
    BUSTER_TAPE_KW("inline", TAPE_KW_INLINE, BUSTER_TAPE_KEYWORD_C99_GNU),
    BUSTER_TAPE_KW("__inline", TAPE_KW_INLINE, 0),
    BUSTER_TAPE_KW("__inline__", TAPE_KW_INLINE, 0),
    BUSTER_TAPE_KW("_Noreturn", TAPE_KW_NORETURN, 0),
    BUSTER_TAPE_KW("_Thread_local", TAPE_KW_THREAD_LOCAL, 0),
    BUSTER_TAPE_KW("__thread", TAPE_KW_THREAD_LOCAL, 0),
    BUSTER_TAPE_KW("thread_local", TAPE_KW_THREAD_LOCAL, BUSTER_TAPE_KEYWORD_C23),
    BUSTER_TAPE_KW("_Alignas", TAPE_KW_ALIGNAS, 0),
    BUSTER_TAPE_KW("alignas", TAPE_KW_ALIGNAS, BUSTER_TAPE_KEYWORD_C23),
    BUSTER_TAPE_KW("__attribute__", TAPE_KW_ATTRIBUTE, 0),
    BUSTER_TAPE_KW("__attribute", TAPE_KW_ATTRIBUTE, 0),
    BUSTER_TAPE_KW("__extension__", TAPE_KW_EXTENSION, 0),
    BUSTER_TAPE_KW("asm", TAPE_KW_ASM, BUSTER_TAPE_KEYWORD_GNU),
    BUSTER_TAPE_KW("__asm", TAPE_KW_ASM, 0),
    BUSTER_TAPE_KW("__asm__", TAPE_KW_ASM, 0),
    BUSTER_TAPE_KW("_Static_assert", TAPE_KW_STATIC_ASSERT, 0),
    BUSTER_TAPE_KW("static_assert", TAPE_KW_STATIC_ASSERT, BUSTER_TAPE_KEYWORD_C23),
    BUSTER_TAPE_KW("if", TAPE_KW_IF, 0),
    BUSTER_TAPE_KW("else", TAPE_KW_ELSE, 0),
    BUSTER_TAPE_KW("while", TAPE_KW_WHILE, 0),
    BUSTER_TAPE_KW("do", TAPE_KW_DO, 0),
    BUSTER_TAPE_KW("for", TAPE_KW_FOR, 0),
    BUSTER_TAPE_KW("switch", TAPE_KW_SWITCH, 0),
    BUSTER_TAPE_KW("case", TAPE_KW_CASE, 0),
    BUSTER_TAPE_KW("default", TAPE_KW_DEFAULT, 0),
    BUSTER_TAPE_KW("break", TAPE_KW_BREAK, 0),
    BUSTER_TAPE_KW("continue", TAPE_KW_CONTINUE, 0),
    BUSTER_TAPE_KW("return", TAPE_KW_RETURN, 0),
    BUSTER_TAPE_KW("goto", TAPE_KW_GOTO, 0),
    BUSTER_TAPE_KW("__label__", TAPE_KW_LABEL, 0),
    BUSTER_TAPE_KW("sizeof", TAPE_KW_SIZEOF, 0),
    BUSTER_TAPE_KW("_Alignof", TAPE_KW_ALIGNOF, 0),
    BUSTER_TAPE_KW("__alignof", TAPE_KW_ALIGNOF, 0),
    BUSTER_TAPE_KW("__alignof__", TAPE_KW_ALIGNOF, 0),
    BUSTER_TAPE_KW("alignof", TAPE_KW_ALIGNOF, BUSTER_TAPE_KEYWORD_C23),
    BUSTER_TAPE_KW("_Generic", TAPE_KW_GENERIC, 0),
    BUSTER_TAPE_KW("__builtin_va_arg", TAPE_KW_VA_ARG, 0),
    BUSTER_TAPE_KW("__builtin_offsetof", TAPE_KW_OFFSETOF, 0),
    BUSTER_TAPE_KW("__builtin_types_compatible_p", TAPE_KW_TYPES_COMPATIBLE, 0),
    BUSTER_TAPE_KW("__builtin_choose_expr", TAPE_KW_CHOOSE_EXPR, 0),
    BUSTER_TAPE_KW("__builtin_constant_p", TAPE_KW_CONSTANT_P, 0),
    BUSTER_TAPE_KW("__builtin_convertvector", TAPE_KW_CONVERTVECTOR, 0),
    BUSTER_TAPE_KW("__func__", TAPE_KW_FUNC_NAME, 0),
    BUSTER_TAPE_KW("__FUNCTION__", TAPE_KW_FUNC_NAME, 0),
    BUSTER_TAPE_KW("__PRETTY_FUNCTION__", TAPE_KW_FUNC_NAME, 0),
    BUSTER_TAPE_KW("__builtin_bit_cast", TAPE_KW_BIT_CAST, 0),
    // The rest of clang's keywords in C (its TokenKinds.def, LLVM 23.1: KEYALL's, and C23's), which the path doesn't
    // take: a unit that spells one, as a name or as the keyword, leaves (#4716).
    BUSTER_TAPE_KW("_BitInt", TAPE_KW_INT128, 0),
    BUSTER_TAPE_KW("_Countof", TAPE_KW_RESERVED, 0),
    BUSTER_TAPE_KW("_Decimal128", TAPE_KW_RESERVED, 0),
    BUSTER_TAPE_KW("_Decimal32", TAPE_KW_RESERVED, 0),
    BUSTER_TAPE_KW("_Decimal64", TAPE_KW_RESERVED, 0),
    BUSTER_TAPE_KW("_ExtInt", TAPE_KW_RESERVED, 0),
    BUSTER_TAPE_KW("_Imaginary", TAPE_KW_RESERVED, 0),
    BUSTER_TAPE_KW("_Nonnull", TAPE_KW_RESERVED, 0),
    BUSTER_TAPE_KW("_Null_unspecified", TAPE_KW_RESERVED, 0),
    BUSTER_TAPE_KW("_Nullable", TAPE_KW_RESERVED, 0),
    BUSTER_TAPE_KW("_Nullable_result", TAPE_KW_RESERVED, 0),
    BUSTER_TAPE_KW("__builtin_COLUMN", TAPE_KW_RESERVED, 0),
    BUSTER_TAPE_KW("__builtin_FILE", TAPE_KW_RESERVED, 0),
    BUSTER_TAPE_KW("__builtin_FILE_NAME", TAPE_KW_RESERVED, 0),
    BUSTER_TAPE_KW("__builtin_FUNCTION", TAPE_KW_RESERVED, 0),
    BUSTER_TAPE_KW("__builtin_LINE", TAPE_KW_RESERVED, 0),
    BUSTER_TAPE_KW("__builtin_available", TAPE_KW_RESERVED, 0),
    BUSTER_TAPE_KW("__builtin_convertvector", TAPE_KW_RESERVED, 0),
    BUSTER_TAPE_KW("__builtin_omp_required_simd_align", TAPE_KW_RESERVED, 0),
    BUSTER_TAPE_KW("__builtin_ptrauth_type_discriminator", TAPE_KW_RESERVED, 0),
    BUSTER_TAPE_KW("__builtin_vectorelements", TAPE_KW_RESERVED, 0),
    BUSTER_TAPE_KW("__cdecl", TAPE_KW_RESERVED, 0),
    BUSTER_TAPE_KW("__fastcall", TAPE_KW_RESERVED, 0),
    BUSTER_TAPE_KW("__fp16", TAPE_KW_RESERVED, 0),
    BUSTER_TAPE_KW("__funcref", TAPE_KW_RESERVED, 0),
    BUSTER_TAPE_KW("__ibm128", TAPE_KW_RESERVED, 0),
    BUSTER_TAPE_KW("__imag", TAPE_KW_RESERVED, 0),
    BUSTER_TAPE_KW("__imag__", TAPE_KW_RESERVED, 0),
    BUSTER_TAPE_KW("__is_bitwise_cloneable", TAPE_KW_RESERVED, 0),
    BUSTER_TAPE_KW("__is_destructible", TAPE_KW_RESERVED, 0),
    BUSTER_TAPE_KW("__is_nothrow_destructible", TAPE_KW_RESERVED, 0),
    BUSTER_TAPE_KW("__module_private__", TAPE_KW_RESERVED, 0),
    BUSTER_TAPE_KW("__nullptr", TAPE_KW_RESERVED, 0),
    BUSTER_TAPE_KW("__ob_trap", TAPE_KW_RESERVED, 0),
    BUSTER_TAPE_KW("__ob_wrap", TAPE_KW_RESERVED, 0),
    BUSTER_TAPE_KW("__objc_no", TAPE_KW_RESERVED, 0),
    BUSTER_TAPE_KW("__objc_yes", TAPE_KW_RESERVED, 0),
    BUSTER_TAPE_KW("__pascal", TAPE_KW_RESERVED, 0),
    BUSTER_TAPE_KW("__private_extern__", TAPE_KW_RESERVED, 0),
    BUSTER_TAPE_KW("__ptrauth", TAPE_KW_RESERVED, 0),
    BUSTER_TAPE_KW("__real", TAPE_KW_RESERVED, 0),
    BUSTER_TAPE_KW("__real__", TAPE_KW_RESERVED, 0),
    BUSTER_TAPE_KW("__regcall", TAPE_KW_RESERVED, 0),
    BUSTER_TAPE_KW("__stdcall", TAPE_KW_RESERVED, 0),
    BUSTER_TAPE_KW("__thiscall", TAPE_KW_RESERVED, 0),
    BUSTER_TAPE_KW("__typeof_unqual", TAPE_KW_RESERVED, 0),
    BUSTER_TAPE_KW("__typeof_unqual__", TAPE_KW_RESERVED, 0),
    BUSTER_TAPE_KW("__vectorcall", TAPE_KW_RESERVED, 0),
    BUSTER_TAPE_KW("true", TAPE_KW_RESERVED, BUSTER_TAPE_KEYWORD_C23),
    BUSTER_TAPE_KW("false", TAPE_KW_RESERVED, BUSTER_TAPE_KEYWORD_C23),
    BUSTER_TAPE_KW("nullptr", TAPE_KW_RESERVED, BUSTER_TAPE_KEYWORD_C23),
    BUSTER_TAPE_KW("constexpr", TAPE_KW_RESERVED, BUSTER_TAPE_KEYWORD_C23),
    BUSTER_TAPE_KW("typeof_unqual", TAPE_KW_RESERVED, BUSTER_TAPE_KEYWORD_C23),
};
#undef BUSTER_TAPE_KW

#define BUSTER_TAPE_KEYWORD_SPELLINGS ((uint32_t)(sizeof(tape_keywords) / sizeof(tape_keywords[0])))

// ---------------------------------------------------------------------------------------------------------------------
// Memory. Fresh pages are the dearest thing a short compile buys from the kernel (a fault and a cleared page each), so
// the path's tables live in one reservation of address space that costs nothing until a page is written, and every
// table is laid out to be written densely from its start. A table takes a span of the reservation and never moves.
// On the 9700X a base page costs about 320 ns to fault in and a huge page 20 us, the price of 63 base pages
// (docs/tape-path.md): so a span is of base pages, where a huge page would be cleared whole for a table that uses a
// corner of it, unless its owner knows it will write a quarter of a megabyte or more and takes it with
// tape_arena_span_huge.

// Pre-mapped persistent spans owned by a per-lane CTapeLaneCache (NULL on single-unit compiles): eliminates
// per-unit mmap/munmap and page faults across multi-file compiles while preserving full virtual table capacities.
#define BUSTER_TAPE_CACHE_FRONT_MACROS_CAP     4608u
#define BUSTER_TAPE_CACHE_FRONT_BODY_CAP       36864u
#define BUSTER_TAPE_CACHE_FRONT_PARAM_CAP      8192u
#define BUSTER_TAPE_CACHE_FRONT_INFOS_CAP      320u
#define BUSTER_TAPE_CACHE_FRONT_NAMES_CAP      73728u
#define BUSTER_TAPE_CACHE_FRONT_NUMBERS_CAP    4096u
#define BUSTER_TAPE_CACHE_FRONT_STRINGS_CAP    4096u
#define BUSTER_TAPE_CACHE_FRONT_STRBYTES_CAP   131072u
#define BUSTER_TAPE_CACHE_FRONT_INFO_PATHS_CAP 1024u
#define BUSTER_TAPE_CACHE_FRONT_INCLUDES_CAP   128u

typedef struct TapeLaneSpans TapeLaneSpans;
struct TapeLaneSpans
{
    uint8_t* front_span;
    void* front_macros;
    uint8_t* front_body_kinds;
    uint8_t* front_body_flags;
    uint32_t* front_body_data;
    uint32_t* front_body_spell;
    uint32_t* front_param_ids;
    void* front_infos;
    uint8_t* front_names;
    void* front_numbers;
    void* front_strings;
    uint8_t* front_string_bytes;
    uint32_t* front_info_paths;
    void* front_includes;
    void* ident_span;
    void* ident_aside;
    uint32_t* ident_slot_of;
    uint8_t* ident_bytes;
    uint8_t* section_bytes[9];
    uint8_t* scratch;
    void* relocs[9];
    void* syms;
    uint8_t* sym_calls;
    void* fixups;
    void* functions;
    void* returns;
    uint8_t* obj_names;
    void* aliases;
    void* cc;
    void* bindings;
    uint32_t* tags;
    uint32_t* tag_marks;
    uint32_t* frame_idents;
    uint32_t* globals;
    void* types;
    uint8_t* type_classes;
    void* members;
    void* member_buckets;
    void* member_buckets_other;
    uint32_t* member_indexes;
    uint32_t* member_indexes_other;
    uint32_t* params;
    uint32_t* param_names;
    uint8_t* header_kinds;
    uint32_t* header_data;
    void* undo;
    void* controls;
    void* labels;
    uint32_t* label_idents;
    void* label_refs;
    void* cases;
    void* f80_values;
    uint64_t* sym_targets;
    uint8_t* replay_kinds;
    uint32_t* replay_data;
    uint8_t* replay_pairs;
    uint8_t* window_pairs;
    uint32_t* census;
    uint32_t* census_params;
    void* window_scan_blocks;
    int64_t* enum_values;
    void* deferred;
    uint8_t* deferred_kinds;
    uint32_t* deferred_data;
    uint32_t* deferred_names;
    uint8_t* deferred_body_kinds;
    uint32_t* deferred_body_data;
    uint8_t* deferred_body_pairs;
    uint8_t* raw_func_kinds;
    uint32_t* raw_func_data;
    void* deferred_scan_blocks;
    char* report_text;
    uint64_t persistent_end;
    bool front_huge_ready;
};

typedef struct TapeArena TapeArena;
struct TapeArena
{
    uint8_t* base;
    uint64_t size;
    uint64_t used;
    uint8_t* small_base;   // unused tail of front_heap's already-faulted 2 MB huge page for small-unit packing (#3743)
    uint64_t small_size;
    uint64_t small_used;
    TapeLaneSpans* spans;  // non-NULL when reusing a per-lane CTapeLaneCache arena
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
#define BUSTER_TAPE_HUGE_NONE 0u   // no huge pages
#define BUSTER_TAPE_HUGE_ASK 1u    // MADV_HUGEPAGE
#define BUSTER_TAPE_HUGE_PLAIN 2u  // a mapping of its own, as the system gives every mapping
#define BUSTER_TAPE_HUGE_UNREAD 3u // the system's mode, not read yet: a unit that never needs a huge page never reads
                                   // it (three system calls, 1.4 us of an empty unit's compile on the 9700X, #3820)

// A test's: the way every compile takes whatever the system's mode, or 0 for the system's. (The unit with debug
// information has no tests of its own to set it, and no second copy of the state: the system's mode there. The
// stream variant likewise.)
#if BUSTER_TAPE_VARIANT
static const uint8_t tape_huge_way_forced = BUSTER_TAPE_HUGE_NONE;
#else
static uint8_t tape_huge_way_forced;
#endif

static uint8_t tape_huge_way(void)
{
    uint8_t way = tape_huge_way_forced;
    // (Read where a span first needs it: BUSTER_TAPE_HUGE_UNREAD until then.)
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
// The main file's size from which the unit's large tables are of huge pages (tape_arena_span_huge).
#define BUSTER_TAPE_LARGE_UNIT (UINT64_C(1) << 18)

#define BUSTER_TAPE_PAGE UINT64_C(4096)

// The unit's main file's name (#4251): "<stdin>" for standard input's text, as clang names it, else the input's path.
static inline const char* tape_request_main_name(const CTapeRequest* request)
{
    return request->input_text != NULL ? "<stdin>" : request->input_path;
}

static bool tape_arena_init(TapeArena* arena, uint64_t bytes)
{
    // Reserve with PROT_NONE then mprotect RW so seccomp/RLIMIT resource contracts (tests/arena/resources.c)
    // fail cleanly to the full pipeline on PROT_NONE or mprotect(RW) refusal when plain -c uses lean_arenas (#4637).
    void* const base = mmap(NULL, bytes, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    bool ok = base != MAP_FAILED;
    if (ok && mprotect(base, bytes, PROT_READ | PROT_WRITE) != 0)
    {
        (void)munmap(base, bytes);
        ok = false;
    }
    arena->base = ok ? (uint8_t*)base : NULL;
    arena->size = ok ? bytes : 0;
    arena->used = 0;
    arena->small_base = NULL;
    arena->small_size = 0;
    arena->small_used = 0;
    arena->spans = NULL;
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
    arena->small_base = NULL;
    arena->small_size = 0;
    arena->small_used = 0;
}

// The way the compile's spans are given huge pages, read at the first span that asks (BUSTER_TAPE_HUGE_UNREAD).
static uint8_t tape_arena_huge_way(TapeArena* arena)
{
    if (arena->huge_way == BUSTER_TAPE_HUGE_UNREAD)
    {
        arena->huge_way = tape_huge_way();
    }
    return arena->huge_way;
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

// A 2 MB-aligned span that starts as base pages (zero huge-page zeroing waste on small/medium units) so its
// untouched tail can be promoted on demand via tape_arena_promote_huge_tail if it grows past ~1.5 MB (#3743).
static void* tape_arena_span_aligned(TapeArena* arena, uint64_t bytes)
{
    const uint64_t start = (uint64_t)(uintptr_t)arena->base + arena->used;
    const uint64_t padding = (BUSTER_TAPE_HUGE_PAGE - (start & (BUSTER_TAPE_HUGE_PAGE - 1u))) & (BUSTER_TAPE_HUGE_PAGE - 1u);
    const uint64_t rounded = (bytes + BUSTER_TAPE_HUGE_PAGE - 1u) & ~(BUSTER_TAPE_HUGE_PAGE - 1u);
    void* result = NULL;
    if (arena->base != NULL && rounded >= bytes && padding <= arena->size - arena->used && rounded <= arena->size - arena->used - padding)
    {
        result = arena->base + arena->used + padding;
        arena->used += padding + rounded;
    }
    return result;
}

static __attribute__((noinline, cold)) void tape_arena_promote_huge_tail(TapeArena* arena, void* base, uint64_t safe_limit_bytes, uint64_t written_up_to)
{
    if (arena != NULL && arena->spans == NULL && arena->huge_way != BUSTER_TAPE_HUGE_NONE &&
        base != NULL && (((uintptr_t)base) & (BUSTER_TAPE_HUGE_PAGE - 1u)) == 0)
    {
        const uint64_t next = (written_up_to + BUSTER_TAPE_HUGE_PAGE - 1u) & ~(BUSTER_TAPE_HUGE_PAGE - 1u);
        const uint64_t ceil = safe_limit_bytes & ~(BUSTER_TAPE_HUGE_PAGE - 1u);
        if (next < ceil)
        {
            const uint64_t avail = ceil - next;
            const uint64_t max_chunk = UINT64_C(16) << 20;
            const uint64_t tail = avail < max_chunk ? avail : max_chunk;
            if (tail != 0)
            {
                (void)tape_huge_span((uint8_t*)base + next, tail, tape_arena_huge_way(arena));
            }
        }
    }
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
    TapeSlot* slots;       // capacity of them, a power of two; linear probing. Grown in place once in a span of its own
    TapeSlot* spare;       // while the first table is the caller's block: the span the first growth moves it to
    TapeSlot* aside;       // a span a growth sets names aside in (tape_idents_grow)
    uint32_t* slot_of;     // id -> its slot's index
    uint64_t* name_of;     // id -> its name's offset in `bytes` and, above it, its length, written once with the
                           // name: only once the front runs on a thread of its own (c_tape_pipe.c, from the names
                           // interned before it starts), whose growths move the slots under a generator that asks for
                           // a name. NULL otherwise.
    uint8_t* bytes;        // the names, each followed by a NUL (for the object's string table and libc's boundaries)
    uint32_t capacity;
    uint32_t mask;
    uint32_t count;        // ids are 1..count
    uint32_t limit;        // count at which the table grows (60% of capacity)
    uint32_t bytes_used;
    uint32_t bytes_capacity;
    uint32_t id_capacity;
    TapeArena* arena;
    uint8_t grown_way;     // how a grown table of a huge page or more is given huge pages
    uint8_t bytes_huge;    // 1 once ident bytes tail past 2 MB has been promoted to huge pages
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

// The live lanes of a block of eight 64-bit keys with `left` keys still to read. _bzhi_u32 takes its index's low byte
// alone, so a block 256 to 263 keys from the end would otherwise read one to seven (#4219).
static inline __mmask8 tape_lanes8(uint32_t left)
{
    return (__mmask8)_bzhi_u32(0xffu, left < 8u ? left : 8u);
}

// Single-cache-line 32-byte prefix mask window for padded identifier text (32x 0xff followed by 32x 0x00).
static const uint8_t tape_mask64[64] __attribute__((aligned(64))) = {
    0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
    0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
};

// A name's first 32 bytes, zero past its end (bytes past it aren't read). The first 16 are its key, the slot's.
// _bzhi_u32 takes its index's low byte alone: a name of 256 or 4,096 bytes read none (#4375, as #4219).
static inline __m256i tape_ident_first32(const uint8_t* text, uint32_t length)
{
    return _mm256_maskz_loadu_epi8((__mmask32)_bzhi_u32(UINT32_MAX, length < 32u ? length : 32u), text);
}

// Fast 2-uOp variant for F->text (always >= 64B zero-padded): unmasked 32B load + 1-cache-line mask, zero k-reg crossing.
static inline __m256i tape_ident_first32_padded(const uint8_t* text, uint32_t length)
{
    const uint32_t n = length < 32u ? length : 32u;
    return _mm256_and_si256(_mm256_loadu_si256((const __m256i*)text), _mm256_loadu_si256((const __m256i*)(tape_mask64 + 32u - n)));
}

// Fold bytes 0..15 with bytes 16..31 by xor (for len <= 16 this is bytes 0..15 unchanged).
static inline __m128i tape_ident_fold(__m256i first32)
{
    return _mm_xor_si128(_mm256_castsi256_si128(first32), _mm256_extracti128_si256(first32, 1));
}

// The hash of a name's folded bytes (tape_ident_fold) and its length: 2 hardware CRC32Q instructions (0.5 cyc
// throughput on Zen 5 ALU pipes with zero vector-packing overhead, #3743).
static inline uint32_t tape_ident_hash(__m128i folded, uint32_t length)
{
    return (uint32_t)_mm_crc32_u64(_mm_crc32_u64(length, (uint64_t)_mm_cvtsi128_si64(folded)), (uint64_t)_mm_extract_epi64(folded, 1));
}

// `folded` with a name's bytes past its first 32 xored in, 64 bytes a masked load folded to 16 (names of 32 bytes or
// fewer read nothing more). Without them, names that shared their first 32 bytes and their length all hashed alike and
// every lookup of one walked the chain of all of them: quadratic in generated code's numbered names (#4375).
#if defined(__clang__) && defined(__x86_64__)
#define BUSTER_TAPE_PRESERVE_MOST __attribute__((preserve_most))
#else
#define BUSTER_TAPE_PRESERVE_MOST
#endif

static __attribute__((noinline)) BUSTER_TAPE_PRESERVE_MOST __m128i tape_ident_fold_tail(__m128i folded, const uint8_t* text, uint32_t length)
{
    for (uint32_t at = 32; at < length; at += 64u)
    {
        const uint32_t left = length - at;
        const __m512i v = _mm512_maskz_loadu_epi8(left < 64u ? _bzhi_u64(~UINT64_C(0), left) : ~UINT64_C(0), text + at);
        const __m256i half = _mm256_xor_si256(_mm512_castsi512_si256(v), _mm512_extracti64x4_epi64(v, 1));
        folded = _mm_xor_si128(folded, _mm_xor_si128(_mm256_castsi256_si128(half), _mm256_extracti128_si256(half, 1)));
    }
    return folded;
}

// The hash of a whole name, given its first 32 bytes (tape_ident_first32): every site that hashes a name into the
// identifier table, or a table or filter keyed by the same hash, uses this one.
static inline uint32_t tape_ident_name_hash(__m256i first32, const uint8_t* text, uint32_t length)
{
    __m128i folded = tape_ident_fold(first32);
    if (__builtin_expect(length > 32u, 0))
    {
        folded = tape_ident_fold_tail(folded, text, length);
    }
    return tape_ident_hash(folded, length);
}

#define BUSTER_TAPE_MADV_POPULATE_WRITE 23 // MADV_POPULATE_WRITE (Linux 5.14), which older headers don't name

// `first`, where the caller gives it, is the first table: a page-aligned block of `first_capacity` slots (a power of
// two of at least 1024) that the caller has not written. The front gives a block of its heap, whose first huge page
// its own state's first write has already taken and cleared: a span of the table's own was 64 base pages more that
// every small unit populated, 60 K of its 1 M kernel cycles on the 9700X (#3743). `populate`: whether the table's
// pages are populated here; false where the caller populates them with more of its own (a small unit's front).
static bool tape_idents_init(TapeIdents* idents, TapeArena* arena, uint32_t first_capacity, TapeSlot* first, bool populate)
{
    uint32_t capacity = 1024;
    while (capacity < first_capacity && capacity < BUSTER_TAPE_IDENT_SLOTS_MAX)
    {
        capacity <<= 1;
    }
    memset(idents, 0, sizeof(*idents));
    TapeLaneSpans* const ls = arena->spans;
    TapeSlot* const span = ls != NULL ? (TapeSlot*)ls->ident_span : (TapeSlot*)tape_arena_span_huge(arena, (uint64_t)BUSTER_TAPE_IDENT_SLOTS_MAX * sizeof(TapeSlot));
    idents->slots = first != NULL ? first : span;
    idents->spare = first != NULL ? span : NULL;
    idents->aside = ls != NULL ? (TapeSlot*)ls->ident_aside : (TapeSlot*)tape_arena_span(arena, (uint64_t)BUSTER_TAPE_IDENT_SLOTS_MAX * sizeof(TapeSlot));
    idents->slot_of = ls != NULL ? ls->ident_slot_of : (uint32_t*)tape_arena_span(arena, (uint64_t)BUSTER_TAPE_IDENT_SLOTS_MAX * sizeof(uint32_t));
    idents->bytes = ls != NULL ? ls->ident_bytes : (uint8_t*)tape_arena_span_aligned(arena, BUSTER_TAPE_IDENT_BYTES_MAX);
    const bool ok = span != NULL && idents->aside != NULL && idents->slot_of != NULL && idents->bytes != NULL;
    if (ok)
    {
        idents->arena = arena;
        idents->capacity = capacity;
        idents->mask = capacity - 1u;
        idents->limit = capacity / 5u * 3u;
        idents->bytes_capacity = BUSTER_TAPE_IDENT_BYTES_MAX;
        idents->id_capacity = BUSTER_TAPE_IDENT_SLOTS_MAX;
        idents->bytes_used = 16; // offset 0 is no name
        idents->grown_way = arena->huge ? BUSTER_TAPE_HUGE_NONE : arena->huge_way;
        if (populate && capacity >= 4096u && (first == NULL || (uint64_t)capacity * sizeof(TapeSlot) >= BUSTER_TAPE_HUGE_PAGE))
        {
            (void)madvise(idents->slots, (uint64_t)capacity * sizeof(TapeSlot), BUSTER_TAPE_MADV_POPULATE_WRITE);
        }
    }
    return ok;
}

// The hash of a slot's name, as tape_ident_name_hash makes it from the name's text: the slot's first 16 bytes and the
// text past them.
static inline uint32_t tape_ident_slot_hash(const TapeIdents* idents, const TapeSlot* slot)
{
    const uint32_t length = slot->length;
    const __mmask16 rest = (__mmask16)_bzhi_u32(0xffffu, length > 32u ? 16u : length > 16u ? length - 16u : 0u);
    const __m128i folded = _mm_xor_si128(_mm_loadu_si128((const __m128i*)slot->name), _mm_maskz_loadu_epi8(rest, idents->bytes + slot->text + 16u));
    return tape_ident_hash(length > 32u ? tape_ident_fold_tail(folded, idents->bytes + slot->text, length) : folded, length);
}

// The most regions a growth makes: the first table's 1,024 slots grown to BUSTER_TAPE_IDENT_GROWN at once.
#define BUSTER_TAPE_IDENT_REGIONS 64u
_Static_assert(BUSTER_TAPE_IDENT_GROWN / 1024u <= BUSTER_TAPE_IDENT_REGIONS, "a growth's regions have their frontiers");

// The table grown to capacity slots (#4371). The grown table is regions of the old one's size, and a name's new home is
// its old home in the region its hash's next bits pick. Once the table is in a span of its own it grows in place: the
// first region is the old table, the others are new pages after it, and only they are populated. The old table is read
// in order, its names hashed 16 slots at a time; a name whose home stays in the first region stays where it is or moves
// back into a slot that a name before it left, and the others are written to the new regions. (A growth copied every
// name into the other of two spans, cleared and populated anew, probing it at the name's hash: a miss a name once the
// tables left the caches, 230 cycles a name on a Zen 4 at 320,000 names. A doubling now writes about half the names
// and populates only the new half of the table.)
//
// The old table's names reach each region in nearly the order of their homes, so each new region is written as a
// stream; its frontier is how far it has been written, and a slot past it is empty without a read (it would be cold). A
// name whose home is behind it probes in the lines just written. In place, a name of the first region takes its slot's
// place among those before it, which the walk has already moved, and never reaches a slot after its own: no name
// passes over one that the walk will move later. Two kinds of names would, and are set aside (`aside`) and put in their
// places last, when every other name is: the old table's run of names at its start, before its first empty slot, which
// may have wrapped around its end, and a name whose probe would wrap around the new table's end.
static __attribute__((noinline, cold)) bool tape_idents_grow(TapeIdents* idents)
{
    const uint32_t old_capacity = idents->capacity;
    bool ok = old_capacity < BUSTER_TAPE_IDENT_SLOTS_MAX;
    const uint32_t target_min = idents->grown_way == BUSTER_TAPE_HUGE_NONE ? BUSTER_TAPE_IDENT_GROWN : (old_capacity < 8192u ? 16384u : BUSTER_TAPE_IDENT_GROWN);
    const uint32_t capacity = old_capacity < target_min ? target_min : old_capacity * 2u;
    const bool in_place = idents->spare == NULL;
    TapeSlot* const slots = in_place ? idents->slots : idents->spare;
    const uint32_t fresh = in_place ? old_capacity : 0u;
    if (ok && idents->grown_way != BUSTER_TAPE_HUGE_NONE && (uint64_t)(capacity - fresh) * sizeof(TapeSlot) >= BUSTER_TAPE_HUGE_PAGE)
    {
        idents->grown_way = idents->grown_way == BUSTER_TAPE_HUGE_UNREAD ? tape_huge_way() : idents->grown_way;
        ok = tape_huge_span(slots + fresh, (uint64_t)(capacity - fresh) * sizeof(TapeSlot), idents->grown_way);
    }
    if (ok)
    {
        // The new regions' pages, never written: populated at once, as a probe reads a slot before a name is written
        // there and each page would fault twice.
        (void)madvise(slots + fresh, (uint64_t)(capacity - fresh) * sizeof(TapeSlot), BUSTER_TAPE_MADV_POPULATE_WRITE);
        const uint32_t mask = capacity - 1u;
        const uint32_t shift = _tzcnt_u32(old_capacity);
        const uint32_t regions = capacity >> shift;
        const TapeSlot* const old_slots = idents->slots;
        uint32_t* const slot_of = idents->slot_of;
        TapeSlot* const aside = idents->aside;
        uint32_t frontier[BUSTER_TAPE_IDENT_REGIONS];
        for (uint32_t r = 0; r < regions; r += 1u)
        {
            frontier[r] = r << shift;
        }
        // In place, the first region is the old table, read where it is: no slot of it is known empty.
        frontier[0] = in_place ? UINT32_MAX : 0u;
        // The old table's first empty slot (it has one: it is at most 60% full), and the run of names before it set
        // aside: in place their slots are emptied. Load 16 slot ids directly (3 loads/cycle on Zen 5, zero vpgatherdd
        // microcode) and find empties with one AVX-512 testn mask (#4593).
        uint32_t empty = 0;
        uint32_t empties = 0;
        for (uint32_t base = 0; empties == 0; base += 16u)
        {
            const TapeSlot* const blk = old_slots + base;
            const __m512i ids = _mm512_setr_epi32(
                (int32_t)blk[0].id, (int32_t)blk[1].id, (int32_t)blk[2].id, (int32_t)blk[3].id,
                (int32_t)blk[4].id, (int32_t)blk[5].id, (int32_t)blk[6].id, (int32_t)blk[7].id,
                (int32_t)blk[8].id, (int32_t)blk[9].id, (int32_t)blk[10].id, (int32_t)blk[11].id,
                (int32_t)blk[12].id, (int32_t)blk[13].id, (int32_t)blk[14].id, (int32_t)blk[15].id);
            empties = (uint32_t)_mm512_testn_epi32_mask(ids, ids);
            empty = base + _tzcnt_u32(empties);
        }
        memcpy(aside, old_slots, (uint64_t)empty * sizeof(TapeSlot));
        if (in_place)
        {
            memset(slots, 0, (uint64_t)empty * sizeof(TapeSlot));
        }
        uint32_t set_aside = empty;
        // In place a name that moves empties its old slot; a copy leaves the old table as it is. What isn't written to
        // the table goes to `spill`.
        TapeSlot spill;
        const __m256i zero = _mm256_setzero_si256();
        for (uint32_t base = empty & ~15u; base < old_capacity; base += 16u)
        {
            const TapeSlot* const block = old_slots + base;
            const __m512i ids = _mm512_setr_epi32(
                (int32_t)block[0].id, (int32_t)block[1].id, (int32_t)block[2].id, (int32_t)block[3].id,
                (int32_t)block[4].id, (int32_t)block[5].id, (int32_t)block[6].id, (int32_t)block[7].id,
                (int32_t)block[8].id, (int32_t)block[9].id, (int32_t)block[10].id, (int32_t)block[11].id,
                (int32_t)block[12].id, (int32_t)block[13].id, (int32_t)block[14].id, (int32_t)block[15].id);
            // (The first block's slots before the empty one are set aside.)
            const uint32_t before = base == (empty & ~15u) ? _bzhi_u32(0xffffu, empty & 15u) : 0u;
            const uint32_t occupied = (uint32_t)_mm512_test_epi32_mask(ids, ids) & ~before;
            uint32_t hashes[16];
            for (uint32_t names = occupied; names != 0; names &= names - 1u)
            {
                const uint32_t k = _tzcnt_u32(names);
                hashes[k] = tape_ident_slot_hash(idents, block + k);
            }
            for (uint32_t names = occupied; names != 0; names &= names - 1u)
            {
                const uint32_t k = _tzcnt_u32(names);
                const TapeSlot moved = block[k];
                const uint32_t self = in_place ? base + k : UINT32_MAX;
                uint32_t at = hashes[k] & mask & ~1u;
                // Whether `at` is open, without a branch on its region (a name's region is its hash's next bit, and a
                // branch on whether its slot was past its region's frontier mispredicted on half the names: 2.6 times
                // the mispredictions of the copy at 80,000 names on the 9700X, #4371; a name of the first region staying
                // in its own slot is as unpredictable). The id is read by a masked load, whose mask is off for a slot at
                // or past the frontier (empty, its cold line not read), for the name's own slot and after a wrap: each
                // reads as 0, open, and the probe has one branch a slot.
                uint32_t region = at >> shift;
                uint32_t id = (uint32_t)_mm_cvtsi128_si32(_mm_maskz_loadu_epi32((__mmask8)((at < frontier[region]) & (at != self)), &slots[at].id));
                bool wraps = false;
                while (id != 0)
                {
                    wraps = at == mask;
                    at = (at + 1u) & mask;
                    region = at >> shift;
                    id = (uint32_t)_mm_cvtsi128_si32(_mm_maskz_loadu_epi32((__mmask8)((at < frontier[region]) & (at != self) & !wraps), &slots[at].id));
                }
                const uint32_t past = at + 1u > frontier[region] ? at + 1u : frontier[region];
                frontier[region] = wraps ? frontier[region] : past;
                at = wraps ? UINT32_MAX : at;
                // A name that stays isn't written: its line is left clean.
                const bool stays = at == self;
                _mm256_storeu_si256((__m256i*)(in_place && !stays ? slots + self : &spill), zero);
                if (at != UINT32_MAX)
                {
                    *(stays ? &spill : slots + at) = moved;
                    // Direct store into slot_of eliminates microcoded vpscatterdd (~900K ucode ops on RAD, #4593).
                    if (!stays)
                    {
                        slot_of[moved.id] = at;
                    }
                }
                else
                {
                    aside[set_aside] = moved;
                    set_aside += 1u;
                }
            }
        }
        // The names set aside, put in their places now that every other name is in its own.
        for (uint32_t i = 0; i < set_aside; i += 1u)
        {
            uint32_t at = tape_ident_slot_hash(idents, aside + i) & mask & ~1u;
            while (slots[at].id != 0)
            {
                at = (at + 1u) & mask;
            }
            slots[at] = aside[i];
            slot_of[aside[i].id] = at;
        }
        idents->spare = NULL;
        idents->slots = slots;
        idents->capacity = capacity;
        idents->mask = mask;
        idents->limit = capacity / 5u * 3u;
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
    if (length <= BUSTER_TAPE_IDENT_LENGTH_MAX && idents->count + 1u < idents->id_capacity && (uint64_t)idents->bytes_used + length + 33u < idents->bytes_capacity)
    {
        if (__builtin_expect(idents->bytes_used >= (UINT32_C(3) << 19) && idents->bytes_huge == 0 && idents->arena != NULL, 0))
        {
            idents->bytes_huge = 1u;
            tape_arena_promote_huge_tail(idents->arena, idents->bytes, idents->bytes_capacity, idents->bytes_used);
        }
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
        if (idents->name_of != NULL)
        {
            idents->name_of[id] = (uint64_t)length << 32 | idents->bytes_used;
        }
        // A name of 63 bytes or fewer, nearly every one, with its terminating zero as one store of 64 bytes (zeros past
        // it, where the next name goes), where the bytes have that room: a call of memcpy for some 13 bytes cost three
        // times the copy (#3743, a system header's thousands of new names).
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

static __attribute__((noinline)) TapeSlot* tape_intern_slot_slow(TapeIdents* idents, uint32_t pair_at, __m128i key, const uint8_t* text, uint32_t length)
{
    const uint32_t mask = idents->mask;
    TapeSlot* const pair = idents->slots + pair_at;
    TapeSlot* result = NULL;
    if (pair[0].id == 0 || pair[1].id == 0)
    {
        const uint32_t empty_at = pair_at + (pair[0].id != 0 ? 1u : 0u);
        const uint32_t id = tape_ident_insert(idents, empty_at, key, text, length);
        result = id != 0 ? idents->slots + idents->slot_of[id] : NULL;
    }
    else
    {
        uint32_t at = (pair_at + 2u) & mask;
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

// The slot of a name, made at its first sight: NULL only when the tables are full. No byte past the name is read.
// The slot's address is good until the next new name (the table may grow); its id for good.
static inline __attribute__((always_inline)) TapeSlot* tape_intern_slot(TapeIdents* idents, const uint8_t* text, uint32_t length)
{
    const __m256i first32 = tape_ident_first32(text, length);
    const __m128i key = _mm256_castsi256_si128(first32);
    const uint32_t at = tape_ident_name_hash(first32, text, length) & idents->mask & ~1u;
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
    else
    {
        result = tape_intern_slot_slow(idents, at, key, text, length);
    }
    return result;
}

static inline uint32_t tape_intern_id(TapeIdents* idents, const uint8_t* text, uint32_t length)
{
    const TapeSlot* const slot = tape_intern_slot(idents, text, length);
    return slot != NULL ? slot->id : 0;
}

static __attribute__((noinline, cold)) const TapeSlot* tape_ident_find_slot_slow(const TapeIdents* idents, const uint8_t* text, uint32_t length, __m128i key, uint32_t at)
{
    const uint32_t mask = idents->mask;
    const TapeSlot* result = NULL;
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
            result = slot;
            searching = false;
        }
        else
        {
            at = (at + 1u) & mask;
        }
    }
    return result;
}

static inline __attribute__((always_inline)) const TapeSlot* tape_ident_find_slot(const TapeIdents* idents, const uint8_t* text, uint32_t length)
{
    const TapeSlot* result = NULL;
    if (__builtin_expect(length != 0 && length <= BUSTER_TAPE_IDENT_LENGTH_MAX, 1))
    {
        const __m256i first32 = tape_ident_first32(text, length);
        const __m128i key = _mm256_castsi256_si128(first32);
        const uint32_t mask = idents->mask;
        const uint32_t at = tape_ident_name_hash(first32, text, length) & mask & ~1u;
        const TapeSlot* const pair = idents->slots + at;
        const uint32_t d0 = ((uint32_t)_mm_movemask_epi8(_mm_cmpeq_epi8(key, _mm_loadu_si128((const __m128i*)pair[0].name))) ^ 0xffffu) | (pair[0].length ^ length);
        const uint32_t d1 = ((uint32_t)_mm_movemask_epi8(_mm_cmpeq_epi8(key, _mm_loadu_si128((const __m128i*)pair[1].name))) ^ 0xffffu) | (pair[1].length ^ length);
        if (d0 == 0 && (length <= 16u || memcmp(idents->bytes + pair[0].text + 16u, text + 16u, length - 16u) == 0))
        {
            result = pair;
        }
        else if (d1 == 0 && (length <= 16u || memcmp(idents->bytes + pair[1].text + 16u, text + 16u, length - 16u) == 0))
        {
            result = pair + 1u;
        }
        else if (__builtin_expect(pair[0].id != 0 && pair[1].id != 0, 0))
        {
            result = tape_ident_find_slot_slow(idents, text, length, key, (at + 2u) & mask);
        }
    }
    return result;
}

static uint32_t tape_ident_find(const TapeIdents* idents, const uint8_t* text, uint32_t length)
{
    const TapeSlot* const slot = tape_ident_find_slot(idents, text, length);
    return slot != NULL ? slot->id : 0;
}

// A name's id (0 when the tables are full), from text that need not be padded: tape_intern_slot reads no byte past
// the name (its loads are masked to the length), so the name is read where it is. (A padded copy on the stack took a
// frame of 4 KB, a fresh page of the stack in an empty unit's compile, #3820.)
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

// The table of the names by id (name_of), for a front about to run on a thread of its own (c_tape_pipe.c): the names
// interned so far written into it, the later ones as they are interned. Whether it could be had.
static bool tape_idents_name_table(TapeIdents* idents, TapeArena* arena)
{
    uint64_t* const name_of = (uint64_t*)tape_arena_span(arena, (uint64_t)BUSTER_TAPE_IDENT_SLOTS_MAX * sizeof(uint64_t));
    for (uint32_t id = 1; id <= idents->count && name_of != NULL; id += 1)
    {
        const TapeSlot* const slot = idents->slots + idents->slot_of[id];
        name_of[id] = (uint64_t)slot->length << 32 | slot->text;
    }
    idents->name_of = name_of;
    return name_of != NULL;
}

// A name's text and its length. Where the front runs on a thread of its own they come from name_of, which no growth
// of the table moves: the generator asks while the front interns (the id itself came with a published window, after
// the name was written).
static inline const char* tape_ident_text(const TapeIdents* idents, uint32_t id)
{
    const uint32_t text = idents->name_of != NULL ? (uint32_t)idents->name_of[id] : idents->slots[idents->slot_of[id]].text;
    return (const char*)(idents->bytes + text);
}

static inline uint32_t tape_ident_length(const TapeIdents* idents, uint32_t id)
{
    return idents->name_of != NULL ? (uint32_t)(idents->name_of[id] >> 32) : idents->slots[idents->slot_of[id]].length;
}

// Whether a keyword's spelling is one in the unit's language: `gnu` has `asm` and `typeof`, `c23` the C23 spellings,
// `c99` restrict (and inline, which GNU's modes have before C99 too).
static inline bool tape_keyword_wanted(const TapeKeyword* kw, bool gnu, bool c23, bool c99)
{
    return kw->when == 0 || (kw->when == BUSTER_TAPE_KEYWORD_GNU && gnu) || (kw->when == BUSTER_TAPE_KEYWORD_C23 && c23) ||
           (kw->when == BUSTER_TAPE_KEYWORD_C99 && c99) || (kw->when == BUSTER_TAPE_KEYWORD_C99_GNU && (c99 || gnu)) ||
           (kw->kind == TAPE_KW_TYPEOF && c23);
}

// The keywords, each spelling a slot with its kind.
// Batched 4-wide VAESENC4 hashing + parallel slot prefetch + direct insertion into the fresh table (#3743).
#define BUSTER_TAPE_KEYWORD_ROOM 256u
_Static_assert(BUSTER_TAPE_KEYWORD_SPELLINGS <= BUSTER_TAPE_KEYWORD_ROOM, "every keyword's spelling fits the batch");
static bool tape_idents_keywords(TapeIdents* idents, bool gnu, bool c23, bool c99)
{
    bool ok = true;
    if (idents->count == 0 && idents->capacity >= 1024u)
    {
        uint8_t picked[BUSTER_TAPE_KEYWORD_ROOM];
        uint32_t n = 0;
        for (uint32_t i = 0; i < BUSTER_TAPE_KEYWORD_SPELLINGS; i += 1u)
        {
            picked[n] = (uint8_t)i;
            n += (uint32_t)tape_keyword_wanted(tape_keywords + i, gnu, c23, c99);
        }
        TapeSlot* const slots = idents->slots;
        uint32_t* const slot_of = idents->slot_of;
        uint8_t* const bytes = idents->bytes;
        const uint32_t mask = idents->mask;
        const uint32_t pmask = mask & ~1u;
        _Alignas(64) __m128i keys[BUSTER_TAPE_KEYWORD_ROOM];
        _Alignas(64) uint32_t hashes[BUSTER_TAPE_KEYWORD_ROOM];
        for (uint32_t j = 0; j < n; j += 1u)
        {
            const TapeKeyword* const kw = tape_keywords + picked[j];
            const __m256i v = tape_ident_first32((const uint8_t*)kw->text, kw->length);
            const __m128i c = _mm256_castsi256_si128(v);
            keys[j] = c;
            const uint32_t h = tape_ident_name_hash(v, (const uint8_t*)kw->text, kw->length);
            hashes[j] = h;
            _mm_prefetch((const char*)(slots + (h & pmask)), _MM_HINT_T0);
        }
        uint32_t bytes_used = idents->bytes_used;
        for (uint32_t i = 0; i < n; i += 1u)
        {
            const TapeKeyword* const kw = tape_keywords + picked[i];
            const uint32_t id = i + 1u;
            const uint32_t length = kw->length;
            uint32_t at = hashes[i] & pmask;
            while (slots[at].id != 0)
            {
                at = (at + 1u) & mask;
            }
            TapeSlot* const slot = slots + at;
            _mm_storeu_si128((__m128i*)slot->name, keys[i]);
            slot->id = id;
            slot->data = id;
            slot->length = (uint16_t)length;
            slot->text = bytes_used;
            slot->kind = kw->kind;
            slot->flags = 0;
            slot_of[id] = at;
            memcpy(bytes + bytes_used, kw->text, length + 1u);
            bytes_used += length + 1u;
        }
        idents->count = n;
        idents->bytes_used = bytes_used;
    }
    else
    {
        for (uint32_t i = 0; i < BUSTER_TAPE_KEYWORD_SPELLINGS && ok; i += 1)
        {
            const TapeKeyword* const keyword = tape_keywords + i;
            if (tape_keyword_wanted(keyword, gnu, c23, c99))
            {
                TapeSlot* const slot = tape_intern_slot(idents, (const uint8_t*)keyword->text, keyword->length);
                ok = slot != NULL;
                if (ok)
                {
                    slot->kind = keyword->kind;
                    slot->data = slot->id;
                }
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
    TAPE_NUMBER_FLOAT16,   // a _Float16 constant (f16): bits the value as a double's, which holds every _Float16 value
    TAPE_NUMBER_FLOAT128,  // a __float128 constant (GNU's q or Q, #4801): bits and text as a long double's
    TAPE_NUMBER_IFLOAT,    // GNU's imaginary constants (an i or j suffix, #4252): a float _Complex whose real part is a
    TAPE_NUMBER_IDOUBLE,   // zero and whose imaginary part the constant is, bits and text as TAPE_NUMBER_FLOAT's; a
    TAPE_NUMBER_ILDOUBLE   // double _Complex's as TAPE_NUMBER_DOUBLE's; a long double _Complex's as TAPE_NUMBER_LDOUBLE's
} TapeNumberType;

// A number whose consumer reads its spelling (TapeNumber.text a string of the tape's): a long double's, a __float128's and
// an imaginary long double's.
#define BUSTER_TAPE_NUMBER_SPELLED(type) ((type) == TAPE_NUMBER_LDOUBLE || (type) == TAPE_NUMBER_FLOAT128 || (type) == TAPE_NUMBER_ILDOUBLE)

// An integer zero from a character literal keeps its spelling kind for pointer comparisons.
#define BUSTER_TAPE_NUMBER_NULL_CHAR UINT32_MAX
// A nonzero integer constant written in hexadecimal, octal or binary: a bit pattern, whose conversion to a signed type of
// as many bits as its value needs clang keeps quiet (its isSameWidthConstantConversion; `char c = 0xe2` is quiet,
// `char c = 226` -Wconstant-conversion). A long's or a long long's is marked so in its TapeNumber's text; an int that a
// narrower type's width would hold so, 0x80 to 0xff and 0x8000 to 0xffff (BUSTER_TAPE_BIT_PATTERN_EDGE), is a
// TAPE_INT_PATTERN token instead, and any other int can't be one a conversion of its width changes.
#define BUSTER_TAPE_NUMBER_BIT_PATTERN (UINT32_MAX - 1u)
// A TapeNumber a character constant holds (a zero's is BUSTER_TAPE_NUMBER_NULL_CHAR, above): its text says so, and the
// expression's engine marks its value a literal's for -Wstring-plus-char (#4729), as a pattern's mark rides its number.
#define BUSTER_TAPE_NUMBER_CHAR (UINT32_MAX - 2u)
#define BUSTER_TAPE_BIT_PATTERN_EDGE(value) (((value) >> 7) == 1u || ((value) >> 15) == 1u)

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
    uint8_t flags;         // BUSTER_TAPE_STRING_*
    uint8_t pad[2];
};

// What clang's unevaluated strings (a _Static_assert's message, an attribute's string argument) refuse or warn of in a
// literal (#3820): a numeric escape (\x or octal) or GNU's \e, its error (other escapes the front doesn't take leave
// anyway), and a u8 prefix (-Winvalid-unevaluated-string, as `prefix` is for the others).
#define BUSTER_TAPE_STRING_NUMERIC 1u
#define BUSTER_TAPE_STRING_U8 2u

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

// Where the tokens of a unit stop being a system header's and start being the user's, or the other way (#4718):
// at the global sequence number of the first token of the new kind (Tape.sys_base is a window's first token's;
// a token's is its window base plus its index). The front writes one only where a file is entered or left, or
// `#pragma GCC system_header` turns its file into a system header's: per file switch, not per token, in every
// variant (the plain one has no origins or line files to ask). The generator defers a static nodebug body only
// where its `{` is a system header's (tape_cc_system_token); a user's own body is compiled at its definition
// even where nothing refers to it, as clang checks it there.
typedef struct TapeSysTrans TapeSysTrans;
struct TapeSysTrans
{
    uint64_t seq;
    uint8_t system;
    uint8_t pad[7];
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

#if BUSTER_TAPE_REPORT
// The reporting variant's (#4403): a token's place when it was not written where it lies in a file's text (a macro's
// expansion's token, a directive's, a text the front made).
#define BUSTER_TAPE_PLACE_NONE UINT32_MAX
#define BUSTER_TAPE_INCLUSION_NONE UINT32_MAX

// A file as the unit entered it once: its text, its name as the search joined it (clang's spelling, #4368), and the
// #include that entered it (`parent`: the inclusion that directive's file is; `parent_place`: the directive's #). The
// main file has no parent.
typedef struct TapeInclusion TapeInclusion;
struct TapeInclusion
{
    uint32_t text;         // its bytes, from Tape.front_text
    uint32_t text_length;
    uint32_t path;         // its name, in Tape.report_names
    uint32_t path_length;
    uint32_t parent;
    uint32_t parent_place;
    uint8_t system;        // a system header's: clang says nothing of what is in one
    uint8_t exact;         // its lines are the text's own and its name its own: no #line, and no text the front made
};
#endif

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
    TapeIdents* names;     // the identifiers its tokens name: its own `idents`, or, for the generator's view of a
                           // piped tape (c_tape_pipe.c), the front's tape's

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

    TapeSysTrans* sys_trans;   // the system/user transitions of the unit so far (#4718, above); a piped view's
    uint32_t sys_trans_count;  // is a published window's snapshot of the front's, whose written entries never change
    uint32_t sys_trans_capacity;
    uint64_t sys_base;         // the global sequence number of kinds[0] in the window
    uint8_t sys_initial;       // a system header's tokens before the first transition (0: the user's)

    const char* bail;      // why the unit left the path, or NULL
    bool bail_reportable;  // ... for a warning the reporting variant says (#4403, CTapeRequest.out_bail_reportable)
    uint64_t tokens;       // the tokens refills have delivered so far (a count for reports)

    TapeArena* arena;
    void* front;           // the front's own state
    struct TapePipe* pipe; // for the generator's view of a piped tape: the pipe its windows come through
                           // (tape_pipe_refill, not tape_refill); NULL otherwise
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
#if BUSTER_TAPE_REPORT
    // The reporting variant's (#4403), beside kinds and data: where each token of the window starts in the text
    // (BUSTER_TAPE_PLACE_NONE: nowhere it was written) and the inclusion that text is. The text is the front's
    // (front_text), and the names too, where they stand after the last refill.
    uint32_t* places;
    uint32_t* origins;
    TapeInclusion* inclusions;
    uint32_t inclusion_count;
    uint32_t inclusion_capacity;
    const uint8_t* report_names;
    bool report_mapped;    // a #pragma mapped a diagnostic: what clang says after it is not the command's alone
#endif
};

// The front's: more tokens (see above). Defined by the front the unit is built with.
static uint32_t tape_refill(Tape* tape, uint32_t keep);
// The same for the generator's view of a piped tape (Tape.pipe), whose front runs on a thread of its own: the window
// is the view's, the tokens the same. Defined by c_tape_pipe.c.
static void tape_pipe_refill(Tape* view, uint32_t keep);

// On-demand lex+expand of one deferred raw system-header function at its original macro state (#3743).
static bool tape_front_lex_raw_func(Tape* tape, uint32_t rf_idx, uint8_t* out_kinds, uint32_t* out_data, uint32_t max_tokens, uint32_t* out_count);
// The same for the generator's view of a piped tape (Tape.pipe), served on the front's thread when running.
static bool tape_pipe_lex_raw_func(Tape* view, uint32_t rf_idx, uint8_t* out_kinds, uint32_t* out_data, uint32_t max_tokens, uint32_t* out_count);

// Position-independent inline assembly template cache (alignment == 1, zero fixups). Persists across units in
// CTapeLaneCache so multi-unit builds (musl) assemble syscall/atomic templates once per lane instead of per TU (#4637).
#define BUSTER_TAPE_ASM_CACHE 128u
#define BUSTER_TAPE_ASM_CACHE_BYTES 32768u

typedef struct TapeAsmCache TapeAsmCache;
struct TapeAsmCache
{
    uint32_t text_hash[BUSTER_TAPE_ASM_CACHE] __attribute__((aligned(64)));
    uint32_t text[BUSTER_TAPE_ASM_CACHE];
    uint32_t text_length[BUSTER_TAPE_ASM_CACHE];
    uint32_t code[BUSTER_TAPE_ASM_CACHE];
    uint32_t code_size[BUSTER_TAPE_ASM_CACHE];
    uint32_t count;
    uint32_t used;
    uint8_t pool[BUSTER_TAPE_ASM_CACHE_BYTES];
};

#endif
