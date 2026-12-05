// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Fused AVX-512 streaming lexer and C17 preprocessor for the direct-to-ELF path (#2850), a file's text in two
// passes on one lane (#3703's step 3, docs/direct-path-redesign.md).
//
// Design:
//   - Pass A, the scan (FastScan): the text 64 bytes a block, a step of blocks at a time, into two words a block (the
//     comments' bytes; the literals' bytes after their opening quotes) and the list of the '#' that start directive
//     lines. Nothing after it decides on a '/' or a quote.
//   - Pass B, the windows (FastWindow): the text between two directive lines as raw tokens on the text's own grid of
//     64 bytes, from the scan's words; then each window's names resolved against the names' table, whose slot holds
//     the token an occurrence emits, and the stream's tokens copied in bulk up to the next event (a macro's call, a
//     token that is fast_lex_one's). A directive's line is an event between two windows.
//   - A window carries nothing to the next one but the names' table (and whether its last name's '(' is an identity
//     macro's): what the lanes of step 4 need.
//   - Zero whole-file raw-token or refined-token arrays, and no whole-file masks: the scan runs a step ahead of the
//     windows, its words and theirs in the first-level cache.
//   - An inactive #if/#ifdef group is a walk along the scan's list of directive lines: nothing of it is lexed.
//   - Identifiers are interned in a table of slots, two a cache line, a name of up to 16 bytes inline in its slot.
//   - All C17 / GNU keywords are pre-interned at fixed low IdentIds so keyword recognition is a single
//     integer compare, and macro activity is a 1-bit-per-IdentId L1-resident bitset.
//   - Include guards (#ifndef G ... #define G ... #endif) and #pragma once are cached by path so repeated
//     system header includes perform zero syscalls.
//   - Strictly iterative (no recursion) to satisfy buster's call-graph rule.
//   - On any syntax/preprocessing error, warning-producing directive (#warning, #error, diagnostic pragmas),
//     or unsupported exotic construct, sets bailout=true so the driver falls back cleanly to the full pipeline.

#ifndef BUSTER_C_DIRECT_LEX_INCLUDED
#define BUSTER_C_DIRECT_LEX_INCLUDED

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/mman.h>
#include <math.h>
#include <time.h>
#include <immintrin.h>

#if defined(BUSTER_HOST_STATIC) && BUSTER_HOST_STATIC
#define BUSTER_DIRECT_HOT __attribute__((section(".text.buster_checker")))
#else
#define BUSTER_DIRECT_HOT
#endif

// ---------------------------------------------------------------------------------------------------------------------
// Token kinds (fits in uint8_t, 0..127 so AVX-512 vpermi2b 128-byte LUTs index directly by kind)

typedef enum FastTokKind
{
    FTOK_EOF = 0,
    FTOK_IDENT = 1,
    FTOK_INT_LIT = 2,       // integer literal (small value inline in data, or index into num_pool)
    FTOK_FLOAT_LIT = 3,     // floating-point literal (index into num_pool / str_pool)
    FTOK_CHAR_LIT = 4,      // character literal (code point in data)
    FTOK_STR_LIT = 5,       // string literal (index into lit_pool: offset + length)

    // Single & multi-char punctuators (6..63)
    FTOK_LPAREN = 6,        // (
    FTOK_RPAREN = 7,        // )
    FTOK_LBRACE = 8,        // {
    FTOK_RBRACE = 9,        // }
    FTOK_LBRACKET = 10,     // [
    FTOK_RBRACKET = 11,     // ]
    FTOK_SEMI = 12,         // ;
    FTOK_COMMA = 13,        // ,
    FTOK_DOT = 14,          // .
    FTOK_ARROW = 15,        // ->
    FTOK_ELLIPSIS = 16,     // ...
    FTOK_QUESTION = 17,     // ?
    FTOK_COLON = 18,        // :
    FTOK_TILDE = 19,        // ~
    FTOK_BANG = 20,         // !
    FTOK_INC = 21,          // ++
    FTOK_DEC = 22,          // --
    FTOK_PLUS = 23,         // +
    FTOK_MINUS = 24,        // -
    FTOK_STAR = 25,         // *
    FTOK_SLASH = 26,        // /
    FTOK_PERCENT = 27,      // %
    FTOK_AMP = 28,          // &
    FTOK_PIPE = 29,         // |
    FTOK_CARET = 30,        // ^
    FTOK_LSHIFT = 31,       // <<
    FTOK_RSHIFT = 32,       // >>
    FTOK_LT = 33,           // <
    FTOK_LE = 34,           // <=
    FTOK_GT = 35,           // >
    FTOK_GE = 36,           // >=
    FTOK_EQ = 37,           // ==
    FTOK_NE = 38,           // !=
    FTOK_LAND = 39,         // &&
    FTOK_LOR = 40,          // ||
    FTOK_ASSIGN = 41,       // =
    FTOK_ADD_ASSIGN = 42,   // +=
    FTOK_SUB_ASSIGN = 43,   // -=
    FTOK_MUL_ASSIGN = 44,   // *=
    FTOK_DIV_ASSIGN = 45,   // /=
    FTOK_MOD_ASSIGN = 46,   // %=
    FTOK_AND_ASSIGN = 47,   // &=
    FTOK_OR_ASSIGN = 48,    // |=
    FTOK_XOR_ASSIGN = 49,   // ^=
    FTOK_SHL_ASSIGN = 50,   // <<=
    FTOK_SHR_ASSIGN = 51,   // >>=
    FTOK_HASH = 52,         // #
    FTOK_HASHHASH = 53,     // ##
    // A number the full pipeline diagnoses where it is used, as clang does (#3577): an invalid suffix, a base without
    // digits, an integer past 64 bits, a floating value out of its type's range. A macro may hold one; the compiler's
    // stream, #if and # or ## refuse it.
    FTOK_BAD_LITERAL = 54,

    // C17 / GNU keywords (64..125)
    FTOK_KW_AUTO = 64,
    FTOK_KW_BREAK = 65,
    FTOK_KW_CASE = 66,
    FTOK_KW_CHAR = 67,
    FTOK_KW_CONST = 68,
    FTOK_KW_CONTINUE = 69,
    FTOK_KW_DEFAULT = 70,
    FTOK_KW_DO = 71,
    FTOK_KW_DOUBLE = 72,
    FTOK_KW_ELSE = 73,
    FTOK_KW_ENUM = 74,
    FTOK_KW_EXTERN = 75,
    FTOK_KW_FLOAT = 76,
    FTOK_KW_FOR = 77,
    FTOK_KW_GOTO = 78,
    FTOK_KW_IF = 79,
    FTOK_KW_INLINE = 80,
    FTOK_KW_INT = 81,
    FTOK_KW_LONG = 82,
    FTOK_KW_REGISTER = 83,
    FTOK_KW_RESTRICT = 84,
    FTOK_KW_RETURN = 85,
    FTOK_KW_SHORT = 86,
    FTOK_KW_SIGNED = 87,
    FTOK_KW_SIZEOF = 88,
    FTOK_KW_STATIC = 89,
    FTOK_KW_STRUCT = 90,
    FTOK_KW_SWITCH = 91,
    FTOK_KW_TYPEDEF = 92,
    FTOK_KW_UNION = 93,
    FTOK_KW_UNSIGNED = 94,
    FTOK_KW_VOID = 95,
    FTOK_KW_VOLATILE = 96,
    FTOK_KW_WHILE = 97,
    FTOK_KW_ALIGNAS = 98,
    FTOK_KW_ALIGNOF = 99,
    FTOK_KW_ATOMIC = 100,
    FTOK_KW_BOOL = 101,
    FTOK_KW_COMPLEX = 102,
    FTOK_KW_GENERIC = 103,
    FTOK_KW_IMAGINARY = 104,
    FTOK_KW_NORETURN = 105,
    FTOK_KW_STATIC_ASSERT = 106,
    FTOK_KW_THREAD_LOCAL = 107,
    FTOK_KW_ATTRIBUTE = 108,
    FTOK_KW_ASM = 109,
    FTOK_KW_EXTENSION = 110,
    FTOK_KW_TYPEOF = 111,
    FTOK_KW_INT128 = 112,
    FTOK_KW_FLOAT128 = 113,
    FTOK_KW_FLOAT16 = 114,
    FTOK_KW_BUILTIN_VA_LIST = 115,
    FTOK_KW_BUILTIN_VA_START = 116,
    FTOK_KW_BUILTIN_VA_ARG = 117,
    FTOK_KW_BUILTIN_VA_END = 118,
    FTOK_KW_BUILTIN_VA_COPY = 119,
    FTOK_KW_BUILTIN_OFFSETOF = 120,
    FTOK_KW_FUNC = 121,      // __func__ / __FUNCTION__ / __PRETTY_FUNCTION__
    FTOK_INT_U32 = 122,      // inline u32 unsigned integer literal
    FTOK_INT_I64 = 123,      // num_pool[data] signed 64-bit integer literal
    FTOK_INT_U64 = 124,      // num_pool[data] unsigned 64-bit integer literal
    FTOK_FLOAT32 = 125,      // num_pool[data] float (32-bit IEEE bits)
    FTOK_FLOAT80 = 126,      // long double literal
    FTOK_PP_OTHER = 127,     // raw PP token
    FTOK_KIND_COUNT = 128
} FastTokKind;

// Whether a preprocessing token's kind is a name's, an identifier's or a keyword's: its data is then an IdentId, which
// a macro or a builtin may be asked about. The kinds past the keywords' are no names: a stray byte's token
// (FTOK_PP_OTHER) has the byte as its data, which a test of `kind >= 64` took for the IdentId of whatever name had that
// number, and expanded as its macro.
#define BUSTER_FTOK_IS_NAME(kind) ((kind) == FTOK_IDENT || (uint32_t)(kind) - 64u < 58u)

// Token flags (uint8_t)
#define BUSTER_FTOK_BOL         0x01u   // first token on line
#define BUSTER_FTOK_SPACE       0x02u   // preceded by whitespace or comment
#define BUSTER_FTOK_UNSIGNED    0x04u   // integer literal has U suffix
#define BUSTER_FTOK_LONG        0x08u   // integer literal has L suffix (or float has f suffix)
#define BUSTER_FTOK_LONGLONG    0x10u   // integer literal has LL suffix (or float has L suffix)
#define BUSTER_FTOK_HEX         0x20u   // hex/octal integer literal (unsigned promotion allowed)
#define BUSTER_FTOK_IN_POOL     0x40u   // INT_LIT payload is index into num_pool (not inline u32)
#define BUSTER_FTOK_BLUE        0x80u   // macro-expansion blue-painted (cannot expand again)
// A character constant with an escape or a prefix keeps its spelling in the literal pool, at the token's extra (#3577:
// # and ## spell it as written); an integer with a base or a suffix always does.
#define BUSTER_FTOK_SPELLED     BUSTER_FTOK_HEX

// #3667: the data of a `for` or `while` the preprocessor read from a file's text, in place of its IdentId, which the
// statement compiler reads where the loop's body is a lone `;` (fast_cc_empty_statement, -Wempty-body) and nothing else
// does: this mark, and in the main file (never a system header) BUSTER_FTOK_PLACED_MAIN and its first byte's offset;
// in another file the file's system-header bit then and its first byte's address's low 29 bits, by which the statement
// compiler finds the mapping the compile kept of the file. One an expansion gives keeps its IdentId.
#define BUSTER_FTOK_PLACED          0x80000000u
#define BUSTER_FTOK_PLACED_MAIN     0x40000000u
#define BUSTER_FTOK_PLACED_OFFSET   0x3fffffffu
#define BUSTER_FTOK_PLACED_SYSTEM   0x20000000u
#define BUSTER_FTOK_PLACED_ADDRESS  0x1fffffffu

// Compact 8-byte token
typedef struct FastTok FastTok;
struct FastTok
{
    uint8_t kind;
    uint8_t flags;
    uint16_t extra;   // string/literal flags or wide/prefix kind or param index in macro body
    uint32_t data;    // ident_id (IDENT/KW), inline u32 or num_pool index (INT/FLOAT), lit_pool index (STR)
};
_Static_assert(sizeof(FastTok) == 8u && offsetof(FastTok, kind) == 0u && offsetof(FastTok, flags) == 1u, "a token's word: its kind's byte, then its flags'");

// A token made in a register and given back whole. A token written a field at a time and then loaded whole waits for
// its stores to leave the store buffer: Zen 5 forwards a store to a load only when the load lies inside that one store
// (#2850's profile on the 9700X: 956 K failed forwards a compile of sqlite3.c, a fifth of them fast_lex_one's token).
static inline FastTok fast_tok_make(uint32_t kind, uint32_t flags, uint32_t extra, uint32_t data)
{
    const uint64_t bits = (uint64_t)(kind & 0xffu) | ((uint64_t)(flags & 0xffu) << 8) | ((uint64_t)(extra & 0xffffu) << 16) | ((uint64_t)data << 32);
    FastTok tok;
    memcpy(&tok, &bits, sizeof(tok));
    return tok;
}

// A lexed literal and where its text ends, in two registers.
typedef struct FastLexed FastLexed;
struct FastLexed
{
    const uint8_t* p;
    FastTok tok;
};

// Literal pool slice (for string literals and float/large-int source text)
typedef struct FastLitSlice FastLitSlice;
struct FastLitSlice
{
    uint32_t offset;
    uint32_t length;
    uint32_t escaped;   // nonzero when a string literal's spelling has an escape (#3577)
};

#define BUSTER_FLIT_GNU_ESCAPE 2u

// ---------------------------------------------------------------------------------------------------------------------
// Lightweight bump allocator for c_direct (uses mmap with MADV_HUGEPAGE; zero libc malloc overhead)

typedef struct FastArena FastArena;
struct FastArena
{
    uint8_t* base;
    uint64_t used;
    uint64_t committed;
    uint64_t reserved;
};

static bool fast_arena_init(FastArena* a, uint64_t reserve_bytes, bool avoid_huge_pages)
{
    bool ok = false;
    a->base = NULL;
    a->used = 0;
    a->committed = 0;
    a->reserved = 0;
    // Sparse small compiles and concurrent workers use base pages. Larger single-worker compiles inherit system THP.
    int flags = MAP_PRIVATE | MAP_ANONYMOUS;
#ifdef MAP_STACK
    if (avoid_huge_pages)
    {
        flags |= MAP_STACK;
    }
#endif
    void* mem = mmap(NULL, reserve_bytes, PROT_READ | PROT_WRITE, flags, -1, 0);
    if (mem != MAP_FAILED)
    {
        if (avoid_huge_pages)
        {
            (void)madvise(mem, reserve_bytes, MADV_NOHUGEPAGE);
        }
        a->base = (uint8_t*)mem;
        a->committed = reserve_bytes;
        a->reserved = reserve_bytes;
        ok = true;
    }
    return ok;
}

static void fast_arena_destroy(FastArena* a)
{
    if (a->base != NULL)
    {
        (void)munmap(a->base, a->reserved);
        a->base = NULL;
        a->used = 0;
        a->committed = 0;
        a->reserved = 0;
    }
}

static void* fast_arena_alloc(FastArena* a, uint64_t size, uint64_t align)
{
    void* result = NULL;
    const uint64_t mask = align - 1u;
    const uint64_t aligned = (a->used + mask) & ~mask;
    // (An arena that failed to map, or was destroyed, has no base and reserves nothing.)
    if (a->base != NULL && aligned + size <= a->reserved)
    {
        result = a->base + aligned;
        a->used = aligned + size;
    }
    return result;
}

// ---------------------------------------------------------------------------------------------------------------------
// The names' table (#3703): identifiers interned in slots that hold what an occurrence emits.
//
// A name has an IdentId, an entry by that id (its spelling, its keyword, its macro) and a slot. The slot holds the
// name itself, up to 16 bytes inline as two words (a longer name's 128-bit hash, its length's low byte and a mark),
// beside what a plain occurrence of the name in a file's text emits: the token's kind and data as the stream has them,
// and flags that say where the stream's own tokens stop. So one lookup answers a keyword, a macro whose body is one
// token, an empty macro and an identity macro, and the window's names' loop (fast_pp_window_names) has no branch on a
// name. fast_pp_name_slot writes that part of a slot wherever the name's meaning changes (a #define, an #undef, the
// language mode).
//
// A bucket is a cache line of two slots: a lookup loads one line and compares both. A name its bucket's two slots don't
// hold is in a later bucket's (fast_ident_find walks them), or new. A long name's hit compares its text, which the
// entry has.
//
// A large unit starts with 2^15 buckets (2 MB: #3703's record measured 1 MB and 0.5 MB 6% and 20% slower on
// sqlite3.c's 257,242 lookups of 13,851 names, the names past their bucket's two slots costing more than the smaller
// table saves). A small unit (#3592) starts with 2^11, 128 KB, and doubles them as its names reach five eighths of
// the slots: a unit of musl's has 670 to 6,325 names, 1,423 the median, and from 2^8 buckets its table was made
// again two to five times before the unit's own text (3,815 times over the 1,355 units; 230 from 2^11). A small
// unit's block of slots is asked for whole (fast_ident_slots_alloc).

#define BUSTER_FIDENT_MAX_IDS            49152u
// A bit set's words, one bit an IdentId: the macros' (FastIdentTable.macro_bits).
#define BUSTER_FIDENT_BIT_WORDS          (BUSTER_FIDENT_MAX_IDS / 64u + 1u)
#define BUSTER_FIDENT_BUCKET_BITS        15u
#define BUSTER_FIDENT_SMALL_BUCKET_BITS  11u
// The table doubles where the names reach five eighths of its slots, and holds every IdentId at 2^16 buckets.
#define BUSTER_FIDENT_MAX_BUCKET_BITS    16u
#define BUSTER_FIDENT_LONG_MARK          (UINT64_C(1) << 63)

// What an occurrence of a name does to the stream's own tokens (FastNameSlot.flags, and a window token's flags).
#define BUSTER_FSLOT_STOP         0x01u   // they stop here: the macro's handler makes what follows (fast_pp_window_macro)
#define BUSTER_FSLOT_DROP         0x02u   // an empty object-like macro: the name goes
#define BUSTER_FSLOT_IDENTITY     0x04u   // a one-parameter identity macro: the name goes where a '(' follows it
#define BUSTER_FSLOT_CHECK        0x08u   // a one-token macro whose token is a name: that token, unless the name is a macro's now
#define BUSTER_FSLOT_EVENT        0x0fu

typedef struct FastNameSlot FastNameSlot;
struct FastNameSlot
{
    uint64_t k0;          // the name's first 8 bytes, zero-padded; a long name's hash (never 0; 0 is an empty slot)
    uint64_t k1;          // its next 8; a long name's second hash, its length's low byte and BUSTER_FIDENT_LONG_MARK
    uint32_t data;        // what an occurrence emits: the name's IdentId, or a one-token macro's token's data
    uint32_t placed;      // all ones for `for` and `while`, whose data is their place in the text (BUSTER_FTOK_PLACED)
    uint8_t kind;         // ... and its kind
    uint8_t flags;        // BUSTER_FSLOT_*
    uint8_t base_kind;    // FTOK_IDENT or the keyword's kind: the name's token where no macro replaces it
    uint8_t pad;
    uint32_t id;          // the name's IdentId
};
_Static_assert(sizeof(FastNameSlot) == 32u, "a name's slot is half a cache line");

typedef struct FastIdentEntry FastIdentEntry;
struct FastIdentEntry
{
    uint32_t str_offset;
    uint16_t length;
    uint8_t kw_kind;      // 0 if ordinary identifier, else FastTokKind (64..125)
    uint8_t pp_kw;        // preprocessor directive / special keyword code
    uint32_t macro_idx;   // 0 if not a macro, else 1-based index into macro table
    uint32_t slot;        // the name's slot's place in the table
};

typedef enum FastPPKw
{
    FPP_KW_NONE = 0,
    FPP_KW_IF,
    FPP_KW_IFDEF,
    FPP_KW_IFNDEF,
    FPP_KW_ELIF,
    FPP_KW_ELSE,
    FPP_KW_ENDIF,
    FPP_KW_DEFINE,
    FPP_KW_UNDEF,
    FPP_KW_INCLUDE,
    FPP_KW_INCLUDE_NEXT,
    FPP_KW_LINE,
    FPP_KW_PRAGMA,
    FPP_KW_ERROR,
    FPP_KW_WARNING,
    FPP_KW_EMBED,
    FPP_KW_DEFINED,
    FPP_KW_VA_ARGS,
    FPP_KW_VA_OPT,
    FPP_KW_LINE_MACRO,
    FPP_KW_FILE_MACRO,
    FPP_KW_COUNTER_MACRO,
    FPP_KW_DATE_MACRO,
    FPP_KW_TIME_MACRO,
    FPP_KW_BASE_FILE_MACRO,
    FPP_KW_INCLUDE_LEVEL_MACRO,
    FPP_KW_PRAGMA_OP,
    FPP_KW_TIMESTAMP_MACRO,
    FPP_KW_FILE_NAME_MACRO,
    FPP_KW_HAS_BUILTIN,
    FPP_KW_HAS_ATTRIBUTE,
    FPP_KW_HAS_FEATURE,
    FPP_KW_HAS_EXTENSION,
    FPP_KW_HAS_INCLUDE,
    FPP_KW_HAS_INCLUDE_NEXT,
    FPP_KW_HAS_C_ATTRIBUTE,
    FPP_KW_BUILDING_MODULE,
    FPP_KW_HAS_WARNING,
    FPP_KW_IS_IDENTIFIER,
    FPP_KW_HAS_DECLSPEC_ATTRIBUTE,
    FPP_KW_HAS_EMBED,
    FPP_KW_HAS_CONSTEXPR_BUILTIN,
    FPP_KW_IS_TARGET_ARCH,
    FPP_KW_IS_TARGET_VENDOR,
    FPP_KW_IS_TARGET_OS,
    FPP_KW_IS_TARGET_ENVIRONMENT,
    FPP_KW_IS_TARGET_VARIANT_OS,
    FPP_KW_IS_TARGET_VARIANT_ENVIRONMENT,
    FPP_KW_ONCE,
    FPP_KW_ELIFDEF,
    FPP_KW_ELIFNDEF,
    FPP_KW_FORMAT_FUNCTION, // printf, fprintf, sprintf, snprintf: the full pipeline checks their formats (#3577)
    // #3577: library functions whose calls the full pipeline checks by name: the memcpy family's sizes
    // (-Wsizeof-pointer-memaccess, a superset of its names: MEMACCESS to FORTIFY_BCOPY), the destinations of those that
    // write and of strcpy, stpcpy and strcat (-Wfortify-source, by how the amount is given: FORTIFY_MEMORY to
    // STRING_COPY), and the integer and floating absolute values' arguments (-Wabsolute-value).
    FPP_KW_MEMACCESS_FUNCTION,
    FPP_KW_FORTIFY_MEMORY_FUNCTION,
    FPP_KW_FORTIFY_LIMITED_FUNCTION,
    FPP_KW_FORTIFY_BZERO_FUNCTION,
    FPP_KW_FORTIFY_BCOPY_FUNCTION,
    FPP_KW_STRING_COPY_FUNCTION,
    FPP_KW_ABS_FUNCTION,
    FPP_KW_FABS_FUNCTION
} FastPPKw;

// The full pipeline's builtin macros (#3577), __LINE__ to __is_target_variant_environment: each is defined (defined(),
// #ifdef), and none may be defined or undefined quietly. The direct path expands __LINE__ to _Pragma and answers the
// queries in #if; __TIMESTAMP__, __FILE_NAME__ and a query outside #if are refused.
#define BUSTER_FPP_KW_LAST_BUILTIN FPP_KW_IS_TARGET_VARIANT_ENVIRONMENT

typedef struct FastIdentTable FastIdentTable;
struct FastIdentTable
{
    FastNameSlot* slots;       // 2 << bucket_bits of them, 64-byte aligned: a bucket is a line of two
    uint32_t bucket_bits;
    uint32_t bucket_shift;     // 64 - bucket_bits: a key's hash >> bucket_shift is its bucket
    uint32_t grow_at;          // the count of names at which the table doubles (UINT32_MAX where it can't)
    bool whole;                // a small unit's: a block of slots is asked for whole (fast_ident_slots_alloc)

    FastIdentEntry* entries;   // 1-based [1 .. count]
    uint32_t count;
    uint32_t capacity;

    uint64_t* macro_bits;      // 1 bit per IdentId (L1-resident fast check!)

    char* strings;             // contiguous NUL-terminated identifier text buffer
    uint64_t str_used;
    uint64_t str_cap;

    uint32_t va_opt_id;        // __VA_OPT__'s IdentId, a seed's (#3577: a macro body's check)

    const uint64_t* waiting;   // the definitions that wait for their names (FastPP.waiting_index), or NULL where none
    const uint64_t* waiting_bits; // ... a bit for each of their hashes' BUSTER_FWAITING_BITS values (FastPP.waiting_bits)
    uint32_t waiting_mask;     // ... its slots' count less one

    FastArena* arena;
};

// The definitions that wait for their names' first use (#3703, fast_pp_definitions_wait): an entry is a macro's index
// under the high half of its name's key's hash, whose low bits are the entry's place; 0 is a free one. The index
// starts with BUSTER_FWAITING_SLOTS and doubles as the definitions reach five eighths of its slots.
#define BUSTER_FWAITING_SLOTS     1024u
#define BUSTER_FWAITING_MAX_SLOTS 32768u
// A name is asked about in the index only where its hash's bit is set among these: 4 KB that stay in the first-level
// cache, where the index is a line fetched for each name a unit meets for the first time (16,900 of them in a
// sqlite3.c compile, of which 574 are a waiting definition's).
#define BUSTER_FWAITING_BITS      32768u
static bool fast_pp_definition_binds(FastIdentTable* t, uint32_t id, uint32_t index, const uint8_t* text, uint32_t len);

static inline uint64_t fast_hash_ident(const uint8_t* p, uint32_t len)
{
    uint64_t h = (uint64_t)len * UINT64_C(0x9e3779b97f4a7c15);
    if (len >= 8u)
    {
        uint64_t w0 = 0;
        uint64_t w1 = 0;
        memcpy(&w0, p, 8);
        memcpy(&w1, p + len - 8u, 8);
        h ^= w0 * UINT64_C(0xbf58476d1ce4e5b9);
        h = (h << 31) | (h >> 33);
        h ^= w1 * UINT64_C(0x94d049bb133111eb);
        if (__builtin_expect(len > 16u, 0))
        {
            for (uint32_t i = 8u; i + 8u < len; i += 8u)
            {
                uint64_t wi = 0;
                memcpy(&wi, p + i, 8);
                h ^= wi * UINT64_C(0x517cc1b727220a95);
                h = (h << 27) | (h >> 37);
            }
        }
    }
    else if (len >= 4u)
    {
        uint32_t a = 0;
        uint32_t b = 0;
        memcpy(&a, p, 4);
        memcpy(&b, p + len - 4u, 4);
        h ^= ((uint64_t)a | ((uint64_t)b << 32)) * UINT64_C(0xbf58476d1ce4e5b9);
    }
    else if (len != 0u)
    {
        uint64_t w = (uint64_t)p[0] | ((uint64_t)p[len >> 1] << 8) | ((uint64_t)p[len - 1u] << 16);
        h ^= w * UINT64_C(0xbf58476d1ce4e5b9);
    }
    h ^= h >> 30;
    h *= UINT64_C(0xbf58476d1ce4e5b9);
    h ^= h >> 27;
    return h;
}

// A key's hash: one multiply of its two words to 128 bits, folded. Its top bucket_bits bits are the bucket.
static inline uint64_t fast_ident_key_hash(uint64_t k0, uint64_t k1)
{
    const __uint128_t product = (__uint128_t)(k0 ^ UINT64_C(0x9e3779b97f4a7c15)) * (k1 ^ UINT64_C(0xc2b2ae3d27d4eb4f));
    return (uint64_t)product ^ (uint64_t)(product >> 64);
}

// A long name's two words (more than 16 bytes at `p`): a hash of all its bytes, its length's low byte and the mark no
// name of 16 bytes or fewer has (an identifier's bytes are ASCII's).
static inline void fast_ident_long_key(const uint8_t* p, uint32_t len, uint64_t* k0, uint64_t* k1)
{
    uint64_t a;
    uint64_t b;
    uint64_t c;
    uint64_t d;
    memcpy(&a, p, 8);
    memcpy(&b, p + 8, 8);
    memcpy(&c, p + len - 16u, 8);
    memcpy(&d, p + len - 8u, 8);
    __uint128_t m1 = (__uint128_t)(a ^ UINT64_C(0x9e3779b97f4a7c15)) * (d ^ UINT64_C(0xc2b2ae3d27d4eb4f));
    const __uint128_t m2 = (__uint128_t)(b ^ UINT64_C(0x165667b19e3779f9)) * (c ^ UINT64_C(0x27d4eb2f165667c5));
    if (__builtin_expect(len > 32u, 0))
    {
        // The bytes between the first and the last sixteen.
        for (uint32_t i = 16u; i + 16u < len; i += 8u)
        {
            uint64_t w;
            memcpy(&w, p + i, 8);
            m1 = (__uint128_t)((uint64_t)m1 ^ w ^ UINT64_C(0xff51afd7ed558ccd)) * ((uint64_t)(m1 >> 64) ^ UINT64_C(0xc4ceb9fe1a85ec53));
        }
    }
    *k0 = ((uint64_t)m1 ^ (uint64_t)(m2 >> 64)) | 1u;
    *k1 = ((((uint64_t)(m1 >> 64) ^ (uint64_t)m2) & ~UINT64_C(0xff)) | (len & 0xffu)) | BUSTER_FIDENT_LONG_MARK;
}

// madvise's request for a range's pages now, writable (Linux 5.14's MADV_POPULATE_WRITE, by its number: a C library's
// headers may be older than the kernel). An older kernel refuses the request, and the pages fault as they are touched.
#define BUSTER_FIDENT_POPULATE 23

// A zero-filled block of slots for 2^bucket_bits buckets, or NULL. `whole`: its pages are asked for in one call (a
// small unit's, whose arenas have base pages). A slot is read before it is written, and a page of the arena that is
// read first faults twice, when it is read and when it is written: 64 faults for a small unit's first 32 pages, a
// quarter of the faults of a unit of musl's.
static FastNameSlot* fast_ident_slots_alloc(FastArena* arena, uint32_t bucket_bits, bool whole)
{
    const uint64_t bytes = ((uint64_t)2 << bucket_bits) * sizeof(FastNameSlot);
    FastNameSlot* const slots = (FastNameSlot*)fast_arena_alloc(arena, bytes, 4096);
    if (whole && slots != NULL)
    {
        (void)madvise(slots, bytes, BUSTER_FIDENT_POPULATE);
    }
    return slots;
}

// The table's slots set, with what follows from their count.
static void fast_ident_slots_set(FastIdentTable* t, FastNameSlot* slots, uint32_t bucket_bits)
{
    const uint32_t slot_count = 2u << bucket_bits;
    t->slots = slots;
    t->bucket_bits = bucket_bits;
    t->bucket_shift = 64u - bucket_bits;
    t->grow_at = bucket_bits < BUSTER_FIDENT_MAX_BUCKET_BITS ? slot_count / 8u * 5u : UINT32_MAX;
}

// Twice the buckets, in a new zero-filled block: each slot to the first free one from its key's bucket on, in the old
// table's order, so that names of one bucket keep their order. A caller's slot pointer is stale after it. Without room
// in the arena the table stays, and is not asked to grow again.
static __attribute__((noinline)) bool fast_ident_grow(FastIdentTable* t)
{
    const uint32_t old_bits = t->bucket_bits;
    const uint32_t new_bits = old_bits + 1u;
    const uint32_t old_count = 2u << old_bits;
    const uint32_t new_mask = (1u << new_bits) - 1u;
    FastNameSlot* const old_slots = t->slots;
    FastNameSlot* const new_slots = fast_ident_slots_alloc(t->arena, new_bits, t->whole);
    const bool grown = new_slots != NULL;
    if (grown)
    {
        const uint32_t new_shift = 64u - new_bits;
        for (uint32_t i = 0; i < old_count; i += 1)
        {
            if (old_slots[i].k0 != 0)
            {
                uint32_t bucket = (uint32_t)(fast_ident_key_hash(old_slots[i].k0, old_slots[i].k1) >> new_shift);
                uint32_t place = 2u * bucket;
                while (new_slots[place].k0 != 0)
                {
                    place += 1u;
                    if (new_slots[place].k0 != 0)
                    {
                        bucket = (bucket + 1u) & new_mask;
                        place = 2u * bucket;
                    }
                }
                new_slots[place] = old_slots[i];
                t->entries[old_slots[i].id].slot = place;
            }
        }
        fast_ident_slots_set(t, new_slots, new_bits);
    }
    else
    {
        t->grow_at = UINT32_MAX;
    }
    return grown;
}

// Whether the long name of `slot` is the `len` bytes at `p`.
static inline bool fast_ident_long_same(const FastIdentTable* t, const FastNameSlot* slot, const uint8_t* p, uint32_t len)
{
    const FastIdentEntry* const entry = t->entries + slot->id;
    return entry->length == len && memcmp(t->strings + entry->str_offset, p, len) == 0;
}

// The slot of the name whose key is (k0, k1), the `len` bytes at `text`, from its bucket on: where it is, or a new one
// with a new IdentId, an identifier's. NULL where the table has no room for another name (or the key is no name's: an
// empty spelling's). The table may grow here: a slot pointer from before is stale.
static __attribute__((noinline)) FastNameSlot* fast_ident_find(FastIdentTable* t, uint64_t k0, uint64_t k1, const uint8_t* text, uint32_t len)
{
    FastNameSlot* found = NULL;
    const bool is_long = (k1 & BUSTER_FIDENT_LONG_MARK) != 0 && len > 16u;
    bool searching = k0 != 0;
    while (searching)
    {
        FastNameSlot* const slots = t->slots;
        const uint32_t mask = (1u << t->bucket_bits) - 1u;
        uint32_t bucket = (uint32_t)(fast_ident_key_hash(k0, k1) >> t->bucket_shift);
        FastNameSlot* empty = NULL;
        while (found == NULL && empty == NULL)
        {
            FastNameSlot* const pair = slots + 2u * (size_t)bucket;
            for (uint32_t i = 0; i < 2u && found == NULL && empty == NULL; i += 1)
            {
                FastNameSlot* const slot = pair + i;
                if (slot->k0 == 0)
                {
                    empty = slot;
                }
                else if (slot->k0 == k0 && slot->k1 == k1 && (!is_long || fast_ident_long_same(t, slot, text, len)))
                {
                    found = slot;
                }
            }
            bucket = (bucket + 1u) & mask;
        }
        searching = false;
        if (found == NULL)
        {
            // A new name. The table doubles first where its names reach its limit, and the search starts again.
            const uint32_t slot_count = 2u << t->bucket_bits;
            if (t->count >= t->grow_at && fast_ident_grow(t))
            {
                searching = true;
            }
            else if (t->count + 1u < t->capacity && t->count + 1u < slot_count / 8u * 7u && t->str_used + len + 1u <= t->str_cap && len <= 65535u)
            {
                const uint32_t id = ++t->count;
                const uint32_t off = (uint32_t)t->str_used;
                memcpy(t->strings + off, text, len);
                t->strings[off + len] = '\0';
                t->str_used += len + 1u;
                t->entries[id] = (FastIdentEntry){
                    .str_offset = off,
                    .length = (uint16_t)len,
                    .kw_kind = 0,
                    .pp_kw = 0,
                    .macro_idx = 0,
                    .slot = (uint32_t)(empty - slots),
                };
                *empty = (FastNameSlot){
                    .k0 = k0,
                    .k1 = k1,
                    .data = id,
                    .placed = 0,
                    .kind = FTOK_IDENT,
                    .flags = 0,
                    .base_kind = FTOK_IDENT,
                    .id = id,
                };
                found = empty;
                // A name's first use: where a definition waits for it, it is that macro's from here on.
                const uint32_t tag = (uint32_t)(fast_ident_key_hash(k0, k1) >> 32);
                if (t->waiting != NULL && ((t->waiting_bits[(tag % BUSTER_FWAITING_BITS) >> 6] >> (tag & 63u)) & 1u) != 0)
                {
                    uint32_t place = tag & t->waiting_mask;
                    uint64_t waits = t->waiting[place];
                    while (waits != 0 && !((uint32_t)(waits >> 32) == tag && fast_pp_definition_binds(t, id, (uint32_t)waits, text, len)))
                    {
                        place = (place + 1u) & t->waiting_mask;
                        waits = t->waiting[place];
                    }
                }
            }
        }
    }
    return found;
}

// The slot of the name whose key is (k0, k1), the `len` bytes at `text`, where the table has the name, else NULL:
// fast_ident_find's search, and no new name. This is the walk from the key's bucket on, for a name its bucket's two
// slots don't answer.
static __attribute__((noinline)) const FastNameSlot* fast_ident_seek_far(const FastIdentTable* t, uint64_t k0, uint64_t k1, const uint8_t* text, uint32_t len)
{
    const FastNameSlot* const slots = t->slots;
    const uint32_t mask = (1u << t->bucket_bits) - 1u;
    const bool is_long = (k1 & BUSTER_FIDENT_LONG_MARK) != 0 && len > 16u;
    uint32_t bucket = (uint32_t)(fast_ident_key_hash(k0, k1) >> t->bucket_shift);
    const FastNameSlot* found = NULL;
    bool ended = k0 == 0;
    while (found == NULL && !ended)
    {
        const FastNameSlot* const pair = slots + 2u * (size_t)bucket;
        const bool first = pair[0].k0 == k0 && pair[0].k1 == k1 && (!is_long || fast_ident_long_same(t, pair, text, len));
        const bool second = pair[1].k0 == k0 && pair[1].k1 == k1 && (!is_long || fast_ident_long_same(t, pair + 1, text, len));
        found = first ? pair : second ? pair + 1 : NULL;
        ended = pair[0].k0 == 0 || pair[1].k0 == 0;
        bucket = (bucket + 1u) & mask;
    }
    return found;
}

// ... and the search itself: the bucket's two slots at once, as fast_ident_lookup compares them. The name is one of
// them, or in neither and nowhere where one of the two is free; any other case is the walk's.
static inline __attribute__((always_inline)) const FastNameSlot* fast_ident_seek(const FastIdentTable* t, uint64_t k0, uint64_t k1, const uint8_t* text, uint32_t len)
{
    const FastNameSlot* const pair = t->slots + 2u * (size_t)(fast_ident_key_hash(k0, k1) >> t->bucket_shift);
    const uint64_t miss0 = (pair[0].k0 ^ k0) | (pair[0].k1 ^ k1);
    const uint64_t miss1 = (pair[1].k0 ^ k0) | (pair[1].k1 ^ k1);
    const FastNameSlot* slot = pair + (miss0 != 0);
    const bool hit = ((uint32_t)(miss0 == 0) | (uint32_t)(miss1 == 0)) != 0 && k0 != 0 && len <= 16u;
    const bool none = ((uint32_t)(miss0 != 0) & (uint32_t)(miss1 != 0)) != 0 && ((uint32_t)(pair[0].k0 == 0) | (uint32_t)(pair[1].k0 == 0)) != 0;
    if (__builtin_expect(!hit, 0))
    {
        slot = none ? NULL : fast_ident_seek_far(t, k0, k1, text, len);
    }
    return slot;
}

// A name's two words where eight bytes are readable at `p`, as a text's name has: fast_ident_key's words, by two loads.
static inline void fast_ident_key_text(const uint8_t* p, uint32_t len, uint64_t* k0, uint64_t* k1)
{
    if (__builtin_expect(len <= 16u, 1))
    {
        uint64_t first;
        memcpy(&first, p, sizeof(first));
        *k0 = _bzhi_u64(first, len * 8u);
        *k1 = 0;
        if (len > 8u)
        {
            // The bytes from the ninth on are the top ones of the name's last eight.
            uint64_t last;
            memcpy(&last, p + len - 8u, sizeof(last));
            *k1 = last >> ((16u - len) * 8u);
        }
    }
    else
    {
        fast_ident_long_key(p, len, k0, k1);
    }
}

// A name's two words: its bytes where it has 16 at most, else its hash (fast_ident_long_key). Reads those bytes alone.
static inline void fast_ident_key(const uint8_t* text, uint32_t len, uint64_t* k0, uint64_t* k1)
{
    if (len <= 16u)
    {
        uint8_t padded[16] = { 0 };
        memcpy(padded, text, len);
        memcpy(k0, padded, 8);
        memcpy(k1, padded + 8, 8);
    }
    else
    {
        fast_ident_long_key(text, len, k0, k1);
    }
}

// The IdentId of the `len` bytes at `text`, interned where they are new; 0 where the table is full. Reads those bytes
// alone.
static BUSTER_DIRECT_HOT uint32_t fast_ident_intern(FastIdentTable* t, const uint8_t* text, uint32_t len)
{
    uint64_t k0 = 0;
    uint64_t k1 = 0;
    fast_ident_key(text, len, &k0, &k1);
    const FastNameSlot* const slot = fast_ident_find(t, k0, k1, text, len);
    return slot != NULL ? slot->id : 0u;
}

static uint32_t fast_ident_intern_cstr(FastIdentTable* t, const char* s)
{
    return fast_ident_intern(t, (const uint8_t*)s, (uint32_t)strlen(s));
}

// A name's slot by its IdentId.
static inline FastNameSlot* fast_ident_slot(const FastIdentTable* t, uint32_t id)
{
    return t->slots + t->entries[id].slot;
}

// `small`: the table at a small unit's size (BUSTER_FIDENT_SMALL_BUCKET_BITS), growing with its names.
static bool fast_ident_init(FastIdentTable* t, FastArena* arena, bool small)
{
    memset(t, 0, sizeof(*t));
    t->arena = arena;
    t->capacity = BUSTER_FIDENT_MAX_IDS;
    t->str_cap = UINT64_C(1) * 1024u * 1024u;

    const uint32_t bucket_bits = small ? BUSTER_FIDENT_SMALL_BUCKET_BITS : BUSTER_FIDENT_BUCKET_BITS;
    // The arena's pages are zero: every slot is empty.
    t->whole = small;
    fast_ident_slots_set(t, fast_ident_slots_alloc(arena, bucket_bits, small), bucket_bits);
    t->entries = (FastIdentEntry*)fast_arena_alloc(arena, (uint64_t)t->capacity * sizeof(FastIdentEntry), 64);
    t->macro_bits = (uint64_t*)fast_arena_alloc(arena, BUSTER_FIDENT_BIT_WORDS * sizeof(uint64_t), 64);
    // A long name's hit compares its text with memcmp, and a short one's key is its slot's: no load passes a spelling.
    t->strings = (char*)fast_arena_alloc(arena, t->str_cap + 7u, 64);

    bool ok = t->slots != NULL && t->entries != NULL && t->macro_bits != NULL && t->strings != NULL;
    if (ok)
    {
        // Pre-seed C17 and GNU keywords
        typedef struct KwSeed KwSeed;
        struct KwSeed
        {
            const char* name;
            uint8_t kw;
            uint8_t pp;
        };
        static const KwSeed seeds[] = {
            { "auto", FTOK_KW_AUTO, 0 },
            { "break", FTOK_KW_BREAK, 0 },
            { "case", FTOK_KW_CASE, 0 },
            { "char", FTOK_KW_CHAR, 0 },
            { "const", FTOK_KW_CONST, 0 },
            { "__const", FTOK_KW_CONST, 0 },
            { "__const__", FTOK_KW_CONST, 0 },
            { "continue", FTOK_KW_CONTINUE, 0 },
            { "default", FTOK_KW_DEFAULT, 0 },
            { "do", FTOK_KW_DO, 0 },
            { "double", FTOK_KW_DOUBLE, 0 },
            { "else", FTOK_KW_ELSE, FPP_KW_ELSE },
            { "enum", FTOK_KW_ENUM, 0 },
            { "extern", FTOK_KW_EXTERN, 0 },
            { "float", FTOK_KW_FLOAT, 0 },
            { "for", FTOK_KW_FOR, 0 },
            { "goto", FTOK_KW_GOTO, 0 },
            { "if", FTOK_KW_IF, FPP_KW_IF },
            { "inline", FTOK_KW_INLINE, 0 },
            { "__inline", FTOK_KW_INLINE, 0 },
            { "__inline__", FTOK_KW_INLINE, 0 },
            { "int", FTOK_KW_INT, 0 },
            { "long", FTOK_KW_LONG, 0 },
            { "register", FTOK_KW_REGISTER, 0 },
            { "restrict", FTOK_KW_RESTRICT, 0 },
            { "__restrict", FTOK_KW_RESTRICT, 0 },
            { "__restrict__", FTOK_KW_RESTRICT, 0 },
            { "return", FTOK_KW_RETURN, 0 },
            { "short", FTOK_KW_SHORT, 0 },
            { "signed", FTOK_KW_SIGNED, 0 },
            { "__signed", FTOK_KW_SIGNED, 0 },
            { "__signed__", FTOK_KW_SIGNED, 0 },
            { "sizeof", FTOK_KW_SIZEOF, 0 },
            { "static", FTOK_KW_STATIC, 0 },
            { "struct", FTOK_KW_STRUCT, 0 },
            { "switch", FTOK_KW_SWITCH, 0 },
            { "typedef", FTOK_KW_TYPEDEF, 0 },
            { "union", FTOK_KW_UNION, 0 },
            { "unsigned", FTOK_KW_UNSIGNED, 0 },
            { "void", FTOK_KW_VOID, 0 },
            { "volatile", FTOK_KW_VOLATILE, 0 },
            { "__volatile", FTOK_KW_VOLATILE, 0 },
            { "__volatile__", FTOK_KW_VOLATILE, 0 },
            { "while", FTOK_KW_WHILE, 0 },
            { "_Alignas", FTOK_KW_ALIGNAS, 0 },
            { "_Alignof", FTOK_KW_ALIGNOF, 0 },
            { "__alignof", FTOK_KW_ALIGNOF, 0 },
            { "__alignof__", FTOK_KW_ALIGNOF, 0 },
            { "_Atomic", FTOK_KW_ATOMIC, 0 },
            { "_Bool", FTOK_KW_BOOL, 0 },
            { "_Complex", FTOK_KW_COMPLEX, 0 },
            { "__complex__", FTOK_KW_COMPLEX, 0 },
            { "_Generic", FTOK_KW_GENERIC, 0 },
            { "_Imaginary", FTOK_KW_IMAGINARY, 0 },
            { "_Noreturn", FTOK_KW_NORETURN, 0 },
            { "_Static_assert", FTOK_KW_STATIC_ASSERT, 0 },
            { "_Thread_local", FTOK_KW_THREAD_LOCAL, 0 },
            { "__thread", FTOK_KW_THREAD_LOCAL, 0 },
            { "__attribute__", FTOK_KW_ATTRIBUTE, 0 },
            { "__attribute", FTOK_KW_ATTRIBUTE, 0 },
            { "asm", FTOK_KW_ASM, 0 },
            { "__asm", FTOK_KW_ASM, 0 },
            { "__asm__", FTOK_KW_ASM, 0 },
            { "__extension__", FTOK_KW_EXTENSION, 0 },
            { "typeof", FTOK_KW_TYPEOF, 0 },
            { "__typeof", FTOK_KW_TYPEOF, 0 },
            { "__typeof__", FTOK_KW_TYPEOF, 0 },
            { "__int128", FTOK_KW_INT128, 0 },
            { "__int128_t", FTOK_KW_INT128, 0 },
            { "__uint128_t", FTOK_KW_INT128, 0 },
            // _Float128, _Float32, _Float64, _Float32x and _Float64x are identifiers, as the full pipeline lexes them:
            // glibc's floatn headers name them with typedefs (#3577).
            { "__float128", FTOK_KW_FLOAT128, 0 },
            { "_Float16", FTOK_KW_FLOAT16, 0 },
            { "__builtin_va_list", FTOK_KW_BUILTIN_VA_LIST, 0 },
            { "__builtin_va_start", FTOK_KW_BUILTIN_VA_START, 0 },
            { "__builtin_va_arg", FTOK_KW_BUILTIN_VA_ARG, 0 },
            { "__builtin_va_end", FTOK_KW_BUILTIN_VA_END, 0 },
            { "__builtin_va_copy", FTOK_KW_BUILTIN_VA_COPY, 0 },
            { "__builtin_offsetof", FTOK_KW_BUILTIN_OFFSETOF, 0 },
            { "__func__", FTOK_KW_FUNC, 0 },
            { "__FUNCTION__", FTOK_KW_FUNC, 0 },
            { "__PRETTY_FUNCTION__", FTOK_KW_FUNC, 0 },
            // Preprocessor directive & special identifiers
            { "ifdef", 0, FPP_KW_IFDEF },
            { "ifndef", 0, FPP_KW_IFNDEF },
            { "elif", 0, FPP_KW_ELIF },
            { "elifdef", 0, FPP_KW_ELIFDEF },
            { "elifndef", 0, FPP_KW_ELIFNDEF },
            { "endif", 0, FPP_KW_ENDIF },
            { "define", 0, FPP_KW_DEFINE },
            { "undef", 0, FPP_KW_UNDEF },
            { "include", 0, FPP_KW_INCLUDE },
            { "include_next", 0, FPP_KW_INCLUDE_NEXT },
            { "line", 0, FPP_KW_LINE },
            { "pragma", 0, FPP_KW_PRAGMA },
            { "error", 0, FPP_KW_ERROR },
            { "warning", 0, FPP_KW_WARNING },
            { "embed", 0, FPP_KW_EMBED },
            { "defined", 0, FPP_KW_DEFINED },
            { "__VA_ARGS__", 0, FPP_KW_VA_ARGS },
            { "__VA_OPT__", 0, FPP_KW_VA_OPT },
            { "__LINE__", 0, FPP_KW_LINE_MACRO },
            { "__FILE__", 0, FPP_KW_FILE_MACRO },
            { "__COUNTER__", 0, FPP_KW_COUNTER_MACRO },
            { "__DATE__", 0, FPP_KW_DATE_MACRO },
            { "__TIME__", 0, FPP_KW_TIME_MACRO },
            { "__BASE_FILE__", 0, FPP_KW_BASE_FILE_MACRO },
            { "__INCLUDE_LEVEL__", 0, FPP_KW_INCLUDE_LEVEL_MACRO },
            { "_Pragma", 0, FPP_KW_PRAGMA_OP },
            { "__has_builtin", 0, FPP_KW_HAS_BUILTIN },
            { "__has_attribute", 0, FPP_KW_HAS_ATTRIBUTE },
            { "__has_feature", 0, FPP_KW_HAS_FEATURE },
            { "__has_extension", 0, FPP_KW_HAS_EXTENSION },
            { "__has_include", 0, FPP_KW_HAS_INCLUDE },
            { "__has_include_next", 0, FPP_KW_HAS_INCLUDE_NEXT },
            { "__has_c_attribute", 0, FPP_KW_HAS_C_ATTRIBUTE },
            { "__building_module", 0, FPP_KW_BUILDING_MODULE },
            { "__has_warning", 0, FPP_KW_HAS_WARNING },
            { "__is_identifier", 0, FPP_KW_IS_IDENTIFIER },
            { "__TIMESTAMP__", 0, FPP_KW_TIMESTAMP_MACRO },
            { "__FILE_NAME__", 0, FPP_KW_FILE_NAME_MACRO },
            { "__has_declspec_attribute", 0, FPP_KW_HAS_DECLSPEC_ATTRIBUTE },
            { "__has_embed", 0, FPP_KW_HAS_EMBED },
            { "__has_constexpr_builtin", 0, FPP_KW_HAS_CONSTEXPR_BUILTIN },
            { "__is_target_arch", 0, FPP_KW_IS_TARGET_ARCH },
            { "__is_target_vendor", 0, FPP_KW_IS_TARGET_VENDOR },
            { "__is_target_os", 0, FPP_KW_IS_TARGET_OS },
            { "__is_target_environment", 0, FPP_KW_IS_TARGET_ENVIRONMENT },
            { "__is_target_variant_os", 0, FPP_KW_IS_TARGET_VARIANT_OS },
            { "__is_target_variant_environment", 0, FPP_KW_IS_TARGET_VARIANT_ENVIRONMENT },
            { "once", 0, FPP_KW_ONCE },
            { "printf", 0, FPP_KW_FORMAT_FUNCTION },
            { "fprintf", 0, FPP_KW_FORMAT_FUNCTION },
            { "sprintf", 0, FPP_KW_FORMAT_FUNCTION },
            { "snprintf", 0, FPP_KW_FORMAT_FUNCTION },
            { "memcpy", 0, FPP_KW_FORTIFY_MEMORY_FUNCTION },
            { "memmove", 0, FPP_KW_FORTIFY_MEMORY_FUNCTION },
            { "memset", 0, FPP_KW_FORTIFY_MEMORY_FUNCTION },
            { "memcmp", 0, FPP_KW_MEMACCESS_FUNCTION },
            { "bcmp", 0, FPP_KW_MEMACCESS_FUNCTION },
            { "bcopy", 0, FPP_KW_FORTIFY_BCOPY_FUNCTION },
            { "bzero", 0, FPP_KW_FORTIFY_BZERO_FUNCTION },
            { "mempcpy", 0, FPP_KW_FORTIFY_MEMORY_FUNCTION },
            { "memccpy", 0, FPP_KW_MEMACCESS_FUNCTION },
            { "strncpy", 0, FPP_KW_FORTIFY_LIMITED_FUNCTION },
            { "strncat", 0, FPP_KW_FORTIFY_LIMITED_FUNCTION },
            { "strncmp", 0, FPP_KW_MEMACCESS_FUNCTION },
            { "strncasecmp", 0, FPP_KW_MEMACCESS_FUNCTION },
            { "strndup", 0, FPP_KW_MEMACCESS_FUNCTION },
            { "stpncpy", 0, FPP_KW_FORTIFY_LIMITED_FUNCTION },
            { "strcpy", 0, FPP_KW_STRING_COPY_FUNCTION },
            { "stpcpy", 0, FPP_KW_STRING_COPY_FUNCTION },
            { "strcat", 0, FPP_KW_STRING_COPY_FUNCTION },
            { "abs", 0, FPP_KW_ABS_FUNCTION },
            { "labs", 0, FPP_KW_ABS_FUNCTION },
            { "llabs", 0, FPP_KW_ABS_FUNCTION },
            { "imaxabs", 0, FPP_KW_ABS_FUNCTION },
            { "fabs", 0, FPP_KW_FABS_FUNCTION },
            { "fabsf", 0, FPP_KW_FABS_FUNCTION },
            { "fabsl", 0, FPP_KW_FABS_FUNCTION },
        };
        for (uint32_t i = 0; i < (uint32_t)(sizeof(seeds) / sizeof(seeds[0])); i += 1)
        {
            const uint32_t id = fast_ident_intern_cstr(t, seeds[i].name);
            if (id == 0)
            {
                ok = false;
                break;
            }
            t->entries[id].kw_kind = seeds[i].kw;
            t->entries[id].pp_kw = seeds[i].pp;
            t->va_opt_id = seeds[i].pp == FPP_KW_VA_OPT ? id : t->va_opt_id;
            // A keyword's occurrence is its kind, and `for`'s and `while`'s data their place (#3667). The builtin
            // macros stop the stream's own tokens: no #define names them, so their slots are written here.
            FastNameSlot* const slot = fast_ident_slot(t, id);
            if (seeds[i].kw != 0)
            {
                slot->kind = seeds[i].kw;
                slot->base_kind = seeds[i].kw;
            }
            if (seeds[i].kw == FTOK_KW_WHILE || seeds[i].kw == FTOK_KW_FOR)
            {
                slot->placed = UINT32_MAX;
                slot->data = 0;
            }
            if (seeds[i].pp >= FPP_KW_LINE_MACRO && seeds[i].pp <= BUSTER_FPP_KW_LAST_BUILTIN)
            {
                t->macro_bits[id >> 6] |= (UINT64_C(1) << (id & 63u));
                slot->flags = BUSTER_FSLOT_STOP;
            }
        }
    }
    return ok;
}

// The IdentId of the `len` bytes at `p` and the name's token's kind, an identifier's or its keyword's (0 where the
// table is full). Its caller guarantees eight readable bytes at `p`; a name longer than that is read to its end only.
static inline uint32_t fast_ident_lookup(FastIdentTable* t, const uint8_t* p, uint32_t len, uint8_t* out_kind)
{
    uint64_t k0;
    uint64_t k1 = 0;
    const bool is_long = len > 16u;
    if (__builtin_expect(!is_long, 1))
    {
        uint64_t first;
        memcpy(&first, p, sizeof(first));
        k0 = _bzhi_u64(first, len * 8u);
        if (len > 8u)
        {
            // The bytes from the ninth on are the top ones of the name's last eight.
            uint64_t last;
            memcpy(&last, p + len - 8u, sizeof(last));
            k1 = last >> ((16u - len) * 8u);
        }
    }
    else
    {
        fast_ident_long_key(p, len, &k0, &k1);
    }
    const FastNameSlot* const pair = t->slots + 2u * (size_t)(fast_ident_key_hash(k0, k1) >> t->bucket_shift);
    const uint64_t miss0 = (pair[0].k0 ^ k0) | (pair[0].k1 ^ k1);
    const uint64_t miss1 = (pair[1].k0 ^ k0) | (pair[1].k1 ^ k1);
    const FastNameSlot* slot = pair + (miss0 != 0);
    if (__builtin_expect(((uint32_t)(miss0 != 0) & (uint32_t)(miss1 != 0)) != 0 || k0 == 0 || (is_long && !fast_ident_long_same(t, slot, p, len)), 0))
    {
        slot = fast_ident_find(t, k0, k1, p, len);
    }
    uint32_t id = 0;
    uint8_t kind = FTOK_IDENT;
    if (__builtin_expect(slot != NULL, 1))
    {
        id = slot->id;
        kind = slot->base_kind;
    }
    *out_kind = kind;
    return id;
}

static inline bool fast_ident_is_macro(const FastIdentTable* t, uint32_t id)
{
    return (t->macro_bits[id >> 6] & (UINT64_C(1) << (id & 63u))) != 0;
}

static inline void fast_ident_set_macro_bit(FastIdentTable* t, uint32_t id, bool active)
{
    const uint64_t mask = UINT64_C(1) << (id & 63u);
    if (active)
    {
        t->macro_bits[id >> 6] |= mask;
    }
    else
    {
        t->macro_bits[id >> 6] &= ~mask;
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// AVX-512 character classification & fast skippers (comments, whitespace, dead #if regions)

// Safe bounded 64-byte load: never reads past `end`
static inline __m512i fast_load64_bounded(const uint8_t* p, const uint8_t* end, uint32_t* out_avail)
{
    const uint64_t rem = (uint64_t)(end - p);
    __m512i v;
    if (__builtin_expect(rem >= 64u, 1))
    {
        *out_avail = 64u;
        v = _mm512_loadu_si512((const void*)p);
    }
    else
    {
        *out_avail = (uint32_t)rem;
        const __mmask64 m = rem == 0 ? 0u : (UINT64_C(1) << rem) - 1u;
        v = _mm512_maskz_loadu_epi8(m, (const void*)p);
    }
    return v;
}

// Skip /* ... */ starting IMMEDIATELY AFTER the opening "/*".
// Updates *line_count with number of '\n' crossed. Returns pointer immediately after "*/", or NULL if unterminated.
static const uint8_t* fast_skip_block_comment(const uint8_t* p, const uint8_t* end, uint32_t* line_count)
{
    const __m512i v_star = _mm512_set1_epi8('*');
    const __m512i v_slash = _mm512_set1_epi8('/');
    const __m512i v_nl = _mm512_set1_epi8('\n');
    uint64_t prev_star = 0;
    uint32_t lines = *line_count;
    const uint8_t* result = NULL;

    while (p < end)
    {
        uint32_t avail = 0;
        const __m512i v = fast_load64_bounded(p, end, &avail);
        const __mmask64 valid_mask = avail == 64u ? ~UINT64_C(0) : ((UINT64_C(1) << avail) - 1u);
        const __mmask64 stars = _mm512_cmpeq_epi8_mask(v, v_star) & valid_mask;
        const __mmask64 slashes = _mm512_cmpeq_epi8_mask(v, v_slash) & valid_mask;
        const __mmask64 nls = _mm512_cmpeq_epi8_mask(v, v_nl) & valid_mask;
        const __mmask64 close = ((stars << 1) | prev_star) & slashes;
        if (close != 0)
        {
            const uint32_t pos = (uint32_t)__builtin_ctzll(close);
            const __mmask64 before = pos == 0 ? 0u : ((UINT64_C(1) << pos) - 1u);
            lines += (uint32_t)__builtin_popcountll(nls & before);
            result = p + pos + 1u;
            break;
        }
        lines += (uint32_t)__builtin_popcountll(nls);
        prev_star = stars >> 63;
        p += avail;
    }
    *line_count = lines;
    return result;
}

// Skip // ... up to (but NOT consuming) the terminating '\n' (or end). Respects backslash-newline line splices.
static const uint8_t fast_char_class[256];

// Whether the newline at `newline` ends a line comment (its text from `comment`) that a backslash and blanks before the
// newline carry on by the full pipeline's reading: its line splice takes blanks between the two, and it warns of them
// (-Wbackslash-newline-escape). The direct path reads the comment's end there and leaves (#3703: it compiled the next
// line, which the full pipeline takes for the comment's). A backslash right before the newline, or before its '\r',
// is the splice both read.
static inline bool fast_line_comment_blank_splice(const uint8_t* comment, const uint8_t* newline)
{
    const uint8_t* q = newline;
    while (q > comment && (fast_char_class[q[-1]] & 8u) != 0)
    {
        q -= 1;
    }
    const bool plain = q == newline || (q + 1 == newline && *q == '\r');
    return !plain && q > comment && q[-1] == '\\';
}

static const uint8_t* fast_skip_line_comment(const uint8_t* p, const uint8_t* end, uint32_t* line_count)
{
    const __m512i v_nl = _mm512_set1_epi8('\n');
    uint32_t lines = *line_count;
    while (p < end)
    {
        uint32_t avail = 0;
        const __m512i v = fast_load64_bounded(p, end, &avail);
        const __mmask64 valid_mask = avail == 64u ? ~UINT64_C(0) : ((UINT64_C(1) << avail) - 1u);
        __mmask64 nls = _mm512_cmpeq_epi8_mask(v, v_nl) & valid_mask;
        bool done = false;
        while (nls != 0)
        {
            const uint32_t pos = (uint32_t)__builtin_ctzll(nls);
            const uint8_t* nl = p + pos;
            // Check for line splice (\ followed by optional \r before \n)
            const uint8_t* prev = nl;
            if (prev > p && prev[-1] == '\r')
            {
                prev -= 1;
            }
            if (prev > p && prev[-1] == '\\')
            {
                lines += 1u;
                nls &= nls - 1u;
                continue;
            }
            // Also check boundary splice at pos == 0 or pos == 1
            if (pos <= 1u && nl > p - 2)
            {
                const uint8_t* check = nl - 1;
                if (*check == '\r')
                {
                    check -= 1;
                }
                if (*check == '\\')
                {
                    lines += 1u;
                    nls &= nls - 1u;
                    continue;
                }
            }
            p = nl;
            done = true;
            break;
        }
        if (done)
        {
            break;
        }
        p += avail;
    }
    *line_count = lines;
    return p;
}

// Identifier character lookup table (1 for [A-Za-z0-9_$], 2 for [A-Za-z_$], 4 for [0-9], 8 for horizontal ws, 16 for the
// '/' that may start a comment before a skipped directive's name)
static const uint8_t fast_char_class[256] = {
    ['\t'] = 8, ['\v'] = 8, ['\f'] = 8, ['\r'] = 8, [' '] = 8, ['/'] = 16,
    ['0'] = 5, ['1'] = 5, ['2'] = 5, ['3'] = 5, ['4'] = 5, ['5'] = 5, ['6'] = 5, ['7'] = 5, ['8'] = 5, ['9'] = 5,
    ['A'] = 3, ['B'] = 3, ['C'] = 3, ['D'] = 3, ['E'] = 3, ['F'] = 3, ['G'] = 3, ['H'] = 3, ['I'] = 3, ['J'] = 3,
    ['K'] = 3, ['L'] = 3, ['M'] = 3, ['N'] = 3, ['O'] = 3, ['P'] = 3, ['Q'] = 3, ['R'] = 3, ['S'] = 3, ['T'] = 3,
    ['U'] = 3, ['V'] = 3, ['W'] = 3, ['X'] = 3, ['Y'] = 3, ['Z'] = 3, ['_'] = 3, ['$'] = 3,
    ['a'] = 3, ['b'] = 3, ['c'] = 3, ['d'] = 3, ['e'] = 3, ['f'] = 3, ['g'] = 3, ['h'] = 3, ['i'] = 3, ['j'] = 3,
    ['k'] = 3, ['l'] = 3, ['m'] = 3, ['n'] = 3, ['o'] = 3, ['p'] = 3, ['q'] = 3, ['r'] = 3, ['s'] = 3, ['t'] = 3,
    ['u'] = 3, ['v'] = 3, ['w'] = 3, ['x'] = 3, ['y'] = 3, ['z'] = 3,
};

// Raw string literals (#3600): R"d(...)d", in clang's GNU modes from C99 and the full pipeline's (pp_raw_strings), and
// also with C11's prefixes. The direct path doesn't lex one: a unit that has one leaves it, wherever the literal is,
// active text, a directive's line or a group the conditionals skip.

// Whether the identifier of `len` characters at `p`, a '"' after it, is a raw string literal's prefix: R or LR, and
// where `raw_strings` is 2 also u8R, uR and UR. Never where `raw_strings` is 0.
static bool fast_raw_prefix(const uint8_t* p, uint32_t len, uint8_t raw_strings)
{
    const bool utf = raw_strings == 2u;
    return raw_strings != 0 && ((len == 1u && p[0] == 'R') ||
                                (len == 2u && p[1] == 'R' && (p[0] == 'L' || (utf && (p[0] == 'u' || p[0] == 'U')))) ||
                                (len == 3u && utf && p[0] == 'u' && p[1] == '8' && p[2] == 'R'));
}

// Whether the '"' at `quote`, which opens a literal, opens a raw string literal: a raw prefix right before it, at a
// token's start (no identifier or number character, nor a byte past ASCII, before the prefix). Its callers ask only
// where the mode has raw string literals; `raw_strings` 2 takes C11's prefixes too.
static bool fast_raw_string_before(const uint8_t* base, const uint8_t* quote, uint8_t raw_strings)
{
    const uint8_t* start = quote - 1;
    bool result = quote > base && start[0] == 'R';
    if (result && raw_strings == 2u && start - base >= 2 && start[-2] == 'u' && start[-1] == '8')
    {
        start -= 2;
    }
    else if (result && start > base && (start[-1] == 'L' || (raw_strings == 2u && (start[-1] == 'u' || start[-1] == 'U'))))
    {
        start -= 1;
    }
    result = result && (start == base || ((fast_char_class[start[-1]] & 1u) == 0 && start[-1] < 0x80u));
    return result;
}

// AVX-512 identifier continuation length using vpshufb range test across 64 bytes
static inline uint32_t fast_scan_ident_len(const uint8_t* p, const uint8_t* end)
{
    uint32_t total = 0;
    const __m512i v_a = _mm512_set1_epi8('a');
    const __m512i v_z = _mm512_set1_epi8('z');
    const __m512i v_0 = _mm512_set1_epi8('0');
    const __m512i v_9 = _mm512_set1_epi8('9');
    const __m512i v_us = _mm512_set1_epi8('_');
    const __m512i v_dl = _mm512_set1_epi8('$');
    const __m512i v_lc = _mm512_set1_epi8(0x20);
    while (p < end)
    {
        uint32_t avail = 0;
        const __m512i v = fast_load64_bounded(p, end, &avail);
        const __m512i lower = _mm512_or_si512(v, v_lc);
        const __mmask64 is_alpha = _mm512_cmpge_epu8_mask(lower, v_a) & _mm512_cmple_epu8_mask(lower, v_z);
        const __mmask64 is_digit = _mm512_cmpge_epu8_mask(v, v_0) & _mm512_cmple_epu8_mask(v, v_9);
        const __mmask64 is_extra = _mm512_cmpeq_epi8_mask(v, v_us) | _mm512_cmpeq_epi8_mask(v, v_dl);
        const __mmask64 valid_mask = avail == 64u ? ~UINT64_C(0) : ((UINT64_C(1) << avail) - 1u);
        const __mmask64 cont = (is_alpha | is_digit | is_extra) & valid_mask;
        const __mmask64 stop = ~cont;
        if (stop != 0)
        {
            total += (uint32_t)__builtin_ctzll(stop);
            break;
        }
        total += avail;
        p += avail;
    }
    return total;
}

// Fast horizontal whitespace skip (64 bytes at a time when > 1 space)
static inline const uint8_t* fast_skip_hspace(const uint8_t* p, const uint8_t* end)
{
    while (p < end && (fast_char_class[*p] & 8u) != 0)
    {
        p += 1;
        if (p + 8 <= end && (fast_char_class[*p] & 8u) != 0 && (fast_char_class[p[1]] & 8u) != 0)
        {
            const __m512i v_sp = _mm512_set1_epi8(' ');
            const __m512i v_tb = _mm512_set1_epi8('\t');
            const __m512i v_cr = _mm512_set1_epi8('\r');
            while (p < end)
            {
                uint32_t avail = 0;
                const __m512i v = fast_load64_bounded(p, end, &avail);
                const __mmask64 valid_mask = avail == 64u ? ~UINT64_C(0) : ((UINT64_C(1) << avail) - 1u);
                const __mmask64 ws = (_mm512_cmpeq_epi8_mask(v, v_sp) | _mm512_cmpeq_epi8_mask(v, v_tb) |
                                      _mm512_cmpeq_epi8_mask(v, v_cr)) & valid_mask;
                const __mmask64 non_ws = ~ws;
                if (non_ws != 0)
                {
                    p += (uint32_t)__builtin_ctzll(non_ws);
                    break;
                }
                p += avail;
            }
        }
    }
    return p;
}

// ---------------------------------------------------------------------------------------------------------------------
// Preprocessor state: macros, include stack, include-guard cache, conditional stack, expansion stack

#define BUSTER_FPP_MAX_INCLUDES    64u
#define BUSTER_FPP_MAX_CONDS       256u
#define BUSTER_FPP_MAX_EXPAND      128u
#define BUSTER_FPP_MAX_PARAMS      64u
#define BUSTER_FPP_MAX_MACROS      16384u
#define BUSTER_FPP_MAX_DIRS        64u
#define BUSTER_FPP_MAX_GUARDS      2048u
#define BUSTER_FPP_MAX_HIDE        64u
#define BUSTER_FPP_MAX_CALLS       16u

// A search directory's descriptor (FastPP.dir_fds): not opened yet, open, or not a directory that can be opened, where
// no search finds anything (#3586).
#define BUSTER_FPP_DIR_UNOPENED    0u
#define BUSTER_FPP_DIR_OPEN        1u
#define BUSTER_FPP_DIR_MISSING     2u

typedef struct FastMacro FastMacro;
struct FastMacro
{
    uint32_t body_start;     // index in macro_toks
    uint32_t body_count;
    uint32_t fast_data;      // pre-encoded SoA data when fast_mode == 1
    uint16_t param_count;
    uint8_t is_func;
    uint8_t is_variadic;
    uint8_t has_ops;         // contains # or ##
    uint8_t active;
    uint8_t fast_mode;       // 0=general, 1=inline 1-tok obj macro, 2=0-param-use func macro (assert/testcase/VVA_ONLY)
    uint8_t fast_kind;       // pre-encoded SoA kind when fast_mode == 1
    uint16_t plain_count;    // a function-like macro's parameters its body names plainly (not after '#' or '##', not
    uint8_t unread;          // its body is still its text (macro_texts): fast_pp_macro_read reads it at its first use
    uint8_t predefined;      // the predefines': defined before any text's macro (a floating literal of its body is read
                             // where it is emitted)
    uint32_t plain_start;    // before '##'), each once in the order of its first such name: macro_params[plain_start..]
    uint16_t use_count;      // a body without '#' and '##': where each parameter's name stands (position << 8 | number),
    uint8_t plain_subst;     // macro_params[plain_start + plain_count..], which the substitution copies around
    uint8_t language_defined; // a __STDC macro of the predefines, or __FLT_EVAL_METHOD__: the full pipeline's builtin (#3577)
};

// #3577: a macro's definition as written after its name, to the line's end, for a redefinition's check
// (fast_pp_same_definition): FastPP's macro_texts, beside the macros every expansion reads. It is also where an unread
// macro's body is (#3703), with the name the macro was defined for.
typedef struct FastMacroText FastMacroText;
struct FastMacroText
{
    const uint8_t* text;
    uint32_t length;
    uint32_t name;           // the name's IdentId; BUSTER_FWAITING_PREDEFINED or 0 while the definition waits for it
};
// A definition that waits is the predefines' (FastMacroText.name, until the macro is bound).
#define BUSTER_FWAITING_PREDEFINED 0x80000000u

// What the reader gives of a definition's line after its name (fast_pp_define_read): the body's tokens' place in
// macro_toks, the parameters' count, and where the line's text ends.
typedef struct FastDefinition FastDefinition;
struct FastDefinition
{
    const uint8_t* text_end;
    uint32_t body_start;
    uint32_t body_count;
    uint16_t param_count;
    bool is_variadic;
    bool has_ops;
};

// The longest text a definition leaves unread, and the copy a macro's first use reads it from: the text and newlines
// after it, as a file whose windows reach past the text (BUSTER_FWIN_TAIL), its scan a few blocks a step.
#define BUSTER_FMACRO_UNREAD_BYTES 192u
#define BUSTER_FMACRO_COPY_BYTES   512u
#define BUSTER_FMACRO_SCAN_BLOCKS  4u

// Pass A, the scan (#3703): a file's text read 64 bytes a step before any of it is lexed, a stretch of blocks at a
// time. For each block it leaves two words, the bytes that are a comment's and the bytes that are a literal's after its
// opening quote, and for the stretch the list of the '#' that start directive lines. The window's lexer reads the
// words in place of deciding on a '/' or a quote, and a skipped group is a walk along the list (fast_scan_blocks has
// how the words are made, fast_pp_scan_at how a reader gets them).
//
// A file on the include stack keeps its own scan: the words of the last blocks scanned (two stretches at most; the
// reader is in the later one), the directive lines among them, and what the blocks before the next one leave it. A
// reader that has moved where the scan has no words (past its end, or back before them), or whose place the words
// read otherwise (a directive's own reader passed bytes another way), starts the scan again there: at a place between
// tokens, outside every comment and literal.
#define BUSTER_FSCAN_STEP_BLOCKS      256u    // blocks a step of the scan: 16 KB of text
#define BUSTER_FSCAN_BUFFER_BLOCKS    (2u * BUSTER_FSCAN_STEP_BLOCKS)
// The directive lines a file's scan holds. A step ends early where fewer than a block's worth are free, so a text of
// nothing but directive lines is scanned in shorter steps.
#define BUSTER_FSCAN_DIRECTIVES       4096u
// C23's apostrophes that may be digit separators (fast_scan_suspect): a step holds this many, and counts more as one
// that is everywhere.
#define BUSTER_FSCAN_DOUBTS           16u

// What the blocks before a block leave it (FastScanState.rare). A block the vector kernel takes with its common part
// alone starts with none of these.
#define BUSTER_FSCAN_LINE             0x01u   // the block's first byte is inside a line comment
#define BUSTER_FSCAN_STRING           0x02u   // ... a string literal, after its opening quote
#define BUSTER_FSCAN_CHAR             0x04u   // ... a character constant
#define BUSTER_FSCAN_ESCAPED          0x08u   // the block's first byte follows a literal's odd run of backslashes
#define BUSTER_FSCAN_OPEN_TOP         0x10u   // the byte before the block is the '/' of a "/*" that started a comment
#define BUSTER_FSCAN_LITERAL          (BUSTER_FSCAN_STRING | BUSTER_FSCAN_CHAR)

// What a scan found that the direct path leaves to the full pipeline wherever it stands (FastScan.leave): a universal
// character name's backslash outside comments and literals, a raw string literal's opening quote (#3600), a block
// comment the file's end cuts, a line comment spliced with blanks, a lone carriage return anywhere (#3719:
// fast_lone_return), and (#3716) a line splice in a literal after an escaped backslash (`\\` and a newline), whose
// escape takes the byte after the splice.
#define BUSTER_FSCAN_LEAVE_UCN        0x01u
#define BUSTER_FSCAN_LEAVE_RAW        0x02u
#define BUSTER_FSCAN_LEAVE_COMMENT    0x04u
#define BUSTER_FSCAN_LEAVE_SPLICE     0x08u
#define BUSTER_FSCAN_LEAVE_RETURN     0x10u
#define BUSTER_FSCAN_LEAVE_ESCAPE     0x20u

typedef struct FastScanState FastScanState;
struct FastScanState
{
    uint64_t in_block;       // the block's first byte is inside a block comment
    uint64_t close_pending;  // the byte before the block is a '*' and the block's first is a '/'
    uint64_t rare;           // BUSTER_FSCAN_*
};

typedef struct FastScan FastScan;
struct FastScan
{
    uint64_t* masks;         // two words a block, for blocks [first_block, end_block), and a pair after them whose
                             // second word's low bit says a literal goes on past them
    uint32_t* directives;    // the '#' that start directive lines among those blocks' bytes from `lower` on, ascending
    uint32_t first_block;
    uint32_t end_block;
    uint32_t step_blocks;    // blocks a step: BUSTER_FSCAN_STEP_BLOCKS, or fewer where a test asks (FastPP.scan_step)
    uint32_t directive_count;
    uint32_t directive_next; // the reader's place in the list (fast_scan_limit)
    uint64_t lower;          // the first byte the words are for: first_block's, or a later one where the scan started
    FastScanState state;     // what the blocks before end_block leave it
    uint32_t doubts[BUSTER_FSCAN_DOUBTS];
    uint32_t doubt_count;    // BUSTER_FSCAN_DOUBTS + 1: more than the list holds
    uint64_t returns_read;   // the bytes before it are read for lone carriage returns (#3719): by the scan's blocks,
                             // or by fast_lone_return where a scan starts after it; the rest when the file is done
    uint8_t leave;           // BUSTER_FSCAN_LEAVE_*
    bool valid;              // the words are this file's (false until its first scan)
    bool bol_lower;          // a line starts at `lower`: only blanks and comments stand between it and its line's start
    bool bol_spliced;        // ... at the backslash before `lower` of a line splice whose newline is at or after it
    bool ended;              // end_block is the file's last block's end
};

typedef struct FastIncludeFile FastIncludeFile;
struct FastIncludeFile
{
    const uint8_t* base;
    const uint8_t* ptr;
    const uint8_t* end;
    uint64_t map_size;
    const char* path;
    uint32_t path_len;
    uint32_t line;
    uint32_t dir_idx;        // directory index where found (for #include_next)
    uint32_t cond_base;      // conditional stack depth on entry
    uint32_t guard_ident;    // candidate include guard macro ID (0 if none)
    uint32_t serial;         // this push's number, which a window of its text carries (never 0)
    uint32_t dependency;     // -MD (#3592): the file's record + 1, when the request collects them
    uint32_t tail_at;        // the offset its windows stop before (BUSTER_FWIN_TAIL): fast_lex_one lexes from there on
    uint8_t guard_state;     // 0=start, 1=saw_ifndef, 2=saw_define, 3=invalidated, 4=closed
    bool at_bol;
    bool owned_mmap;
    bool is_system;          // a system header's inclusion: the file's own level, or its includer's (#3592)
    struct FastFileRecord* again; // the file's record where the unit read it before, until this reading asks for its scan
    FastScan scan;           // pass A's words and directive lines for the text around ptr
};

// A window of a file's raw tokens (#2850, #3703): pass B's unit of work. The lexer's 64-byte loop writes the tokens
// of a stretch of text from pass A's words (fast_window_lex) and does nothing else: no byte is decided on there, no
// identifier looked up and no macro asked about, so the loop has no branch on a token. The readers take their tokens
// from it and never lex a byte twice: the stream's emitter (fast_pp_emit_window), and the directives' and the macro
// arguments' reader (fast_pp_read_tok, fast_pp_read_line, fast_pp_window_args).
//
// A raw token is its kind as the classes give it (FTOK_IDENT, FTOK_INT_LIT for a number's run, FTOK_STR_LIT and
// FTOK_CHAR_LIT for a literal from its opening quote to its tail's last byte, or a punctuator's), its first byte's
// offset from the window's origin (16 bits: a window's tokens start within 64 KB of it), and its length (a literal's
// where a byte holds it, else 0). A token the classes can't give whole is marked fast_lex_one's (BUSTER_FWIN_SCALAR),
// and its readers lex it there.
//
// For the stream, a second set of arrays holds what each token emits (fast_pp_window_resolve): its kind and data as
// the stream has them, a name's from its table's slot, and flags where the stream's own tokens stop (a macro's name,
// fast_lex_one's token) or a token's value is still to be made (a literal, where the stream reaches it). The emitter
// scans the flags 64 a compare and copies the tokens between two flagged ones.
//
// Nothing in a window depends on another window's but the names' table: the tokens are the text's and the masks'.
#define BUSTER_FWIN_CAPACITY       2048u
// The window's arrays, one region, so that one register addresses them all: the raw kinds, the lengths, the emitted
// kinds and the flags a byte a token, then the first bytes' offsets from the window's origin (16 bits) and the emitted
// data (32), each with 128 slots past the capacity (the loops store and load whole vectors).
#define BUSTER_FWIN_ROOM           (BUSTER_FWIN_CAPACITY + 128u)
#define BUSTER_FWIN_LENS_OFFSET    BUSTER_FWIN_ROOM
#define BUSTER_FWIN_EKINDS_OFFSET  (2u * BUSTER_FWIN_ROOM)
#define BUSTER_FWIN_FLAGS_OFFSET   (3u * BUSTER_FWIN_ROOM)
#define BUSTER_FWIN_STARTS_OFFSET  (4u * BUSTER_FWIN_ROOM)
#define BUSTER_FWIN_DATA_OFFSET    (8u * BUSTER_FWIN_ROOM)
#define BUSTER_FWIN_REGION_BYTES   (12u * BUSTER_FWIN_ROOM)
// A window's tokens start fewer than 65,536 bytes after its origin, the block of its first byte.
#define BUSTER_FWIN_SPAN           (65536u - 192u)
// A file's windows stop this far before its end, at a block's first byte: the lexer's loads of 65 bytes from a block's
// first, and the names' and the numbers' loads of 16 from a token's first, stay inside the file. fast_lex_one lexes
// from there on (FastIncludeFile.tail_at).
#define BUSTER_FWIN_TAIL           79u
#define BUSTER_FWIN_STOP_CAPACITY  0u   // the lexing goes on at lex_ptr: the window is full, or the scan's blocks end there
#define BUSTER_FWIN_STOP_TAIL      1u   // lex_ptr is in the file's tail, or the token there reaches into it
#define BUSTER_FWIN_STOP_DIRECTIVE 2u   // the '#' at lex_ptr starts a directive line
#define BUSTER_FWIN_STOP_SCALAR    3u   // the token at lex_ptr is fast_lex_one's: no window holds it whole
#define BUSTER_FWIN_STOP_EOL       4u   // a line's window: the newline that ends the line is at lex_ptr
#define BUSTER_FWIN_STOP_BAIL      5u   // the compile bailed out
// A window token's kind where the token is fast_lex_one's: its readers lex it there.
#define BUSTER_FWIN_SCALAR         FTOK_EOF
// A window token's flags beside its name's slot's (BUSTER_FSLOT_*): the token is fast_lex_one's; its kind and data
// are made where the stream reaches it, by its own lexer (a literal, a number that is no plain decimal or hex).
#define BUSTER_FWIN_FLAG_SCALAR    0x10u
#define BUSTER_FWIN_FLAG_LITERAL   0x20u
#define BUSTER_FWIN_FLAG_EVENT     (BUSTER_FSLOT_EVENT | BUSTER_FWIN_FLAG_SCALAR)

typedef struct FastWindow FastWindow;
struct FastWindow
{
    uint8_t* kinds;          // capacity + 128 each: the loops store and load whole vectors
    uint8_t* lens;
    uint8_t* ekinds;         // what the stream takes of a token: its kind,
    uint8_t* flags;          // what stops the stream's own tokens at it (BUSTER_FSLOT_*, BUSTER_FWIN_FLAG_*),
    uint16_t* starts;        // (a token's first byte, from the window's origin)
    uint32_t* data;          // and its data
    uint32_t origin;         // the offset the starts count from: the first byte of the block the window starts in
    uint32_t count;
    uint32_t pos;            // the next token to take: every one before it starts before the file's ptr
    uint32_t serial;         // the file's, or 0 for no window
    uint32_t generation;     // counts the windows lexed, for a reader that takes a token back
    const uint8_t* lex_ptr;  // the first byte past what the window covers
    uint8_t stop;            // BUSTER_FWIN_STOP_*: what is at lex_ptr
    bool line_mode;          // lexed to its line's end only (a directive's line)
    bool resolved;           // the tokens from pos on have what they emit (fast_pp_window_resolve)
    bool cut;                // the token at lex_ptr goes on past the scan's blocks: the next window scans on first
};

typedef struct FastCondFrame FastCondFrame;
struct FastCondFrame
{
    uint8_t active;          // currently taking tokens
    uint8_t taken;           // some branch already taken
    uint8_t saw_else;        // already saw #else
    uint8_t is_guard;        // matches file's outer #ifndef guard
};

// A file the compile has opened, by its path (#3586): its mapping, which the compile keeps, so that a header with no
// guard, as glibc's <bits/mathcalls.h> and clang's <stddef.h>, is included again with no system call (sqlite3.c
// opened 155 files 216 times, and mapped and unmapped each time), and its path. In the persistent arena, where only a
// file the compile opens writes one: the guard table's entries stay 16 bytes, and the table, which FastPP holds and
// every unit clears, as small as it was.
// A header read again is scanned once more than its second reading (#3703): that reading scans it whole, from its first
// byte, and the record keeps the scan (fast_pp_scan_again): the words of its blocks and the pair after them, and its
// directive lines' places. The scan is the text's alone, so every later reading starts with it. (A unit of musl's reads
// <bits/alltypes.h> eleven times, half the blocks it scans; a unit of Lua's reads clang's <stddef.h> ten times.)
typedef struct FastFileRecord FastFileRecord;
struct FastFileRecord
{
    const uint8_t* bytes;    // the file's text, or NULL where no mapping is kept
    uint64_t size;           // the mapping's size: 0 for an empty file, which maps nothing
    uint64_t* scan_words;    // its scan, kept whole: NULL where none is
    uint32_t* scan_directives;
    uint32_t scan_directive_count;
    uint8_t scan_asked;      // its second reading asked for the scan, kept or not: no later one scans it whole again
    FastScanState scan_state;
    char path[];             // NUL-terminated
};

typedef struct FastGuardEntry FastGuardEntry;
struct FastGuardEntry
{
    uint32_t hash;
    uint32_t record;         // the file's FastFileRecord, by its offset in the persistent arena
    uint16_t path_len;
    uint8_t once;
    uint8_t used;
    uint32_t guard_ident;
};

// -MD and its kin (#3592): the most files a unit that collects them may read; and in a guard entry's record (FastPP's
// guard_dependencies), the bit that #pragma GCC system_header set, which makes the file a system header from then on,
// in its later inclusions too (clang's MarkFileSystemHeader, the full pipeline's PPFile.system).
#define BUSTER_FPP_MAX_DEPENDENCIES 4096u
#define BUSTER_FPP_SYSTEM_PRAGMA    0x80000000u

// A path an #include's search found no readable file at: the search asks once (#2850). A header that the third
// directory holds is asked for in the first two each time it is included, 3 times in 4 of sqlite3.c's 290 includes.
#define BUSTER_FPP_MAX_MISSING 1024u
typedef struct FastMissingPath FastMissingPath;
struct FastMissingPath
{
    uint32_t hash;           // 0 for an empty slot
    uint32_t length;
    const char* path;
};

typedef struct FastExpandFrame FastExpandFrame;
struct FastExpandFrame
{
    const FastTok* toks;
    uint32_t pos;
    uint32_t count;
    uint32_t macro_ident;    // IdentId being expanded (for hide set)
    uint32_t saved_scratch;  // scratch offset to restore when frame finishes (UINT32_MAX = no rewind)
};

typedef struct FastMacroCall FastMacroCall;
struct FastMacroCall
{
    uint32_t macro_id;
    uint32_t macro_idx;      // its FastMacro's index, which no directive changes while the call runs
    uint32_t saved_exp_used;
    uint32_t saved_arg_used;
    uint32_t min_expand_depth;
    uint32_t base_expand_depth;
    uint32_t source_line;    // the root call's source line before argument collection; nested calls keep its guard
    uint32_t scan_body_idx;
    uint32_t active_pidx;
    uint32_t arg_out_start;
    uint32_t arg_count;
    uint32_t arg_starts[BUSTER_FPP_MAX_PARAMS + 1u];
    uint32_t arg_counts[BUSTER_FPP_MAX_PARAMS + 1u];
    uint32_t exp_arg_starts[BUSTER_FPP_MAX_PARAMS + 1u];
    uint32_t exp_arg_counts[BUSTER_FPP_MAX_PARAMS + 1u];
    uint8_t exp_arg_in_argbuf[BUSTER_FPP_MAX_PARAMS + 1u];
    uint8_t tok_flags;
    uint8_t state;
    bool allow_file;
    // The variadic argument was left out (clang's isVarargsElidedUse): F(x) for F(x, ...), and F() for F(...) or
    // F(x, ...). Only then does `, ## __VA_ARGS__` drop its comma; F(x,) passes an empty one and keeps it.
    bool va_elided;
};

typedef struct FastPP FastPP;
struct FastPP
{
    FastArena* arena;        // persistent arena
    FastArena* scratch;      // reusable scratch arena
    FastIdentTable idents;

    // Preprocessed output token stream in SoA layout (5 bytes/token: 1B kind + 4B data!)
    // 64 kinds fit in one ZMM register for AVX-512 parsing & body pre-scanning!
    uint8_t* out_kind;
    uint32_t* out_data;
    uint32_t out_count;
    uint32_t out_cap;

    // Number literal pool (64-bit integer values & IEEE-754 double/float values)
    uint64_t* num_pool;
    uint32_t num_count;
    uint32_t num_cap;

    // String / float-text literal byte pool
    char* lit_bytes;
    uint64_t lit_bytes_used;
    uint64_t lit_bytes_cap;
    FastLitSlice* lit_slices;
    uint32_t lit_count;
    uint32_t lit_cap;
    // One bit a literal: spelled with an encoding prefix or a numeric escape, which an attribute's string and an asm
    // label can't take as their bytes (#3595). The arena's pages are zero, and only such a literal writes one.
    uint64_t* lit_coded;

    // Macro definitions
    FastMacro* macros;
    FastMacroText* macro_texts; // each macro's text as written (#3577), beside macros
    uint32_t macro_count;
    FastTok* macro_toks;
    uint32_t macro_tok_count;
    uint32_t macro_tok_cap;
    uint32_t* macro_params;
    uint32_t macro_param_count;
    uint32_t macro_param_cap;

    // Include search directories
    const char* dirs[BUSTER_FPP_MAX_DIRS];
    uint32_t dir_lens[BUSTER_FPP_MAX_DIRS];
    uint8_t dir_is_system[BUSTER_FPP_MAX_DIRS];
    // Each directory's descriptor (O_PATH), opened by its first search: BUSTER_FPP_DIR_* (#3586)
    int dir_fds[BUSTER_FPP_MAX_DIRS];
    uint8_t dir_states[BUSTER_FPP_MAX_DIRS];
    uint32_t dir_count;
    uint32_t angled_first;

    // Include guard cache (open-addressed)
    FastGuardEntry guards[BUSTER_FPP_MAX_GUARDS];
    // The paths the include search found nothing at (open-addressed)
    FastMissingPath missing[BUSTER_FPP_MAX_MISSING];
    uint32_t missing_count;

    // Mapped file cache (keep small number of system headers? Or unmap immediately on pop!)
    FastIncludeFile files[BUSTER_FPP_MAX_INCLUDES];
    uint32_t file_depth;

    // Conditional stack
    FastCondFrame conds[BUSTER_FPP_MAX_CONDS];
    uint32_t cond_depth;

    // Macro expansion stack
    FastExpandFrame expand[BUSTER_FPP_MAX_EXPAND];
    uint32_t expand_depth;

    // Scratch buffer for macro expansion arguments & pasted tokens
    FastTok* exp_buf;
    uint32_t exp_used;
    uint32_t exp_cap;
    FastTok* arg_buf;
    uint32_t arg_used;
    uint32_t arg_cap;
    FastMacroCall* call_stack;

    // Hide set stack (active macros currently being expanded)
    uint32_t hide_ids[BUSTER_FPP_MAX_HIDE];
    uint32_t hide_count;

    // The top file's raw tokens (FastWindow)
    FastWindow win;
    uint32_t file_serial;
    // What an unread macro's first use reads its body with (fast_pp_macro_tokens): a window of its own, the copy of
    // the body's text and the copy's scan.
    FastWindow unread_window;
    uint8_t* unread_text;
    uint64_t* unread_masks;
    uint32_t* unread_directives;
    // The definitions that wait for their names' first use (fast_pp_definitions_wait): their index, its slots in use
    // and the definitions in it, and the block a growth copies the entries through.
    uint64_t* waiting_index;
    uint64_t* waiting_spare;
    uint64_t* waiting_bits;
    uint32_t waiting_slots;
    uint32_t waiting_count;
    // Pass A's buffers (FastScan), a pair for each depth of the include stack, made at a depth's first file; the blocks
    // a scan's step takes (BUSTER_FSCAN_STEP_BLOCKS, or fewer where a test asks); and whether the next window's first
    // token, a '(', is an identity macro's, whose name was the last token of the window before (#3577).
    uint64_t* scan_masks[BUSTER_FPP_MAX_INCLUDES];
    uint32_t* scan_directives[BUSTER_FPP_MAX_INCLUDES];
    uint32_t scan_step;
    bool identity_paren;

    // -MD and its kin (#3592), when the request collects them (dependency_records isn't NULL): the files the unit read,
    // a record each in the order of their first reading, and their devices and inodes, by which a file's record is found
    // (fast_pp_dependency_find); a guard entry's record (by the entry's place), for an include its guard or #pragma once
    // skips; the record the last file reading made or found; and the main file's record.
    CDirectDependency* dependency_records;
    uint64_t* dependency_devices;
    uint64_t* dependency_inodes;
    uint32_t* guard_dependencies;
    uint32_t dependency_count;
    uint32_t dependency_last;
    uint32_t dependency_main;
    // The main file's push, or 0 before it: #pragma once and GCC system_header there are the full pipeline's warnings
    // (#3577), which leave the direct path.
    uint32_t main_serial;
    // The main file's text (#3667: where a loop keyword's BUSTER_FTOK_PLACED_MAIN offset is), or NULL before its push.
    const uint8_t* main_text;
    const uint8_t* main_text_end;

    // Current source state
    uint32_t counter_val;
    // How many __LINE__ the compile has expanded (#3734): a condition over several lines leaves where it expanded one.
    uint32_t line_uses;
    const char* base_file;
    bool bailout;
    const char* bailout_reason;
    bool unsigned_char;
    bool c23;
    bool strict_iso;          // CDirectRequest.strict_iso: no GNU extensions (-std=cNN)
    bool trigraphs;           // CDirectRequest.trigraphs: a file with a trigraph leaves the direct path

    // #3577: what the full pipeline answers and checks.
    uint32_t (*feature_query)(void* context, uint32_t query, const uint8_t* name, uint32_t length); // __has_* and __is_target_*
    void* feature_context;
    bool in_predefines;       // running the predefines: a __STDC macro defined there is a builtin
    bool time_made;           // __DATE__'s and __TIME__'s text, made at the first use
    char date_text[16];
    char time_text[16];
    // Included files stay mapped until the end, so that a macro's text can be read again by a redefinition.
    const uint8_t** mapped_bases;
    uint64_t* mapped_sizes;
    uint32_t mapped_count;
    uint32_t mapped_cap;
    uint8_t raw_strings;      // CDirectRequest.raw_strings: a raw string literal leaves the direct path (#3600)
};

static void fast_pp_read_tok(FastPP* pp, FastIncludeFile* f, bool stop_at_eol, FastTok* out_tok);
static uint32_t fast_pp_read_line(FastPP* pp, FastIncludeFile* f, FastTok* out, uint32_t capacity);
static void fast_pp_macro_read(FastPP* pp, uint32_t index);
static uint64_t fast_scan_line_end(const FastScan* scan, const uint8_t* text, uint64_t from, uint64_t limit);

static __attribute__((cold, noinline)) void fast_pp_bail(FastPP* pp, const char* reason)
{
    if (!pp->bailout)
    {
        pp->bailout = true;
        pp->bailout_reason = reason;
    }
}

static inline uint32_t fast_pp_add_num(FastPP* pp, uint64_t val)
{
    uint32_t idx = 0;
    if (__builtin_expect(pp->num_count < pp->num_cap, 1))
    {
        idx = pp->num_count++;
        pp->num_pool[idx] = val;
    }
    else
    {
        fast_pp_bail(pp, "num_pool capacity");
    }
    return idx;
}

static inline uint32_t fast_pp_add_lit(FastPP* pp, const char* bytes, uint32_t len)
{
    uint32_t idx = 0;
    if (__builtin_expect(((uint32_t)(pp->lit_count < pp->lit_cap) & (uint32_t)(pp->lit_bytes_used + len + 1u <= pp->lit_bytes_cap)) != 0, 1))
    {
        idx = pp->lit_count++;
        const uint32_t off = (uint32_t)pp->lit_bytes_used;
        memcpy(pp->lit_bytes + off, bytes, len);
        pp->lit_bytes[off + len] = '\0';
        pp->lit_bytes_used += len + 1u;
        pp->lit_slices[idx] = (FastLitSlice){ .offset = off, .length = len };
    }
    else
    {
        fast_pp_bail(pp, "lit_pool capacity");
    }
    return idx;
}

// ---------------------------------------------------------------------------------------------------------------------
// Fast single-token lexer from a byte buffer (handles splices, numbers, strings, punctuators, identifiers)

// Parse integer or floating-point preprocessing number at [p, end). `flags_in` are the token's flags so far.
// Whether an integer literal's suffix is one C has (#3577): u or U, and l, L, ll or LL (the two of one case), in either
// order; the full pipeline refuses any other.
static bool fast_integer_suffix_valid(const uint8_t* s, uint32_t n)
{
    uint32_t i = 0;
    const bool u_first = n != 0 && (s[0] == 'u' || s[0] == 'U');
    i += u_first ? 1u : 0u;
    if (i < n && (s[i] == 'l' || s[i] == 'L'))
    {
        const uint8_t l = s[i];
        i += 1u;
        if (i < n && s[i] == l) { i += 1u; }
    }
    if (!u_first && i < n && (s[i] == 'u' || s[i] == 'U')) { i += 1u; }
    return i == n;
}

// Whether a floating literal's text before its exponent has a digit other than 0 (#3577): such a literal that reads
// as 0 underflowed, which the full pipeline warns of (-Wliteral-range).
static __attribute__((cold, noinline)) bool fast_float_mantissa_nonzero(const char* text, uint32_t length)
{
    const bool hex = length > 1u && text[0] == '0' && (text[1] == 'x' || text[1] == 'X');
    bool nonzero = false;
    for (uint32_t i = hex ? 2u : 0u; i < length; i += 1)
    {
        const char c = text[i];
        if (hex ? (c == 'p' || c == 'P') : (c == 'e' || c == 'E')) { break; }
        nonzero = nonzero || (c >= '1' && c <= '9') || (hex && ((c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F')));
    }
    return nonzero;
}

// A floating literal whose value isn't read yet (#3592): its data until fast_float_read reads it from the literal's text,
// which its extra names. The predefines' floating literals are made so: their macros (DBL_MAX's __DBL_MAX__ and its
// kin) are seldom used, and glibc's strtod read their 20 values in about 1,500 instructions each, 4% of a one-function
// unit's instructions and 7% of its user cycles on the 9700X. A num_pool index never reaches it.
#define BUSTER_FFLOAT_UNREAD UINT32_MAX

// A floating literal's value from its text (the literal pool's copy, which ends in a NUL): its double in num_pool, and
// its kind, FTOK_BAD_LITERAL where the full pipeline diagnoses it.
static __attribute__((noinline)) FastTok fast_float_read(FastPP* pp, FastTok tok)
{
    const FastLitSlice sl = pp->lit_slices[tok.extra];
    const char* const text = pp->lit_bytes + sl.offset;
    char* ep = NULL;
    double d = strtod(text, &ep);
    // #3577: the literal is read whole but for an f or F suffix (another, a long double's l or L included, is
    // refused: the full pipeline reads them as it does), and its magnitude is in its type's range and doesn't
    // round to 0 (-Wliteral-range); a float's value is read as a float, as the full pipeline rounds it once.
    const uint32_t rest = (uint32_t)(text + sl.length - ep);
    const bool single = rest == 1u && (ep[0] == 'f' || ep[0] == 'F');
    const bool extended = rest == 1u && (ep[0] == 'l' || ep[0] == 'L');
    if (single)
    {
        d = (double)strtof(text, NULL);
    }
    if ((rest != 0 && !single && !extended) || (!extended && (isinf(d) || (d == 0.0 && fast_float_mantissa_nonzero(text, sl.length)))))
    {
        tok.kind = FTOK_BAD_LITERAL;
    }
    uint64_t bits = 0;
    memcpy(&bits, &d, 8);
    tok.data = fast_pp_add_num(pp, bits);
    return tok;
}

static FastLexed fast_lex_number(FastPP* pp, const uint8_t* p, const uint8_t* end, uint32_t flags_in)
{
    const uint8_t* const start = p;
    // Fast path for single ASCII digit followed by non-ident/non-dot char (super common: 0, 1, 2, ...)
    if (__builtin_expect(p + 1 < end && (fast_char_class[p[1]] & 1u) == 0 && p[1] != '.' && p[1] != '\\' && p[1] != '\'', 1))
    {
        return (FastLexed){ .p = p + 1, .tok = fast_tok_make(FTOK_INT_LIT, flags_in, 0, (uint32_t)(p[0] - '0')) };
    }

    bool is_float = false;
    bool is_hex = false;
    bool is_bin = false;
    bool has_splice = false;

    if (p + 1 < end && p[0] == '0' && (p[1] == 'x' || p[1] == 'X'))
    {
        is_hex = true;
        p += 2;
    }
    else if (p + 1 < end && p[0] == '0' && (p[1] == 'b' || p[1] == 'B'))
    {
        is_bin = true;
        p += 2;
    }

    while (p < end)
    {
        const uint8_t c = *p;
        if ((fast_char_class[c] & 1u) != 0)
        {
            if ((!is_hex && (c == 'e' || c == 'E')) || (is_hex && (c == 'p' || c == 'P')))
            {
                is_float = true;
                p += 1;
                if (p < end && (*p == '+' || *p == '-'))
                {
                    p += 1;
                }
                continue;
            }
            p += 1;
        }
        else if (c == '.')
        {
            is_float = true;
            p += 1;
        }
        else if (c == '\'')
        {
            // C23 digit separator -> bail or skip
            fast_pp_bail(pp, "digit separator");
            p += 1;
        }
        else if (c == '\\' && p + 1 < end && (p[1] == '\n' || (p[1] == '\r' && p + 2 < end && p[2] == '\n')))
        {
            has_splice = true;
            p += p[1] == '\r' ? 3 : 2;
        }
        else
        {
            break;
        }
    }

    if (has_splice)
    {
        fast_pp_bail(pp, "spliced number");
        return (FastLexed){ .p = p, .tok = fast_tok_make(FTOK_EOF, flags_in, 0, 0) };
    }

    const uint32_t len = (uint32_t)(p - start);
    if (is_float)
    {
        uint32_t float_flags = flags_in;
        // Check suffix f/F/l/L
        const uint8_t last = p[-1];
        if (last == 'f' || last == 'F')
        {
            float_flags |= BUSTER_FTOK_LONG; // f32
        }
        else if (last == 'l' || last == 'L')
        {
            float_flags |= BUSTER_FTOK_LONGLONG; // f80 (long double)
        }
        // The text in the literal pool, and the value read from it there: where the token is emitted for a predefined
        // macro's (#3592), now for any other.
        FastTok tok = fast_tok_make(FTOK_FLOAT_LIT, float_flags, 0, BUSTER_FFLOAT_UNREAD);
        if (len < 128u)
        {
            tok.extra = (uint16_t)fast_pp_add_lit(pp, (const char*)start, len);
            if (!pp->in_predefines && !pp->bailout)
            {
                tok = fast_float_read(pp, tok);
            }
        }
        else
        {
            fast_pp_bail(pp, "long float literal");
        }
        return (FastLexed){ .p = p, .tok = tok };
    }

    // Integer literal
    const uint8_t* dig = start;
    const uint8_t* dig_end = p;
    uint8_t flags = 0;
    // Strip suffixes (u/U, l/L, ll/LL)
    uint32_t l_count = 0;
    while (dig_end > dig)
    {
        const uint8_t s = dig_end[-1];
        if (s == 'u' || s == 'U')
        {
            flags |= BUSTER_FTOK_UNSIGNED;
            dig_end -= 1;
        }
        else if (s == 'l' || s == 'L')
        {
            l_count += 1u;
            dig_end -= 1;
        }
        else
        {
            break;
        }
    }
    if (l_count == 1u)
    {
        flags |= BUSTER_FTOK_LONG;
    }
    else if (l_count >= 2u)
    {
        flags |= BUSTER_FTOK_LONGLONG;
    }
    // #3577: a suffix C has, digits after 0x or 0b, and a value in 64 bits, or the full pipeline's error where the
    // number is used (FTOK_BAD_LITERAL).
    uint32_t too_large = (uint32_t)((is_hex || is_bin) && dig_end <= dig + 2);
    if (dig_end != p && !fast_integer_suffix_valid(dig_end, (uint32_t)(p - dig_end)))
    {
        too_large = 1u;
    }

    uint64_t val = 0;
    if (is_hex)
    {
        flags |= BUSTER_FTOK_HEX;
        dig += 2;
        while (dig < dig_end)
        {
            const uint8_t c = *dig++;
            uint32_t d = 0;
            if (c >= '0' && c <= '9')
            {
                d = (uint32_t)(c - '0');
            }
            else if (c >= 'a' && c <= 'f')
            {
                d = (uint32_t)(c - 'a' + 10);
            }
            else if (c >= 'A' && c <= 'F')
            {
                d = (uint32_t)(c - 'A' + 10);
            }
            else
            {
                fast_pp_bail(pp, "invalid hex literal");
                break;
            }
            too_large |= (uint32_t)((val >> 60) != 0);
            val = (val << 4) | d;
        }
    }
    else if (is_bin)
    {
        flags |= BUSTER_FTOK_HEX;
        dig += 2;
        while (dig < dig_end)
        {
            const uint8_t c = *dig++;
            if (c != '0' && c != '1')
            {
                fast_pp_bail(pp, "invalid bin literal");
                break;
            }
            too_large |= (uint32_t)((val >> 63) != 0);
            val = (val << 1) | (uint64_t)(c - '0');
        }
    }
    else if (dig < dig_end && *dig == '0' && dig + 1 < dig_end)
    {
        flags |= BUSTER_FTOK_HEX;
        dig += 1;
        while (dig < dig_end)
        {
            const uint8_t c = *dig++;
            if (c < '0' || c > '7')
            {
                fast_pp_bail(pp, "invalid oct literal");
                break;
            }
            too_large |= (uint32_t)((val >> 61) != 0);
            val = (val << 3) | (uint64_t)(c - '0');
        }
    }
    else
    {
        // #3577: past 2^64 - 1 the full pipeline's error; only 20 digits or more can get there.
        const bool long_literal = dig_end - dig >= 20;
        while (dig < dig_end)
        {
            const uint8_t c = *dig++;
            if (c < '0' || c > '9')
            {
                fast_pp_bail(pp, "invalid dec literal");
                break;
            }
            if (long_literal)
            {
                too_large |= (uint32_t)(val > (UINT64_MAX - (uint64_t)(c - '0')) / 10u);
            }
            val = val * 10u + (uint64_t)(c - '0');
        }
    }

    uint32_t int_flags = flags_in | flags;
    uint32_t int_data = (uint32_t)val;
    if (val > UINT32_MAX)
    {
        int_flags |= BUSTER_FTOK_IN_POOL;
        int_data = fast_pp_add_num(pp, val);
    }
    const uint32_t int_kind = FTOK_INT_LIT ^ ((FTOK_INT_LIT ^ FTOK_BAD_LITERAL) & (UINT32_C(0) - (uint32_t)(too_large != 0)));
    // #3577: a base or a suffix keeps the spelling, which # and ## give as written.
    uint32_t int_extra = 0;
    if ((int_flags & (BUSTER_FTOK_UNSIGNED | BUSTER_FTOK_LONG | BUSTER_FTOK_LONGLONG | BUSTER_FTOK_HEX)) != 0)
    {
        int_extra = fast_pp_add_lit(pp, (const char*)start, len);
    }
    return (FastLexed){ .p = p, .tok = fast_tok_make(int_kind, int_flags, int_extra, int_data) };
}

static inline uint64_t fast_tok_int_val(const FastPP* pp, FastTok tok)
{
    return (tok.flags & BUSTER_FTOK_IN_POOL) != 0 ? pp->num_pool[tok.data] : (uint64_t)tok.data;
}

// Decode a C escape sequence at *pp_ptr (pointing past '\'). Returns decoded value.
static uint32_t fast_decode_escape(const uint8_t** pp_ptr, const uint8_t* end, bool* ok)
{
    const uint8_t* p = *pp_ptr;
    uint32_t val = 0;
    if (p >= end)
    {
        *ok = false;
    }
    else
    {
        const uint8_t c = *p++;
        switch (c)
        {
            case 'n': val = '\n'; break;
            case 't': val = '\t'; break;
            case 'r': val = '\r'; break;
            case 'a': val = '\a'; break;
            case 'b': val = '\b'; break;
            case 'f': val = '\f'; break;
            case 'v': val = '\v'; break;
            case '\\': val = '\\'; break;
            case '\'': val = '\''; break;
            case '"': val = '"'; break;
            case '?': val = '?'; break;
            case 'e': val = 0x1bu; break;
            case 'x':
            {
                // #3577: past a byte the full pipeline's error ("hex escape sequence out of range"), a wide literal's too
                // (refused here); the bound is checked at each digit, so that leading zeros stay valid.
                bool any = false;
                bool big = false;
                while (p < end)
                {
                    const uint8_t h = *p;
                    if (h >= '0' && h <= '9') { val = (val << 4) | (uint32_t)(h - '0'); p += 1; any = true; }
                    else if (h >= 'a' && h <= 'f') { val = (val << 4) | (uint32_t)(h - 'a' + 10); p += 1; any = true; }
                    else if (h >= 'A' && h <= 'F') { val = (val << 4) | (uint32_t)(h - 'A' + 10); p += 1; any = true; }
                    else { break; }
                    big = big || val > 0xffu;
                }
                *ok = *ok && any && !big;
            } break;
            case '0': case '1': case '2': case '3': case '4': case '5': case '6': case '7':
            {
                val = (uint32_t)(c - '0');
                for (uint32_t i = 0; i < 2u && p < end && *p >= '0' && *p <= '7'; i += 1)
                {
                    val = (val << 3) | (uint32_t)(*p++ - '0');
                }
                // #3577: \400 to \777 are out of a byte's range, the full pipeline's error.
                *ok = *ok && val <= 0xffu;
            } break;
            default:
                *ok = false;
                break;
        }
    }
    *pp_ptr = p;
    return val;
}

// Where the string literal whose text starts at `p` (past its opening quote) stops, by 64-byte scans for '"', '\\'
// and '\n': at its closing quote, at a newline no backslash precedes, or at `end`. `*out_stopped` says which.
#define BUSTER_FSTRING_CLOSED       0u
#define BUSTER_FSTRING_NEWLINE      1u
#define BUSTER_FSTRING_UNTERMINATED 2u

static const uint8_t* fast_scan_string_close(const uint8_t* p, const uint8_t* end, bool* out_has_escape, uint32_t* out_stopped)
{
    const __m512i v_q = _mm512_set1_epi8('"');
    const __m512i v_bs = _mm512_set1_epi8('\\');
    const __m512i v_nl = _mm512_set1_epi8('\n');
    bool has_escape = false;
    uint32_t stopped = BUSTER_FSTRING_UNTERMINATED;

    while (p < end)
    {
        uint32_t avail = 0;
        const __m512i v = fast_load64_bounded(p, end, &avail);
        const __mmask64 valid_mask = avail == 64u ? ~UINT64_C(0) : ((UINT64_C(1) << avail) - 1u);
        const __mmask64 special = (_mm512_cmpeq_epi8_mask(v, v_q) | _mm512_cmpeq_epi8_mask(v, v_bs) |
                                   _mm512_cmpeq_epi8_mask(v, v_nl)) & valid_mask;
        if (special != 0)
        {
            const uint32_t pos = (uint32_t)__builtin_ctzll(special);
            p += pos;
            if (*p == '"')
            {
                stopped = BUSTER_FSTRING_CLOSED;
                break;
            }
            else if (*p == '\\')
            {
                has_escape = true;
                p += 1;
                if (p < end)
                {
                    if (*p == '\r' && p + 1 < end && p[1] == '\n')
                    {
                        p += 2;
                    }
                    else
                    {
                        p += 1;
                    }
                }
                continue;
            }
            else
            {
                stopped = BUSTER_FSTRING_NEWLINE;
                break;
            }
        }
        p += avail;
    }
    *out_has_escape = has_escape;
    *out_stopped = stopped;
    return p;
}

// Lex string literal starting at '"' using AVX-512 to scan for '"' or '\' or '\n'
static FastLexed fast_lex_string(FastPP* pp, const uint8_t* p, const uint8_t* end, uint32_t flags_in, uint16_t prefix_kind)
{
    p += 1; // skip opening '"'
    const uint8_t* const start = p;
    uint32_t tok_kind = FTOK_EOF;
    uint32_t tok_extra = 0;
    uint32_t tok_data = 0;
    bool has_escape = false;
    bool coded = prefix_kind != 0;
    uint32_t stopped = 0;
    p = fast_scan_string_close(p, end, &has_escape, &stopped);
    const bool closed = stopped == BUSTER_FSTRING_CLOSED;
    if (stopped == BUSTER_FSTRING_NEWLINE)
    {
        // Unescaped newline in string literal
        fast_pp_bail(pp, "newline in string");
    }

    if (!closed)
    {
        fast_pp_bail(pp, "unterminated string");
    }
    else
    {
        const uint32_t raw_len = (uint32_t)(p - start);
        p += 1; // skip closing '"'
        tok_kind = FTOK_STR_LIT;
        tok_extra = prefix_kind;
        if (!has_escape)
        {
            tok_data = fast_pp_add_lit(pp, (const char*)start, raw_len);
        }
        else if (pp->lit_count < pp->lit_cap && pp->lit_bytes_used + raw_len + 1u <= pp->lit_bytes_cap)
        {
            const uint32_t off = (uint32_t)pp->lit_bytes_used;
            char* dst = pp->lit_bytes + off;
            uint32_t out_len = 0;
            const uint8_t* q = start;
            const uint8_t* const q_end = start + raw_len;
            bool ok = true;
            bool gnu_escape = false;
            while (q < q_end && ok)
            {
                if (*q == '\\')
                {
                    q += 1;
                    if (q < q_end && (*q == '\n' || (*q == '\r' && q + 1 < q_end && q[1] == '\n')))
                    {
                        q += *q == '\r' ? 2 : 1;
                    }
                    else
                    {
                        // Unevaluated strings need the spelling of numeric and GNU escapes.
                        const uint8_t escape = q < q_end ? *q : 0;
                        coded = coded || escape == 'x' || (escape >= '0' && escape <= '7') || escape == 'u' || escape == 'U';
                        gnu_escape |= escape == 'e';
                        const uint32_t ch = fast_decode_escape(&q, q_end, &ok);
                        dst[out_len++] = (char)(ch & 0xffu);
                    }
                }
                else
                {
                    dst[out_len++] = (char)*q++;
                }
            }
            if (!ok)
            {
                fast_pp_bail(pp, "bad string escape");
            }
            dst[out_len] = '\0';
            pp->lit_bytes_used += out_len + 1u;
            const uint32_t idx = pp->lit_count++;
            pp->lit_slices[idx] = (FastLitSlice){
                .offset = off,
                .length = out_len,
                .escaped = 1u | ((uint32_t)gnu_escape * BUSTER_FLIT_GNU_ESCAPE),
            };
            tok_data = idx;
        }
        else
        {
            fast_pp_bail(pp, "lit_pool overflow");
        }
        if (coded)
        {
            pp->lit_coded[tok_data >> 6] |= UINT64_C(1) << (tok_data & 63u);
        }
    }
    return (FastLexed){ .p = p, .tok = fast_tok_make(tok_kind, flags_in, tok_extra, tok_data) };
}

// Lex character literal starting at '\''
static FastLexed fast_lex_char(FastPP* pp, const uint8_t* p, const uint8_t* end, uint32_t flags_in, uint16_t prefix_kind)
{
    // The spelling's start: the prefix (L, u or U, or u8) before the quote.
    const uint8_t* const spelling = p - (prefix_kind == 4u ? 2u : prefix_kind != 0 ? 1u : 0u);
    p += 1; // skip opening '\''
    uint32_t val = 0;
    uint32_t chars = 0;
    bool ok = true;
    bool escaped = false;
    FastTok tok = fast_tok_make(FTOK_EOF, flags_in, 0, 0);
    while (p < end && *p != '\'' && *p != '\n' && ok)
    {
        uint32_t ch = 0;
        if (*p == '\\')
        {
            p += 1;
            escaped = true;
            ch = fast_decode_escape(&p, end, &ok);
        }
        else
        {
            ch = *p++;
        }
        val = (val << 8) | (ch & 0xffu);
        chars += 1u;
    }
    // #3577: a constant of more than one character is the full pipeline's warning (-Wmultichar), or its error when wide.
    if (!ok || p >= end || *p != '\'' || chars != 1u)
    {
        fast_pp_bail(pp, "invalid char literal");
    }
    else
    {
        p += 1; // skip closing '\''
        if (chars == 1u && prefix_kind == 0 && !pp->unsigned_char)
        {
            val = (uint32_t)(int32_t)(int8_t)(val & 0xffu);
        }
        // #3577: an escape or a prefix keeps the spelling (BUSTER_FTOK_SPELLED), which # and ## give as written and
        // which tells a u, U or u8 constant, whose type isn't int, apart.
        uint32_t char_flags = flags_in;
        uint32_t char_extra = 0;
        if (escaped || prefix_kind != 0)
        {
            char_flags |= BUSTER_FTOK_SPELLED;
            char_extra = fast_pp_add_lit(pp, (const char*)spelling, (uint32_t)(p - spelling));
        }
        tok = fast_tok_make(FTOK_CHAR_LIT, char_flags, char_extra, val);
    }
    return (FastLexed){ .p = p, .tok = tok };
}

// The first byte at or after `p` that isn't part of a line splice: each backslash followed by blanks and a newline ("\r\n"
// and "\n\r" one newline) is passed, as the full pipeline's lexer reads them (c_lexer.c's escaped_newline_size).
static const uint8_t* fast_skip_splices(const uint8_t* p, const uint8_t* end)
{
    const uint8_t* at = p;
    bool spliced = true;
    while (spliced && at < end && *at == '\\')
    {
        const uint8_t* q = at + 1;
        while (q < end && (*q == ' ' || *q == '\t' || *q == '\f' || *q == '\v'))
        {
            q += 1;
        }
        spliced = q < end && (*q == '\n' || *q == '\r');
        if (spliced)
        {
            const uint8_t newline = *q;
            q += 1;
            q += q < end && (*q == '\n' || *q == '\r') && *q != newline ? 1 : 0;
            at = q;
        }
    }
    return at;
}

// Whether the backslash at `p` starts a universal character name: a 'u', 'U' or 'N' after it, past any line splices.
// The full pipeline's lexer reports a basic, control or surrogate character's in active text, a directive's line, a
// macro's definition, an unused argument and (#3655) a skipped group; the direct path leaves at every one (#3577).
static inline bool fast_backslash_starts_ucn(const uint8_t* p, const uint8_t* end)
{
    const uint8_t* const letter = fast_skip_splices(p + 1, end);
    return letter < end && (*letter == 'u' || *letter == 'U' || *letter == 'N');
}

// A stray backslash at `p` (not a splice's) that starts a UCN leaves the direct path for `reason`. Out of line and cold:
// such a backslash is rare, and its walk inline made the lexer's hot paths longer.
static __attribute__((noinline, cold)) void fast_pp_stray_backslash(FastPP* pp, const uint8_t* p, const uint8_t* end, const char* reason)
{
    if (fast_backslash_starts_ucn(p, end))
    {
        fast_pp_bail(pp, reason);
    }
}

// Whether the quote at `s`, past the file's first byte, may be C23's digit separator, which opens no literal: after a
// name's or a number's character, a '.', or an exponent's sign (`1'000`, `1.'5`, `1e+'5`; a prefix's quote too, `L'x'`).
// Out of line and cold, as the skip of an inactive group asks it only where a literal hides an event.
static __attribute__((noinline, cold)) bool fast_quote_may_separate(const uint8_t* base, const uint8_t* s)
{
    const uint8_t before = s[-1];
    const bool sign = (before == '+' || before == '-') && s - 1 > base && ((s[-2] | 0x20) == 'e' || (s[-2] | 0x20) == 'p');
    return (fast_char_class[before] & 1u) != 0 || before == '.' || sign;
}

// The text after the line splices that start at `p` (fast_skip_splices's), with the newlines they hold in *lines; `p`
// where no splice starts there.
static __attribute__((noinline, cold)) const uint8_t* fast_pass_splices(const uint8_t* p, const uint8_t* end, uint32_t* lines)
{
    const uint8_t* const joined = fast_skip_splices(p, end);
    uint32_t newlines = 0;
    for (const uint8_t* c = p; c < joined; c += 1)
    {
        newlines += *c == '\n' ? 1u : 0u;
    }
    *lines = newlines;
    return joined;
}

// A conditional's keyword (FPP_KW_*) for the name of `length` bytes at `name`, or 0.
static uint32_t fast_conditional_keyword(const uint8_t* name, uint32_t length)
{
    uint32_t kw = 0;
    if (length == 2u && name[0] == 'i' && name[1] == 'f') { kw = FPP_KW_IF; }
    else if (length == 5u && memcmp(name, "ifdef", 5) == 0) { kw = FPP_KW_IFDEF; }
    else if (length == 6u && memcmp(name, "ifndef", 6) == 0) { kw = FPP_KW_IFNDEF; }
    else if (length == 5u && memcmp(name, "endif", 5) == 0) { kw = FPP_KW_ENDIF; }
    else if (length == 4u && memcmp(name, "else", 4) == 0) { kw = FPP_KW_ELSE; }
    else if (length == 4u && memcmp(name, "elif", 4) == 0) { kw = FPP_KW_ELIF; }
    else if (length == 7u && memcmp(name, "elifdef", 7) == 0) { kw = FPP_KW_ELIFDEF; }
    else if (length == 8u && memcmp(name, "elifndef", 8) == 0) { kw = FPP_KW_ELIFNDEF; }
    return kw;
}

// The conditional (FPP_KW_*, 0 for none) that a skipped directive's name spells as the full pipeline reads it, from `p`
// at or before the name: past the blanks, line splices and block comments before it (#3577: `#/**/else`, `#\` + newline
// + `endif`), and the splices in it (`#el\` + newline + `se`). *leave is set where a backslash in the name starts no
// splice (a UCN's) or a comment doesn't end.
static uint32_t fast_skipped_directive_keyword(const uint8_t* p, const uint8_t* end, bool* leave)
{
    const uint8_t* at = p;
    bool left = false;
    bool before = true;
    while (before && !left && at < end)
    {
        const uint8_t* const joined = fast_skip_splices(at, end);
        if (joined != at)
        {
            at = joined;
        }
        else if ((fast_char_class[*at] & 8u) != 0)
        {
            at += 1;
        }
        else if (*at == '/' && at + 1 < end && at[1] == '*')
        {
            uint32_t comment_lines = 0;
            const uint8_t* const after = fast_skip_block_comment(at + 2, end, &comment_lines);
            left = after == NULL;
            at = after == NULL ? end : after;
        }
        else
        {
            before = false;
        }
    }
    uint8_t spelled[8] = { 0 };
    uint32_t length = 0;
    bool more = true;
    while (more && !left && at < end)
    {
        if ((fast_char_class[*at] & 1u) != 0)
        {
            spelled[length & 7u] = *at;
            length += 1;
            at += 1;
        }
        else if (*at == '\\')
        {
            const uint8_t* const joined = fast_skip_splices(at, end);
            left = joined == at;
            at = joined;
        }
        else
        {
            more = false;
        }
    }
    *leave = left;
    return left ? 0u : fast_conditional_keyword(spelled, length);
}

// A backslash at `at` right after a skipped directive's name, or after its '#' and blanks (#3577): where it starts a
// line splice, the name goes on past it. Where the name the full pipeline reads then is another conditional than the one
// the skip read (`#el\` + newline + `se` is an #else, `#endif\` + newline + `x` no directive), or a backslash in the
// name starts no splice (a UCN's), the unit leaves the direct path. Text before `at` that isn't a '#', blanks and a name
// is no directive's, and is left as it is.
static __attribute__((noinline, cold)) void fast_check_spliced_directive(FastPP* pp, const uint8_t* base, const uint8_t* at, const uint8_t* end)
{
    const uint8_t* name = at;
    while (name > base && (fast_char_class[name[-1]] & 1u) != 0)
    {
        name -= 1;
    }
    const uint8_t* after_hash = name;
    while (after_hash > base && (fast_char_class[after_hash[-1]] & 8u) != 0)
    {
        after_hash -= 1;
    }
    if (after_hash > base && after_hash[-1] == '#')
    {
        bool leave = false;
        const uint32_t spelled = fast_skipped_directive_keyword(name, end, &leave);
        if (leave || spelled != fast_conditional_keyword(name, (uint32_t)(at - name)))
        {
            fast_pp_bail(pp, "directive name across a line splice in a skipped group");
        }
    }
}

// A block comment at `p`, right after a skipped directive's '#' and its blanks (#3577): the full pipeline reads the
// directive's name after it (`#/**/else` is an #else). Where that is a conditional's, or the comment doesn't end, the
// unit leaves the direct path; another directive's name is no conditional, as the skip read it.
static __attribute__((noinline, cold)) void fast_check_commented_directive(FastPP* pp, const uint8_t* p, const uint8_t* end)
{
    bool leave = false;
    const uint32_t spelled = fast_skipped_directive_keyword(p, end, &leave);
    if (leave || spelled != 0)
    {
        fast_pp_bail(pp, "directive name after a comment in a skipped group");
    }
}

// The skip's event at a backslash that may start a line splice (#3577): the text after the splices, with their newlines
// in *lines. A backslash before blanks that starts none leaves the direct path.
static __attribute__((noinline, cold)) const uint8_t* fast_skip_line_splices(FastPP* pp, const uint8_t* base, const uint8_t* at, const uint8_t* end,
                                                                             uint32_t* lines)
{
    fast_check_spliced_directive(pp, base, at, end);
    const uint8_t* joined = fast_pass_splices(at, end, lines);
    if (joined == at)
    {
        fast_pp_bail(pp, "backslash before a blank in a skipped group");
        joined = end;
    }
    return joined;
}

// ---------------------------------------------------------------------------------------------------------------------
// Pass A's kernel (FastScan, #3703): a block's two words, and the '#' that start directive lines.
//
// The reading. A byte is code, a comment's, a literal's opening quote, or a literal's later byte (its tail):
//   - "/*" opens a block comment, which its first "*/" after those two bytes closes; "//" opens a line comment, which
//     ends before the first newline that no backslash precedes, nor a backslash and a '\r' (fast_skip_line_comment's
//     splices). A comment's bytes are its delimiters' too; the newline that ends a line comment is code.
//   - A quote or an apostrophe opens a literal. A backslash in it takes the next byte, whatever it is; its own
//     delimiter closes it; a newline cuts it (the newline is code) unless a splice ends there as the full pipeline
//     reads one, an unescaped backslash and blanks before it (fast_scan_literal_splice). That is the skipped groups'
//     reading; in text and on a directive's line the lexers that take a literal's token refuse what they read
//     otherwise (a blank between the backslash and the newline).
//   - A '#' in code starts a directive line where only blanks and comments stand between it and its line's start, a
//     line splice's two or three bytes ('\\' '\n', '\\' '\r' '\n') counting as blanks (fast_scan_line_start): the
//     text's rule (fast_lex_one's). A skipped group's reader looks again at the lines a splice with blanks joins.
//
// The vector kernel (fast_scan_blocks) computes a block's words from compares and three adds, as if no construct's
// opening bytes stood inside another, and checks that; a block that fails a check is read by the byte machine
// (fast_scan_block_bytes), which is the reading itself, from the state the blocks before left. A file's last block or
// two, whose loads would pass the file's end, and a scan's first block from a byte of its own are the kernel's too, by
// loads of the bytes that are the scan's.

// The run of backslashes before the newline at text[at], inside a literal, past the blanks and a '\r' right before it.
static uint64_t fast_scan_literal_backslashes(const uint8_t* text, uint64_t at)
{
    uint64_t r = at;
    r -= (r != 0 && text[r - 1u] == '\r') ? 1u : 0u;
    while (r != 0 && (text[r - 1u] == ' ' || text[r - 1u] == '\t' || text[r - 1u] == '\f' || text[r - 1u] == '\v'))
    {
        r -= 1u;
    }
    uint64_t run = 0;
    while (r != 0 && text[r - 1u] == '\\')
    {
        r -= 1u;
        run += 1u;
    }
    return run;
}

// Whether the newline at text[at], inside a literal, ends a line splice as the full pipeline reads one
// (fast_skip_splices): an unescaped backslash, blanks, and the newline, "\r\n" one newline. An odd run of backslashes'
// last takes no byte before these. An even run's last splices too, in C's translation phases and the full pipeline,
// where the backslash before it escapes the byte after the splice: the scan leaves there (#3716).
static bool fast_scan_literal_splice(const uint8_t* text, uint64_t at)
{
    return (fast_scan_literal_backslashes(text, at) & 1u) != 0;
}

// A byte's place among 64.
_Alignas(64) static const uint8_t fast_iota64[64] = {
    0,  1,  2,  3,  4,  5,  6,  7,  8,  9,  10, 11, 12, 13, 14, 15,
    16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31,
    32, 33, 34, 35, 36, 37, 38, 39, 40, 41, 42, 43, 44, 45, 46, 47,
    48, 49, 50, 51, 52, 53, 54, 55, 56, 57, 58, 59, 60, 61, 62, 63,
};

// The scan's words for block `block`.
static inline uint64_t* fast_scan_words(const FastScan* scan, uint64_t block)
{
    return scan->masks + 2u * (block - scan->first_block);
}

// Whether the byte at `at`, code, is its line's first that is no blank and no comment's. The words of the bytes from
// scan->lower to it are written; at `lower` the answer is the scan's own (bol_lower).
static bool fast_scan_line_start(const FastScan* scan, const uint8_t* text, uint64_t at)
{
    const uint64_t lower = scan->lower;
    uint64_t q = at;
    bool decided = false;
    bool start = false;
    while (!decided)
    {
        if (q <= lower)
        {
            start = scan->bol_lower;
            decided = true;
        }
        else
        {
            q -= 1u;
            const uint8_t c = text[q];
            const uint64_t word = fast_scan_words(scan, q >> 6)[0];
            const uint32_t bit = (uint32_t)(q & 63u);
            if (((word >> bit) & 1u) != 0)
            {
                // A comment's byte: its block's bytes before it that are the comment's too are passed at once (a long
                // comment's walk a byte at a time was most of a scan's step, #3703's record).
                const uint64_t others = ~word & _bzhi_u64(~UINT64_C(0), bit);
                const uint64_t run_start = (q & ~UINT64_C(63)) + (others != 0 ? 64u - _lzcnt_u64(others) : 0u);
                q = run_start > lower ? run_start : lower;
            }
            else if ((fast_char_class[c] & 8u) == 0)
            {
                // A newline starts the line unless a splice ends there: then the line goes on before its backslash,
                // which the scan answers for (bol_spliced) where it has no words for the bytes before it.
                const uint64_t before = q - ((q != 0 && text[q - 1u] == '\r') ? 1u : 0u);
                const bool spliced = c == '\n' && before != 0 && text[before - 1u] == '\\';
                if (spliced && before > lower)
                {
                    q = before - 1u;
                }
                else
                {
                    start = spliced ? scan->bol_spliced : c == '\n';
                    decided = true;
                }
            }
        }
    }
    return start;
}

// C23 (#3577): the apostrophe at `at` opens a character constant by the scan's reading and stands after a name's or a
// number's character, a '.' or an exponent's sign, where the full pipeline may read a digit separator, which opens
// nothing. The two readings pair the line's quotes differently, and part only where the rest of its line (they agree
// on where it ends) holds what one of them hides in a literal: a comment's start, a universal character name's
// backslash, a quote that may open a raw string literal. Such an apostrophe is a doubt, and a skipped group that
// holds one leaves the direct path (in text, the number's own lexer refuses a separator).
static __attribute__((noinline, cold)) void fast_scan_suspect(FastScan* scan, const uint8_t* text, uint64_t size, uint64_t at)
{
    bool hides = false;
    bool more = true;
    for (uint64_t q = at + 1u; more && !hides && q < size; q += 1u)
    {
        const uint8_t c = text[q];
        const uint8_t d = q + 1u < size ? text[q + 1u] : 0u;
        more = !(c == '\n' && text[q - 1u] != '\\');
        hides = more && ((c == '/' && (d == '*' || d == '/')) || (c == '\\' && fast_backslash_starts_ucn(text + q, text + size)) || (c == '"' && text[q - 1u] == 'R'));
    }
    if (hides)
    {
        if (scan->doubt_count < BUSTER_FSCAN_DOUBTS)
        {
            scan->doubts[scan->doubt_count] = (uint32_t)at;
        }
        scan->doubt_count += scan->doubt_count <= BUSTER_FSCAN_DOUBTS ? 1u : 0u;
    }
}

// The '#' of block `block` outside comments and literals, by their bits: those that start a directive line go to the
// scan's list. The block's words are written.
static __attribute__((noinline)) void fast_scan_hashes(FastScan* scan, const uint8_t* text, uint64_t block, uint64_t hashes)
{
    uint64_t rest = hashes;
    while (rest != 0)
    {
        const uint64_t at = block * 64u + (uint64_t)__builtin_ctzll(rest);
        rest &= rest - 1u;
        if (at >= scan->lower && fast_scan_line_start(scan, text, at))
        {
            scan->directives[scan->directive_count] = (uint32_t)at;
            scan->directive_count += 1u;
        }
    }
}

// A lone carriage return (#3719): a '\r' with no '\n' after it. clang's lexer and the full pipeline's end a line there,
// count it and end a line comment at it, where the direct path's readers take it for a blank, so a file that holds one
// anywhere (code, comments, literals, skipped groups) leaves the direct path; "\r\n" is one newline, and stays. Whether
// bytes [from, to) of `text`, `size` bytes, hold one: 64 a step, each '\r' against the byte after it by a load one
// further on, the file's last byte against none. Reads no byte at or past `size`.
static inline bool fast_lone_return(const uint8_t* text, uint64_t size, uint64_t from, uint64_t to)
{
    const __m512i v_return = _mm512_set1_epi8('\r');
    const __m512i v_newline = _mm512_set1_epi8('\n');
    uint64_t lone = 0;
    for (uint64_t at = from; lone == 0 && at < to; at += 64u)
    {
        const uint64_t left = to - at;
        const uint64_t after = size - at - 1u;
        const __mmask64 here = left >= 64u ? ~UINT64_C(0) : _bzhi_u64(~UINT64_C(0), (uint32_t)left);
        const __mmask64 next = after >= 64u ? ~UINT64_C(0) : _bzhi_u64(~UINT64_C(0), (uint32_t)after);
        const uint64_t returns = _mm512_mask_cmpeq_epi8_mask(here, _mm512_maskz_loadu_epi8(here, (const void*)(text + at)), v_return);
        lone = _mm512_mask_cmpneq_epi8_mask(returns, _mm512_maskz_loadu_epi8(next, (const void*)(text + at + 1u)), v_newline);
    }
    return lone != 0;
}

// A block read by the byte machine: what it leaves the next block, its two words, its '#' in code, its apostrophes
// that C23 may read as digit separators, and what it found that leaves the direct path.
typedef struct FastScanBlock FastScanBlock;
struct FastScanBlock
{
    FastScanState state;
    uint64_t comment;
    uint64_t tail;
    uint64_t hashes;
    uint64_t suspects;
    uint32_t leave;
};

// Block `block` of the text from its byte `from` (0, or a place in code where a scan starts), with the state `entry`
// the blocks before left. Reads no byte at or past `size`.
static __attribute__((noinline)) FastScanBlock fast_scan_block_bytes(const uint8_t* text, uint64_t size, uint64_t block, uint32_t from, FastScanState entry,
                                                                    uint8_t raw_strings, bool c23)
{
    enum { CODE, BLOCK, LINE, STRING, CHARACTER };
    const uint64_t base = block * 64u;
    const uint32_t count = size - base < 64u ? (uint32_t)(size - base) : 64u;
    uint32_t mode = entry.in_block != 0 ? BLOCK : (entry.rare & BUSTER_FSCAN_LINE) != 0 ? LINE : (entry.rare & BUSTER_FSCAN_STRING) != 0 ? STRING :
                    (entry.rare & BUSTER_FSCAN_CHAR) != 0 ? CHARACTER : CODE;
    uint64_t comment = 0;
    uint64_t tail = 0;
    uint64_t hashes = 0;
    uint64_t suspects = 0;
    uint64_t close_pending = 0;
    uint64_t open_top = 0;
    uint64_t escaped = 0;
    uint32_t leave = from < count && fast_lone_return(text, size, base + from, base + count) ? BUSTER_FSCAN_LEAVE_RETURN : 0u;
    uint32_t i = from;
    // The '*' of a "/*" whose '/' was the block before's last byte closes nothing.
    bool skip_star = (entry.rare & BUSTER_FSCAN_OPEN_TOP) != 0;
    if (i == 0 && count != 0 && mode == BLOCK && entry.close_pending != 0 && !skip_star)
    {
        comment |= 1u;
        mode = CODE;
        i = 1u;
    }
    if (i == 0 && count != 0 && (mode == STRING || mode == CHARACTER) && (entry.rare & BUSTER_FSCAN_ESCAPED) != 0)
    {
        tail |= 1u;
        i = 1u;
    }
    while (i < count)
    {
        const uint64_t at = base + i;
        const uint8_t c = text[at];
        const uint8_t d = at + 1u < size ? text[at + 1u] : 0u;
        const uint64_t bit = UINT64_C(1) << i;
        if (mode == CODE)
        {
            if (c == '/' && d == '*')
            {
                comment |= bit;
                mode = BLOCK;
                if (i == 63u) { open_top = 1u; }
                else { comment |= bit << 1; i += 1u; }
            }
            else if (c == '/' && d == '/')
            {
                comment |= bit;
                mode = LINE;
            }
            else if (c == '"')
            {
                mode = STRING;
                leave |= raw_strings != 0 && fast_raw_string_before(text, text + at, raw_strings) ? BUSTER_FSCAN_LEAVE_RAW : 0u;
            }
            else if (c == '\'')
            {
                mode = CHARACTER;
                suspects |= c23 && at != 0 && fast_quote_may_separate(text, text + at) ? bit : 0u;
            }
            else if (c == '#')
            {
                hashes |= bit;
            }
            else if (c == '\\')
            {
                leave |= fast_backslash_starts_ucn(text + at, text + size) ? BUSTER_FSCAN_LEAVE_UCN : 0u;
            }
        }
        else if (mode == BLOCK)
        {
            comment |= bit;
            if (c == '*' && d == '/' && !(skip_star && i == 0))
            {
                if (i == 63u) { close_pending = 1u; }
                else { comment |= bit << 1; i += 1u; mode = CODE; }
            }
        }
        else if (mode == LINE)
        {
            const bool spliced = (at != 0 && text[at - 1u] == '\\') || (at > 1u && text[at - 1u] == '\r' && text[at - 2u] == '\\');
            if (c == '\n' && !spliced)
            {
                // (The walk back stops at the comment's "//": a blank or a backslash is neither of its bytes.)
                leave |= fast_line_comment_blank_splice(text, text + at) ? BUSTER_FSCAN_LEAVE_SPLICE : 0u;
                mode = CODE;
            }
            else { comment |= bit; }
        }
        else if (c == '\\' && at + 1u < size)
        {
            tail |= bit;
            if (i == 63u) { escaped = 1u; }
            else { tail |= bit << 1; i += 1u; }
        }
        else if (c == (mode == STRING ? '"' : '\''))
        {
            tail |= bit;
            mode = CODE;
        }
        else if (c == '\n' && !fast_scan_literal_splice(text, at))
        {
            leave |= fast_scan_literal_backslashes(text, at) != 0 ? BUSTER_FSCAN_LEAVE_ESCAPE : 0u;
            mode = CODE;
        }
        else
        {
            tail |= bit;
        }
        skip_star = false;
        i += 1u;
    }
    return (FastScanBlock){
        .state = {
            .in_block = mode == BLOCK,
            .close_pending = close_pending,
            .rare = (mode == LINE ? BUSTER_FSCAN_LINE : 0u) | (mode == STRING ? BUSTER_FSCAN_STRING : 0u) | (mode == CHARACTER ? BUSTER_FSCAN_CHAR : 0u) |
                    (escaped != 0 ? BUSTER_FSCAN_ESCAPED : 0u) | (open_top != 0 ? BUSTER_FSCAN_OPEN_TOP : 0u),
        },
        .comment = comment,
        .tail = tail,
        .hashes = hashes,
        .suspects = suspects,
        .leave = leave,
    };
}

// The bytes a block's rare part is for, by a lookup of each byte's low seven bits: a byte of 128 or more may pass for
// one of them, which only sends its block to the rare part, where every mask is a compare's.
_Alignas(64) static const uint8_t fast_scan_rare[128] = {
    ['"'] = 1, ['\''] = 1, ['\\'] = 1, ['#'] = 1,
};

// A block's common masks: its block comments, and what sends it to the rare part.
typedef struct FastScanCommon FastScanCommon;
struct FastScanCommon
{
    uint64_t in_block;       // the bytes inside block comments, their delimiters too
    uint64_t real_opens;     // the '/' that opened one
    uint64_t close_stars;    // the '*' of each "*/"
    uint64_t line_opens;     // the first '/' of each "//" outside block comments
    uint64_t block_out;      // a block comment goes on after the block
    uint64_t unusual;        // not 0: the block is the rare part's
    uint64_t conflict;       // a "*/" shares its '/' or its '*' with a "/*" of this block
    uint64_t returns;        // the lone carriage returns (fast_lone_return), comments' and literals' too
};

// A block comment is set by the '/' of "/*" and reset by the '/' of "*/", whatever came before: an add of the opens to
// every byte that is no reset carries the set through the bytes up to the reset, and across blocks by its carry. The
// bytes one further on (v_next) give each byte's successor, so that no bit crosses a block's end by a shift. A '\r'
// whose successor is no '\n' sends the block to the rare part wherever it stands; "\r\n" doesn't.
static inline __attribute__((always_inline)) FastScanCommon fast_scan_common(__m512i v, __m512i v_next, __m512i v_slash, __m512i v_star, __m512i v_rare_lo,
                                                                            __m512i v_rare_hi, __m512i v_return, __m512i v_newline, uint64_t in_block_carry,
                                                                            uint64_t close_pending)
{
    const uint64_t slash = _mm512_cmpeq_epi8_mask(v, v_slash);
    const uint64_t star = _mm512_cmpeq_epi8_mask(v, v_star);
    const uint64_t slash_next = _mm512_cmpeq_epi8_mask(v_next, v_slash);
    const uint64_t star_next = _mm512_cmpeq_epi8_mask(v_next, v_star);
    const uint64_t returns = _mm512_mask_cmpneq_epi8_mask(_mm512_cmpeq_epi8_mask(v, v_return), v_next, v_newline);
    const __m512i rare_bytes = _mm512_permutex2var_epi8(v_rare_lo, v, v_rare_hi);
    const uint64_t rare = _mm512_test_epi8_mask(rare_bytes, rare_bytes);
    const uint64_t opens = slash & star_next;
    const uint64_t close_stars = star & slash_next;
    const uint64_t closes = (close_stars << 1) | close_pending;
    const uint64_t propagate = ~closes;
    const uint64_t partial = propagate + opens;
    const uint64_t sum = partial + in_block_carry;
    const uint64_t flipped = sum ^ propagate;
    const uint64_t in_block = flipped | opens;
    const uint64_t conflict = opens & (closes | (close_stars >> 1));
    const uint64_t line_opens = slash & slash_next & ~in_block;
    return (FastScanCommon){
        .in_block = in_block,
        .real_opens = opens & ~(flipped ^ opens),
        .close_stars = close_stars,
        .line_opens = line_opens,
        // (The add's carry by compares: of the two words, and of the carry into a word of ones.)
        .block_out = (uint64_t)(partial < opens) | ((uint64_t)(partial == ~UINT64_C(0)) & in_block_carry),
        .unusual = (rare & ~in_block) | line_opens | conflict | returns,
        .conflict = conflict,
        .returns = returns,
    };
}

// The '#' of block `b` (`hashes`: outside comments and literals) that are the first of their lines, by the block's
// own bytes, to the scan's list: a line starts after a newline that is no comment's and no splice's (`spliced`), and a
// carry from each start runs through the blanks, the comments and the splices (their newlines and `splice_slashes`)
// after it to the line's first character. A '#' that the block's first bytes lead to has its line's start in a block
// before: the walk back's (fast_scan_line_start). `own_start` is the bit of the byte a scan starts at inside the block,
// where a line starts there (FastScan.bol_lower), else 0. The block's words are written.
static inline __attribute__((always_inline)) void fast_scan_directives(FastScan* scan, const uint8_t* text, uint64_t b, __m512i v, uint64_t hashes, uint64_t comment,
                                                                      uint64_t newline, uint64_t spliced, uint64_t splice_slashes, uint64_t own_start)
{
    const __m512i v_blank_base = _mm512_sub_epi8(v, _mm512_set1_epi8('\t'));
    const uint64_t blank = (_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8(' ')) | _mm512_cmple_epu8_mask(v_blank_base, _mm512_set1_epi8(4))) & ~newline;
    const uint64_t passes = blank | comment | spliced | splice_slashes;
    const uint64_t starts = ((newline & ~comment & ~spliced) << 1) | own_start;
    const uint64_t firsts = (starts | (passes + (starts & passes))) & ~passes;
    const uint64_t lead = ~passes & (passes + 1u);
    uint64_t found = hashes & firsts;
    if (__builtin_expect((hashes & lead) != 0, 0))
    {
        const uint64_t at = b * 64u + (uint64_t)__builtin_ctzll(lead);
        found |= at >= scan->lower && fast_scan_line_start(scan, text, at) ? lead : 0u;
    }
    // Their places, in order, sixteen to a store: the list has a block's worth free, and a block holds 32 at most (a
    // line between two is a byte at least).
    const __m512i places = _mm512_maskz_compress_epi8(found, _mm512_load_si512((const void*)fast_iota64));
    const __m512i v_base = _mm512_set1_epi32((int)(uint32_t)(b * 64u));
    const uint32_t count = scan->directive_count;
    const uint32_t more = (uint32_t)__builtin_popcountll(found);
    _mm512_storeu_si512((void*)(scan->directives + count), _mm512_add_epi32(_mm512_cvtepu8_epi32(_mm512_castsi512_si128(places)), v_base));
    if (__builtin_expect(more > 16u, 0))
    {
        _mm512_storeu_si512((void*)(scan->directives + count + 16u), _mm512_add_epi32(_mm512_cvtepu8_epi32(_mm512_extracti32x4_epi32(places, 1)), v_base));
    }
    scan->directive_count = count + more;
}

// The prefix parity of a word's set bits: bit i is set where an odd count of them is at or below i, so from each
// opening quote to the byte before its closing one, and from one that nothing closes to the word's last. The bits of
// odd rank (the first, the third) open and the others close, and a pair's bytes are the closer's bit less the
// opener's: a deposit, an and and a subtraction. (A carry-less multiply by all ones gives the same word, and is not
// in the host's feature set, host_isa.h.)
static inline uint64_t fast_prefix_parity(uint64_t bits)
{
    const uint64_t openers = _pdep_u64(UINT64_C(0x5555555555555555), bits);
    return (bits & ~openers) - openers;
}

// The text's blocks from `first` on by the vector kernel, until `last`, a block whose checks fail, or a directive
// list with less than a block's worth free: the first block it did not take, with what the blocks before it leave it in
// *state. The blocks before `whole` have 65 readable bytes from their first, and are loaded whole. A file's last block
// or two have fewer, and a scan's first block may start at a byte of its own (`from`, not 0): such a block is the rare
// part's, by loads that read only the bytes that are the scan's, the others being 0, which no compare matches. (They
// were the byte machine's, 64 bytes of it a file's reading: a tenth of a Lua unit's scan, #3703's record.)
//
// A block's work is in two parts. Every block: four compares (its '/' and '*', and the same of the bytes one further
// on), a lookup for the rare bytes, and the block comments' add. Only a block with a quote, an apostrophe, a backslash
// or a '#' outside block comments, with a "//" there, or one that starts inside a literal or a line comment, goes on
// to the rare part: line comments by the same add with the newline as the reset; escaped bytes by two adds over the
// runs of backslashes (a run's start added to the run carries to the byte after it, which is escaped where its place's
// parity is not the start's: Langdale and Lemire, "Parsing Gigabytes of JSON per Second", 2019); strings by the parity
// of the quotes outside comments (fast_prefix_parity); character constants the same way in a block with no string.
// The common blocks run in a loop of their own, which a rare block ends: what that loop carries is two bits,
// and what the rare part needs stays out of its registers (#3703's record: 0.37 cycles a byte against 0.41 as one
// loop).
//
// The three constructs are computed as if none of the others' opening bytes stood inside them, and that is checked: a
// comment's start inside a line comment or a literal, a newline inside a literal, a line comment's newline after a
// backslash, a backslash outside literals, a string and a character constant in one block, a "*/" that shares a byte
// with a "/*". A block that fails a check is the byte machine's.
static __attribute__((noinline)) uint64_t fast_scan_blocks(FastScan* scan, const uint8_t* text, uint64_t size, uint64_t first, uint64_t last, uint64_t whole,
                                                           uint32_t from, FastScanState* state, uint8_t raw_strings, bool c23)
{
    const __m512i v_rare_lo = _mm512_load_si512((const void*)fast_scan_rare);
    const __m512i v_rare_hi = _mm512_load_si512((const void*)(fast_scan_rare + 64));
    const __m512i v_slash = _mm512_set1_epi8('/');
    const __m512i v_star = _mm512_set1_epi8('*');
    const __m512i v_return = _mm512_set1_epi8('\r');
    const __m512i v_newline = _mm512_set1_epi8('\n');
    const uint64_t odd_bits = UINT64_C(0xAAAAAAAAAAAAAAAA);
    uint64_t in_block_carry = state->in_block;
    uint64_t close_pending = state->close_pending;
    uint64_t rare_state = state->rare;
    uint64_t b = first;
    uint32_t skip = from;
    bool stopped = false;
    const uint64_t common_last = last < whole ? last : whole;

    while (b < last && !stopped)
    {
        // Block b's bytes and common masks, where the common loop ended at it: the rare part's too (`read`).
        __m512i v = _mm512_setzero_si512();
        FastScanCommon c = { 0 };
        bool read = false;
        // The common blocks.
        if (rare_state == 0 && skip == 0 && b < common_last)
        {
            const uint8_t* p = text + b * 64u;
            uint64_t* m = fast_scan_words(scan, b);
            uint64_t left = common_last - b;
            while (left != 0)
            {
                v = _mm512_loadu_si512((const void*)p);
                c = fast_scan_common(v, _mm512_loadu_si512((const void*)(p + 1)), v_slash, v_star, v_rare_lo, v_rare_hi, v_return, v_newline, in_block_carry,
                                     close_pending);
                const uint64_t open_top = c.real_opens >> 63;
                if (__builtin_expect(c.unusual != 0, 0))
                {
                    read = true;
                    break;
                }
                m[0] = c.in_block;
                m[1] = 0;
                in_block_carry = c.block_out;
                close_pending = c.close_stars >> 63;
                p += 64;
                m += 2;
                left -= 1u;
                if (__builtin_expect(open_top != 0, 0))
                {
                    // A comment opened by the block's last byte: the next block is the rare part's.
                    rare_state = BUSTER_FSCAN_OPEN_TOP;
                    break;
                }
            }
            b = common_last - left;
        }

        // The rare part of block b.
        if (b < last)
        {
            const uint8_t* const p = text + b * 64u;
            // The block's bytes that are the scan's (`valid`): all of them, but in a file's last block or two and in
            // the block a scan starts inside, which the common loop never takes.
            uint64_t valid = ~UINT64_C(0);
            uint64_t own_r = 0;
            uint64_t own_start = 0;
            if (!read)
            {
                // ... and those that have a byte after them in the file.
                const uint64_t rest = size - b * 64u;
                const bool part = b >= whole || skip != 0;
                valid = (rest < 64u ? _bzhi_u64(~UINT64_C(0), (uint32_t)rest) : ~UINT64_C(0)) & (~UINT64_C(0) << skip);
                const uint64_t followed = rest < 65u ? _bzhi_u64(~UINT64_C(0), (uint32_t)rest - 1u) : ~UINT64_C(0);
                v = part ? _mm512_maskz_loadu_epi8(valid, (const void*)p) : _mm512_loadu_si512((const void*)p);
                const __m512i v_next = part ? _mm512_maskz_loadu_epi8(followed, (const void*)(p + 1)) : _mm512_loadu_si512((const void*)(p + 1));
                // The byte before the scan's first, which a quote there may make a raw string literal's (#3600).
                own_r = (uint64_t)(skip != 0 && p[skip - 1u] == 'R') << skip;
                own_start = (uint64_t)(skip != 0 && scan->bol_lower) << skip;
                skip = 0;
                c = fast_scan_common(v, v_next, v_slash, v_star, v_rare_lo, v_rare_hi, v_return, v_newline, in_block_carry, close_pending);
            }
            // A lone carriage return leaves (#3719); the block is read on, as for the other leaves. (A part block's bytes
            // past the file's end load as zeros, so its last byte's '\r' is lone, as fast_lone_return reads it.)
            scan->leave |= c.returns != 0 ? BUSTER_FSCAN_LEAVE_RETURN : 0u;
            const uint64_t quote = _mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('"'));
            const uint64_t apostrophe = _mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('\''));
            const uint64_t backslash = _mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('\\'));
            const uint64_t hash = _mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('#'));
            const uint64_t newline = _mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('\n'));
            const uint64_t backslash_top = (uint64_t)(b != 0 && p[-1] == '\\');
            // A "*/" that shares its '*' with the "/*" whose '/' is the last byte of the block before is a conflict too.
            uint64_t conflict = c.conflict | (((rare_state / BUSTER_FSCAN_OPEN_TOP) & 1u) & c.close_stars);
            // A block with no apostrophe or backslash outside its block comments, no "//" and nothing open from the
            // block before: its rare bytes are '#' (most of the rare blocks are a directive line's) and quotes (half
            // of the others in sqlite3.c). Nothing is escaped and no line comment or character constant stands in
            // it: the strings are the quotes' parity, and the checks are theirs (a comment's start or a newline
            // inside one). A block that fails one goes on below, where the same check sends it to the byte machine.
            // It computes only what it reads: the rest of the rare part's masks are made after it (a rare block was
            // 285 instructions of the kernel in a musl unit, #3703's record).
            if (((apostrophe | backslash) & ~c.in_block) == 0 && (c.line_opens | conflict | (rare_state & ~(uint64_t)BUSTER_FSCAN_OPEN_TOP)) == 0)
            {
                const uint64_t quotes = quote & ~c.in_block;
                const uint64_t in_string = fast_prefix_parity(quotes);
                if (((c.real_opens | newline) & in_string) == 0)
                {
                    uint64_t* const m = fast_scan_words(scan, b);
                    const uint64_t hashes = hash & ~c.in_block & ~in_string;
                    m[0] = c.in_block & valid;
                    m[1] = (in_string ^ quotes) & valid;
                    // A quote that opens a string after an 'R' may open a raw string literal (#3600).
                    uint64_t raw_candidates = raw_strings != 0 ? quotes & in_string & ((_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('R')) << 1) | (uint64_t)(b != 0 && p[-1] == 'R') | own_r) : 0u;
                    while (__builtin_expect(raw_candidates != 0, 0))
                    {
                        scan->leave |= fast_raw_string_before(text, p + __builtin_ctzll(raw_candidates), raw_strings) ? BUSTER_FSCAN_LEAVE_RAW : 0u;
                        raw_candidates &= raw_candidates - 1u;
                    }
                    if (hashes != 0)
                    {
                        // The block's backslashes are its comments', and no newline outside a comment follows one of
                        // those, or one and a '\r' (a comment ends with a '/'): only the block before's last bytes
                        // splice a newline here, its first byte or the one after its first '\r'.
                        const uint64_t carriage_first = _mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('\r')) & 1u;
                        const uint64_t spliced_tops = backslash_top | ((carriage_first & backslash_top) << 1) |
                                                      (uint64_t)(b != 0 && p[-1] == '\r' && (b * 64u > 1u) && p[-2] == '\\');
                        fast_scan_directives(scan, text, b, v, hashes, c.in_block, newline, newline & ~c.in_block & spliced_tops, 0, own_start);
                    }
                    in_block_carry = c.block_out;
                    close_pending = c.close_stars >> 63;
                    rare_state = ((c.real_opens >> 63) * BUSTER_FSCAN_OPEN_TOP) | ((in_string >> 63) * BUSTER_FSCAN_STRING);
                    b += 1u;
                    stopped = scan->directive_count + 64u > BUSTER_FSCAN_DIRECTIVES;
                    continue;
                }
            }

            const uint64_t carriage = _mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('\r'));
            const uint64_t st_in_line = rare_state & BUSTER_FSCAN_LINE;
            const uint64_t st_in_string = (rare_state / BUSTER_FSCAN_STRING) & 1u;
            const uint64_t st_in_char = (rare_state / BUSTER_FSCAN_CHAR) & 1u;
            const uint64_t st_escaped = (rare_state / BUSTER_FSCAN_ESCAPED) & 1u;
            // The bytes after a backslash, and after a backslash and a '\r': a line comment's newline there goes on.
            const uint64_t after_backslash = (backslash << 1) | backslash_top;
            const uint64_t after_spliced_return = ((carriage & after_backslash) << 1) | (uint64_t)(b != 0 && p[-1] == '\r' && (b * 64u > 1u) && p[-2] == '\\');

            // Line comments: set at a "//" outside a block comment, reset at a newline.
            const uint64_t line_propagate = ~newline;
            unsigned long long line_sum = 0;
            const uint64_t line_out = _addcarry_u64((unsigned char)st_in_line, line_propagate, c.line_opens, &line_sum);
            const uint64_t line_flipped = line_sum ^ line_propagate;
            const uint64_t in_line = (line_flipped | c.line_opens) & ~newline;
            const uint64_t real_line_opens = c.line_opens & ~(line_flipped ^ c.line_opens);
            conflict |= c.real_opens & in_line;
            conflict |= newline & line_flipped & (after_backslash | after_spliced_return);
            // ... and after a backslash and blanks, the full pipeline's splice that the direct path leaves at: a carry
            // from the byte after each of a line comment's backslashes runs through the blanks to what ends them. Where
            // the block starts in a line comment and blanks lead to its newline, the backslash may be in the block
            // before: the byte machine's walk back. (The splice leaves only where the block passes its checks: one that
            // fails them may hold no line comment at all, a "//" inside a literal, and is the byte machine's to read.)
            uint32_t splice_leave = 0;
            if (__builtin_expect(((backslash & in_line) | st_in_line) != 0, 0))
            {
                const __m512i v_blank_base = _mm512_sub_epi8(v, _mm512_set1_epi8('\t'));
                const uint64_t blank = (_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8(' ')) | _mm512_cmple_epu8_mask(v_blank_base, _mm512_set1_epi8(4))) & ~newline;
                const uint64_t after = (backslash & in_line) << 1;
                const uint64_t reached = (after | (blank + (after & blank))) & ~blank;
                const uint64_t ends = newline & line_flipped & ~(after_backslash | after_spliced_return);
                splice_leave = (reached & ends) != 0 ? BUSTER_FSCAN_LEAVE_SPLICE : 0u;
                const uint64_t lead = ~blank & (blank + 1u) & ends;
                const uint64_t blank_top = (uint64_t)(b != 0 && (fast_char_class[p[-1]] & 8u) != 0);
                conflict |= st_in_line != 0 && (lead > 1u || (lead & blank_top) != 0) ? lead : 0u;
            }
            const uint64_t comment = c.in_block | in_line;

            // Escaped bytes: the one after each run of backslashes (outside comments) of odd length. The run that
            // reaches the block's last byte carries out of the add of its starts' parity, and is odd where that is.
            const uint64_t slashes = backslash & ~comment;
            const uint64_t runs = slashes & ~st_escaped;
            const uint64_t run_starts = runs & ~(runs << 1);
            const uint64_t after_even = (runs + (run_starts & ~odd_bits)) & ~runs;
            unsigned long long odd_sum = 0;
            const uint64_t escaped_out = _addcarry_u64(0, runs, run_starts & odd_bits, &odd_sum);
            const uint64_t after_odd = odd_sum & ~runs;
            const uint64_t escaped = (after_even & odd_bits) | (after_odd & ~odd_bits) | st_escaped;

            // Strings: the parity of the quotes outside comments.
            const uint64_t quotes = quote & ~comment & ~escaped;
            const uint64_t in_string = fast_prefix_parity(quotes) ^ (UINT64_C(0) - st_in_string);
            conflict |= (c.real_opens | real_line_opens) & in_string;
            conflict |= newline & in_string;
            // Character constants: the parity of the apostrophes outside strings, in a block that has no string (one
            // with both is the byte machine's: a quote may be a constant's character, an apostrophe a string's).
            const uint64_t apostrophes = apostrophe & ~comment & ~escaped & ~in_string;
            uint64_t in_char = 0;
            if ((apostrophes | st_in_char) != 0)
            {
                conflict |= quotes | st_in_string;
                in_char = fast_prefix_parity(apostrophes) ^ (UINT64_C(0) - st_in_char);
                conflict |= (c.real_opens | real_line_opens | newline) & in_char;
            }
            // A backslash outside comments and literals (a line splice's, most often) escapes nothing, and the escapes
            // above took it for one: that misreads a quote right after it, and the next block's first byte after one
            // at this block's last.
            const uint64_t strays = slashes & ~in_string & ~in_char;
            conflict |= ((strays << 1) & (quote | apostrophe)) | (strays >> 63);
            if (conflict != 0)
            {
                stopped = true;
            }
            else
            {
                uint64_t* const m = fast_scan_words(scan, b);
                m[0] = comment & valid;
                m[1] = ((in_string ^ quotes) | (in_char ^ apostrophes)) & valid;
                scan->leave |= (uint8_t)splice_leave;
                // ... and one that starts a universal character name leaves the direct path (#3577).
                uint64_t stray = strays;
                while (__builtin_expect(stray != 0, 0))
                {
                    scan->leave |= fast_backslash_starts_ucn(p + __builtin_ctzll(stray), text + size) ? BUSTER_FSCAN_LEAVE_UCN : 0u;
                    stray &= stray - 1u;
                }
                // A quote that opens a string after an 'R' may open a raw string literal (#3600), and C23's apostrophe
                // that opens a constant after a name's or a number's character may be a digit separator.
                uint64_t raw_candidates = raw_strings != 0 ? quotes & in_string & ((_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('R')) << 1) | (uint64_t)(b != 0 && p[-1] == 'R') | own_r) : 0u;
                while (__builtin_expect(raw_candidates != 0, 0))
                {
                    scan->leave |= fast_raw_string_before(text, p + __builtin_ctzll(raw_candidates), raw_strings) ? BUSTER_FSCAN_LEAVE_RAW : 0u;
                    raw_candidates &= raw_candidates - 1u;
                }
                uint64_t openers = c23 ? apostrophes & in_char : 0u;
                while (__builtin_expect(openers != 0, 0))
                {
                    const uint64_t at = b * 64u + (uint64_t)__builtin_ctzll(openers);
                    openers &= openers - 1u;
                    if (at != 0 && fast_quote_may_separate(text, text + at))
                    {
                        fast_scan_suspect(scan, text, size, at);
                    }
                }
                const uint64_t hashes = hash & ~comment & ~in_string & ~in_char;
                if (hashes != 0)
                {
                    const uint64_t spliced = newline & ~comment & (after_backslash | after_spliced_return);
                    fast_scan_directives(scan, text, b, v, hashes, comment, newline, spliced, strays & ((newline >> 1) | ((carriage >> 1) & (newline >> 2))), own_start);
                }
                in_block_carry = c.block_out;
                close_pending = c.close_stars >> 63;
                rare_state = ((c.real_opens >> 63) * BUSTER_FSCAN_OPEN_TOP) | line_out | ((in_string >> 63) * BUSTER_FSCAN_STRING) | ((in_char >> 63) * BUSTER_FSCAN_CHAR) |
                             (escaped_out * BUSTER_FSCAN_ESCAPED);
                b += 1u;
                stopped = scan->directive_count + 64u > BUSTER_FSCAN_DIRECTIVES;
            }
        }
    }
    state->in_block = in_block_carry;
    state->close_pending = close_pending;
    state->rare = rare_state;
    return b;
}

// A scan that starts at byte `at` of its text, in code, where a line starts if `at_bol`: no block is scanned yet.
static void fast_scan_start(FastScan* scan, uint64_t at, bool at_bol)
{
    scan->first_block = (uint32_t)(at >> 6);
    scan->end_block = (uint32_t)(at >> 6);
    scan->directive_count = 0;
    scan->directive_next = 0;
    scan->lower = at;
    scan->state = (FastScanState){ 0 };
    scan->doubt_count = 0;
    scan->valid = true;
    scan->bol_lower = at_bol;
    scan->bol_spliced = false;
    scan->ended = false;
}

// One more step of the scan of `text`: up to scan->step_blocks blocks from scan->end_block on. The buffer holds two
// steps' words: where it has no room for a step, the words of the blocks before the one that holds byte `keep` are given
// up (a reader keeps what its window starts in). False where no block was scanned: the file's end is reached
// (scan->ended), or the blocks from `keep`'s on fill the buffer, which a token longer than a step's text does.
static __attribute__((noinline)) bool fast_scan_step(FastScan* scan, const uint8_t* text, uint64_t size, uint64_t keep, uint8_t raw_strings, bool c23)
{
    const uint64_t total = (size + 63u) / 64u;
    // The blocks the vector kernel may load: 65 bytes from a block's first are the file's.
    const uint64_t whole = size >= 65u ? (size - 65u) / 64u + 1u : 0u;
    const uint64_t keep_block = keep >> 6;
    const uint32_t step = scan->step_blocks;
    const uint32_t capacity = 2u * step;
    uint32_t used = scan->end_block - scan->first_block;
    if (used + step > capacity && keep_block > scan->first_block)
    {
        const uint64_t kept_from = keep_block * 64u;
        const uint32_t dropped = (uint32_t)(keep_block - scan->first_block);
        if (kept_from > scan->lower)
        {
            // What a walk back to a line's start finds past the words given up: whether a line starts at the first byte
            // kept, and at the backslash of a splice that ends there (its newline, or its '\r', the first byte kept).
            // (At the file's end no byte follows, and no line's start is asked.)
            const bool inside = kept_from < size;
            const uint64_t backslash = !inside ? 0u : text[kept_from - 1u] == '\\' ? kept_from - 1u :
                                       kept_from >= 2u && text[kept_from - 1u] == '\r' && text[kept_from - 2u] == '\\' ? kept_from - 2u : 0u;
            const bool spliced = backslash != 0 && backslash >= scan->lower && fast_scan_line_start(scan, text, backslash);
            scan->bol_lower = inside && fast_scan_line_start(scan, text, kept_from);
            scan->bol_spliced = spliced;
            scan->lower = kept_from;
        }
        memmove(scan->masks, scan->masks + 2u * (size_t)dropped, (size_t)(used - dropped) * 2u * sizeof(uint64_t));
        uint32_t doubts = 0;
        for (uint32_t i = 0; i < scan->doubt_count && i < BUSTER_FSCAN_DOUBTS; i += 1)
        {
            scan->doubts[doubts] = scan->doubts[i];
            doubts += scan->doubts[i] >= kept_from ? 1u : 0u;
        }
        scan->doubt_count = scan->doubt_count > BUSTER_FSCAN_DOUBTS ? scan->doubt_count : doubts;
        scan->first_block = (uint32_t)keep_block;
        used -= dropped;
    }
    // The directive lines before `keep` are behind every reader, whether their blocks' words are given up or not: the
    // list gives them up at each step, so that the lines of the blocks it keeps don't fill it. (A step ends where the
    // list has less than a block's worth free, and takes no block where it starts with as little: 4,096 lines in the
    // two steps' text the buffer holds, with a reader that has passed none of them.)
    uint32_t gone = 0;
    while (gone < scan->directive_count && scan->directives[gone] < keep)
    {
        gone += 1u;
    }
    if (gone != 0)
    {
        memmove(scan->directives, scan->directives + gone, (size_t)(scan->directive_count - gone) * sizeof(uint32_t));
        scan->directive_count -= gone;
        scan->directive_next = scan->directive_next > gone ? scan->directive_next - gone : 0u;
    }
    const uint64_t room = capacity - used < step ? capacity - used : step;
    const uint64_t first = scan->end_block;
    const uint64_t last = total - first < room ? total : first + room;
    FastScanState state = scan->state;
    uint64_t b = first;
    bool full = scan->directive_count + 64u > BUSTER_FSCAN_DIRECTIVES;
    while (b < last && !full)
    {
        // A scan's first block may start at a byte of its own.
        const uint32_t from = b * 64u < scan->lower ? (uint32_t)(scan->lower - b * 64u) : 0u;
        b = fast_scan_blocks(scan, text, size, b, last, whole, from, &state, raw_strings, c23);
        full = scan->directive_count + 64u > BUSTER_FSCAN_DIRECTIVES;
        if (b < last && !full)
        {
            // The block whose checks failed: the byte machine's, from the scan's first byte where the block holds it.
            const uint32_t failed_from = b * 64u < scan->lower ? (uint32_t)(scan->lower - b * 64u) : 0u;
            const FastScanBlock read = fast_scan_block_bytes(text, size, b, failed_from, state, raw_strings, c23);
            uint64_t* const m = fast_scan_words(scan, b);
            m[0] = read.comment;
            m[1] = read.tail;
            state = read.state;
            scan->leave |= (uint8_t)read.leave;
            uint64_t suspects = read.suspects;
            while (suspects != 0)
            {
                fast_scan_suspect(scan, text, size, b * 64u + (uint64_t)__builtin_ctzll(suspects));
                suspects &= suspects - 1u;
            }
            if (read.hashes != 0)
            {
                fast_scan_hashes(scan, text, b, read.hashes);
            }
            b += 1u;
            full = scan->directive_count + 64u > BUSTER_FSCAN_DIRECTIVES;
        }
    }
    const bool scanned = b != first;
    scan->state = state;
    scan->end_block = (uint32_t)b;
    scan->ended = b == total;
    // The blocks read the bytes from `lower` on for lone carriage returns, past the ones read before where they reach.
    const uint64_t read_to = (uint64_t)b * 64u < size ? (uint64_t)b * 64u : size;
    scan->returns_read = scan->lower <= scan->returns_read && read_to > scan->returns_read ? read_to : scan->returns_read;
    // The pair after the last block: a literal that is open there goes on, as far as its token's reader may know.
    uint64_t* const after = fast_scan_words(scan, b);
    after[0] = 0;
    after[1] = (state.rare & BUSTER_FSCAN_LITERAL) != 0 ? 1u : 0u;
    if (scan->ended && state.in_block != 0)
    {
        scan->leave |= BUSTER_FSCAN_LEAVE_COMMENT;
    }
    return scanned;
}

// Whether a reader may stand at byte `at` by the scan's reading: outside every literal and comment, a comment's first
// byte being outside. `at` is among the scanned bytes from scan->lower on. A comment's byte right after another
// comment's is taken for inside one: no reader stops between two comments.
static inline bool fast_scan_code_at(const FastScan* scan, uint64_t at)
{
    const uint64_t* const m = fast_scan_words(scan, at >> 6);
    const uint32_t bit = (uint32_t)(at & 63u);
    bool code = ((m[1] >> bit) & 1u) == 0;
    if (code && ((m[0] >> bit) & 1u) != 0)
    {
        code = at == scan->lower || ((fast_scan_words(scan, (at - 1u) >> 6)[0] >> ((at - 1u) & 63u)) & 1u) == 0;
    }
    return code;
}

// The first directive line at or after byte `at` among the scanned bytes (*out_directive), or their end, the file's
// size at most.
static inline uint64_t fast_scan_limit(FastScan* scan, uint64_t size, uint64_t at, bool* out_directive)
{
    const uint32_t* const directives = scan->directives;
    const uint32_t count = scan->directive_count;
    uint32_t i = scan->directive_next;
    while (i < count && directives[i] < at)
    {
        i += 1u;
    }
    while (i != 0 && directives[i - 1u] >= at)
    {
        i -= 1u;
    }
    scan->directive_next = i;
    const uint64_t scanned = (uint64_t)scan->end_block * 64u;
    *out_directive = i < count;
    return i < count ? directives[i] : scanned < size ? scanned : size;
}

// What a scan found that leaves the direct path (FastScan.leave).
static __attribute__((cold, noinline)) void fast_pp_scan_leave(FastPP* pp, const FastScan* scan)
{
    fast_pp_bail(pp, (scan->leave & BUSTER_FSCAN_LEAVE_RETURN) != 0 ? "lone carriage return" :
                     (scan->leave & BUSTER_FSCAN_LEAVE_RAW) != 0 ? "raw string literal" :
                     (scan->leave & BUSTER_FSCAN_LEAVE_UCN) != 0 ? "universal character name" :
                     (scan->leave & BUSTER_FSCAN_LEAVE_SPLICE) != 0 ? "line comment spliced with blanks" :
                     (scan->leave & BUSTER_FSCAN_LEAVE_ESCAPE) != 0 ? "escaped backslash before a line splice in a literal" : "unterminated block comment");
}

// The scan of a file the unit read before (FastIncludeFile.again), for a reading that has none yet (#3703): the whole
// file's, from its first byte, where the record keeps one, which is copied into f's buffers; and where the record has
// not been asked, this reading scans the file whole and the record keeps that. Only a file the buffers hold whole (two
// steps' blocks, which every header a corpus unit reads again is well within), whose scan finds nothing that leaves
// the direct path or that a skipped group would doubt: for another, f's scan stays as it was, none, and the reading
// scans from where its reader stands, as a first reading does. A reader that stands where the whole scan reads no
// code (a quote in an #error's text opens no literal for the directive's reader) starts its own there, as ever.
static __attribute__((noinline)) void fast_pp_scan_again(FastPP* pp, FastIncludeFile* f)
{
    FastScan* const scan = &f->scan;
    FastFileRecord* const record = f->again;
    const uint64_t size = (uint64_t)(f->end - f->base);
    const uint64_t total = (size + 63u) / 64u;
    const size_t words_size = (size_t)(total + 1u) * 2u * sizeof(uint64_t);
    f->again = NULL;
    if (record->scan_words != NULL)
    {
        memcpy(scan->masks, record->scan_words, words_size);
        memcpy(scan->directives, record->scan_directives, (size_t)record->scan_directive_count * sizeof(uint32_t));
        fast_scan_start(scan, 0, true);
        scan->end_block = (uint32_t)total;
        scan->directive_count = record->scan_directive_count;
        scan->state = record->scan_state;
        scan->ended = true;
        // The unit's first reading of the file read every byte of it for lone carriage returns (#3719) and left at one.
        scan->returns_read = size;
    }
    else if (record->scan_asked == 0 && total != 0 && total <= 2u * (uint64_t)scan->step_blocks)
    {
        record->scan_asked = 1;
        fast_scan_start(scan, 0, true);
        bool more = true;
        while (more && !scan->ended)
        {
            more = fast_scan_step(scan, f->base, size, 0, pp->raw_strings, pp->c23);
        }
        if (scan->ended && scan->leave == 0 && scan->doubt_count == 0)
        {
            uint64_t* const words = (uint64_t*)fast_arena_alloc(pp->arena, words_size, 64);
            uint32_t* const directives = (uint32_t*)fast_arena_alloc(pp->arena, ((uint64_t)scan->directive_count + 1u) * sizeof(uint32_t), 4);
            if (words != NULL && directives != NULL)
            {
                memcpy(words, scan->masks, words_size);
                memcpy(directives, scan->directives, (size_t)scan->directive_count * sizeof(uint32_t));
                record->scan_words = words;
                record->scan_directives = directives;
                record->scan_directive_count = scan->directive_count;
                record->scan_state = scan->state;
            }
        }
        else
        {
            scan->valid = false;
            scan->leave = 0;
        }
    }
}

// f's scan for a reader that stands at byte `at` of its text, between tokens (outside every comment and literal),
// where a line starts if `at_bol`: with at's block scanned unless `at` is the file's end, and the words reading `at`
// as the reader does. The scan goes on where the reader has reached its end, and starts again at `at` where it has no
// words for it or reads it otherwise. A file read again starts with its whole scan (fast_pp_scan_again).
static FastScan* fast_pp_scan_at(FastPP* pp, FastIncludeFile* f, uint64_t at, bool at_bol)
{
    FastScan* const scan = &f->scan;
    const uint64_t block = at >> 6;
    bool held = scan->valid && at >= scan->lower && block >= scan->first_block && block < scan->end_block;
    if (__builtin_expect(!(held && fast_scan_code_at(scan, at)), 0))
    {
        if (!scan->valid && f->again != NULL)
        {
            fast_pp_scan_again(pp, f);
            held = scan->valid && block < scan->end_block;
        }
        if (!(held && fast_scan_code_at(scan, at)))
        {
            const bool goes_on = scan->valid && at >= scan->lower && block == scan->end_block && (at & 63u) == 0 && scan->state.in_block == 0 && scan->state.rare == 0;
            if (!goes_on)
            {
                // The bytes before `at` that no scan read, where a reader passed them (a token or a skip past a scan's
                // end, a directive line read where it stands): read for lone carriage returns here, so that the new
                // scan's blocks go on from what was read (#3719).
                const uint64_t read = scan->returns_read;
                if (__builtin_expect(at > read, 0))
                {
                    scan->leave |= fast_lone_return(f->base, (uint64_t)(f->end - f->base), read, at) ? BUSTER_FSCAN_LEAVE_RETURN : 0u;
                    scan->returns_read = at;
                }
                fast_scan_start(scan, at, at_bol);
            }
            (void)fast_scan_step(scan, f->base, (uint64_t)(f->end - f->base), at, pp->raw_strings, pp->c23);
            if (__builtin_expect(scan->leave != 0, 0))
            {
                fast_pp_scan_leave(pp, scan);
            }
        }
    }
    return scan;
}

// f's scan for a window that goes on at byte `at`, where the window before it ended (a block's first byte, which may be
// a comment's, or a token's): one more step where `at` is the scan's end, or the token at `at` goes on past it
// (`more`). False where the scan can't give the blocks asked for: those from at's on fill the buffer, or the file has
// no more.
static bool fast_pp_scan_on(FastPP* pp, FastIncludeFile* f, uint64_t at, bool more)
{
    FastScan* const scan = &f->scan;
    const uint64_t block = at >> 6;
    bool ok = scan->valid && at >= scan->lower && block >= scan->first_block && block <= scan->end_block;
    if (!ok)
    {
        fast_pp_bail(pp, "a window past its file's scan");
    }
    else if (more || block == scan->end_block)
    {
        ok = !scan->ended && fast_scan_step(scan, f->base, (uint64_t)(f->end - f->base), at, pp->raw_strings, pp->c23);
        if (__builtin_expect(scan->leave != 0, 0))
        {
            fast_pp_scan_leave(pp, scan);
        }
    }
    return ok;
}

// The first byte at or after `at`, where a window ended, that is no comment's by the scan's words, the scan taking the
// steps it needs: where fast_lex_one goes on after a window whose end, a block's first byte, a comment crosses (the
// comment's first byte is behind it, and its words may be given up). The file's size where no such byte is left.
static uint64_t fast_pp_scan_past_comment(FastPP* pp, FastIncludeFile* f, uint64_t at)
{
    const FastScan* const scan = &f->scan;
    const uint64_t size = (uint64_t)(f->end - f->base);
    uint64_t result = at;
    bool done = false;
    while (!done)
    {
        if (result >= size)
        {
            done = true;
        }
        else if (result >= (uint64_t)scan->end_block * 64u)
        {
            done = !fast_pp_scan_on(pp, f, result, false) || pp->bailout;
        }
        else
        {
            const uint32_t bit = (uint32_t)(result & 63u);
            const uint64_t code = ~fast_scan_words(scan, result >> 6)[0] >> bit;
            done = code != 0;
            result += done ? (uint64_t)__builtin_ctzll(code) : 64u - bit;
        }
    }
    return result < size ? result : size;
}

// Whether no token stands in the text's bytes [from, to): each is a blank (fast_lex_one's whitespace, the newline too)
// or a comment's by the scan's words, which hold those bytes' blocks. *out_newlines is the newlines among them where
// none does. Every block before `to` has 64 readable bytes.
static inline bool fast_scan_blank(const FastScan* scan, const uint8_t* text, uint64_t from, uint64_t to, uint32_t* out_newlines)
{
    const __m512i v_space = _mm512_set1_epi8(' ');
    const __m512i v_tab = _mm512_set1_epi8('\t');
    const __m512i v_four = _mm512_set1_epi8(4);
    const __m512i v_newline = _mm512_set1_epi8('\n');
    const uint64_t* m = fast_scan_words(scan, from >> 6);
    uint64_t block = from & ~UINT64_C(63);
    uint64_t live = ~UINT64_C(0) << (from & 63u);
    uint64_t solid = 0;
    uint64_t newlines = 0;
    while (solid == 0 && block < to)
    {
        if (to - block < 64u)
        {
            live &= ~(~UINT64_C(0) << (to - block));
        }
        const __m512i v = _mm512_loadu_si512((const void*)(text + block));
        // (The bytes from '\t' to '\r' and the space: fast_lex_class's BUSTER_FCLASS_SPACE.)
        const uint64_t blank = _mm512_cmpeq_epi8_mask(v, v_space) | _mm512_cmple_epu8_mask(_mm512_sub_epi8(v, v_tab), v_four);
        solid = ~blank & ~m[0] & live;
        newlines += (uint64_t)__builtin_popcountll(_mm512_cmpeq_epi8_mask(v, v_newline) & live);
        block += 64u;
        m += 2;
        live = ~UINT64_C(0);
    }
    *out_newlines = (uint32_t)newlines;
    return solid == 0;
}

// Whether no token stands between the text's byte `from` and its line's end: blanks and comments up to the first
// newline that is code, by the scan's words (a line splice's backslash is no blank, so that newline ends the line).
// *out_end is the newline's place and *out_newlines the newlines before it, a comment's. False too where no line ends
// before `limit`, which the scan's words reach. Every block before `limit` has 64 readable bytes.
static inline bool fast_scan_blank_line(const FastScan* scan, const uint8_t* text, uint64_t from, uint64_t limit, uint64_t* out_end, uint32_t* out_newlines)
{
    const __m512i v_space = _mm512_set1_epi8(' ');
    const __m512i v_tab = _mm512_set1_epi8('\t');
    const __m512i v_four = _mm512_set1_epi8(4);
    const __m512i v_newline = _mm512_set1_epi8('\n');
    const uint64_t* m = fast_scan_words(scan, from >> 6);
    uint64_t block = from & ~UINT64_C(63);
    uint64_t live = ~UINT64_C(0) << (from & 63u);
    uint64_t newlines = 0;
    uint64_t end = limit;
    bool blank = true;
    bool ended = false;
    while (blank && !ended && block < limit)
    {
        if (limit - block < 64u)
        {
            live &= ~(~UINT64_C(0) << (limit - block));
        }
        const __m512i v = _mm512_loadu_si512((const void*)(text + block));
        const uint64_t all_newlines = _mm512_cmpeq_epi8_mask(v, v_newline) & live;
        const uint64_t line_ends = all_newlines & ~m[0] & ~m[1];
        const uint64_t spaces = _mm512_cmpeq_epi8_mask(v, v_space) | _mm512_cmple_epu8_mask(_mm512_sub_epi8(v, v_tab), v_four);
        // The bytes before the line's end, or all of the block's where it has none.
        const uint64_t before = _blsi_u64(line_ends) - 1u;
        blank = (~spaces & ~m[0] & live & before) == 0;
        newlines += (uint64_t)__builtin_popcountll(all_newlines & before);
        ended = line_ends != 0;
        end = ended ? block + (uint64_t)_tzcnt_u64(line_ends) : end;
        block += 64u;
        m += 2;
        live = ~UINT64_C(0);
    }
    *out_end = end;
    *out_newlines = (uint32_t)newlines;
    return blank && ended;
}

// The newlines in [p, end).
static uint32_t fast_count_newlines(const uint8_t* p, const uint8_t* end)
{
    const __m512i v_nl = _mm512_set1_epi8('\n');
    uint64_t count = 0;
    while (p < end)
    {
        uint32_t avail = 0;
        const __m512i v = fast_load64_bounded(p, end, &avail);
        const __mmask64 valid_mask = avail == 64u ? ~UINT64_C(0) : ((UINT64_C(1) << avail) - 1u);
        count += (uint64_t)__builtin_popcountll(_mm512_cmpeq_epi8_mask(v, v_nl) & valid_mask);
        p += avail;
    }
    return (uint32_t)count;
}

// Lex ONE raw preprocessing token from [p, end), updating *line_count and *at_bol.
// Returns pointer past the lexed token (or end if FTOK_EOF).
// If stop_at_eol is true, returns FTOK_EOF upon reaching '\n' without consuming '\n'.
static BUSTER_DIRECT_HOT const uint8_t* fast_lex_one(FastPP* pp, const uint8_t* p, const uint8_t* end, uint32_t* line_count,
                                   bool* at_bol, bool stop_at_eol, FastTok* out_tok)
{
    uint8_t flags = 0;
    bool bol = *at_bol;
    // The token's fields stay in registers and are stored once, whole (fast_tok_make).
    uint32_t tok_kind = FTOK_EOF;
    uint32_t tok_flags = 0;
    uint32_t tok_data = 0;
    FastLexed literal = { 0 };
    bool is_literal = false;

    for (;;)
    {
        // Fast skip horizontal whitespace
        if (p < end && (fast_char_class[*p] & 8u) != 0)
        {
            flags |= BUSTER_FTOK_SPACE;
            p = fast_skip_hspace(p, end);
        }
        if (p >= end)
        {
            break;
        }
        const uint8_t c = *p;
        if (c == '\n')
        {
            if (stop_at_eol)
            {
                break;
            }
            p += 1;
            *line_count += 1u;
            bol = true;
            flags |= BUSTER_FTOK_SPACE;
            continue;
        }
        if (c == '\\' && p + 1 < end && (p[1] == '\n' || (p[1] == '\r' && p + 2 < end && p[2] == '\n')))
        {
            p += p[1] == '\r' ? 3 : 2;
            *line_count += 1u;
            continue;
        }
        if (c == '/' && p + 1 < end)
        {
            if (p[1] == '*')
            {
                flags |= BUSTER_FTOK_SPACE;
                p = fast_skip_block_comment(p + 2, end, line_count);
                if (p == NULL)
                {
                    fast_pp_bail(pp, "unterminated block comment");
                    p = end;
                    break;
                }
                continue;
            }
            if (p[1] == '/')
            {
                const uint8_t* const comment = p + 2;
                flags |= BUSTER_FTOK_SPACE;
                p = fast_skip_line_comment(comment, end, line_count);
                if (__builtin_expect(p < end && fast_line_comment_blank_splice(comment, p), 0))
                {
                    fast_pp_bail(pp, "line comment spliced with blanks");
                }
                continue;
            }
        }

        // We have a real token!
        if (bol)
        {
            flags |= BUSTER_FTOK_BOL;
        }
        bol = false;
        tok_flags = flags;

        const uint8_t cls = fast_char_class[c];
        if ((cls & 2u) != 0)
        {
            // Identifier or wide/UTF string/char prefix (L"..", u"..", U"..", u8"..")
            if (p + 1 < end && (c == 'L' || c == 'u' || c == 'U') && (p[1] == '"' || p[1] == '\''))
            {
                const uint16_t pk = c == 'L' ? 1u : c == 'u' ? 2u : 3u;
                literal = p[1] == '"' ? fast_lex_string(pp, p + 1, end, flags, pk) : fast_lex_char(pp, p + 1, end, flags, pk);
                is_literal = true;
                break;
            }
            if (c == 'u' && p + 2 < end && p[1] == '8' && (p[2] == '"' || p[2] == '\''))
            {
                literal = p[2] == '"' ? fast_lex_string(pp, p + 2, end, flags, 4u) : fast_lex_char(pp, p + 2, end, flags, 4u);
                is_literal = true;
                break;
            }
            const uint32_t len = fast_scan_ident_len(p, end);
            const uint8_t after = p + len < end ? p[len] : 0u;
            // A raw string literal where the mode has them (#3600): its prefix is an identifier with a '"' right after it.
            if (__builtin_expect(after == '"', 0) && fast_raw_prefix(p, len, pp->raw_strings))
            {
                fast_pp_bail(pp, "raw string literal");
                p = end;
                break;
            }
            // Check for backslash-newline splice continuing identifier
            if (__builtin_expect(after == '\\', 0))
            {
                fast_pp_bail(pp, "spliced identifier");
                p = end;
                break;
            }
            uint8_t kw_resolved = FTOK_IDENT;
            const uint32_t id = ((size_t)(end - p) >= 8u) ?
                                fast_ident_lookup(&pp->idents, p, len, &kw_resolved) :
                                fast_ident_intern(&pp->idents, p, len);
            if (__builtin_expect(id == 0, 0))
            {
                fast_pp_bail(pp, "ident table full");
                p = end;
                break;
            }
            if ((size_t)(end - p) < 8u)
            {
                const uint8_t kw = pp->idents.entries[id].kw_kind;
                kw_resolved = kw != 0 ? kw : FTOK_IDENT;
            }
            tok_kind = kw_resolved;
            tok_data = id;
            p += len;
            break;
        }
        if ((cls & 4u) != 0)
        {
            literal = fast_lex_number(pp, p, end, flags);
            is_literal = true;
            break;
        }
        if (c == '"')
        {
            literal = fast_lex_string(pp, p, end, flags, 0);
            is_literal = true;
            break;
        }
        if (c == '\'')
        {
            literal = fast_lex_char(pp, p, end, flags, 0);
            is_literal = true;
            break;
        }

        // Punctuators
        const uint8_t c1 = p + 1 < end ? p[1] : 0;
        const uint8_t c2 = p + 2 < end ? p[2] : 0;
        switch (c)
        {
            case '(': tok_kind = FTOK_LPAREN; p += 1; break;
            case ')': tok_kind = FTOK_RPAREN; p += 1; break;
            case '{': tok_kind = FTOK_LBRACE; p += 1; break;
            case '}': tok_kind = FTOK_RBRACE; p += 1; break;
            case '[': tok_kind = FTOK_LBRACKET; p += 1; break;
            case ']': tok_kind = FTOK_RBRACKET; p += 1; break;
            case ';': tok_kind = FTOK_SEMI; p += 1; break;
            case ',': tok_kind = FTOK_COMMA; p += 1; break;
            case '?': tok_kind = FTOK_QUESTION; p += 1; break;
            case ':': tok_kind = FTOK_COLON; p += 1; break;
            case '~': tok_kind = FTOK_TILDE; p += 1; break;
            case '.':
                if (c1 >= '0' && c1 <= '9') { literal = fast_lex_number(pp, p, end, flags); is_literal = true; }
                else if (c1 == '.' && c2 == '.') { tok_kind = FTOK_ELLIPSIS; p += 3; }
                else { tok_kind = FTOK_DOT; p += 1; }
                break;
            case '-':
                if (c1 == '>') { tok_kind = FTOK_ARROW; p += 2; }
                else if (c1 == '-') { tok_kind = FTOK_DEC; p += 2; }
                else if (c1 == '=') { tok_kind = FTOK_SUB_ASSIGN; p += 2; }
                else { tok_kind = FTOK_MINUS; p += 1; }
                break;
            case '+':
                if (c1 == '+') { tok_kind = FTOK_INC; p += 2; }
                else if (c1 == '=') { tok_kind = FTOK_ADD_ASSIGN; p += 2; }
                else { tok_kind = FTOK_PLUS; p += 1; }
                break;
            case '*':
                if (c1 == '=') { tok_kind = FTOK_MUL_ASSIGN; p += 2; }
                else { tok_kind = FTOK_STAR; p += 1; }
                break;
            case '/':
                if (c1 == '=') { tok_kind = FTOK_DIV_ASSIGN; p += 2; }
                else { tok_kind = FTOK_SLASH; p += 1; }
                break;
            case '%':
                if (c1 == '=') { tok_kind = FTOK_MOD_ASSIGN; p += 2; }
                else { tok_kind = FTOK_PERCENT; p += 1; }
                break;
            case '&':
                if (c1 == '&') { tok_kind = FTOK_LAND; p += 2; }
                else if (c1 == '=') { tok_kind = FTOK_AND_ASSIGN; p += 2; }
                else { tok_kind = FTOK_AMP; p += 1; }
                break;
            case '|':
                if (c1 == '|') { tok_kind = FTOK_LOR; p += 2; }
                else if (c1 == '=') { tok_kind = FTOK_OR_ASSIGN; p += 2; }
                else { tok_kind = FTOK_PIPE; p += 1; }
                break;
            case '^':
                if (c1 == '=') { tok_kind = FTOK_XOR_ASSIGN; p += 2; }
                else { tok_kind = FTOK_CARET; p += 1; }
                break;
            case '!':
                if (c1 == '=') { tok_kind = FTOK_NE; p += 2; }
                else { tok_kind = FTOK_BANG; p += 1; }
                break;
            case '=':
                if (c1 == '=') { tok_kind = FTOK_EQ; p += 2; }
                else { tok_kind = FTOK_ASSIGN; p += 1; }
                break;
            case '<':
                if (c1 == '<')
                {
                    if (c2 == '=') { tok_kind = FTOK_SHL_ASSIGN; p += 3; }
                    else { tok_kind = FTOK_LSHIFT; p += 2; }
                }
                else if (c1 == '=') { tok_kind = FTOK_LE; p += 2; }
                else { tok_kind = FTOK_LT; p += 1; }
                break;
            case '>':
                if (c1 == '>')
                {
                    if (c2 == '=') { tok_kind = FTOK_SHR_ASSIGN; p += 3; }
                    else { tok_kind = FTOK_RSHIFT; p += 2; }
                }
                else if (c1 == '=') { tok_kind = FTOK_GE; p += 2; }
                else { tok_kind = FTOK_GT; p += 1; }
                break;
            case '#':
                if (c1 == '#') { tok_kind = FTOK_HASHHASH; p += 2; }
                else { tok_kind = FTOK_HASH; p += 1; }
                break;
            default:
                // #3577: a stray backslash that starts a UCN, in text, a definition or an argument nothing uses.
                if (__builtin_expect(c == '\\', 0))
                {
                    fast_pp_stray_backslash(pp, p, end, "universal character name");
                }
                tok_kind = FTOK_PP_OTHER;
                tok_data = c;
                p += 1;
                break;
        }
        break;
    }

    *at_bol = bol;
    if (is_literal)
    {
        // A string's line splices are lines of the text, as fast_pp_sync_file counts them past a window's string: a
        // line's number doesn't depend on which lexer took the literal before it (a number and a character constant
        // have no splice that their lexers take).
        if (literal.tok.kind == FTOK_STR_LIT)
        {
            *line_count += fast_count_newlines(p, literal.p);
        }
        *out_tok = literal.tok;
        p = literal.p;
    }
    else
    {
        *out_tok = fast_tok_make(tok_kind, tok_flags, 0, tok_data);
    }
    return p;
}

// ---------------------------------------------------------------------------------------------------------------------
// Include guard cache & file resolution

static inline uint32_t fast_guard_hash(const char* s, uint32_t len)
{
    const uint64_t h = fast_hash_ident((const uint8_t*)s, len);
    return (uint32_t)(h ^ (h >> 32)) | 1u;
}

static inline FastFileRecord* fast_guard_record(const FastPP* pp, const FastGuardEntry* e)
{
    return (FastFileRecord*)(void*)(pp->arena->base + e->record);
}

static FastGuardEntry* fast_guard_lookup(FastPP* pp, const char* path, uint32_t len, bool create)
{
    const uint32_t h = fast_guard_hash(path, len);
    const uint32_t mask = BUSTER_FPP_MAX_GUARDS - 1u;
    uint32_t idx = h & mask;
    FastGuardEntry* result = NULL;
    for (uint32_t probe = 0; probe < BUSTER_FPP_MAX_GUARDS; probe += 1)
    {
        FastGuardEntry* e = pp->guards + idx;
        if (e->used == 0)
        {
            FastFileRecord* const record = create ? (FastFileRecord*)fast_arena_alloc(pp->arena, sizeof(FastFileRecord) + len + 1u, 8) : NULL;
            if (record != NULL)
            {
                record->bytes = NULL;
                record->size = 0;
                record->scan_words = NULL;
                record->scan_directives = NULL;
                record->scan_directive_count = 0;
                record->scan_asked = 0;
                record->scan_state = (FastScanState){ 0 };
                memcpy(record->path, path, len);
                record->path[len] = '\0';
                e->hash = h;
                e->record = (uint32_t)((const uint8_t*)record - pp->arena->base);
                e->path_len = (uint16_t)len;
                e->once = 0;
                e->guard_ident = 0;
                e->used = 1;
                result = e;
            }
            break;
        }
        if (e->hash == h && e->path_len == len && memcmp(fast_guard_record(pp, e)->path, path, len) == 0)
        {
            result = e;
            break;
        }
        idx = (idx + 1u) & mask;
    }
    return result;
}

// Whether `len` bytes at `p` hold a trigraph, "??" and one of = ( / ) ' < ! > -, which a unit compiled with trigraphs
// (-std=c99, c11 or c17, or -trigraphs) replaces in translation phase 1, comments and literals included, and the direct
// path doesn't (#3592). 64 places a step from loads at p + i and p + i + 1, the last step's masked to `len`; where two
// '?' meet, the byte after them by a 64-entry table on its low six bits, for the bytes 0x20 to 0x3f.
_Alignas(64) static const uint8_t fast_trigraph_third[64] = {
    ['!' & 63] = 1, ['\'' & 63] = 1, ['(' & 63] = 1, [')' & 63] = 1, ['-' & 63] = 1,
    ['/' & 63] = 1, ['<' & 63] = 1, ['=' & 63] = 1, ['>' & 63] = 1,
};

static bool fast_has_trigraph(const uint8_t* p, uint64_t len)
{
    bool found = false;
    const __m512i question = _mm512_set1_epi8('?');
    const __m512i table = _mm512_load_si512((const void*)fast_trigraph_third);
    for (uint64_t i = 0; !found && i + 2u < len; i += 64u)
    {
        const uint64_t left = len - i;
        const __mmask64 first = left >= 64u ? ~UINT64_C(0) : _bzhi_u64(~UINT64_C(0), (uint32_t)left);
        const __mmask64 second = left - 1u >= 64u ? ~UINT64_C(0) : _bzhi_u64(~UINT64_C(0), (uint32_t)(left - 1u));
        const __m512i b0 = _mm512_maskz_loadu_epi8(first, (const void*)(p + i));
        const __m512i b1 = _mm512_maskz_loadu_epi8(second, (const void*)(p + i + 1u));
        const uint64_t pairs = _mm512_mask_cmpeq_epi8_mask(second, b0, question) & _mm512_mask_cmpeq_epi8_mask(second, b1, question);
        if (pairs != 0)
        {
            const __mmask64 third = left - 2u >= 64u ? ~UINT64_C(0) : _bzhi_u64(~UINT64_C(0), (uint32_t)(left - 2u));
            const __m512i b2 = _mm512_maskz_loadu_epi8(third, (const void*)(p + i + 2u));
            const __m512i marks = _mm512_permutexvar_epi8(b2, table);
            const uint64_t low = _mm512_cmpeq_epi8_mask(_mm512_and_si512(b2, _mm512_set1_epi8((char)0xc0)), _mm512_setzero_si512());
            found = (pairs & third & low & _mm512_test_epi8_mask(marks, marks)) != 0;
        }
    }
    return found;
}

// -MD and its kin (#3592): the tables of the files a unit reads, from the arena, whose pages are zero.
static __attribute__((cold, noinline)) bool fast_pp_collect_dependencies(FastPP* pp)
{
    pp->dependency_records = (CDirectDependency*)fast_arena_alloc(pp->arena, (uint64_t)BUSTER_FPP_MAX_DEPENDENCIES * sizeof(CDirectDependency), 64);
    pp->dependency_devices = (uint64_t*)fast_arena_alloc(pp->arena, (uint64_t)BUSTER_FPP_MAX_DEPENDENCIES * sizeof(uint64_t), 64);
    pp->dependency_inodes = (uint64_t*)fast_arena_alloc(pp->arena, (uint64_t)BUSTER_FPP_MAX_DEPENDENCIES * sizeof(uint64_t), 64);
    pp->guard_dependencies = (uint32_t*)fast_arena_alloc(pp->arena, (uint64_t)BUSTER_FPP_MAX_GUARDS * sizeof(uint32_t), 64);
    const bool ok = pp->dependency_records != NULL && pp->dependency_devices != NULL && pp->dependency_inodes != NULL && pp->guard_dependencies != NULL;
    pp->dependency_records = ok ? pp->dependency_records : NULL;
    return ok;
}

// The record of the file with this device and inode, + 1, or 0 for none: eight records a step, their inodes and devices
// compared as 64-bit lanes (#3592).
static uint32_t fast_pp_dependency_find(const FastPP* pp, uint64_t device, uint64_t inode)
{
    const __m512i want_device = _mm512_set1_epi64((long long)device);
    const __m512i want_inode = _mm512_set1_epi64((long long)inode);
    uint32_t result = 0;
    for (uint32_t i = 0; result == 0 && i < pp->dependency_count; i += 8u)
    {
        const uint32_t left = pp->dependency_count - i;
        const __mmask8 live = left >= 8u ? (__mmask8)0xffu : (__mmask8)((1u << left) - 1u);
        const __m512i devices = _mm512_maskz_loadu_epi64(live, (const void*)(pp->dependency_devices + i));
        const __m512i inodes = _mm512_maskz_loadu_epi64(live, (const void*)(pp->dependency_inodes + i));
        const uint32_t same = (uint32_t)(_mm512_mask_cmpeq_epi64_mask(live, devices, want_device) & _mm512_mask_cmpeq_epi64_mask(live, inodes, want_inode));
        result = same != 0 ? i + (uint32_t)__builtin_ctz(same) + 1u : 0u;
    }
    return result;
}

// A reading of the file at `path` (`length` bytes), with the device and inode its stat gave, as a system header's or not
// (#3592): a new record, under this spelling, or the file's, which a reading as a user file's makes a user file's, as the
// full pipeline's pp_dependency_observe has it. Returns the record + 1, or 0 when the unit read more files than the
// tables hold or memory ran out, and then the unit leaves.
static __attribute__((cold, noinline)) uint32_t fast_pp_dependency_observe(FastPP* pp, const char* path, uint32_t length, const struct stat* status,
                                                                          bool system)
{
    uint32_t result = fast_pp_dependency_find(pp, (uint64_t)status->st_dev, (uint64_t)status->st_ino);
    if (result != 0)
    {
        pp->dependency_records[result - 1u].system &= system;
    }
    else if (pp->dependency_count < BUSTER_FPP_MAX_DEPENDENCIES)
    {
        char* const copy = (char*)fast_arena_alloc(pp->arena, (uint64_t)length + 1u, 1);
        if (copy != NULL)
        {
            memcpy(copy, path, length);
            copy[length] = '\0';
            const uint32_t index = pp->dependency_count;
            pp->dependency_records[index] = (CDirectDependency){
                .path = copy,
                .length = length,
                .used = true,
                .system = system,
            };
            pp->dependency_devices[index] = (uint64_t)status->st_dev;
            pp->dependency_inodes[index] = (uint64_t)status->st_ino;
            pp->dependency_count = index + 1u;
            result = index + 1u;
        }
    }
    if (result == 0)
    {
        fast_pp_bail(pp, "too many files for a dependency rule");
    }
    pp->dependency_last = result;
    return result;
}

// A reading of the file a guard entry names, whose record the entry keeps (#3592): an include its guard or #pragma once
// skips, a reading from the mapping the compile kept of it (#3586), or a __has_include, of a file the unit read before.
// An entry without a record leaves.
static __attribute__((cold, noinline)) void fast_pp_dependency_again(FastPP* pp, const FastGuardEntry* ge, bool system)
{
    const uint32_t entry = pp->guard_dependencies[ge - pp->guards];
    const uint32_t record = entry & ~BUSTER_FPP_SYSTEM_PRAGMA;
    if (record != 0)
    {
        pp->dependency_records[record - 1u].system &= system || (entry & BUSTER_FPP_SYSTEM_PRAGMA) != 0;
    }
    else
    {
        fast_pp_bail(pp, "a file read without its dependency record");
    }
    pp->dependency_last = record;
}

static bool fast_pp_push_memory(FastPP* pp, const char* name, const uint8_t* bytes, uint64_t len, uint32_t dir_idx,
                                bool owned_mmap, bool is_system)
{
    bool ok = pp->file_depth < BUSTER_FPP_MAX_INCLUDES;
    if (!ok)
    {
        fast_pp_bail(pp, "include depth exceeded");
    }
    else if (pp->trigraphs && fast_has_trigraph(bytes, len))
    {
        fast_pp_bail(pp, "trigraph");
        ok = false;
    }
    else if (len >= UINT32_MAX - 65536u)
    {
        // A token's place in its file is 32 bits.
        fast_pp_bail(pp, "file too large");
        ok = false;
    }
    else
    {
        const uint32_t name_len = (uint32_t)strlen(name);
        const uint32_t depth = pp->file_depth;
        char* saved = (char*)fast_arena_alloc(pp->arena, name_len + 1u, 1);
        // Pass A's buffers for this depth, made at its first file: two steps' words and a pair after them, and the list.
        if (pp->scan_masks[depth] == NULL)
        {
            pp->scan_masks[depth] = (uint64_t*)fast_arena_alloc(pp->arena, (2u * (uint64_t)BUSTER_FSCAN_STEP_BLOCKS + 2u) * 2u * sizeof(uint64_t), 64);
            pp->scan_directives[depth] = (uint32_t*)fast_arena_alloc(pp->arena, (uint64_t)BUSTER_FSCAN_DIRECTIVES * sizeof(uint32_t), 64);
        }
        if (saved == NULL || pp->scan_masks[depth] == NULL || pp->scan_directives[depth] == NULL)
        {
            fast_pp_bail(pp, "arena full for path");
            ok = false;
        }
        else
        {
            memcpy(saved, name, name_len + 1u);
            pp->files[pp->file_depth++] = (FastIncludeFile){
                .base = bytes,
                .ptr = bytes,
                .end = bytes + len,
                .map_size = len,
                .path = saved,
                .path_len = name_len,
                .line = 1u,
                .dir_idx = dir_idx,
                .cond_base = pp->cond_depth,
                .guard_ident = 0,
                .serial = ++pp->file_serial,
                // The windows' last block ends BUSTER_FWIN_TAIL bytes before the file's end, or earlier.
                .tail_at = len < BUSTER_FWIN_TAIL + 64u ? 0u : (uint32_t)((len - BUSTER_FWIN_TAIL) & ~UINT64_C(63)),
                .guard_state = 0,
                .at_bol = true,
                .owned_mmap = owned_mmap,
                .is_system = is_system,
                .scan = {
                    .masks = pp->scan_masks[depth],
                    .directives = pp->scan_directives[depth],
                    .step_blocks = pp->scan_step,
                },
            };
        }
    }
    return ok;
}

static void fast_pp_pop_file(FastPP* pp)
{
    if (pp->file_depth != 0)
    {
        FastIncludeFile* f = pp->files + (--pp->file_depth);
        if (f->cond_base != pp->cond_depth)
        {
            fast_pp_bail(pp, "unmatched #if in file");
        }
        // The bytes no scan read for lone carriage returns (#3719): the tail fast_lex_one lexes, a small file whole,
        // what a reader passed after the last scan's end.
        const uint64_t size = (uint64_t)(f->end - f->base);
        if (!pp->bailout && f->scan.returns_read < size && fast_lone_return(f->base, size, f->scan.returns_read, size))
        {
            fast_pp_bail(pp, "lone carriage return");
        }
        if (f->guard_state == 4u && f->guard_ident != 0)
        {
            FastGuardEntry* ge = fast_guard_lookup(pp, f->path, f->path_len, true);
            if (ge != NULL)
            {
                ge->guard_ident = f->guard_ident;
                if (pp->dependency_records != NULL)
                {
                    pp->guard_dependencies[ge - pp->guards] = (pp->guard_dependencies[ge - pp->guards] & BUSTER_FPP_SYSTEM_PRAGMA) | f->dependency;
                }
            }
        }
        if (f->owned_mmap && f->base != NULL && f->map_size != 0)
        {
            // Unmapped at the end (fast_pp_release_files, #3577): the macros the file defined keep their text.
            if (pp->mapped_count < pp->mapped_cap)
            {
                pp->mapped_bases[pp->mapped_count] = f->base;
                pp->mapped_sizes[pp->mapped_count] = f->map_size;
                pp->mapped_count += 1u;
            }
            else
            {
                (void)munmap((void*)(uintptr_t)f->base, f->map_size);
                fast_pp_bail(pp, "too many included files");
            }
        }
    }
}

// Reads the file at `path`, found in search directory `dir_idx` (UINT32_MAX for none), as a system header's inclusion or
// not (`is_system`), unless its guard or #pragma once skips it: from the mapping the compile kept of it, if it has read
// it before (#3586), else mapped whole from `fd` (the include search's descriptor, which this closes, or -1 to open
// `path`). A file the guard table has no room for is mapped for this push alone. With -MD (#3592), the reading is
// recorded either way, as the full pipeline's pp_enter_file observes a file before its guard; a file's guard entry
// keeps its record from its first reading.
static bool fast_pp_open_and_push(FastPP* pp, const char* path, uint32_t path_len, uint32_t dir_idx, bool is_system, int fd, const struct stat* opened_stat)
{
    static const uint8_t empty_byte = 0;
    bool ok = false;
    // Check include-guard cache BEFORE open()!
    FastGuardEntry* ge = fast_guard_lookup(pp, path, path_len, false);
    FastFileRecord* const known = ge != NULL ? fast_guard_record(pp, ge) : NULL;
    if (ge != NULL && (ge->once != 0 || (ge->guard_ident != 0 && fast_ident_is_macro(&pp->idents, ge->guard_ident))))
    {
        if (pp->dependency_records != NULL)
        {
            fast_pp_dependency_again(pp, ge, is_system);
        }
        ok = true; // Skipped with ZERO syscalls!
    }
    else
    {
        // A file #pragma GCC system_header marked is a system header from its start.
        is_system |= ge != NULL && pp->dependency_records != NULL && (pp->guard_dependencies[ge - pp->guards] & BUSTER_FPP_SYSTEM_PRAGMA) != 0;
        if (known != NULL && known->bytes != NULL)
        {
            if (pp->dependency_records != NULL)
            {
                fast_pp_dependency_again(pp, ge, is_system);
            }
            ok = fast_pp_push_memory(pp, path, known->bytes, known->size, dir_idx, false, is_system);
            if (ok)
            {
                pp->files[pp->file_depth - 1u].dependency = pp->dependency_records != NULL ? pp->dependency_last : 0u;
                pp->files[pp->file_depth - 1u].again = known;
            }
        }
        else
        {
            fd = fd >= 0 ? fd : open(path, O_RDONLY | O_CLOEXEC);
            struct stat st;
            const struct stat* const info = opened_stat != NULL ? opened_stat : &st;
            if (fd >= 0 && (opened_stat != NULL || fstat(fd, &st) == 0) && S_ISREG(info->st_mode))
            {
                const uint32_t record = pp->dependency_records != NULL ? fast_pp_dependency_observe(pp, path, path_len, info, is_system) : 0u;
                const uint64_t sz = (uint64_t)info->st_size;
                // The whole file is read: its pages are mapped by this call and not by a fault each sixteen pages.
                void* const mem = sz == 0 ? (void*)(uintptr_t)&empty_byte : mmap(NULL, sz, PROT_READ, MAP_PRIVATE | MAP_POPULATE, fd, 0);
                if (mem != MAP_FAILED)
                {
                    FastGuardEntry* const entry = ge != NULL ? ge : fast_guard_lookup(pp, path, path_len, true);
                    FastFileRecord* const kept = entry != NULL ? fast_guard_record(pp, entry) : NULL;
                    if (kept != NULL)
                    {
                        kept->bytes = (const uint8_t*)mem;
                        kept->size = sz;
                    }
                    if (entry != NULL && pp->dependency_records != NULL)
                    {
                        pp->guard_dependencies[entry - pp->guards] = (pp->guard_dependencies[entry - pp->guards] & BUSTER_FPP_SYSTEM_PRAGMA) | record;
                    }
                    const bool owned = kept == NULL && sz != 0;
                    ok = fast_pp_push_memory(pp, path, (const uint8_t*)mem, sz, dir_idx, owned, is_system);
                    if (ok)
                    {
                        pp->files[pp->file_depth - 1u].dependency = record;
                    }
                    else if (owned)
                    {
                        (void)munmap(mem, sz);
                    }
                }
            }
        }
    }
    if (fd >= 0)
    {
        (void)close(fd);
    }
    return ok;
}

// The file mappings the compile kept and the search directories' descriptors, released (#3586). A compile that bailed
// out leaves its process to the full pipeline, and a caller that goes on running asks for its memory back; a process
// that exits after its compile leaves them to its exit, which tears the whole address space down at once.
static void fast_pp_release_files(FastPP* pp)
{
    // #3577: the files mapped for their push alone (the guard table had no room), whose unmapping waited for the end: the
    // macros they defined keep their text.
    for (uint32_t i = 0; i < pp->mapped_count; i += 1)
    {
        (void)munmap((void*)(uintptr_t)pp->mapped_bases[i], pp->mapped_sizes[i]);
    }
    pp->mapped_count = 0;
    for (uint32_t i = 0; i < BUSTER_FPP_MAX_GUARDS; i += 1)
    {
        if (pp->guards[i].used != 0)
        {
            FastFileRecord* const record = fast_guard_record(pp, pp->guards + i);
            if (record->bytes != NULL && record->size != 0)
            {
                (void)munmap((void*)(uintptr_t)record->bytes, record->size);
            }
            record->bytes = NULL;
            record->size = 0;
            record->scan_words = NULL;
            record->scan_directives = NULL;
            record->scan_directive_count = 0;
            record->scan_asked = 0;
        }
    }
    // A compile that bailed out inside a file: the mappings of its own that the include stack holds.
    for (uint32_t i = 0; i < pp->file_depth; i += 1)
    {
        FastIncludeFile* const f = pp->files + i;
        if (f->owned_mmap && f->base != NULL && f->map_size != 0)
        {
            (void)munmap((void*)(uintptr_t)f->base, f->map_size);
        }
        f->owned_mmap = false;
    }
    for (uint32_t d = 0; d < pp->dir_count; d += 1)
    {
        if (pp->dir_states[d] == BUSTER_FPP_DIR_OPEN)
        {
            (void)close(pp->dir_fds[d]);
        }
        pp->dir_states[d] = BUSTER_FPP_DIR_UNOPENED;
    }
}

// Search directory `d`'s descriptor, which its first search opens, or -1 where it can't be opened (#3586). A file is
// looked up from it by its name alone: the kernel walks the directory's path once, not again for each name.
static int fast_pp_dir_fd(FastPP* pp, uint32_t d)
{
    if (pp->dir_states[d] == BUSTER_FPP_DIR_UNOPENED)
    {
        const int fd = open(pp->dirs[d], O_PATH | O_DIRECTORY | O_CLOEXEC);
        pp->dir_fds[d] = fd;
        pp->dir_states[d] = fd >= 0 ? BUSTER_FPP_DIR_OPEN : BUSTER_FPP_DIR_MISSING;
    }
    return pp->dir_states[d] == BUSTER_FPP_DIR_OPEN ? pp->dir_fds[d] : -1;
}

// Whether the include search may take `path`: a file the unit has read already, or a readable one. A path that was
// not is remembered, and not asked for again in this compile. `name` is the path's part after search directory `dir`
// (UINT32_MAX for a path of its own), which is looked up from the directory's descriptor (#3586). With `fd`, a file
// found readable is opened, and `*fd` is its descriptor (-1 where it has been read before), which the caller closes;
// without, it is only asked for.
static bool fast_pp_include_candidate(FastPP* pp, const char* path, uint32_t length, uint32_t dir, const char* name, int* fd)
{
    if (fd != NULL)
    {
        *fd = -1;
    }
    bool found = fast_guard_lookup(pp, path, length, false) != NULL;
    if (!found)
    {
        const uint32_t hash = fast_guard_hash(path, length);
        const uint32_t mask = BUSTER_FPP_MAX_MISSING - 1u;
        uint32_t index = hash & mask;
        bool known_missing = false;
        FastMissingPath* slot = pp->missing + index;
        while (slot->hash != 0)
        {
            if (slot->hash == hash && slot->length == length && memcmp(slot->path, path, length) == 0)
            {
                known_missing = true;
                break;
            }
            index = (index + 1u) & mask;
            slot = pp->missing + index;
        }
        if (!known_missing)
        {
            const int at = dir == UINT32_MAX ? AT_FDCWD : fast_pp_dir_fd(pp, dir);
            const char* const looked = dir == UINT32_MAX ? path : name;
            if (at == AT_FDCWD || at >= 0)
            {
                if (fd != NULL)
                {
                    *fd = openat(at, looked, O_RDONLY | O_CLOEXEC);
                    found = *fd >= 0;
                }
                else
                {
                    found = faccessat(at, looked, R_OK, 0) == 0;
                }
            }
            // Half full at most, so that a search for a free slot ends.
            if (!found && pp->missing_count < BUSTER_FPP_MAX_MISSING / 2u)
            {
                char* const saved = (char*)fast_arena_alloc(pp->arena, (uint64_t)length + 1u, 1);
                if (saved != NULL)
                {
                    memcpy(saved, path, length);
                    saved[length] = '\0';
                    slot->hash = hash;
                    slot->length = length;
                    slot->path = saved;
                    pp->missing_count += 1u;
                }
            }
        }
    }
    return found;
}

// The file `name` names, by the include search: its path, its directory's index and whether it is a system header.
// `fd` as fast_pp_include_candidate's.
static bool fast_pp_resolve_include(FastPP* pp, const char* name, uint32_t name_len, bool angled, bool is_next,
                                    char* out_path, uint32_t out_cap, uint32_t* out_dir_idx, bool* out_system, int* fd)
{
    if (fd != NULL)
    {
        *fd = -1;
    }
    bool found = false;
    if (name_len > 0 && name[0] == '/')
    {
        if (name_len < out_cap)
        {
            memcpy(out_path, name, name_len);
            out_path[name_len] = '\0';
            if (access(out_path, R_OK) == 0)
            {
                *out_dir_idx = UINT32_MAX;
                *out_system = false;
                found = true;
            }
        }
        return found;
    }

    const FastIncludeFile* cur = pp->file_depth > 0 ? pp->files + (pp->file_depth - 1u) : NULL;
    uint32_t start_dir = 0;
    if (is_next && cur != NULL)
    {
        start_dir = cur->dir_idx == UINT32_MAX ? 0u : cur->dir_idx + 1u;
    }
    else
    {
        // Quoted include searches current file's directory first
        if (!angled && cur != NULL)
        {
            const char* slash = NULL;
            for (uint32_t i = cur->path_len; i > 0; i -= 1)
            {
                if (cur->path[i - 1u] == '/')
                {
                    slash = cur->path + i;
                    break;
                }
            }
            const uint32_t dlen = slash != NULL ? (uint32_t)(slash - cur->path) : 0u;
            if (dlen + name_len + 1u < out_cap)
            {
                if (dlen != 0)
                {
                    memcpy(out_path, cur->path, dlen);
                }
                memcpy(out_path + dlen, name, name_len);
                out_path[dlen + name_len] = '\0';
                const uint32_t total = dlen + name_len;
                if (fast_pp_include_candidate(pp, out_path, total, UINT32_MAX, NULL, fd))
                {
                    *out_dir_idx = UINT32_MAX;
                    *out_system = cur->is_system;
                    found = true;
                }
            }
        }
        start_dir = angled ? pp->angled_first : 0u;
    }

    for (uint32_t d = start_dir; !found && d < pp->dir_count; d += 1)
    {
        const uint32_t dlen = pp->dir_lens[d];
        if (dlen + 1u + name_len + 1u < out_cap)
        {
            memcpy(out_path, pp->dirs[d], dlen);
            out_path[dlen] = '/';
            memcpy(out_path + dlen + 1u, name, name_len);
            out_path[dlen + 1u + name_len] = '\0';
            const uint32_t total = dlen + 1u + name_len;
            if (fast_pp_include_candidate(pp, out_path, total, d, out_path + dlen + 1u, fd))
            {
                *out_dir_idx = d;
                *out_system = pp->dir_is_system[d] != 0;
                found = true;
            }
        }
    }
    return found;
}

// Whether `id` names a macro, for defined, #ifdef, #ifndef, #elifdef and #elifndef: a macro, or __has_include or
// __has_include_next, which clang and the full pipeline define as builtin macros and this path answers (#3592: glibc's
// <bits/statx.h> and <bits/unistd_ext.h> include other files where they aren't defined).
static inline bool fast_pp_defined(const FastPP* pp, uint32_t id)
{
    const uint8_t pkw = pp->idents.entries[id].pp_kw;
    return fast_ident_is_macro(&pp->idents, id) || pkw == FPP_KW_HAS_INCLUDE || pkw == FPP_KW_HAS_INCLUDE_NEXT;
}

// -MD (#3592): a __has_include that finds a file reads it, as the full pipeline's pp_builtin_value observes it, as much a
// system header's as the file found (`system`) and the file that asks are. A file the unit read before has its guard
// entry's record; another is stat'd for its device and inode, and one that isn't a regular file leaves (the search took
// a directory, where the full pipeline's goes on).
static __attribute__((cold, noinline)) void fast_pp_dependency_probe(FastPP* pp, const char* path, bool system)
{
    const bool level = system || (pp->file_depth != 0 && pp->files[pp->file_depth - 1u].is_system);
    const uint32_t length = (uint32_t)strlen(path);
    const FastGuardEntry* const ge = fast_guard_lookup(pp, path, length, false);
    struct stat status;
    if (ge != NULL)
    {
        fast_pp_dependency_again(pp, ge, level);
    }
    else if (stat(path, &status) == 0 && S_ISREG(status.st_mode))
    {
        (void)fast_pp_dependency_observe(pp, path, length, &status, level);
    }
    else
    {
        fast_pp_bail(pp, "__has_include found no regular file");
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// Macro expansion engine (iterative, supports object & function-like macros, #, ##, variadics, hide sets)

static inline bool fast_pp_is_hidden(const FastPP* pp, uint32_t id)
{
    bool hidden = false;
    for (uint32_t i = 0; i < pp->hide_count; i += 1)
    {
        if (pp->hide_ids[i] == id)
        {
            hidden = true;
            break;
        }
    }
    return hidden;
}

// Note: fast_pp_try_expand is strictly self-contained and iterative (NEVER calls fast_pp_expand_buffer -> ZERO cycle!).

// Read next raw token from top expansion frame (>= min_expand_depth) or current file (when allow_file).
static bool fast_pp_next_raw_for_args(FastPP* pp, FastTok* out_tok, bool stop_at_eol,
                                      uint32_t min_expand_depth, bool allow_file)
{
    bool got = false;
    while (pp->expand_depth > min_expand_depth)
    {
        FastExpandFrame* ef = pp->expand + (pp->expand_depth - 1u);
        if (ef->pos < ef->count)
        {
            *out_tok = ef->toks[ef->pos++];
            got = true;
            break;
        }
        // Pop exhausted expansion frame and its hide-set entry (do NOT rewind exp_used while collecting child args!)
        if (ef->macro_ident != 0 && pp->hide_count > 0)
        {
            pp->hide_count -= 1u;
        }
        pp->expand_depth -= 1u;
    }
    if (!got && allow_file && pp->file_depth > 0)
    {
        FastIncludeFile* f = pp->files + (pp->file_depth - 1u);
        fast_pp_read_tok(pp, f, stop_at_eol, out_tok);
        got = out_tok->kind != FTOK_EOF;
    }
    return got;
}

// Peek whether next non-space token is '(' without consuming it unless it IS '('!
static bool fast_pp_consume_lparen(FastPP* pp, bool stop_at_eol, uint32_t min_expand_depth, bool allow_file)
{
    bool found = false;
    // Check active expansion frames down to min_expand_depth first
    for (int32_t i = (int32_t)pp->expand_depth - 1; i >= (int32_t)min_expand_depth; i -= 1)
    {
        FastExpandFrame* ef = pp->expand + i;
        if (ef->pos < ef->count)
        {
            if (ef->toks[ef->pos].kind == FTOK_LPAREN)
            {
                ef->pos += 1u;
                found = true;
            }
            return found;
        }
    }
    if (allow_file && pp->file_depth > 0)
    {
        FastIncludeFile* f = pp->files + (pp->file_depth - 1u);
        const uint8_t* saved_ptr = f->ptr;
        const uint32_t saved_line = f->line;
        const bool saved_bol = f->at_bol;
        const uint32_t saved_generation = pp->win.generation;
        const uint32_t saved_pos = pp->win.pos;
        FastTok peek = { 0 };
        fast_pp_read_tok(pp, f, stop_at_eol, &peek);
        if (peek.kind == FTOK_LPAREN)
        {
            found = true;
        }
        else
        {
            // The token is given back: the file's position, and the window's place where the window is the same.
            f->ptr = saved_ptr;
            f->line = saved_line;
            f->at_bol = saved_bol;
            pp->win.pos = pp->win.generation == saved_generation ? saved_pos : 0u;
        }
    }
    return found;
}

// Format a FastTok back to text (for # stringification and ## pasting)
static uint32_t fast_tok_to_text(const FastPP* pp, FastTok tok, char* buf, uint32_t cap)
{
    uint32_t n = 0;
    if (tok.kind == FTOK_IDENT || (tok.kind >= 64u && tok.kind < 126u))
    {
        const FastIdentEntry* e = pp->idents.entries + tok.data;
        if (e->length < cap)
        {
            memcpy(buf, pp->idents.strings + e->str_offset, e->length);
            n = e->length;
        }
    }
    else if ((tok.kind == FTOK_INT_LIT && (tok.flags & (BUSTER_FTOK_UNSIGNED | BUSTER_FTOK_LONG | BUSTER_FTOK_LONGLONG | BUSTER_FTOK_HEX)) != 0) ||
             (tok.kind == FTOK_CHAR_LIT && (tok.flags & BUSTER_FTOK_SPELLED) != 0))
    {
        // As written (#3577): a base or a suffix, an escape or a prefix.
        const FastLitSlice sl = pp->lit_slices[tok.extra];
        if (sl.length < cap)
        {
            memcpy(buf, pp->lit_bytes + sl.offset, sl.length);
            n = sl.length;
        }
    }
    else if (tok.kind == FTOK_INT_LIT)
    {
        const uint64_t v = fast_tok_int_val(pp, tok);
        const char* suf = (tok.flags & BUSTER_FTOK_UNSIGNED) != 0 ?
                          ((tok.flags & BUSTER_FTOK_LONGLONG) != 0 ? "ULL" : (tok.flags & BUSTER_FTOK_LONG) != 0 ? "UL" : "U") :
                          ((tok.flags & BUSTER_FTOK_LONGLONG) != 0 ? "LL" : (tok.flags & BUSTER_FTOK_LONG) != 0 ? "L" : "");
        const int r = snprintf(buf, cap, "%llu%s", (unsigned long long)v, suf);
        n = r > 0 && (uint32_t)r < cap ? (uint32_t)r : 0u;
    }
    else if (tok.kind == FTOK_FLOAT_LIT)
    {
        const FastLitSlice sl = pp->lit_slices[tok.extra];
        if (sl.length < cap)
        {
            memcpy(buf, pp->lit_bytes + sl.offset, sl.length);
            n = sl.length;
        }
    }
    else if (tok.kind == FTOK_STR_LIT)
    {
        const FastLitSlice sl = pp->lit_slices[tok.data];
        if (sl.length + 2u < cap)
        {
            buf[n++] = '"';
            for (uint32_t i = 0; i < sl.length && n + 2u < cap; i += 1)
            {
                const char c = pp->lit_bytes[sl.offset + i];
                if (c == '"' || c == '\\') { buf[n++] = '\\'; }
                buf[n++] = c;
            }
            buf[n++] = '"';
        }
    }
    else if (tok.kind == FTOK_CHAR_LIT)
    {
        const int r = snprintf(buf, cap, "'%c'", (char)(tok.data & 0xffu));
        n = r > 0 && (uint32_t)r < cap ? (uint32_t)r : 0u;
    }
    else if (tok.kind == FTOK_PP_OTHER)
    {
        if (cap > 1u) { buf[n++] = (char)(tok.data & 0xffu); }
    }
    else
    {
        static const char* const puncts[] = {
            [FTOK_LPAREN] = "(", [FTOK_RPAREN] = ")", [FTOK_LBRACE] = "{", [FTOK_RBRACE] = "}",
            [FTOK_LBRACKET] = "[", [FTOK_RBRACKET] = "]", [FTOK_SEMI] = ";", [FTOK_COMMA] = ",",
            [FTOK_DOT] = ".", [FTOK_ARROW] = "->", [FTOK_ELLIPSIS] = "...", [FTOK_QUESTION] = "?",
            [FTOK_COLON] = ":", [FTOK_TILDE] = "~", [FTOK_BANG] = "!", [FTOK_INC] = "++",
            [FTOK_DEC] = "--", [FTOK_PLUS] = "+", [FTOK_MINUS] = "-", [FTOK_STAR] = "*",
            [FTOK_SLASH] = "/", [FTOK_PERCENT] = "%", [FTOK_AMP] = "&", [FTOK_PIPE] = "|",
            [FTOK_CARET] = "^", [FTOK_LSHIFT] = "<<", [FTOK_RSHIFT] = ">>", [FTOK_LT] = "<",
            [FTOK_LE] = "<=", [FTOK_GT] = ">", [FTOK_GE] = ">=", [FTOK_EQ] = "==", [FTOK_NE] = "!=",
            [FTOK_LAND] = "&&", [FTOK_LOR] = "||", [FTOK_ASSIGN] = "=", [FTOK_ADD_ASSIGN] = "+=",
            [FTOK_SUB_ASSIGN] = "-=", [FTOK_MUL_ASSIGN] = "*=", [FTOK_DIV_ASSIGN] = "/=",
            [FTOK_MOD_ASSIGN] = "%=", [FTOK_AND_ASSIGN] = "&=", [FTOK_OR_ASSIGN] = "|=",
            [FTOK_XOR_ASSIGN] = "^=", [FTOK_SHL_ASSIGN] = "<<=", [FTOK_SHR_ASSIGN] = ">>=",
            [FTOK_HASH] = "#", [FTOK_HASHHASH] = "##",
        };
        const char* s = tok.kind < (sizeof(puncts) / sizeof(puncts[0])) ? puncts[tok.kind] : NULL;
        if (s != NULL)
        {
            const uint32_t slen = (uint32_t)strlen(s);
            if (slen < cap) { memcpy(buf, s, slen); n = slen; }
        }
    }
    if (n < cap) { buf[n] = '\0'; }
    return n;
}

// Paste two tokens into one by concatenating their text and re-lexing
// Whether fast_tok_to_text spells a token as it was written (#3577): an integer and a character constant are (their
// spelling is kept where their value doesn't give it), and a string literal without a prefix or an escape, whose value
// is its spelling; a prefixed or escaped string isn't, nor a number the full pipeline diagnoses, and a stray backslash
// stringized makes an invalid string.
// (A macro, not a function: every pasted and stringized token asks.) 1 when exact, else 0.
#define BUSTER_FAST_TOK_SPELLING_EXACT(pp, tok) \
    ((((uint32_t)((tok).kind == FTOK_STR_LIT) & ((uint32_t)((tok).extra != 0) | (uint32_t)((tok).kind == FTOK_STR_LIT && (pp)->lit_slices[(tok).data].escaped != 0))) | \
      ((uint32_t)((tok).kind == FTOK_PP_OTHER) & (uint32_t)(((tok).data & 0xffu) == '\\')) | (uint32_t)((tok).kind == FTOK_BAD_LITERAL)) == 0)

static __attribute__((noinline)) FastTok fast_pp_paste(FastPP* pp, FastTok lhs, FastTok rhs)
{
    if ((BUSTER_FAST_TOK_SPELLING_EXACT(pp, lhs) & BUSTER_FAST_TOK_SPELLING_EXACT(pp, rhs)) == 0)
    {
        fast_pp_bail(pp, "paste of a token spelled from its value");
    }
    char buf[512];
    const uint32_t n1 = fast_tok_to_text(pp, lhs, buf, sizeof(buf) / 2u);
    const uint32_t n2 = fast_tok_to_text(pp, rhs, buf + n1, sizeof(buf) - n1);
    const uint32_t total = n1 + n2;
    FastTok res = { 0 };
    if (total == 0)
    {
        res.kind = FTOK_EOF;
    }
    else
    {
        uint32_t dummy_line = 1u;
        bool dummy_bol = false;
        const uint8_t* p = (const uint8_t*)buf;
        const uint8_t* end = p + total;
        p = fast_lex_one(pp, p, end, &dummy_line, &dummy_bol, false, &res);
        // #3577: one token, which a comment's start (// or /*) is not: the full pipeline's error.
        if (p != end || res.kind == FTOK_EOF)
        {
            fast_pp_bail(pp, "invalid token paste");
        }
        res.flags = (uint8_t)(res.flags | (lhs.flags & BUSTER_FTOK_SPACE));
    }
    return res;
}

// Stringify a slice of tokens into a single FTOK_STR_LIT
static __attribute__((noinline)) FastTok fast_pp_stringify(FastPP* pp, const FastTok* toks, uint32_t count)
{
    char buf[2048];
    uint32_t n = 0;
    for (uint32_t i = 0; i < count && n + 8u < sizeof(buf); i += 1)
    {
        if (i > 0 && (toks[i].flags & BUSTER_FTOK_SPACE) != 0)
        {
            buf[n++] = ' ';
        }
        if (!BUSTER_FAST_TOK_SPELLING_EXACT(pp, toks[i]))
        {
            fast_pp_bail(pp, "stringize of a token spelled from its value");
            break;
        }
        char tmp[512];
        const uint32_t tn = fast_tok_to_text(pp, toks[i], tmp, sizeof(tmp));
        if (n + tn < sizeof(buf))
        {
            memcpy(buf + n, tmp, tn);
            n += tn;
        }
        else
        {
            fast_pp_bail(pp, "stringify overflow");
            break;
        }
    }
    FastTok res = { 0 };
    res.kind = FTOK_STR_LIT;
    res.data = fast_pp_add_lit(pp, buf, n);
    return res;
}

// __DATE__'s and __TIME__'s text (#3577), as the full pipeline makes it: the unit's time in local time, "Nov 25 2026" and
// "09:41:00", at the first use of either; a time that can't be converted, or a year outside 0000 to 9999, is its error.
static __attribute__((cold, noinline)) bool fast_pp_unit_time(FastPP* pp)
{
    if (!pp->time_made)
    {
        static const char months[12][4] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };
        const time_t now = time(NULL);
        struct tm calendar;
        const bool converted = now != (time_t)-1 && localtime_r(&now, &calendar) != NULL;
        const bool valid = converted && calendar.tm_year >= -1900 && calendar.tm_year <= 9999 - 1900 && calendar.tm_mon >= 0 &&
                           calendar.tm_mon < 12 && calendar.tm_mday >= 1 && calendar.tm_mday <= 31 && calendar.tm_hour >= 0 &&
                           calendar.tm_hour < 24 && calendar.tm_min >= 0 && calendar.tm_min < 60 && calendar.tm_sec >= 0 &&
                           calendar.tm_sec <= 60;
        if (valid)
        {
            snprintf(pp->date_text, sizeof(pp->date_text), "%s %2d %04d", months[calendar.tm_mon], calendar.tm_mday, calendar.tm_year + 1900);
            snprintf(pp->time_text, sizeof(pp->time_text), "%02d:%02d:%02d", calendar.tm_hour, calendar.tm_min, calendar.tm_sec);
            pp->time_made = true;
        }
        else
        {
            fast_pp_bail(pp, "the unit's time");
        }
    }
    return pp->time_made;
}

// Expand builtin dynamic or object-like macro. Sets *out_is_func = true if tok is an active unhidden function-like macro.
static bool fast_pp_try_expand_nonfunc(FastPP* pp, FastTok tok, bool nested, FastTok* out_replacement, bool* out_is_func)
{
    *out_is_func = false;
    if ((tok.flags & BUSTER_FTOK_BLUE) != 0)
    {
        return false;
    }
    const uint32_t id = tok.data;
    const FastIdentEntry* ie = pp->idents.entries + id;

    // Builtin dynamic macros (__LINE__, __FILE__, __COUNTER__, __DATE__, __TIME__, etc.)
    if (ie->pp_kw >= FPP_KW_LINE_MACRO && ie->pp_kw <= BUSTER_FPP_KW_LAST_BUILTIN)
    {
        const FastIncludeFile* cur = pp->file_depth > 0 ? pp->files + (pp->file_depth - 1u) : NULL;
        if (ie->pp_kw == FPP_KW_LINE_MACRO)
        {
            // The argument collector retains tokens, but not their individual lines. A prescan must not replace an
            // argument's __LINE__ with the closing ')''s line, including one reached through another macro (#3718).
            // A macro body's rescan has nested=false and intentionally uses the closing line, as clang does.
            const bool lost_line = nested && cur != NULL && pp->call_stack[0].source_line != cur->line;
            if (lost_line)
            {
                fast_pp_bail(pp, "__LINE__ in a multiline macro argument");
            }
            else
            {
                pp->line_uses += 1u;
                *out_replacement = (FastTok){ .kind = FTOK_INT_LIT, .flags = tok.flags, .data = cur != NULL ? cur->line : 1u };
            }
            return !lost_line;
        }
        if (ie->pp_kw == FPP_KW_FILE_MACRO)
        {
            const char* fn = cur != NULL ? cur->path : "";
            *out_replacement = (FastTok){ .kind = FTOK_STR_LIT, .flags = tok.flags, .data = fast_pp_add_lit(pp, fn, (uint32_t)strlen(fn)) };
            return true;
        }
        if (ie->pp_kw == FPP_KW_BASE_FILE_MACRO)
        {
            const char* fn = pp->base_file != NULL ? pp->base_file : "";
            *out_replacement = (FastTok){ .kind = FTOK_STR_LIT, .flags = tok.flags, .data = fast_pp_add_lit(pp, fn, (uint32_t)strlen(fn)) };
            return true;
        }
        if (ie->pp_kw == FPP_KW_COUNTER_MACRO)
        {
            *out_replacement = (FastTok){ .kind = FTOK_INT_LIT, .flags = tok.flags, .data = pp->counter_val++ };
            return true;
        }
        if (ie->pp_kw == FPP_KW_INCLUDE_LEVEL_MACRO)
        {
            *out_replacement = (FastTok){ .kind = FTOK_INT_LIT, .flags = tok.flags, .data = pp->file_depth > 0 ? pp->file_depth - 1u : 0u };
            return true;
        }
        if (ie->pp_kw == FPP_KW_DATE_MACRO || ie->pp_kw == FPP_KW_TIME_MACRO)
        {
            // #3577: the full pipeline's text, of the unit's time.
            if (!fast_pp_unit_time(pp))
            {
                return false;
            }
            const char* text = ie->pp_kw == FPP_KW_DATE_MACRO ? pp->date_text : pp->time_text;
            *out_replacement = (FastTok){ .kind = FTOK_STR_LIT, .flags = tok.flags, .data = fast_pp_add_lit(pp, text, (uint32_t)strlen(text)) };
            return true;
        }
        // _Pragma, __TIMESTAMP__, __FILE_NAME__, and a query (__has_attribute, ...) outside #if, which the full
        // pipeline expands or reports.
        fast_pp_bail(pp, "builtin macro the direct path doesn't expand");
        return false;
    }

    if (ie->macro_idx == 0 || fast_pp_is_hidden(pp, id))
    {
        return false;
    }
    const FastMacro* m = pp->macros + ie->macro_idx;
    if (m->active == 0)
    {
        return false;
    }
    if (m->is_func)
    {
        *out_is_func = true;
        return false;
    }
    if (__builtin_expect(m->unread != 0, 0))
    {
        fast_pp_macro_read(pp, ie->macro_idx);
        if (pp->bailout)
        {
            return false;
        }
    }

    // Object-like macro fast path
    if (m->body_count == 0)
    {
        out_replacement->kind = FTOK_EOF;
        return true;
    }
    if (m->body_count == 1u && !m->has_ops)
    {
        const FastTok bt = pp->macro_toks[m->body_start];
        if (bt.kind != FTOK_IDENT || !fast_ident_is_macro(&pp->idents, bt.data))
        {
            *out_replacement = bt;
            out_replacement->flags = (uint8_t)((bt.flags & ~BUSTER_FTOK_BOL) | (tok.flags & (BUSTER_FTOK_SPACE | BUSTER_FTOK_BOL)));
            return true;
        }
    }
    if (pp->expand_depth >= BUSTER_FPP_MAX_EXPAND || pp->hide_count >= BUSTER_FPP_MAX_HIDE)
    {
        fast_pp_bail(pp, "macro expand depth");
        return false;
    }
    if (!m->has_ops)
    {
        pp->hide_ids[pp->hide_count++] = id;
        pp->expand[pp->expand_depth++] = (FastExpandFrame){
            .toks = pp->macro_toks + m->body_start,
            .pos = 0,
            .count = m->body_count,
            .macro_ident = id,
            .saved_scratch = nested ? UINT32_MAX : pp->exp_used,
        };
        out_replacement->kind = FTOK_EOF;
        return true;
    }
    // Object-like macro with ##
    const uint32_t saved = pp->exp_used;
    const uint32_t out_start = pp->exp_used;
    for (uint32_t i = 0; i < m->body_count; i += 1)
    {
        const FastTok bt = pp->macro_toks[m->body_start + i];
        if (bt.kind == FTOK_HASHHASH && pp->exp_used > out_start && i + 1u < m->body_count)
        {
            pp->exp_buf[pp->exp_used - 1u] = fast_pp_paste(pp, pp->exp_buf[pp->exp_used - 1u], pp->macro_toks[m->body_start + i + 1u]);
            i += 1u;
        }
        else if (pp->exp_used < pp->exp_cap)
        {
            pp->exp_buf[pp->exp_used++] = bt;
        }
        else
        {
            fast_pp_bail(pp, "exp_buf overflow");
            break;
        }
    }
    pp->hide_ids[pp->hide_count++] = id;
    pp->expand[pp->expand_depth++] = (FastExpandFrame){
        .toks = pp->exp_buf + out_start,
        .pos = 0,
        .count = pp->exp_used - out_start,
        .macro_ident = id,
        .saved_scratch = nested ? UINT32_MAX : saved,
    };
    out_replacement->kind = FTOK_EOF;
    return true;
}

// A function-like macro's call whose '(' was read: the call stack's root, which collects the arguments next.
static inline FastMacroCall* fast_pp_call_start(FastPP* pp, FastTok tok, uint32_t min_expand_depth, bool allow_file)
{
    FastMacroCall* const root = pp->call_stack;
    root->macro_id = tok.data;
    root->macro_idx = pp->idents.entries[tok.data].macro_idx;
    root->saved_exp_used = pp->exp_used;
    root->saved_arg_used = pp->arg_used;
    root->min_expand_depth = min_expand_depth;
    root->source_line = pp->file_depth > 0 ? pp->files[pp->file_depth - 1u].line : 1u;
    root->tok_flags = tok.flags;
    root->state = 0;
    root->allow_file = allow_file;
    return root;
}

// A call's `arg_count` arguments are in exp_buf (cf->arg_starts, cf->arg_counts), `saw_any` whether any token stood
// between its parentheses: their count checked against the macro's parameters, an empty variable argument added where
// none was given, and the call moved on to its prescans. False where the compile bailed out.
static bool fast_pp_call_collected(FastPP* pp, FastMacroCall* cf, const FastMacro* m, uint32_t arg_count, bool saw_any)
{
    const uint32_t max_named = m->param_count;
    cf->va_elided = m->is_variadic && (arg_count == max_named || (max_named == 0 && !saw_any));
    if (max_named == 0 && !m->is_variadic)
    {
        if (arg_count > 1u || (arg_count == 1u && cf->arg_counts[0] != 0))
        {
            fast_pp_bail(pp, "macro arg count mismatch");
        }
    }
    else if (!m->is_variadic && arg_count != max_named)
    {
        fast_pp_bail(pp, "macro arg count mismatch");
    }
    else if (m->is_variadic && arg_count < max_named)
    {
        fast_pp_bail(pp, "variadic macro too few args");
    }
    else if (m->is_variadic && arg_count == max_named)
    {
        cf->arg_starts[max_named] = pp->exp_used;
        cf->arg_counts[max_named] = 0;
        arg_count += 1u;
    }
    if (!pp->bailout)
    {
        cf->arg_count = arg_count;
        cf->scan_body_idx = 0;
        cf->state = 1u;
    }
    return !pp->bailout;
}

// `n` tokens from src to dst (which don't overlap), four a 32-byte load and store: the copies are read back soon, and
// Zen 5 forwards a 32-byte store to a narrower load anywhere inside it.
static inline void fast_tok_copy(FastTok* dst, const FastTok* src, uint32_t n)
{
    uint32_t k = 0;
    for (; k + 4u <= n; k += 4u)
    {
        _mm256_storeu_si256((__m256i*)(void*)(dst + k), _mm256_loadu_si256((const __m256i*)(const void*)(src + k)));
    }
    for (; k < n; k += 1u)
    {
        dst[k] = src[k];
    }
}

// The parentheses' depth after each of 64 tokens, `depth` before the first, from the tokens that are '(' and ')': a
// prefix sum of +1 at a '(' and -1 at a ')', six steps of a shift across the register and an add (bytes: the depth
// before 64 tokens stays below 64).
static inline __m512i fast_paren_depths(uint64_t opens, uint64_t closes, uint32_t depth)
{
    const __m512i v_iota = _mm512_load_si512((const void*)fast_iota64);
    const __m512i v_one = _mm512_set1_epi8(1);
    __m512i v = _mm512_sub_epi8(_mm512_maskz_mov_epi8(opens, v_one), _mm512_maskz_mov_epi8(closes, v_one));
    v = _mm512_mask_add_epi8(v, 1u, v, _mm512_set1_epi8((char)depth));
    for (uint32_t shift = 1u; shift < 64u; shift *= 2u)
    {
        const __m512i from = _mm512_sub_epi8(v_iota, _mm512_set1_epi8((char)shift));
        v = _mm512_add_epi8(v, _mm512_maskz_permutexvar_epi8(~UINT64_C(0) << shift, from, v));
    }
    return v;
}

// A call's closing ')' and its arguments' separating commas from 64 of its tokens' '(', ')' and ',' (bits; `live` the
// tokens there are), `*io_depth` the depth before them: the ')' is the first token at depth 0 (fast_paren_depths), the
// separators the commas at depth 1 before it, the first `named` arguments' of a variadic macro. The arguments found are
// recorded in cf (their starts from `base`, `*io_start` the next one's, relative to the call's first token, and
// `offset` this block's first token's place there). Returns the ')''s bit (0 where these tokens have none, and
// *io_depth is the depth after them), or UINT64_MAX where the call isn't taken in bulk (more arguments than a call
// holds, a depth past what the bytes count).
static inline uint64_t fast_call_block(uint64_t opens, uint64_t closes, uint64_t commas, uint64_t live, uint32_t* io_depth,
                                       const FastMacro* m, FastMacroCall* cf, uint32_t base, uint32_t offset, uint32_t* io_start,
                                       uint32_t* io_arg_count)
{
    // Most calls hold no '(' before their first ')', at depth 1: that ')' closes the call, and every comma before it
    // is at depth 1. Only the others wait on the prefix sum's chain of shifts.
    const uint64_t first_close = _blsi_u64(closes & live);
    const bool flat = *io_depth == 1u && (opens & live & (first_close - 1u)) == 0;
    uint64_t closing = first_close;
    uint64_t at_one = live;
    uint32_t depth = 1u;
    if (!flat)
    {
        const __m512i depths = fast_paren_depths(opens, closes, *io_depth);
        closing = _blsi_u64(_mm512_testn_epi8_mask(depths, depths) & closes & live);
        at_one = _mm512_cmpeq_epi8_mask(depths, _mm512_set1_epi8(1));
        depth = (uint32_t)(int32_t)(int8_t)_mm_extract_epi8(_mm512_extracti32x4_epi32(depths, 3), 15);
    }
    uint64_t separators = commas & at_one & live & (closing - 1u);
    uint32_t arg_count = *io_arg_count;
    uint32_t arg_start = *io_start;
    bool taken = true;
    while (separators != 0 && taken && (m->is_variadic == 0 || arg_count < m->param_count))
    {
        const uint32_t at = offset + (uint32_t)__builtin_ctzll(separators);
        separators &= separators - 1u;
        taken = arg_count < BUSTER_FPP_MAX_PARAMS;
        cf->arg_starts[arg_count] = base + arg_start;
        cf->arg_counts[arg_count] = at - arg_start;
        arg_count += taken ? 1u : 0u;
        arg_start = at + 1u;
    }
    *io_depth = depth;
    *io_start = arg_start;
    *io_arg_count = arg_count;
    return taken && (closing != 0 || depth < 64u) ? closing : UINT64_MAX;
}

// The last argument of a call taken in bulk, `span` tokens after its '(', and the arguments' count. An empty call of a
// macro without parameters has one empty argument here, which fast_pp_call_collected takes as none.
static inline uint32_t fast_call_last_arg(FastMacroCall* cf, uint32_t base, uint32_t span, uint32_t arg_start, uint32_t arg_count)
{
    cf->arg_starts[arg_count] = base + arg_start;
    cf->arg_counts[arg_count] = span - arg_start;
    return arg_count + 1u;
}

// A call's arguments from the expansion frame on top, where it holds the call to its ')' after the '(' it gave: the
// tokens up to the ')' copied into exp_buf, the arguments split as fast_pp_window_args splits them, the frame's place
// after the ')'. False, with nothing changed, where the call isn't taken in bulk (the frame is the call's caller's,
// spent, or ends before the ')'); fast_pp_run_calls then reads the arguments a token at a time.
static bool fast_pp_frame_args(FastPP* pp, FastMacroCall* cf, const FastMacro* m, uint32_t* out_arg_count)
{
    // The frame on top where the call has one of its own (a call from the file's text has none open).
    const bool framed = pp->expand_depth > cf->min_expand_depth;
    FastExpandFrame* const ef = framed ? pp->expand + (pp->expand_depth - 1u) : NULL;
    const uint32_t first = framed ? ef->pos : 0u;
    const uint32_t count = framed ? ef->count : 0u;
    const uint32_t base_used = pp->exp_used;
    const __m512i v_low = _mm512_set1_epi64(0xff);
    const __m512i v_lparen = _mm512_set1_epi64(FTOK_LPAREN);
    const __m512i v_rparen = _mm512_set1_epi64(FTOK_RPAREN);
    const __m512i v_comma = _mm512_set1_epi64(FTOK_COMMA);
    uint32_t depth = 1u;
    uint32_t close = UINT32_MAX;
    uint32_t arg_count = 0;
    uint32_t arg_start = 0;
    bool taken = first < count;
    for (uint32_t b = first; taken && close == UINT32_MAX && b < count; b += 64u)
    {
        // The kinds of eight tokens a load, as bits.
        const uint32_t lanes = count - b < 64u ? count - b : 64u;
        uint64_t opens = 0;
        uint64_t closes = 0;
        uint64_t commas = 0;
        for (uint32_t j = 0; j < lanes; j += 8u)
        {
            const __mmask8 present = (__mmask8)_bzhi_u32(0xffu, lanes - j);
            const __m512i kinds = _mm512_and_si512(_mm512_maskz_loadu_epi64(present, (const void*)(ef->toks + b + j)), v_low);
            opens |= (uint64_t)_mm512_mask_cmpeq_epi64_mask(present, kinds, v_lparen) << j;
            closes |= (uint64_t)_mm512_mask_cmpeq_epi64_mask(present, kinds, v_rparen) << j;
            commas |= (uint64_t)_mm512_mask_cmpeq_epi64_mask(present, kinds, v_comma) << j;
        }
        const uint64_t closing = fast_call_block(opens, closes, commas, _bzhi_u64(~UINT64_C(0), lanes), &depth, m, cf, base_used, b - first,
                                                 &arg_start, &arg_count);
        taken = closing != UINT64_MAX;
        close = taken && closing != 0 ? b + (uint32_t)__builtin_ctzll(closing) : UINT32_MAX;
    }
    const uint32_t span = close - first;
    taken = taken && close != UINT32_MAX && base_used + span <= pp->exp_cap;
    if (taken)
    {
        *out_arg_count = fast_call_last_arg(cf, base_used, span, arg_start, arg_count);
        fast_tok_copy(pp->exp_buf + base_used, ef->toks + first, span);
        pp->exp_used = base_used + span;
        ef->pos = close + 1u;
    }
    return taken;
}

// A call's body without '#' and '##' (FastMacro.plain_subst) with its parameters replaced: the stretches of body tokens
// between the parameters' names (the macro's uses) and each name's prescanned argument copied into exp_buf, the
// argument's first token with the name's BUSTER_FTOK_SPACE. False, with nothing written, where exp_buf has no room for
// them all (fast_pp_run_calls's token loop then bails out where it runs out).
static bool fast_pp_substitute_plain(FastPP* pp, const FastMacroCall* cf, const FastMacro* m, const FastTok* body)
{
    const uint32_t* const uses = pp->macro_params + m->plain_start + m->plain_count;
    const uint32_t use_count = m->use_count;
    uint32_t total = m->body_count - use_count;
    for (uint32_t u = 0; u < use_count; u += 1)
    {
        total += cf->exp_arg_counts[uses[u] & 0xffu];
    }
    const bool room = pp->exp_used + total <= pp->exp_cap;
    if (room)
    {
        FastTok* out = pp->exp_buf + pp->exp_used;
        uint32_t i = 0;
        for (uint32_t u = 0; u < use_count; u += 1)
        {
            const uint32_t at = uses[u] >> 8;
            const uint32_t pidx = uses[u] & 0xffu;
            const uint32_t count = cf->exp_arg_counts[pidx];
            fast_tok_copy(out, body + i, at - i);
            out += at - i;
            if (count != 0)
            {
                const FastTok* const src = (cf->exp_arg_in_argbuf[pidx] != 0 ? pp->arg_buf : pp->exp_buf) + cf->exp_arg_starts[pidx];
                fast_tok_copy(out, src, count);
                // The first token again, whole, with the name's space.
                const FastTok first = src[0];
                out[0] = fast_tok_make(first.kind, (first.flags & ~BUSTER_FTOK_SPACE) | (body[at].flags & BUSTER_FTOK_SPACE), first.extra, first.data);
                out += count;
            }
            i = at + 1u;
        }
        fast_tok_copy(out, body + i, m->body_count - i);
        out += m->body_count - i;
        pp->exp_used = (uint32_t)(out - pp->exp_buf);
    }
    return room;
}

// Strictly iterative macro expansion (ZERO recursion, zero calls to fast_pp_expand_buffer!): the call stack from its
// root (fast_pp_call_start) on. Uses pp->call_stack + pp->arg_buf for nested function-like macro argument prescanning.
static BUSTER_DIRECT_HOT bool fast_pp_run_calls(FastPP* pp, FastTok* out_replacement)
{
    uint32_t cdepth = 1u;
    FastMacroCall* const root = pp->call_stack;
    while (cdepth > 0 && !pp->bailout)
    {
        FastMacroCall* cf = pp->call_stack + (cdepth - 1u);
        const FastMacro* m = pp->macros + cf->macro_idx;
        if (__builtin_expect(m->unread != 0, 0))
        {
            fast_pp_macro_read(pp, cf->macro_idx);
            if (pp->bailout)
            {
                break;
            }
        }
        const uint32_t max_named = m->param_count;
        const FastTok* const body = pp->macro_toks + m->body_start;
        const uint32_t bcount = m->body_count;

        uint32_t bulk_count = 0;
        if (cf->state == 0 && fast_pp_frame_args(pp, cf, m, &bulk_count))
        {
            // The arguments from the frame on top, in bulk. A call taken in bulk has its last argument recorded, so a
            // token stood between its parentheses where it has two arguments or a first that isn't empty.
            fast_pp_call_collected(pp, cf, m, bulk_count, bulk_count > 1u || cf->arg_counts[0] != 0);
        }
        else if (cf->state == 0)
        {
            // Collect raw arguments into pp->exp_buf, a token at a time
            uint32_t arg_count = 0;
            uint32_t cur_start = pp->exp_used;
            uint32_t paren_depth = 1u;
            bool saw_any_tok = false;
            while (paren_depth > 0 && !pp->bailout)
            {
                FastTok at = { 0 };
                if (!fast_pp_next_raw_for_args(pp, &at, false, cf->min_expand_depth, cf->allow_file))
                {
                    fast_pp_bail(pp, "unterminated macro args");
                    break;
                }
                if (at.kind == FTOK_LPAREN)
                {
                    paren_depth += 1u;
                    if (pp->exp_used < pp->exp_cap) { pp->exp_buf[pp->exp_used++] = at; }
                    else { fast_pp_bail(pp, "exp_buf overflow"); break; }
                    saw_any_tok = true;
                }
                else if (at.kind == FTOK_RPAREN)
                {
                    paren_depth -= 1u;
                    if (paren_depth == 0)
                    {
                        if (max_named > 0 || m->is_variadic || saw_any_tok || arg_count > 0)
                        {
                            if (arg_count <= BUSTER_FPP_MAX_PARAMS)
                            {
                                cf->arg_starts[arg_count] = cur_start;
                                cf->arg_counts[arg_count] = pp->exp_used - cur_start;
                                arg_count += 1u;
                            }
                        }
                        break;
                    }
                    if (pp->exp_used < pp->exp_cap) { pp->exp_buf[pp->exp_used++] = at; }
                    else { fast_pp_bail(pp, "exp_buf overflow"); break; }
                    saw_any_tok = true;
                }
                else if (at.kind == FTOK_COMMA && paren_depth == 1u && (!m->is_variadic || arg_count < max_named))
                {
                    if (arg_count < BUSTER_FPP_MAX_PARAMS)
                    {
                        cf->arg_starts[arg_count] = cur_start;
                        cf->arg_counts[arg_count] = pp->exp_used - cur_start;
                        arg_count += 1u;
                        cur_start = pp->exp_used;
                        saw_any_tok = true;
                    }
                    else
                    {
                        fast_pp_bail(pp, "too many macro args");
                        break;
                    }
                }
                else if (__builtin_expect(at.kind == FTOK_HASH && (at.flags & BUSTER_FTOK_BOL) != 0, 0))
                {
                    // A line's first '#' starts a directive among the arguments (#3717): C leaves it undefined, and
                    // the full pipeline acts on it or refuses it. The unit leaves.
                    fast_pp_bail(pp, "directive inside macro arguments");
                    break;
                }
                else
                {
                    if (pp->exp_used < pp->exp_cap) { pp->exp_buf[pp->exp_used++] = at; }
                    else { fast_pp_bail(pp, "exp_buf overflow"); break; }
                    saw_any_tok = true;
                }
            }
            if (pp->bailout || !fast_pp_call_collected(pp, cf, m, arg_count, saw_any_tok)) { break; }
        }
        else if (cf->state == 1u)
        {
            // The next argument the body names plainly (the macro's plain list, fast_pp_handle_define): an empty one
            // and one without an active macro's name are used as they are, any other is prescanned (state 2).
            const uint32_t* const plain = pp->macro_params + m->plain_start;
            bool started_prescan = false;
            while (cf->scan_body_idx < m->plain_count && !started_prescan && !pp->bailout)
            {
                const uint32_t pidx = plain[cf->scan_body_idx++];
                const uint32_t ac = cf->arg_counts[pidx];
                const FastTok* const raw = pp->exp_buf + cf->arg_starts[pidx];
                cf->exp_arg_starts[pidx] = cf->arg_starts[pidx];
                cf->exp_arg_counts[pidx] = ac;
                cf->exp_arg_in_argbuf[pidx] = 0;
                bool has_macro = false;
                for (uint32_t k = 0; k < ac && !has_macro; k += 1)
                {
                    const FastTok rt = raw[k];
                    has_macro = BUSTER_FTOK_IS_NAME(rt.kind) && (rt.flags & BUSTER_FTOK_BLUE) == 0 &&
                                fast_ident_is_macro(&pp->idents, rt.data);
                }
                if (has_macro && pp->expand_depth >= BUSTER_FPP_MAX_EXPAND)
                {
                    fast_pp_bail(pp, "arg prescan depth");
                }
                else if (has_macro)
                {
                    cf->active_pidx = pidx;
                    cf->arg_out_start = pp->arg_used;
                    cf->base_expand_depth = pp->expand_depth;
                    pp->expand[pp->expand_depth++] = (FastExpandFrame){
                        .toks = raw,
                        .pos = 0,
                        .count = ac,
                        .macro_ident = 0,
                        .saved_scratch = UINT32_MAX,
                    };
                    cf->state = 2u;
                    started_prescan = true;
                }
            }
            if (!started_prescan && !pp->bailout)
            {
                cf->state = 3u;
            }
        }
        else if (cf->state == 2u)
        {
            // Iteratively prescan active argument into pp->arg_buf
            bool pushed_child = false;
            while (pp->expand_depth > cf->base_expand_depth && !pp->bailout)
            {
                FastExpandFrame* ef = pp->expand + (pp->expand_depth - 1u);
                if (ef->pos >= ef->count)
                {
                    if (ef->macro_ident != 0 && pp->hide_count > 0)
                    {
                        pp->hide_count -= 1u;
                    }
                    pp->expand_depth -= 1u;
                    continue;
                }
                FastTok at = ef->toks[ef->pos++];
                if (BUSTER_FTOK_IS_NAME(at.kind) && fast_ident_is_macro(&pp->idents, at.data))
                {
                    FastTok rep = { 0 };
                    bool child_is_func = false;
                    if (fast_pp_try_expand_nonfunc(pp, at, true, &rep, &child_is_func))
                    {
                        if (rep.kind != FTOK_EOF)
                        {
                            if (pp->arg_used < pp->arg_cap) { pp->arg_buf[pp->arg_used++] = rep; }
                            else { fast_pp_bail(pp, "arg_buf overflow"); break; }
                        }
                        continue;
                    }
                    if (child_is_func && fast_pp_consume_lparen(pp, false, cf->base_expand_depth, false))
                    {
                        if (cdepth >= BUSTER_FPP_MAX_CALLS)
                        {
                            fast_pp_bail(pp, "macro call depth");
                            break;
                        }
                        FastMacroCall* child = pp->call_stack + cdepth++;
                        child->macro_id = at.data;
                        child->macro_idx = pp->idents.entries[at.data].macro_idx;
                        child->saved_exp_used = pp->exp_used;
                        child->saved_arg_used = pp->arg_used;
                        child->min_expand_depth = cf->base_expand_depth;
                        child->tok_flags = at.flags;
                        child->state = 0;
                        child->allow_file = false;
                        pushed_child = true;
                        break;
                    }
                    if (fast_pp_is_hidden(pp, at.data))
                    {
                        at.flags |= BUSTER_FTOK_BLUE;
                    }
                }
                if (pp->arg_used < pp->arg_cap)
                {
                    pp->arg_buf[pp->arg_used++] = at;
                }
                else
                {
                    fast_pp_bail(pp, "arg_buf overflow");
                    break;
                }
            }
            if (!pushed_child && !pp->bailout)
            {
                const uint32_t pidx = cf->active_pidx;
                cf->exp_arg_in_argbuf[pidx] = 1u;
                cf->exp_arg_starts[pidx] = cf->arg_out_start;
                cf->exp_arg_counts[pidx] = pp->arg_used - cf->arg_out_start;
                cf->state = 1u;
            }
        }
        else
        {
            // state == 3: Substitute body into pp->exp_buf, restore pp->arg_used, and push substituted frame! A body
            // without '#' and '##' by copies (fast_pp_substitute_plain), any other a token at a time.
            const uint32_t subst_start = pp->exp_used;
            const bool copied = m->plain_subst != 0 && fast_pp_substitute_plain(pp, cf, m, body);
            for (uint32_t i = 0; i < bcount && !pp->bailout && !copied; i += 1)
            {
                const FastTok bt = body[i];
                if (bt.kind == FTOK_HASH && i + 1u < bcount &&
                    (body[i + 1u].kind == FTOK_IDENT || body[i + 1u].kind >= 64u) && body[i + 1u].extra != 0)
                {
                    const uint32_t pidx = (uint32_t)body[i + 1u].extra - 1u;
                    const FastTok st = fast_pp_stringify(pp, pp->exp_buf + cf->arg_starts[pidx], cf->arg_counts[pidx]);
                    if (pp->exp_used < pp->exp_cap) { pp->exp_buf[pp->exp_used++] = st; }
                    else { fast_pp_bail(pp, "exp_buf overflow"); break; }
                    i += 1u;
                    continue;
                }
                if (bt.kind == FTOK_HASHHASH && i + 1u < bcount)
                {
                    const FastTok next = body[i + 1u];
                    const bool next_is_param = (next.kind == FTOK_IDENT || next.kind >= 64u) && next.extra != 0;
                    const bool variadic_next = m->is_variadic && next_is_param && next.extra == (uint16_t)(max_named + 1u);
                    const bool comma_before = pp->exp_used > subst_start && pp->exp_buf[pp->exp_used - 1u].kind == FTOK_COMMA;
                    // GNU's `, ## __VA_ARGS__` drops the comma before a left-out variadic argument, as clang does
                    // (TokenLexer::MaybeRemoveCommaBeforeVaArgs): not before an empty one, and without GNU's
                    // extensions not where the variadic parameter is the macro's only one.
                    if (variadic_next && cf->arg_counts[max_named] == 0 && cf->va_elided && !(pp->strict_iso && max_named == 0))
                    {
                        if (comma_before)
                        {
                            pp->exp_used -= 1u;
                        }
                        i += 1u;
                        continue;
                    }
                    if (next_is_param)
                    {
                        const uint32_t pidx = (uint32_t)next.extra - 1u;
                        const uint32_t rc = cf->arg_counts[pidx];
                        if (rc > 0)
                        {
                            const FastTok* rt = pp->exp_buf + cf->arg_starts[pidx];
                            // And before a variadic argument with tokens it pastes nothing: the argument follows the
                            // comma unexpanded (clang's VaArgsPseudoPaste, #3592), where `,` ## `x` would be no token.
                            if (pp->exp_used > subst_start && !(variadic_next && comma_before))
                            {
                                pp->exp_buf[pp->exp_used - 1u] = fast_pp_paste(pp, pp->exp_buf[pp->exp_used - 1u], rt[0]);
                                for (uint32_t k = 1u; k < rc; k += 1)
                                {
                                    if (pp->exp_used < pp->exp_cap) { pp->exp_buf[pp->exp_used++] = rt[k]; }
                                    else { fast_pp_bail(pp, "exp_buf overflow"); break; }
                                }
                            }
                            else
                            {
                                for (uint32_t k = 0; k < rc; k += 1)
                                {
                                    if (pp->exp_used < pp->exp_cap) { pp->exp_buf[pp->exp_used++] = rt[k]; }
                                    else { fast_pp_bail(pp, "exp_buf overflow"); break; }
                                }
                            }
                        }
                    }
                    else if (pp->exp_used > subst_start)
                    {
                        pp->exp_buf[pp->exp_used - 1u] = fast_pp_paste(pp, pp->exp_buf[pp->exp_used - 1u], next);
                    }
                    else if (pp->exp_used < pp->exp_cap)
                    {
                        pp->exp_buf[pp->exp_used++] = next;
                    }
                    i += 1u;
                    continue;
                }
                if ((bt.kind == FTOK_IDENT || bt.kind >= 64u) && bt.extra != 0)
                {
                    const uint32_t pidx = (uint32_t)bt.extra - 1u;
                    const bool next_paste = i + 1u < bcount && body[i + 1u].kind == FTOK_HASHHASH;
                    const FastTok* src_arr = next_paste ? (pp->exp_buf + cf->arg_starts[pidx]) :
                                             ((cf->exp_arg_in_argbuf[pidx] != 0 ? pp->arg_buf : pp->exp_buf) + cf->exp_arg_starts[pidx]);
                    const uint32_t src_cnt = next_paste ? cf->arg_counts[pidx] : cf->exp_arg_counts[pidx];
                    if (pp->exp_used + src_cnt <= pp->exp_cap)
                    {
                        for (uint32_t k = 0; k < src_cnt; k += 1)
                        {
                            FastTok at = src_arr[k];
                            if (k == 0) { at.flags = (uint8_t)((at.flags & ~BUSTER_FTOK_SPACE) | (bt.flags & BUSTER_FTOK_SPACE)); }
                            pp->exp_buf[pp->exp_used++] = at;
                        }
                    }
                    else
                    {
                        fast_pp_bail(pp, "exp_buf overflow");
                        break;
                    }
                    continue;
                }
                if (pp->exp_used < pp->exp_cap)
                {
                    FastTok ot = bt;
                    if (ot.kind == FTOK_IDENT || ot.kind >= 64u) { ot.extra = 0; }
                    pp->exp_buf[pp->exp_used++] = ot;
                }
                else
                {
                    fast_pp_bail(pp, "exp_buf overflow");
                    break;
                }
            }
            pp->arg_used = cf->saved_arg_used;
            if (!pp->bailout && pp->expand_depth < BUSTER_FPP_MAX_EXPAND && pp->hide_count < BUSTER_FPP_MAX_HIDE)
            {
                if (pp->exp_used > subst_start)
                {
                    // The whole token again: the frame reads it next, and a one-byte store would not forward to that.
                    const FastTok first = pp->exp_buf[subst_start];
                    pp->exp_buf[subst_start] = fast_tok_make(first.kind, first.flags | (cf->tok_flags & (BUSTER_FTOK_SPACE | BUSTER_FTOK_BOL)), first.extra, first.data);
                }
                pp->hide_ids[pp->hide_count++] = cf->macro_id;
                pp->expand[pp->expand_depth++] = (FastExpandFrame){
                    .toks = pp->exp_buf + subst_start,
                    .pos = 0,
                    .count = pp->exp_used - subst_start,
                    .macro_ident = cf->macro_id,
                    .saved_scratch = cdepth == 1u ? cf->saved_exp_used : UINT32_MAX,
                };
            }
            else if (!pp->bailout)
            {
                fast_pp_bail(pp, "expand stack full");
            }
            cdepth -= 1u;
        }
    }

    if (pp->bailout)
    {
        pp->arg_used = root->saved_arg_used;
        return false;
    }
    out_replacement->kind = FTOK_EOF;
    return true;
}

static BUSTER_DIRECT_HOT bool fast_pp_try_expand_ex(FastPP* pp, FastTok tok, bool stop_at_eol,
                                                    uint32_t min_expand_depth, bool allow_file, FastTok* out_replacement)
{
    bool is_func = false;
    bool expanded = fast_pp_try_expand_nonfunc(pp, tok, false, out_replacement, &is_func);
    if (!expanded && is_func && fast_pp_consume_lparen(pp, stop_at_eol, min_expand_depth, allow_file))
    {
        fast_pp_call_start(pp, tok, min_expand_depth, allow_file);
        expanded = fast_pp_run_calls(pp, out_replacement);
    }
    return expanded;
}

static inline bool fast_pp_try_expand(FastPP* pp, FastTok tok, bool stop_at_eol, FastTok* out_replacement)
{
    return fast_pp_try_expand_ex(pp, tok, stop_at_eol, 0u, true, out_replacement);
}

// Expand a token slice `in_toks[0..in_count]` into `out_toks[0..out_cap]`.
// Used for prescanning macro arguments AND for expanding `#if` / `#elif` expressions!
// The question a builtin feature query asks the full pipeline's tables (CDirectQuery, #3577), or UINT32_MAX for the ones
// this path answers itself or refuses.
static uint32_t fast_pp_feature_query(uint8_t pkw)
{
    uint32_t query = UINT32_MAX;
    switch (pkw)
    {
        case FPP_KW_HAS_ATTRIBUTE: query = C_DIRECT_QUERY_HAS_ATTRIBUTE; break;
        case FPP_KW_HAS_BUILTIN: query = C_DIRECT_QUERY_HAS_BUILTIN; break;
        case FPP_KW_HAS_FEATURE: query = C_DIRECT_QUERY_HAS_FEATURE; break;
        case FPP_KW_HAS_EXTENSION: query = C_DIRECT_QUERY_HAS_EXTENSION; break;
        case FPP_KW_HAS_C_ATTRIBUTE: query = C_DIRECT_QUERY_HAS_C_ATTRIBUTE; break;
        case FPP_KW_HAS_DECLSPEC_ATTRIBUTE: query = C_DIRECT_QUERY_HAS_DECLSPEC_ATTRIBUTE; break;
        case FPP_KW_HAS_CONSTEXPR_BUILTIN: query = C_DIRECT_QUERY_HAS_CONSTEXPR_BUILTIN; break;
        case FPP_KW_IS_TARGET_ARCH: query = C_DIRECT_QUERY_IS_TARGET_ARCH; break;
        case FPP_KW_IS_TARGET_VENDOR: query = C_DIRECT_QUERY_IS_TARGET_VENDOR; break;
        case FPP_KW_IS_TARGET_OS: query = C_DIRECT_QUERY_IS_TARGET_OS; break;
        case FPP_KW_IS_TARGET_ENVIRONMENT: query = C_DIRECT_QUERY_IS_TARGET_ENVIRONMENT; break;
        case FPP_KW_IS_TARGET_VARIANT_OS: query = C_DIRECT_QUERY_IS_TARGET_VARIANT_OS; break;
        case FPP_KW_IS_TARGET_VARIANT_ENVIRONMENT: query = C_DIRECT_QUERY_IS_TARGET_VARIANT_ENVIRONMENT; break;
        case FPP_KW_BUILDING_MODULE: query = C_DIRECT_QUERY_BUILDING_MODULE; break;
        default: break;
    }
    return query;
}

static bool fast_pp_expand_buffer(FastPP* pp, const FastTok* in_toks, uint32_t in_count,
                                  FastTok* out_toks, uint32_t out_cap, uint32_t* out_count, bool eval_defined)
{
    const uint32_t base_depth = pp->expand_depth;
    if (pp->expand_depth >= BUSTER_FPP_MAX_EXPAND)
    {
        fast_pp_bail(pp, "expand_buffer depth");
        *out_count = 0;
        return false;
    }
    pp->expand[pp->expand_depth++] = (FastExpandFrame){
        .toks = in_toks,
        .pos = 0,
        .count = in_count,
        .macro_ident = 0,
        .saved_scratch = pp->exp_used,
    };

    uint32_t oc = 0;
    while (pp->expand_depth > base_depth && !pp->bailout)
    {
        FastExpandFrame* ef = pp->expand + (pp->expand_depth - 1u);
        if (ef->pos >= ef->count)
        {
            if (ef->macro_ident != 0 && pp->hide_count > 0)
            {
                pp->hide_count -= 1u;
            }
            pp->expand_depth -= 1u;
            if (pp->expand_depth == 0) { pp->exp_used = 0; }
            else if (ef->saved_scratch != UINT32_MAX && ef->saved_scratch < pp->exp_used) { pp->exp_used = ef->saved_scratch; }
            continue;
        }
        FastTok tok = ef->toks[ef->pos++];
        if (eval_defined && BUSTER_FTOK_IS_NAME(tok.kind))
        {
            const uint8_t pkw = pp->idents.entries[tok.data].pp_kw;
            if (pkw == FPP_KW_DEFINED)
            {
                // Read X or (X) without macro expansion
                FastTok nt = { 0 };
                bool has_paren = false;
                if (ef->pos < ef->count) { nt = ef->toks[ef->pos++]; }
                if (nt.kind == FTOK_LPAREN)
                {
                    has_paren = true;
                    nt.kind = FTOK_EOF;
                    if (ef->pos < ef->count) { nt = ef->toks[ef->pos++]; }
                }
                uint32_t is_def = 0;
                if (nt.kind == FTOK_IDENT || (nt.kind >= 64u && nt.kind < 126u))
                {
                    is_def = fast_pp_defined(pp, nt.data) ? 1u : 0u;
                }
                else
                {
                    fast_pp_bail(pp, "bad defined()");
                }
                if (has_paren)
                {
                    if (ef->pos >= ef->count || ef->toks[ef->pos].kind != FTOK_RPAREN)
                    {
                        fast_pp_bail(pp, "missing ) in defined");
                    }
                    else
                    {
                        ef->pos += 1u;
                    }
                }
                if (oc < out_cap) { out_toks[oc++] = (FastTok){ .kind = FTOK_INT_LIT, .data = is_def }; }
                continue;
            }
            if (pkw >= FPP_KW_HAS_BUILTIN && pkw <= BUSTER_FPP_KW_LAST_BUILTIN)
            {
                // #3577: the full pipeline's answer, or a refusal. A feature query `( name )` asks the full pipeline's
                // tables (the request's feature_query; a name that is a macro, which it expands, is refused);
                // __has_include and __has_include_next search here, as it does, for a plain string or a header name
                // spelled without blanks; __has_warning, __is_identifier and __has_embed, and any other form, are
                // refused.
                uint32_t val = 0;
                const uint32_t query = fast_pp_feature_query(pkw);
                if (pkw == FPP_KW_HAS_INCLUDE || pkw == FPP_KW_HAS_INCLUDE_NEXT)
                {
                    uint32_t arg_start = ef->pos;
                    uint32_t arg_end = ef->pos;
                    bool closed = false;
                    if (ef->pos < ef->count && ef->toks[ef->pos].kind == FTOK_LPAREN)
                    {
                        ef->pos += 1u;
                        arg_start = ef->pos;
                        while (ef->pos < ef->count && ef->toks[ef->pos].kind != FTOK_RPAREN)
                        {
                            ef->pos += 1u;
                        }
                        arg_end = ef->pos;
                        closed = ef->pos < ef->count;
                        ef->pos += closed ? 1u : 0u;
                    }
                    char hname[512];
                    uint32_t hlen = 0;
                    bool angled = false;
                    const FastTok arg = arg_start < arg_end ? ef->toks[arg_start] : (FastTok){ 0 };
                    if (closed && arg_end == arg_start + 1u && arg.kind == FTOK_STR_LIT && arg.extra == 0 &&
                        pp->lit_slices[arg.data].escaped == 0 && pp->lit_slices[arg.data].length < sizeof(hname))
                    {
                        const FastLitSlice sl = pp->lit_slices[arg.data];
                        memcpy(hname, pp->lit_bytes + sl.offset, sl.length);
                        hlen = sl.length;
                    }
                    else if (closed && arg_start + 2u <= arg_end && arg.kind == FTOK_LT && ef->toks[arg_end - 1u].kind == FTOK_GT)
                    {
                        angled = true;
                        for (uint32_t hi = arg_start + 1u; hi + 1u < arg_end && hlen + 8u < sizeof(hname) && !pp->bailout; hi += 1)
                        {
                            if ((ef->toks[hi].flags & BUSTER_FTOK_SPACE) != 0 || (ef->toks[hi + 1u].flags & BUSTER_FTOK_SPACE) != 0 ||
                                !BUSTER_FAST_TOK_SPELLING_EXACT(pp, ef->toks[hi]))
                            {
                                fast_pp_bail(pp, "__has_include header name");
                            }
                            hlen += fast_tok_to_text(pp, ef->toks[hi], hname + hlen, sizeof(hname) - hlen);
                        }
                    }
                    hname[hlen] = '\0';
                    if (hlen == 0)
                    {
                        fast_pp_bail(pp, "__has_include operand");
                    }
                    else
                    {
                        char tmp_path[1024];
                        uint32_t d = 0;
                        bool sys = false;
                        val = fast_pp_resolve_include(pp, hname, hlen, angled, pkw == FPP_KW_HAS_INCLUDE_NEXT, tmp_path, sizeof(tmp_path), &d, &sys, NULL) ? 1u : 0u;
                        if (val != 0 && pp->dependency_records != NULL)
                        {
                            fast_pp_dependency_probe(pp, tmp_path, sys);
                        }
                    }
                }
                else if (query != UINT32_MAX)
                {
                    const bool shaped = ef->pos + 3u <= ef->count && ef->toks[ef->pos].kind == FTOK_LPAREN && ef->toks[ef->pos + 2u].kind == FTOK_RPAREN;
                    const FastTok arg = shaped ? ef->toks[ef->pos + 1u] : (FastTok){ 0 };
                    const bool named = arg.kind == FTOK_IDENT || (arg.kind >= 64u && arg.kind < 126u);
                    if (!shaped || !named || fast_ident_is_macro(&pp->idents, arg.data) || pp->feature_query == NULL)
                    {
                        fast_pp_bail(pp, "feature query the direct path can't answer");
                    }
                    else
                    {
                        const FastIdentEntry* ae = pp->idents.entries + arg.data;
                        val = pp->feature_query(pp->feature_context, query, (const uint8_t*)(pp->idents.strings + ae->str_offset), ae->length);
                        ef->pos += 3u;
                    }
                }
                else
                {
                    fast_pp_bail(pp, "builtin query the direct path doesn't answer");
                }
                if (oc < out_cap) { out_toks[oc++] = (FastTok){ .kind = FTOK_INT_LIT, .data = val }; }
                continue;
            }
        }
        if (BUSTER_FTOK_IS_NAME(tok.kind) && fast_ident_is_macro(&pp->idents, tok.data))
        {
            FastTok rep = { 0 };
            if (fast_pp_try_expand_ex(pp, tok, false, base_depth, false, &rep))
            {
                if (rep.kind != FTOK_EOF && oc < out_cap)
                {
                    out_toks[oc++] = rep;
                }
                continue;
            }
            if (fast_pp_is_hidden(pp, tok.data))
            {
                tok.flags |= BUSTER_FTOK_BLUE;
            }
        }
        if (oc < out_cap)
        {
            out_toks[oc++] = tok;
        }
        else
        {
            fast_pp_bail(pp, "expand_buffer overflow");
            break;
        }
    }
    *out_count = oc;
    return !pp->bailout;
}

// ---------------------------------------------------------------------------------------------------------------------
// Iterative #if / #elif 64-bit integer constant expression evaluator (ZERO recursion!)

typedef struct FastPPVal FastPPVal;
struct FastPPVal
{
    uint64_t val;
    bool is_unsigned;
};

static uint8_t fast_pp_prec(uint8_t kind)
{
    uint8_t p = 0;
    switch (kind)
    {
        case FTOK_QUESTION: p = 1; break;
        case FTOK_LOR:      p = 2; break;
        case FTOK_LAND:     p = 3; break;
        case FTOK_PIPE:     p = 4; break;
        case FTOK_CARET:    p = 5; break;
        case FTOK_AMP:      p = 6; break;
        case FTOK_EQ: case FTOK_NE: p = 7; break;
        case FTOK_LT: case FTOK_LE: case FTOK_GT: case FTOK_GE: p = 8; break;
        case FTOK_LSHIFT: case FTOK_RSHIFT: p = 9; break;
        case FTOK_PLUS: case FTOK_MINUS: p = 10; break;
        case FTOK_STAR: case FTOK_SLASH: case FTOK_PERCENT: p = 11; break;
        default: p = 0; break;
    }
    return p;
}

#define BUSTER_FPP_OP_UNARY_PLUS  128u
#define BUSTER_FPP_OP_UNARY_MINUS 129u
#define BUSTER_FPP_OP_UNARY_TILDE 130u
#define BUSTER_FPP_OP_UNARY_BANG  131u
#define BUSTER_FPP_OP_LPAREN      132u
#define BUSTER_FPP_OP_TERNARY     133u

static void fast_pp_apply_op(FastPP* pp, uint16_t op, FastPPVal* vals, uint32_t* vsp)
{
    if (op >= BUSTER_FPP_OP_UNARY_PLUS && op <= BUSTER_FPP_OP_UNARY_BANG)
    {
        if (*vsp < 1u) { fast_pp_bail(pp, "pp expr underflow"); return; }
        FastPPVal* a = vals + (*vsp - 1u);
        // #3577: negating INT64_MIN overflows (the full pipeline's warning); the negation is then defined.
        if (((uint32_t)(op == BUSTER_FPP_OP_UNARY_MINUS) & (uint32_t)!a->is_unsigned & (uint32_t)(a->val == (uint64_t)INT64_MIN)) != 0)
        {
            fast_pp_bail(pp, "pp overflow");
            return;
        }
        if (op == BUSTER_FPP_OP_UNARY_MINUS) { a->val = UINT64_C(0) - a->val; }
        else if (op == BUSTER_FPP_OP_UNARY_TILDE) { a->val = ~a->val; }
        else if (op == BUSTER_FPP_OP_UNARY_BANG) { a->val = a->val == 0 ? 1u : 0u; a->is_unsigned = false; }
        return;
    }
    if (op == BUSTER_FPP_OP_TERNARY)
    {
        if (*vsp < 3u) { fast_pp_bail(pp, "pp ternary underflow"); return; }
        const FastPPVal f = vals[--(*vsp)];
        const FastPPVal t = vals[--(*vsp)];
        const FastPPVal c = vals[--(*vsp)];
        const bool u = t.is_unsigned || f.is_unsigned;
        vals[(*vsp)++] = (FastPPVal){ .val = c.val != 0 ? t.val : f.val, .is_unsigned = u };
        return;
    }
    if (*vsp < 2u) { fast_pp_bail(pp, "pp binop underflow"); return; }
    const FastPPVal b = vals[--(*vsp)];
    const FastPPVal a = vals[--(*vsp)];
    const bool u = a.is_unsigned | b.is_unsigned;
    FastPPVal r = { .val = 0, .is_unsigned = u };
    // #3577: what the full pipeline diagnoses in an integer constant expression: a negative signed operand made unsigned
    // by the other's type (#if's "converted from negative value to unsigned"; not for shifts, whose operands aren't
    // converted together, nor && and ||), a signed overflow (+ - *, INT64_MIN / -1, which also traps on x86), a shift
    // count out of range or negative, and a negative value shifted left; the computations below are then defined.
    // (Branch-free: #if lines and constant expressions apply operators by the thousand.)
    // (A test of the operator first: #if lines apply operators by the thousand, and each asks its own question.)
    const uint32_t shift = (uint32_t)(op == FTOK_LSHIFT) | (uint32_t)(op == FTOK_RSHIFT);
    const uint32_t logical = (uint32_t)(op == FTOK_LAND) | (uint32_t)(op == FTOK_LOR);
    const uint32_t a_negative = (uint32_t)!a.is_unsigned & (uint32_t)((int64_t)a.val < 0);
    const uint32_t b_negative = (uint32_t)!b.is_unsigned & (uint32_t)((int64_t)b.val < 0);
    uint32_t diagnosed = (uint32_t)u & (shift ^ 1u) & (logical ^ 1u) & (a_negative | b_negative);
    if (!u && (op == FTOK_PLUS || op == FTOK_MINUS || op == FTOK_STAR || op == FTOK_SLASH || op == FTOK_PERCENT))
    {
        int64_t ignored = 0;
        if (op == FTOK_PLUS) { diagnosed |= (uint32_t)__builtin_add_overflow((int64_t)a.val, (int64_t)b.val, &ignored); }
        else if (op == FTOK_MINUS) { diagnosed |= (uint32_t)__builtin_sub_overflow((int64_t)a.val, (int64_t)b.val, &ignored); }
        else if (op == FTOK_STAR) { diagnosed |= (uint32_t)__builtin_mul_overflow((int64_t)a.val, (int64_t)b.val, &ignored); }
        else { diagnosed |= (uint32_t)(a.val == (uint64_t)INT64_MIN) & (uint32_t)((int64_t)b.val == -1); }
    }
    else if (shift != 0)
    {
        // A left shift of a non-negative signed value by 1 to 63 loses bits when any is at or above bit 63 - count (the
        // count is masked where it is out of range, which is refused anyway).
        const uint32_t bits_lost = (uint32_t)(b.val != 0) & (uint32_t)((a.val >> ((63u - b.val) & 63u)) != 0);
        diagnosed |= b_negative | (uint32_t)(b.val >= 64u) |
                     ((uint32_t)(op == FTOK_LSHIFT) & (uint32_t)!a.is_unsigned & ((uint32_t)((int64_t)a.val < 0) | bits_lost));
    }
    if (diagnosed != 0)
    {
        fast_pp_bail(pp, "pp constant expression the full pipeline diagnoses");
        return;
    }
    switch (op)
    {
        // (The comparisons and the right shift select their signed and unsigned results without a branch.)
        case FTOK_LOR:    r.val = (uint64_t)((a.val | b.val) != 0); r.is_unsigned = false; break;
        case FTOK_LAND:   r.val = (uint64_t)((uint32_t)(a.val != 0) & (uint32_t)(b.val != 0)); r.is_unsigned = false; break;
        case FTOK_PIPE:   r.val = a.val | b.val; break;
        case FTOK_CARET:  r.val = a.val ^ b.val; break;
        case FTOK_AMP:    r.val = a.val & b.val; break;
        case FTOK_EQ:     r.val = (uint64_t)(a.val == b.val); r.is_unsigned = false; break;
        case FTOK_NE:     r.val = (uint64_t)(a.val != b.val); r.is_unsigned = false; break;
        case FTOK_LT:     r.val = (uint64_t)(((uint32_t)u & (uint32_t)(a.val < b.val)) | ((uint32_t)!u & (uint32_t)((int64_t)a.val < (int64_t)b.val))); r.is_unsigned = false; break;
        case FTOK_LE:     r.val = (uint64_t)(((uint32_t)u & (uint32_t)(a.val <= b.val)) | ((uint32_t)!u & (uint32_t)((int64_t)a.val <= (int64_t)b.val))); r.is_unsigned = false; break;
        case FTOK_GT:     r.val = (uint64_t)(((uint32_t)u & (uint32_t)(a.val > b.val)) | ((uint32_t)!u & (uint32_t)((int64_t)a.val > (int64_t)b.val))); r.is_unsigned = false; break;
        case FTOK_GE:     r.val = (uint64_t)(((uint32_t)u & (uint32_t)(a.val >= b.val)) | ((uint32_t)!u & (uint32_t)((int64_t)a.val >= (int64_t)b.val))); r.is_unsigned = false; break;
        case FTOK_LSHIFT: r.val = a.val << (b.val & 63u); r.is_unsigned = a.is_unsigned; break;
        case FTOK_RSHIFT:
        {
            const uint64_t logical_shift = a.val >> (b.val & 63u);
            const uint64_t arithmetic_shift = (uint64_t)((int64_t)a.val >> (b.val & 63u));
            r.val = arithmetic_shift ^ ((arithmetic_shift ^ logical_shift) & (UINT64_C(0) - (uint64_t)a.is_unsigned));
            r.is_unsigned = a.is_unsigned;
        } break;
        case FTOK_PLUS:   r.val = a.val + b.val; break;
        case FTOK_MINUS:  r.val = a.val - b.val; break;
        case FTOK_STAR:   r.val = a.val * b.val; break;
        case FTOK_SLASH:
            if (b.val == 0) { fast_pp_bail(pp, "pp div by zero"); }
            else { r.val = u ? (a.val / b.val) : (uint64_t)((int64_t)a.val / (int64_t)b.val); }
            break;
        case FTOK_PERCENT:
            if (b.val == 0) { fast_pp_bail(pp, "pp mod by zero"); }
            else { r.val = u ? (a.val % b.val) : (uint64_t)((int64_t)a.val % (int64_t)b.val); }
            break;
        default:
            fast_pp_bail(pp, "pp unknown op");
            break;
    }
    vals[(*vsp)++] = r;
}

static bool fast_pp_eval_if_expr(FastPP* pp, const FastTok* toks, uint32_t count)
{
    FastPPVal vals[128];
    uint16_t ops[128];
    uint32_t vsp = 0;
    uint32_t osp = 0;
    bool expect_operand = true;
    uint32_t skip_depth = 0; // non-zero when short-circuiting inactive RHS of &&, ||, ?:

    for (uint32_t i = 0; i < count && !pp->bailout; i += 1)
    {
        const FastTok t = toks[i];
        if (expect_operand)
        {
            if (t.kind == FTOK_LPAREN)
            {
                if (osp < 128u) { ops[osp++] = BUSTER_FPP_OP_LPAREN; }
                else { fast_pp_bail(pp, "pp op stack"); }
            }
            else if (t.kind == FTOK_PLUS)  { if (osp < 128u) { ops[osp++] = BUSTER_FPP_OP_UNARY_PLUS; } }
            else if (t.kind == FTOK_MINUS) { if (osp < 128u) { ops[osp++] = BUSTER_FPP_OP_UNARY_MINUS; } }
            else if (t.kind == FTOK_TILDE) { if (osp < 128u) { ops[osp++] = BUSTER_FPP_OP_UNARY_TILDE; } }
            else if (t.kind == FTOK_BANG)  { if (osp < 128u) { ops[osp++] = BUSTER_FPP_OP_UNARY_BANG; } }
            else if (t.kind == FTOK_INT_LIT)
            {
                const uint64_t v = fast_tok_int_val(pp, t);
                const bool u = (t.flags & BUSTER_FTOK_UNSIGNED) != 0 || ((t.flags & BUSTER_FTOK_HEX) != 0 && v > (uint64_t)INT64_MAX);
                if (vsp < 128u) { vals[vsp++] = (FastPPVal){ .val = v, .is_unsigned = u }; }
                expect_operand = false;
            }
            else if (t.kind == FTOK_CHAR_LIT)
            {
                if (vsp < 128u) { vals[vsp++] = (FastPPVal){ .val = (uint64_t)(int64_t)(int32_t)t.data, .is_unsigned = false }; }
                expect_operand = false;
            }
            else if (t.kind == FTOK_IDENT || (t.kind >= 64u && t.kind < 126u))
            {
                // Unexpanded identifier in #if evaluates to 0 (true -> 1 in C23)
                const uint64_t v = (pp->c23 && strcmp(pp->idents.strings + pp->idents.entries[t.data].str_offset, "true") == 0) ? 1u : 0u;
                if (vsp < 128u) { vals[vsp++] = (FastPPVal){ .val = v, .is_unsigned = false }; }
                expect_operand = false;
            }
            else
            {
                fast_pp_bail(pp, "pp unexpected operand");
            }
        }
        else
        {
            if (t.kind == FTOK_RPAREN)
            {
                while (osp > 0 && ops[osp - 1u] != BUSTER_FPP_OP_LPAREN)
                {
                    fast_pp_apply_op(pp, ops[--osp], vals, &vsp);
                }
                if (osp == 0) { fast_pp_bail(pp, "pp unmatched )"); break; }
                osp -= 1u;
            }
            else if (t.kind == FTOK_COLON)
            {
                while (osp > 0 && ops[osp - 1u] != FTOK_QUESTION && ops[osp - 1u] != BUSTER_FPP_OP_LPAREN)
                {
                    fast_pp_apply_op(pp, ops[--osp], vals, &vsp);
                }
                if (osp == 0 || ops[osp - 1u] != FTOK_QUESTION) { fast_pp_bail(pp, "pp unmatched :"); break; }
                ops[osp - 1u] = BUSTER_FPP_OP_TERNARY;
                expect_operand = true;
            }
            else if (t.kind == FTOK_COMMA)
            {
                while (osp > 0 && ops[osp - 1u] != BUSTER_FPP_OP_LPAREN)
                {
                    fast_pp_apply_op(pp, ops[--osp], vals, &vsp);
                }
                if (vsp > 0) { vsp -= 1u; }
                expect_operand = true;
            }
            else
            {
                const uint8_t prec = fast_pp_prec(t.kind);
                if (prec == 0)
                {
                    fast_pp_bail(pp, "pp unexpected operator");
                    break;
                }
                while (osp > 0 && ops[osp - 1u] != BUSTER_FPP_OP_LPAREN)
                {
                    const uint16_t top = ops[osp - 1u];
                    const uint8_t tprec = (top >= BUSTER_FPP_OP_UNARY_PLUS && top <= BUSTER_FPP_OP_UNARY_BANG) ? 12u :
                                          top == BUSTER_FPP_OP_TERNARY ? 1u : fast_pp_prec((uint8_t)top);
                    const bool right_assoc = (t.kind == FTOK_QUESTION);
                    if (tprec > prec || (tprec == prec && !right_assoc))
                    {
                        fast_pp_apply_op(pp, ops[--osp], vals, &vsp);
                    }
                    else
                    {
                        break;
                    }
                }
                if (osp < 128u) { ops[osp++] = t.kind; }
                expect_operand = true;
            }
        }
    }
    (void)skip_depth;
    while (osp > 0 && !pp->bailout)
    {
        if (ops[osp - 1u] == BUSTER_FPP_OP_LPAREN || ops[osp - 1u] == FTOK_QUESTION)
        {
            fast_pp_bail(pp, "pp unclosed ( or ?");
            break;
        }
        fast_pp_apply_op(pp, ops[--osp], vals, &vsp);
    }
    if (vsp != 1u && !pp->bailout)
    {
        fast_pp_bail(pp, "pp bad expr result");
    }
    return !pp->bailout && vsp == 1u && vals[0].val != 0;
}

// ---------------------------------------------------------------------------------------------------------------------
// Directive handling

// The rest of a directive's line, lexed as clang lexes it (#3603): a comment may go on past the line's end, and a
// literal holds no comment. A literal that the line's end cuts leaves the direct path, as clang warns of it, and so
// does a raw string literal (#3600). fast_pp_skip_to_eol's out-of-line part: its registers are saved only here.
static __attribute__((noinline)) void fast_pp_skip_rest_of_line(FastPP* pp, FastIncludeFile* f)
{
    const uint8_t* p = f->ptr;
    const uint8_t* const end = f->end;
    uint32_t line = f->line;
    while (p < end)
    {
        if (*p == '\n')
        {
            p += 1;
            line += 1u;
            break;
        }
        if (*p == '\\' && p + 1 < end && (p[1] == '\n' || (p[1] == '\r' && p + 2 < end && p[2] == '\n')))
        {
            p += p[1] == '\r' ? 3 : 2;
            line += 1u;
            continue;
        }
        // #3577: what this passes unread (an #elif's operands after a taken group, a pragma nothing acts on) the full
        // pipeline's lexer reads: a UCN's start leaves.
        if (*p == '\\')
        {
            fast_pp_stray_backslash(pp, p, end, "universal character name in a directive's line");
        }
        if (*p == '/' && p + 1 < end && p[1] == '*')
        {
            const uint8_t* next = fast_skip_block_comment(p + 2, end, &line);
            p = next != NULL ? next : end;
            continue;
        }
        if (*p == '/' && p + 1 < end && p[1] == '/')
        {
            const uint8_t* const comment = p + 2;
            uint32_t comment_lines = 0;
            p = fast_skip_line_comment(comment, end, &comment_lines);
            line += comment_lines;
            if (__builtin_expect(p < end && fast_line_comment_blank_splice(comment, p), 0))
            {
                fast_pp_bail(pp, "line comment spliced with blanks");
            }
            continue;
        }
        if (*p == '"' || *p == '\'')
        {
            const uint8_t quote = *p;
            bool closed = !(pp->raw_strings != 0 && quote == '"' && fast_raw_string_before(f->base, p, pp->raw_strings));
            p += 1;
            while (closed && p < end && *p != quote && *p != '\n')
            {
                if (*p == '\\' && p + 1 < end)
                {
                    line += p[1] == '\n' ? 1u : 0u;
                    p += 2;
                }
                else
                {
                    p += 1;
                }
            }
            closed = closed && p < end && *p == quote;
            if (!closed)
            {
                fast_pp_bail(pp, "a literal on a directive's line that the direct path doesn't take");
                p = end;
            }
            else
            {
                p += 1;
            }
            continue;
        }
        p += 1;
    }
    f->ptr = p;
    f->line = line;
    f->at_bol = true;
}

// A macro definition's text after its name, as C compares two definitions (#3577): line splices removed, each run of
// blanks and comments one space, literals as written, no space at either end, and in a function-like macro's parameter
// list none at all, nor one between the list and the replacement. UINT32_MAX if it doesn't fit `cap` bytes.
static __attribute__((cold, noinline)) uint32_t fast_pp_definition_normalize(const uint8_t* p, const uint8_t* end, bool is_func, uint8_t* out, uint32_t cap)
{
    uint32_t n = 0;
    bool space = false;      // a blank is pending
    uint32_t params = is_func ? 1u : 0u; // 1 inside the parameter list, 2 just after it
    uint8_t quote = 0;
    bool ok = true;
    while (p < end && ok)
    {
        const uint8_t c = *p;
        if (c == '\\' && p + 1 < end && (p[1] == '\n' || (p[1] == '\r' && p + 2 < end && p[2] == '\n')))
        {
            p += p[1] == '\r' ? 3 : 2;
            continue;
        }
        if (quote == 0 && c == '/' && p + 1 < end && (p[1] == '*' || p[1] == '/'))
        {
            uint32_t ignored = 0;
            const uint8_t* next = p[1] == '*' ? fast_skip_block_comment(p + 2, end, &ignored) : end;
            p = next != NULL ? next : end;
            space = true;
            continue;
        }
        if (quote == 0 && (fast_char_class[c] & 8u) != 0)
        {
            p += 1;
            space = true;
            continue;
        }
        // A pending blank is kept between two tokens of the replacement list, never in or right after the parameters.
        if (space && n != 0 && params == 0)
        {
            ok = n < cap;
            out[n < cap ? n : 0] = ' ';
            n += 1u;
        }
        space = false;
        if (quote != 0)
        {
            // A literal's bytes as written: an escaped character is copied with its backslash.
            if (c == '\\' && p + 1 < end)
            {
                ok = n + 1u < cap;
                out[n < cap ? n : 0] = c;
                out[n + 1u < cap ? n + 1u : 0] = p[1];
                n += 2u;
                p += 2;
                continue;
            }
            quote = c == quote ? 0 : quote;
        }
        else if (c == '"' || c == '\'')
        {
            quote = c;
        }
        params = params == 1u && quote == 0 && c == ')' ? 2u : params == 2u ? 0u : params;
        ok = ok && n < cap;
        out[n < cap ? n : 0] = c;
        n += 1u;
        p += 1;
    }
    return ok ? n : UINT32_MAX;
}

// Whether a redefinition is the macro's definition again (#3577): of the same kind and the same text as C compares it;
// any other is the full pipeline's warning ("macro redefined"). A text that doesn't fit the buffers counts as another.
static __attribute__((cold, noinline)) bool fast_pp_same_definition(const FastMacro* old, const FastMacroText* old_text, bool is_func, const uint8_t* text, uint32_t text_length)
{
    uint8_t a[2048];
    uint8_t b[2048];
    const uint32_t na = fast_pp_definition_normalize(old_text->text, old_text->text + old_text->length, old->is_func != 0, a, sizeof(a));
    const uint32_t nb = fast_pp_definition_normalize(text, text + text_length, is_func, b, sizeof(b));
    return (old->is_func != 0) == is_func && na != UINT32_MAX && na == nb && memcmp(a, b, na) == 0;
}

// Whether a pragma's first name is one the full pipeline knows (#3577; c_check_ignored_pragma.c's rules, the clang and
// STDC namespaces, omp, align, options and comment): it acts on such a pragma or reports it, where it ignores an
// unknown one.
static bool fast_pp_pragma_known(const char* name)
{
    static const char* const known[] = {
        "clang", "STDC", "pack", "unroll", "nounroll", "unroll_and_jam", "nounroll_and_jam", "message", "push_macro", "pop_macro",
        "redefine_extname", "weak", "ms_struct", "float_control", "acc", "omp", "align", "options", "comment",
    };
    bool found = false;
    for (uint32_t i = 0; !found && i < sizeof(known) / sizeof(known[0]); i += 1)
    {
        found = strcmp(name, known[i]) == 0;
    }
    return found;
}

// The rest of a directive's line once its operands are read (#3577): only blanks and comments may be left, or the full
// pipeline warns (-Wextra-tokens), and a comment left open is its error. It skips the line as fast_pp_skip_to_eol does,
// with the same branches: what isn't a blank is noted without one.
static void fast_pp_finish_directive(FastPP* pp, FastIncludeFile* f)
{
    const uint8_t* p = f->ptr;
    const uint8_t* const end = f->end;
    uint32_t line = f->line;
    uint32_t extra = 0;
    uint32_t line_comment = 0;
    const uint8_t* comment = p;
    // Most directives end where their operands do, at the newline: fast_pp_skip_to_eol's test, ahead of the walk.
    const uint32_t ended = (uint32_t)(p < end) && *p == '\n';
    if (__builtin_expect(ended != 0, 1))
    {
        p += 1;
        line += 1u;
    }
    while (ended == 0 && p < end)
    {
        if (*p == '\n')
        {
            // (A line comment that a backslash and blanks carry on by the full pipeline's reading leaves, as in text.)
            if (__builtin_expect(line_comment != 0 && fast_line_comment_blank_splice(comment, p), 0))
            {
                fast_pp_bail(pp, "line comment spliced with blanks");
            }
            p += 1;
            line += 1u;
            break;
        }
        if (*p == '\\' && p + 1 < end && (p[1] == '\n' || (p[1] == '\r' && p + 2 < end && p[2] == '\n')))
        {
            p += p[1] == '\r' ? 3 : 2;
            line += 1u;
            continue;
        }
        if (*p == '/')
        {
            const uint8_t next_byte = p + 1 < end ? p[1] : 0u;
            if (next_byte == '*' && line_comment == 0)
            {
                const uint8_t* next = fast_skip_block_comment(p + 2, end, &line);
                if (next == NULL)
                {
                    fast_pp_bail(pp, "unterminated comment");
                }
                p = next != NULL ? next : end;
                continue;
            }
            comment = line_comment == 0 && next_byte == '/' ? p : comment;
            line_comment |= (uint32_t)(next_byte == '/');
        }
        extra |= (uint32_t)((fast_char_class[*p] & 8u) == 0) & (line_comment ^ 1u);
        p += 1;
    }
    f->ptr = p;
    f->line = line;
    f->at_bol = true;
    if (extra != 0)
    {
        fast_pp_bail(pp, "extra tokens at the end of a directive");
    }
}

// Whether a name the predefines define is one the full pipeline takes for its own builtin (#3577): a __STDC macro or
// __FLT_EVAL_METHOD__, which no #define or #undef may change quietly.
static inline bool fast_pp_language_defined_name(const uint8_t* name, uint32_t length)
{
    return (length >= 6u && memcmp(name, "__STDC", 6) == 0) || (length == 19u && memcmp(name, "__FLT_EVAL_METHOD__", 19) == 0);
}

// What a plain occurrence of the name `id` in a file's text emits, written to the name's slot (FastNameSlot) from its
// keyword and its macro: at a #define, at an #undef, and where the language mode takes a keyword away.
//   - a one-token object-like macro (fast_mode 1): that token, pre-encoded; where it is a name, the occurrence checks
//     that the name is no macro's now (BUSTER_FSLOT_CHECK);
//   - an empty object-like macro (4): the name goes; a one-parameter identity macro (5): it goes where a '(' follows;
//   - any other macro, and a builtin one: the stream's own tokens stop, and fast_pp_window_macro makes what follows;
//   - `for` and `while` with no macro: their place in the text (#3667), which the window's names' loop fills in;
//   - any other name: its token, an identifier's or its keyword's, with its IdentId.
static void fast_pp_name_slot(FastPP* pp, uint32_t id)
{
    const FastIdentEntry* const entry = pp->idents.entries + id;
    FastNameSlot* const slot = fast_ident_slot(&pp->idents, id);
    const uint8_t base = entry->kw_kind != 0 ? entry->kw_kind : (uint8_t)FTOK_IDENT;
    uint8_t kind = base;
    uint32_t data = id;
    uint32_t placed = 0;
    uint8_t flags = 0;
    if (entry->macro_idx != 0)
    {
        const FastMacro* const m = pp->macros + entry->macro_idx;
        if (m->fast_mode == 1u)
        {
            kind = m->fast_kind;
            data = m->fast_data;
            flags = m->fast_kind == FTOK_IDENT ? BUSTER_FSLOT_CHECK : 0u;
        }
        else
        {
            flags = m->fast_mode == 4u ? BUSTER_FSLOT_DROP : m->fast_mode == 5u ? BUSTER_FSLOT_IDENTITY : BUSTER_FSLOT_STOP;
        }
    }
    else if (fast_ident_is_macro(&pp->idents, id))
    {
        flags = BUSTER_FSLOT_STOP;
    }
    else if (base == FTOK_KW_WHILE || base == FTOK_KW_FOR)
    {
        placed = UINT32_MAX;
        data = 0;
    }
    slot->data = data;
    slot->placed = placed;
    slot->kind = kind;
    slot->flags = flags;
    slot->base_kind = base;
}

static inline void fast_pp_bind_macro(FastPP* pp, uint32_t name_id, FastMacro macro)
{
    const uint32_t index = ++pp->macro_count;
    pp->macros[index] = macro;
    pp->idents.entries[name_id].macro_idx = index;
    fast_ident_set_macro_bit(&pp->idents, name_id, true);
    fast_pp_name_slot(pp, name_id);
}

// The rest of a directive's line. Most directives end where their tokens do, at the newline, and pay a test of it.
static inline void fast_pp_skip_to_eol(FastPP* pp, FastIncludeFile* f)
{
    const uint8_t* const p = f->ptr;
    if (__builtin_expect(p < f->end && *p == '\n', 1))
    {
        f->ptr = p + 1;
        f->line += 1u;
        f->at_bol = true;
    }
    else
    {
        fast_pp_skip_rest_of_line(pp, f);
    }
}

// An object-like macro's one-token body (no '#' or '##'), pre-encoded as the output's (kind, data), so that fast_pp_drain
// replaces the macro's name in place: its fast_mode, 1, or 0 where the token needs the general path (a floating
// literal, a prefixed string). The reader's definitions' and the plain ones' (fast_pp_plain_macro).
static inline uint8_t fast_pp_one_token_mode(FastPP* pp, FastTok bt, uint8_t* out_kind, uint32_t* out_data)
{
    uint8_t fmode = 0;
    uint8_t fkind = 0;
    uint32_t fdata = 0;
    if (bt.kind == FTOK_INT_LIT)
    {
        const uint8_t fl = bt.flags;
        if ((fl & (BUSTER_FTOK_UNSIGNED | BUSTER_FTOK_LONG | BUSTER_FTOK_LONGLONG | BUSTER_FTOK_IN_POOL)) == 0 && bt.data <= (uint32_t)INT32_MAX)
        {
            fmode = 1u; fkind = FTOK_INT_LIT; fdata = bt.data;
        }
        else
        {
            const uint64_t v = fast_tok_int_val(pp, bt);
            const bool u = (fl & BUSTER_FTOK_UNSIGNED) != 0;
            const bool is_l = (fl & (BUSTER_FTOK_LONG | BUSTER_FTOK_LONGLONG)) != 0;
            const bool is_hex = (fl & BUSTER_FTOK_HEX) != 0;
            if (!is_l && !u && v <= (uint64_t)INT32_MAX) { fmode = 1u; fkind = FTOK_INT_LIT; fdata = (uint32_t)v; }
            else if (!is_l && (u || is_hex) && v <= UINT32_MAX) { fmode = 1u; fkind = FTOK_INT_U32; fdata = (uint32_t)v; }
            else if (!u && v <= (uint64_t)INT64_MAX) { fmode = 1u; fkind = FTOK_INT_I64; fdata = (fl & BUSTER_FTOK_IN_POOL) != 0 ? bt.data : fast_pp_add_num(pp, v); }
            else { fmode = 1u; fkind = FTOK_INT_U64; fdata = (fl & BUSTER_FTOK_IN_POOL) != 0 ? bt.data : fast_pp_add_num(pp, v); }
        }
    }
    else if ((bt.kind >= 64u && bt.kind <= 121u) || (bt.kind >= 6u && bt.kind <= 51u) || bt.kind == FTOK_CHAR_LIT ||
             (bt.kind == FTOK_STR_LIT && bt.extra == 0))
    {
        fmode = 1u; fkind = bt.kind; fdata = bt.data;
    }
    else if (bt.kind == FTOK_IDENT)
    {
        // Safe if we verify !macro_bits[fdata] at expansion time!
        fmode = 1u; fkind = FTOK_IDENT; fdata = bt.data;
    }
    *out_kind = fkind;
    *out_data = fdata;
    return fmode;
}

// glibc's <ctype.h> (#3592): where __OPTIMIZE__ is defined, tolower and toupper (and tolower_l and toupper_l) expand to
// __tobody, a statement expression, which the direct path doesn't compile:
//     #define __tobody(c, f, a, args) (__extension__ ({ int __res; if (sizeof (c) > 1) { if (__builtin_constant_p (c))
//         { int __c = (c); __res = __c < -128 || __c > 255 ? __c : (a)[__c]; } else __res = f args; }
//         else __res = (a)[(int) (c)]; __res; }))
// That definition, token for token, takes the conditional expression it computes as its body, made of its own tokens:
//     ((int) (sizeof (c) > 1 ? (__builtin_constant_p (c) ? ((int) (c) < -128 || (int) (c) > 255 ? (int) (c)
//         : (a)[(int) (c)]) : f args) : (a)[(int) (c)]))
// Each arm is what its branch assigns to __res, and the whole is an int's value, as __res's is. Both conditions are
// constants, so the direct path compiles the arm they select and checks the others without code (#3592's dead arms): c
// is evaluated once, by that arm, as in glibc's, since sizeof's and __builtin_constant_p's operands are not evaluated.
// The constant arm names c four times, where c is a constant. A redefinition is still checked against the definition's
// text (macro_texts), and any other body keeps its tokens: a use of it leaves the direct path at its `({`.
#define BUSTER_FPP_TOBODY_TOKENS 80u
static const char* const buster_fpp_tobody_glibc[] = {
    "(", "__extension__", "(", "{", "int", "__res", ";",
    "if", "(", "sizeof", "(", "c", ")", ">", "1", ")",
    "{",
    "if", "(", "__builtin_constant_p", "(", "c", ")", ")",
    "{", "int", "__c", "=", "(", "c", ")", ";",
    "__res", "=", "__c", "<", "-", "128", "||", "__c", ">", "255", "?", "__c", ":", "(", "a", ")", "[", "__c", "]", ";",
    "}",
    "else", "__res", "=", "f", "args", ";",
    "}",
    "else", "__res", "=", "(", "a", ")", "[", "(", "int", ")", "(", "c", ")", "]", ";",
    "__res", ";", "}", ")", ")",
};
static const char* const buster_fpp_tobody_conditional[] = {
    "(", "(", "int", ")", "(",
    "sizeof", "(", "c", ")", ">", "1", "?",
    "(", "__builtin_constant_p", "(", "c", ")", "?",
    "(", "(", "int", ")", "(", "c", ")", "<", "-", "128", "||", "(", "int", ")", "(", "c", ")", ">", "255", "?",
    "(", "int", ")", "(", "c", ")", ":", "(", "a", ")", "[", "(", "int", ")", "(", "c", ")", "]", ")",
    ":", "f", "args", ")",
    ":", "(", "a", ")", "[", "(", "int", ")", "(", "c", ")", "]",
    ")", ")",
};
_Static_assert(sizeof(buster_fpp_tobody_glibc) / sizeof(buster_fpp_tobody_glibc[0]) == BUSTER_FPP_TOBODY_TOKENS, "glibc's __tobody body");
_Static_assert(sizeof(buster_fpp_tobody_conditional) / sizeof(buster_fpp_tobody_conditional[0]) <= BUSTER_FPP_TOBODY_TOKENS,
               "__tobody's conditional body fits where glibc's stood");

// A word of the bodies above that is a punctuator: its kind, or FTOK_EOF.
static uint8_t fast_pp_tobody_punctuator(const char* word)
{
    static const struct { char spelling[3]; uint8_t kind; } punctuators[] = {
        { "(", FTOK_LPAREN }, { ")", FTOK_RPAREN }, { "{", FTOK_LBRACE }, { "}", FTOK_RBRACE }, { "[", FTOK_LBRACKET },
        { "]", FTOK_RBRACKET }, { ";", FTOK_SEMI }, { "=", FTOK_ASSIGN }, { "<", FTOK_LT }, { ">", FTOK_GT },
        { "-", FTOK_MINUS }, { "||", FTOK_LOR }, { "?", FTOK_QUESTION }, { ":", FTOK_COLON },
    };
    uint8_t kind = FTOK_EOF;
    for (uint32_t i = 0; kind == FTOK_EOF && i < (uint32_t)(sizeof(punctuators) / sizeof(punctuators[0])); i += 1)
    {
        kind = strcmp(word, punctuators[i].spelling) == 0 ? punctuators[i].kind : FTOK_EOF;
    }
    return kind;
}

// A body word's parameter, c, f, a and args numbered from 1 as a body's tokens number them (extra), or 0.
static uint32_t fast_pp_tobody_parameter(const char* word)
{
    static const char* const names[] = { "c", "f", "a", "args" };
    uint32_t number = 0;
    for (uint32_t i = 0; number == 0 && i < 4u; i += 1)
    {
        number = strcmp(word, names[i]) == 0 ? i + 1u : 0u;
    }
    return number;
}

// The body of a macro named __tobody that is glibc's, token for token, made the conditional expression above in place;
// its new count, or body_count for any other. FOUR_PARAMETERS: a function-like macro's of four, not variadic. Read where
// a definition has 80 tokens (each <ctype.h> of a compile, once).
static __attribute__((cold, noinline)) uint32_t fast_pp_tobody_body(const FastPP* pp, uint32_t name_id, bool four_parameters, FastTok* body, uint32_t body_count)
{
    enum { conditional_count = sizeof(buster_fpp_tobody_conditional) / sizeof(buster_fpp_tobody_conditional[0]) };
    const FastIdentEntry* const name = pp->idents.entries + name_id;
    bool same = four_parameters && body_count == BUSTER_FPP_TOBODY_TOKENS && name->length == 8u && memcmp(pp->idents.strings + name->str_offset, "__tobody", 8) == 0;
    for (uint32_t i = 0; same && i < BUSTER_FPP_TOBODY_TOKENS; i += 1)
    {
        const char* const word = buster_fpp_tobody_glibc[i];
        const FastTok t = body[i];
        const bool named = t.kind == FTOK_IDENT || (t.kind >= 64u && t.kind < 126u);
        const uint32_t parameter = fast_pp_tobody_parameter(word);
        if (parameter != 0)
        {
            same = named && t.extra == parameter;
        }
        else if (word[0] >= '0' && word[0] <= '9')
        {
            const uint32_t suffixed = BUSTER_FTOK_UNSIGNED | BUSTER_FTOK_LONG | BUSTER_FTOK_LONGLONG | BUSTER_FTOK_HEX | BUSTER_FTOK_IN_POOL;
            same = t.kind == FTOK_INT_LIT && (t.flags & suffixed) == 0 && t.data == (uint32_t)strtoul(word, NULL, 10);
        }
        else if (word[0] == '_' || (word[0] >= 'a' && word[0] <= 'z'))
        {
            // A keyword's data is its name's IdentId, as an identifier's is.
            const FastIdentEntry* const e = named ? pp->idents.entries + t.data : NULL;
            same = e != NULL && t.extra == 0 && e->length == strlen(word) && memcmp(pp->idents.strings + e->str_offset, word, e->length) == 0;
        }
        else
        {
            same = t.kind == fast_pp_tobody_punctuator(word);
        }
    }
    // Each word of the conditional is glibc's token of the same word, the first it has.
    uint8_t from[conditional_count];
    for (uint32_t i = 0; same && i < (uint32_t)conditional_count; i += 1)
    {
        uint32_t j = 0;
        while (j < BUSTER_FPP_TOBODY_TOKENS && strcmp(buster_fpp_tobody_glibc[j], buster_fpp_tobody_conditional[i]) != 0)
        {
            j += 1u;
        }
        same = j < BUSTER_FPP_TOBODY_TOKENS;
        from[i] = (uint8_t)j;
    }
    uint32_t count = body_count;
    if (same)
    {
        FastTok glibc[BUSTER_FPP_TOBODY_TOKENS];
        memcpy(glibc, body, sizeof(glibc));
        for (uint32_t i = 0; i < (uint32_t)conditional_count; i += 1)
        {
            body[i] = glibc[from[i]];
        }
        count = (uint32_t)conditional_count;
    }
    return count;
}

// ---------------------------------------------------------------------------------------------------------------------
// A directive's line read where it stands (#3703): its name and the name it takes from the text's bytes, with no window.
// Most directive lines hold nothing else (#endif, #else, #ifdef X, #undef X, #include <x.h>: 6,204 of the 12,728
// directive lines of a sqlite3.c compile, each of which had a window of its own, lexed on whole 64-byte blocks), and a
// header is little else. A line in any other form is the token reader's (fast_pp_read_tok), as before: these read only
// what the reader would give the same token for.

// The directives' names of up to eight bytes, by a multiplicative hash of the name's bytes as a word (its top five bits:
// no two names share a slot; test-direct checks the table against the names the identifier table is seeded with).
#define BUSTER_FDIRECTIVE_MULTIPLIER UINT64_C(0x297a21d76bc78bf5)
typedef struct FastDirectiveName FastDirectiveName;
struct FastDirectiveName
{
    uint64_t key;            // the name's bytes, zero-padded
    uint32_t keyword;        // FPP_KW_*
};
static const FastDirectiveName fast_directive_names[32] = {
    [21] = { UINT64_C(0x6669), FPP_KW_IF },
    [26] = { UINT64_C(0x6665646669), FPP_KW_IFDEF },
    [12] = { UINT64_C(0x6665646e6669), FPP_KW_IFNDEF },
    [19] = { UINT64_C(0x66696c65), FPP_KW_ELIF },
    [2] = { UINT64_C(0x65736c65), FPP_KW_ELSE },
    [11] = { UINT64_C(0x6669646e65), FPP_KW_ENDIF },
    [8] = { UINT64_C(0x656e69666564), FPP_KW_DEFINE },
    [18] = { UINT64_C(0x6665646e75), FPP_KW_UNDEF },
    [28] = { UINT64_C(0x6564756c636e69), FPP_KW_INCLUDE },
    [3] = { UINT64_C(0x656e696c), FPP_KW_LINE },
    [16] = { UINT64_C(0x616d67617270), FPP_KW_PRAGMA },
    [7] = { UINT64_C(0x726f727265), FPP_KW_ERROR },
    [14] = { UINT64_C(0x676e696e726177), FPP_KW_WARNING },
    [13] = { UINT64_C(0x6465626d65), FPP_KW_EMBED },
    [6] = { UINT64_C(0x66656466696c65), FPP_KW_ELIFDEF },
    [22] = { UINT64_C(0x6665646e66696c65), FPP_KW_ELIFNDEF },
};

// How many of the sixteen bytes at `p` are an identifier's characters, from the first on (16 where all are).
static inline uint32_t fast_ident_run16(const uint8_t* p)
{
    const __m128i v = _mm_loadu_si128((const __m128i*)(const void*)p);
    const __m128i lower = _mm_or_si128(v, _mm_set1_epi8(0x20));
    const uint32_t alpha = (uint32_t)_mm_cmple_epu8_mask(_mm_sub_epi8(lower, _mm_set1_epi8('a')), _mm_set1_epi8('z' - 'a'));
    const uint32_t digit = (uint32_t)_mm_cmple_epu8_mask(_mm_sub_epi8(v, _mm_set1_epi8('0')), _mm_set1_epi8(9));
    const uint32_t extra = (uint32_t)(_mm_cmpeq_epi8_mask(v, _mm_set1_epi8('_')) | _mm_cmpeq_epi8_mask(v, _mm_set1_epi8('$')));
    return (uint32_t)_tzcnt_u32(~(alpha | digit | extra) | 0x10000u);
}

// The directive whose name stands at f's position, right after the line's '#' (FPP_KW_*), with the position moved past
// the name; or 0 with nothing moved, where the token reader has to read the name: blanks other than spaces and tabs
// before it, a comment or a line splice, a name of more than eight bytes or that is no directive's, a backslash right
// after it (which may splice it), or a place in the file's tail, whose bytes only fast_lex_one reads.
static inline uint32_t fast_pp_directive_keyword(FastIncludeFile* f)
{
    const uint8_t* p = f->ptr;
    const uint8_t* const limit = f->base + f->tail_at;
    uint32_t keyword = 0;
    while (p < limit && (*p == ' ' || *p == '\t'))
    {
        p += 1;
    }
    if (p < limit)
    {
        const uint32_t length = fast_ident_run16(p);
        uint64_t word;
        memcpy(&word, p, sizeof(word));
        const uint64_t key = _bzhi_u64(word, length * 8u);
        const FastDirectiveName* const name = fast_directive_names + ((key * BUSTER_FDIRECTIVE_MULTIPLIER) >> 59);
        if (length - 1u <= 7u && name->key == key && p[length] != '\\')
        {
            keyword = name->keyword;
            f->ptr = p + length;
            f->at_bol = false;
        }
    }
    return keyword;
}

// The name a directive takes at f's position (#ifdef's, #undef's, a #define's): the token fast_pp_read_tok gives for it,
// from the text's bytes where a name of up to 255 bytes stands there after spaces and tabs, with no quote or backslash
// right after it (a literal's prefix, a spliced name: fast_lex_one's), outside the file's tail. Any other token is the
// reader's.
static inline void fast_pp_directive_operand(FastPP* pp, FastIncludeFile* f, FastTok* out_tok)
{
    const uint8_t* p = f->ptr;
    const uint8_t* const limit = f->base + f->tail_at;
    bool taken = false;
    while (p < limit && (*p == ' ' || *p == '\t'))
    {
        p += 1;
    }
    if (p < limit && (fast_char_class[*p] & 2u) != 0)
    {
        uint32_t length = fast_ident_run16(p);
        if (length == 16u)
        {
            length = fast_scan_ident_len(p, f->end);
        }
        // (A name that runs to the file's last byte has no byte after it to look at.)
        const bool inside = length <= 255u && p + length < f->end;
        const uint8_t after = inside ? p[length] : (uint8_t)'\\';
        if (after != '\\' && after != '"' && after != '\'')
        {
            uint8_t kind = FTOK_IDENT;
            const uint32_t id = fast_ident_lookup(&pp->idents, p, length, &kind);
            if (__builtin_expect(id == 0, 0))
            {
                fast_pp_bail(pp, "ident table full");
                *out_tok = fast_tok_make(FTOK_EOF, 0, 0, 0);
                f->ptr = f->end;
            }
            else
            {
                *out_tok = fast_tok_make(kind, p != f->ptr ? BUSTER_FTOK_SPACE : 0u, 0, id);
                f->ptr = p + length;
            }
            f->at_bol = false;
            taken = true;
        }
    }
    if (!taken)
    {
        fast_pp_read_tok(pp, f, true, out_tok);
    }
}

// What the 64 bytes from a definition's name's end hold, where the line's body is nothing or one token in a plain form:
// the form (1 a number: its run of digits, letters and '.', and an exponent's sign; 2 a name; 3 a string literal with
// no prefix and no escape; 4 no token: blanks, then the line's end or a comment; 0 any other body), the blanks before
// the token, its length, and where the first byte after it that is no blank stands (64: none among these bytes).
typedef struct FastPlainBody FastPlainBody;
struct FastPlainBody
{
    uint32_t form;
    uint32_t lead;
    uint32_t length;
    uint32_t stop;
};

static inline FastPlainBody fast_pp_plain_body(const uint8_t* after_name)
{
    const __m512i v = _mm512_loadu_si512((const void*)after_name);
    const __m512i lower = _mm512_or_si512(v, _mm512_set1_epi8(0x20));
    const uint64_t newline = _mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('\n'));
    const uint64_t blank = (_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8(' ')) | _mm512_cmple_epu8_mask(_mm512_sub_epi8(v, _mm512_set1_epi8('\t')), _mm512_set1_epi8(4))) & ~newline;
    const uint64_t digit = _mm512_cmple_epu8_mask(_mm512_sub_epi8(v, _mm512_set1_epi8('0')), _mm512_set1_epi8(9));
    const uint64_t run = _mm512_cmple_epu8_mask(_mm512_sub_epi8(lower, _mm512_set1_epi8('a')), _mm512_set1_epi8('z' - 'a')) | digit |
                         _mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('_')) | _mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('$'));
    const uint32_t lead = (uint32_t)_tzcnt_u64(~blank);
    const uint64_t first = lead < 64u ? UINT64_C(1) << lead : 0u;
    const uint8_t* const s = after_name + lead;
    uint32_t form = 0;
    uint32_t length = 0;
    if ((first & digit) != 0)
    {
        // (With the sign after an 'e' or a 'p', an exponent's: fast_lex_number says where the number ends, and a number
        // that ends elsewhere is the reader's.)
        const uint64_t exponent = _mm512_cmpeq_epi8_mask(lower, _mm512_set1_epi8('e')) | _mm512_cmpeq_epi8_mask(lower, _mm512_set1_epi8('p'));
        const uint64_t sign = (_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('+')) | _mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('-'))) & (exponent << 1);
        const uint64_t number = (run | sign | _mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('.'))) >> lead;
        length = (uint32_t)_tzcnt_u64(~number);
        form = lead != 0 && lead + length < 64u ? 1u : 0u;
    }
    else if ((first & run) != 0)
    {
        length = (uint32_t)_tzcnt_u64(~(run >> lead));
        form = lead != 0 && lead + length < 64u ? 2u : 0u;
    }
    else if (lead < 64u && *s == '"')
    {
        const uint64_t stops = (_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('"')) | _mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('\\')) | newline) & ~(first | (first - 1u));
        const uint32_t close = (uint32_t)_tzcnt_u64(stops);
        length = close - lead + 1u;
        form = lead != 0 && close < 63u && after_name[close] == '"' ? 3u : 0u;
    }
    else if (lead < 64u && (*s == '\n' || *s == '/'))
    {
        form = 4u;
    }
    return (FastPlainBody){
        .form = form,
        .lead = lead,
        .length = length,
        .stop = form != 0 ? (uint32_t)_tzcnt_u64(~blank & ~_bzhi_u64(~UINT64_C(0), lead + length)) : 64u,
    };
}

// A plain body's token (forms 1 to 3) at `s`, by its own lexer (fast_lex_number, the names' lookup, fast_lex_string),
// without the blank before it, as the reader stores a body's first token. False where that lexer ends the token
// elsewhere, or the direct path leaves.
static inline bool fast_pp_plain_token(FastPP* pp, const uint8_t* s, const uint8_t* end, FastPlainBody body, FastTok* out_tok)
{
    FastTok tok = fast_tok_make(FTOK_EOF, 0, 0, 0);
    const uint8_t* token_end = s + body.length;
    if (body.form == 1u)
    {
        const FastLexed lexed = fast_lex_number(pp, s, end, 0);
        tok = lexed.tok;
        token_end = lexed.p;
    }
    else if (body.form == 2u)
    {
        uint8_t kind = FTOK_IDENT;
        const uint32_t id = fast_ident_lookup(&pp->idents, s, body.length, &kind);
        tok = fast_tok_make(kind, 0, 0, id);
        // A full table leaves here, as it does the reader; __VA_OPT__ outside a variadic macro is the full pipeline's
        // error, which the reader reports (#3577).
        if (__builtin_expect(id == 0, 0))
        {
            fast_pp_bail(pp, "ident table full");
        }
        token_end = kind == FTOK_IDENT && id == pp->idents.va_opt_id ? NULL : token_end;
    }
    else if (body.form == 3u)
    {
        const FastLexed lexed = fast_lex_string(pp, s, end, 0, 0);
        tok = lexed.tok;
        token_end = lexed.p;
    }
    *out_tok = tok;
    return token_end == s + body.length && !pp->bailout;
}

// The macro of a plain body, its token (`tok`, forms 1 to 3) stored: what fast_pp_handle_define makes of such a line.
static inline FastMacro fast_pp_plain_macro(FastPP* pp, FastPlainBody body, FastTok tok)
{
    const uint32_t body_start = pp->macro_tok_count;
    uint8_t fkind = 0;
    uint32_t fdata = 0;
    uint8_t fmode = 4u;
    if (body.form != 4u)
    {
        pp->macro_toks[body_start] = tok;
        pp->macro_tok_count = body_start + 1u;
        fmode = fast_pp_one_token_mode(pp, tok, &fkind, &fdata);
    }
    return (FastMacro){
        .body_start = body_start,
        .body_count = body.form != 4u ? 1u : 0u,
        .fast_data = fdata,
        .active = 1u,
        .fast_mode = fmode,
        .fast_kind = fkind,
        .plain_start = pp->macro_param_count,
    };
}

// An object-like macro's definition whose line, after the name at f's position, holds nothing or one token in a plain
// form (fast_pp_plain_body), defined here as fast_pp_handle_define defines it, without a window and the reader: the
// token after blanks and before blanks and comments up to the line's end, or blanks and comments alone. 3,814 of the
// 5,157 definitions a sqlite3.c compile reads this way are such lines (#3703).
// False, with nothing defined and nothing lexed, where the line is the reader's: any other body, a function-like
// macro, a line splice, a line that goes on past the scan's words or into the file's tail.
static bool fast_pp_define_plain(FastPP* pp, FastIncludeFile* f, uint32_t name_id, bool language_defined)
{
    const uint8_t* const text = f->base;
    const uint8_t* const after_name = f->ptr;
    const uint64_t at = (uint64_t)(after_name - text);
    bool defined = false;
    if (at < f->tail_at)
    {
        const FastPlainBody body = fast_pp_plain_body(after_name);
        uint64_t line_end = 0;
        uint32_t newlines = 0;
        // The line's end: the newline that blanks alone lead to from the token, among the body's 64 bytes; any other
        // line (a comment after the token, a longer run of blanks) by the scan's words.
        bool ended = false;
        // (A body's token needs the room the reader asks for.)
        if (body.form != 0 && (body.form == 4u || pp->macro_tok_cap - pp->macro_tok_count > 16u) && !pp->bailout)
        {
            if (body.stop < 64u && after_name[body.stop] == '\n' && at + body.stop < f->tail_at)
            {
                line_end = at + body.stop;
                ended = true;
            }
            else
            {
                const FastScan* const scan = fast_pp_scan_at(pp, f, at, false);
                const uint64_t scanned = (uint64_t)scan->end_block * 64u;
                const uint64_t limit = scanned < f->tail_at ? scanned : f->tail_at;
                ended = !pp->bailout && fast_scan_blank_line(scan, text, at + body.lead + body.length, limit, &line_end, &newlines);
            }
        }
        if (ended)
        {
            FastTok tok = fast_tok_make(FTOK_EOF, 0, 0, 0);
            if (body.form == 4u || fast_pp_plain_token(pp, after_name + body.lead, f->end, body, &tok))
            {
                FastMacro macro = fast_pp_plain_macro(pp, body, tok);
                macro.language_defined = language_defined ? 1u : 0u;
                macro.predefined = pp->in_predefines ? 1u : 0u;
                fast_pp_bind_macro(pp, name_id, macro);
                // #3577: the text after the name, to the line's end, which a redefinition compares.
                pp->macro_texts[pp->macro_count] = (FastMacroText){ .text = after_name, .length = (uint32_t)(line_end - at), .name = name_id };
                f->line += newlines + 1u;
                f->ptr = text + line_end + 1u;
                f->at_bol = true;
                defined = true;
            }
            // (A bailout stops the compile where it stands.)
            defined = defined || pp->bailout;
        }
    }
    return defined;
}

// A definition's line after its name, read by f's reader: a function-like macro's parameters (`is_func`: the '(' at
// f's position) and the body's tokens, into macro_toks, each parameter's name in the body marked with its number, and
// the line passed. False where the direct path leaves at the definition: what the full pipeline diagnoses there (#3577),
// or a table that is full.
static bool fast_pp_define_read(FastPP* pp, FastIncludeFile* f, bool is_func, FastDefinition* out)
{
    uint32_t params[BUSTER_FPP_MAX_PARAMS];
    uint16_t param_count = 0;
    bool is_variadic = false;
    uint32_t vararg_name = 0;

    // The rest of the line, read in bulk where it stands (fast_pp_read_line): a function-like macro's parameters up to
    // their ')', then the body, which moves to the start.
    const uint32_t body_start = pp->macro_tok_count;
    FastTok* const body = pp->macro_toks + body_start;
    const uint32_t room = pp->macro_tok_cap - body_start > 16u ? pp->macro_tok_cap - body_start - 16u : 0u;
    f->ptr += is_func ? 1 : 0;
    const uint32_t line_count = fast_pp_read_line(pp, f, body, room);
    if (line_count > room)
    {
        fast_pp_bail(pp, "macro_toks overflow");
        return false;
    }
    // #3577: the definition's text ends at the line's end, where the bulk read stops (a redefinition's check).
    const uint8_t* const text_end = f->ptr;
    uint32_t at = 0;
    if (is_func)
    {
        // #3577: names separated by commas, the last of them or `...` alone variadic, and no name twice or
        // __VA_ARGS__ (a 64-bit filter of the names; the list is read again only where two share a bit); anything else
        // is the full pipeline's error.
        const FastTok none = fast_tok_make(FTOK_EOF, 0, 0, 0);
        FastTok pt = at < line_count ? body[at++] : none;
        uint64_t param_filter = 0;
        uint32_t param_collision = 0;
        bool need_param = false;
        while ((pt.kind != FTOK_RPAREN || need_param) && pt.kind != FTOK_EOF && !pp->bailout)
        {
            if (pt.kind == FTOK_ELLIPSIS)
            {
                is_variadic = true;
                pt = at < line_count ? body[at++] : none;
                break;
            }
            if (pt.kind == FTOK_IDENT || (pt.kind >= 64u && pt.kind < 126u))
            {
                const uint32_t pid = pt.data;
                const uint64_t bit = UINT64_C(1) << (pid & 63u);
                param_collision |= (uint32_t)((param_filter & bit) != 0) | (uint32_t)(pp->idents.entries[pid].pp_kw == FPP_KW_VA_ARGS);
                param_filter |= bit;
                pt = at < line_count ? body[at++] : none;
                if (pt.kind == FTOK_ELLIPSIS)
                {
                    is_variadic = true;
                    vararg_name = pid;
                    pt = at < line_count ? body[at++] : none;
                    break;
                }
                if (param_count < BUSTER_FPP_MAX_PARAMS)
                {
                    params[param_count++] = pid;
                }
                else
                {
                    fast_pp_bail(pp, "too many macro params");
                }
                need_param = pt.kind == FTOK_COMMA;
                if (pt.kind == FTOK_COMMA)
                {
                    pt = at < line_count ? body[at++] : none;
                }
                else if (pt.kind != FTOK_RPAREN)
                {
                    fast_pp_bail(pp, "expected a comma in macro parameters");
                }
            }
            else
            {
                fast_pp_bail(pp, "bad macro param");
                break;
            }
        }
        if (pt.kind != FTOK_RPAREN)
        {
            fast_pp_bail(pp, "unterminated macro params");
            return false;
        }
        if (param_collision != 0)
        {
            for (uint32_t i = 0; i < param_count; i += 1)
            {
                for (uint32_t j = 0; j < i; j += 1)
                {
                    if (params[i] == params[j]) { fast_pp_bail(pp, "duplicate macro parameter"); }
                }
                if (params[i] == vararg_name || pp->idents.entries[params[i]].pp_kw == FPP_KW_VA_ARGS)
                {
                    fast_pp_bail(pp, "duplicate macro parameter");
                }
            }
            if (vararg_name != 0 && pp->idents.entries[vararg_name].pp_kw == FPP_KW_VA_ARGS)
            {
                fast_pp_bail(pp, "__VA_ARGS__ as a parameter");
            }
        }
        // (A list that ends in a comma reaches its ')' refused.)
        if (pp->bailout)
        {
            return false;
        }
        memmove(body, body + at, (size_t)(line_count - at) * sizeof(FastTok));
    }
    uint32_t body_count = line_count - at;
    bool has_ops = false;
    // #3577: an object-like macro's body that starts with no blank after the name (C99's warning), one that starts with
    // ##, and __VA_OPT__ in any but a variadic macro's (which leaves below): the full pipeline's.
    uint32_t body_bad = 0;
    const uint32_t va_opt_id = pp->idents.va_opt_id;
    // The first token without the space before it, written again whole: the loop below loads its kind and flags as one
    // word, which a one-byte store of the flags alone doesn't forward to (#3577: 0.4 M cycles a compile of sqlite3.c on
    // the 9700X; writing every token again whole measured 0.04 ms slower on its 5,757 defines, #3584). The empty asm
    // keeps Clang from narrowing the store back to the flags' byte.
    if (body_count != 0)
    {
        uint64_t first;
        memcpy(&first, body, sizeof(first));
        __asm__("" : "+r"(first));
        const uint32_t first_kind = (uint32_t)(first & 0xffu);
        const uint32_t first_flags = (uint32_t)((first >> 8) & 0xffu);
        body_bad = ((uint32_t)!is_func & (uint32_t)((first_flags & BUSTER_FTOK_SPACE) == 0)) | (uint32_t)(first_kind == FTOK_HASHHASH);
        first &= ~((uint64_t)(BUSTER_FTOK_SPACE | BUSTER_FTOK_BOL) << 8);
        memcpy(body, &first, sizeof(first));
    }
    for (uint32_t i = 0; i < body_count; i += 1)
    {
        const FastTok bt = body[i];
        has_ops = has_ops || bt.kind == FTOK_HASH || bt.kind == FTOK_HASHHASH;
        body_bad |= (uint32_t)(bt.kind == FTOK_IDENT) & (uint32_t)(bt.data == va_opt_id);
        // #3577: a macro's `(` says it is one (its data 1; the file's are 0), for -Wparentheses-equality, which a
        // macro's grouping quiets.
        if (bt.kind == FTOK_LPAREN)
        {
            body[i] = fast_tok_make(FTOK_LPAREN, bt.flags, bt.extra, 1u);
        }
        if (is_func && (bt.kind == FTOK_IDENT || (bt.kind >= 64u && bt.kind < 126u)))
        {
            uint16_t extra = 0;
            if (is_variadic && (pp->idents.entries[bt.data].pp_kw == FPP_KW_VA_ARGS ||
                                (vararg_name != 0 && bt.data == vararg_name)))
            {
                extra = (uint16_t)(param_count + 1u);
            }
            else if (is_variadic && pp->idents.entries[bt.data].pp_kw == FPP_KW_VA_OPT)
            {
                fast_pp_bail(pp, "__VA_OPT__");
                return false;
            }
            else
            {
                for (uint16_t k = 0; k < param_count; k += 1)
                {
                    if (params[k] == bt.data)
                    {
                        extra = (uint16_t)(k + 1u);
                        break;
                    }
                }
            }
            body[i] = fast_tok_make(bt.kind, bt.flags, extra, bt.data);
        }
    }
    pp->macro_tok_count = body_start + body_count;
    fast_pp_skip_to_eol(pp, f);
    // #3577: '#' before anything but a parameter in a function-like macro, '##' at the end, and __VA_ARGS__ in a macro
    // whose variadic parameter has a name: the full pipeline's errors, looked for only in a body with '#' or '##' or in a
    // named variadic macro's (the loop above has marked the parameters).
    if (has_ops || vararg_name != 0)
    {
        uint32_t after_hash = 0;
        for (uint32_t i = 0; i < body_count; i += 1)
        {
            const FastTok bt = body[i];
            const uint32_t is_name = (uint32_t)(bt.kind == FTOK_IDENT) | ((uint32_t)(bt.kind >= 64u) & (uint32_t)(bt.kind < 126u));
            const uint32_t parameter = is_name & (uint32_t)is_func & (uint32_t)(bt.extra != 0);
            body_bad |= after_hash & (parameter ^ 1u);
            body_bad |= (uint32_t)(vararg_name != 0 && is_name != 0 && pp->idents.entries[bt.data].pp_kw == FPP_KW_VA_ARGS);
            after_hash = (uint32_t)is_func & (uint32_t)(bt.kind == FTOK_HASH);
        }
        body_bad |= after_hash | (uint32_t)(body_count != 0 && body[body_count - 1u].kind == FTOK_HASHHASH);
    }
    if (body_bad != 0)
    {
        fast_pp_bail(pp, "macro definition the full pipeline diagnoses");
        return false;
    }
    *out = (FastDefinition){
        .text_end = text_end,
        .body_start = body_start,
        .body_count = body_count,
        .param_count = param_count,
        .is_variadic = is_variadic,
        .has_ops = has_ops,
    };
    return true;
}

// The macro a definition's line makes, from what its reader gave (fast_pp_define_read): glibc's __tobody's body made
// the expression it computes, the parameters the body names for the substitution's walk, and the fast mode its body
// allows. `own_index` is the macro's place in the table.
static FastMacro fast_pp_define_macro(FastPP* pp, uint32_t name_id, uint32_t own_index, bool is_func, FastDefinition definition)
{
    const uint32_t body_start = definition.body_start;
    FastTok* const body = pp->macro_toks + body_start;
    uint32_t body_count = definition.body_count;
    const uint16_t param_count = definition.param_count;
    const bool is_variadic = definition.is_variadic;
    const bool has_ops = definition.has_ops;
    // glibc's __tobody (#3592) is looked at where a body has as many tokens as its: one test a definition.
    if (__builtin_expect(body_count == BUSTER_FPP_TOBODY_TOKENS, 0))
    {
        body_count = fast_pp_tobody_body(pp, name_id, is_func && !is_variadic && param_count == 4u, body, body_count);
        pp->macro_tok_count = body_start + body_count;
    }

    // The parameters the body names plainly, by the walk fast_pp_run_calls's substitution makes: '#' and a parameter,
    // and '##' and the token after it, are taken together, and a parameter before '##' takes its argument as written.
    const uint32_t plain_start = pp->macro_param_count;
    uint32_t plain_count = 0;
    uint64_t named[2] = { 0, 0 };
    uint32_t walk = 0;
    while (is_func && walk < body_count)
    {
        const FastTok bt = body[walk];
        const bool has_next = walk + 1u < body_count;
        const bool next_param = has_next && (body[walk + 1u].kind == FTOK_IDENT || body[walk + 1u].kind >= 64u) && body[walk + 1u].extra != 0;
        const bool param = (bt.kind == FTOK_IDENT || bt.kind >= 64u) && bt.extra != 0;
        if ((bt.kind == FTOK_HASH && next_param) || (bt.kind == FTOK_HASHHASH && has_next))
        {
            walk += 2u;
        }
        else
        {
            const uint32_t pidx = param ? (uint32_t)bt.extra - 1u : 0u;
            if (param && !(has_next && body[walk + 1u].kind == FTOK_HASHHASH) && ((named[pidx >> 6] >> (pidx & 63u)) & 1u) == 0)
            {
                named[pidx >> 6] |= UINT64_C(1) << (pidx & 63u);
                if (pp->macro_param_count < pp->macro_param_cap)
                {
                    pp->macro_params[pp->macro_param_count++] = pidx;
                    plain_count += 1u;
                }
                else
                {
                    fast_pp_bail(pp, "macro_params overflow");
                }
            }
            walk += 1u;
        }
    }
    // A body without '#' and '##' names each parameter plainly: where each name stands, for the substitution's copies
    // (fast_pp_substitute_plain).
    uint32_t use_count = 0;
    bool plain_subst = is_func && !has_ops;
    for (uint32_t i = 0; plain_subst && i < body_count; i += 1)
    {
        const FastTok bt = body[i];
        if ((bt.kind == FTOK_IDENT || bt.kind >= 64u) && bt.extra != 0)
        {
            plain_subst = pp->macro_param_count < pp->macro_param_cap && use_count < UINT16_MAX;
            if (plain_subst)
            {
                pp->macro_params[pp->macro_param_count++] = (i << 8) | ((uint32_t)bt.extra - 1u);
                use_count += 1u;
            }
        }
    }

    const uint32_t bcnt = body_count;
    uint8_t fmode = 0;
    uint8_t fkind = 0;
    uint32_t fdata = 0;
    if (!is_func && bcnt == 1u && !has_ops)
    {
        fmode = fast_pp_one_token_mode(pp, pp->macro_toks[body_start], &fkind, &fdata);
    }
    else if (!is_func && !has_ops && bcnt == 0)
    {
        // Empty object-like macro (SQLITE_API, SQLITE_APICALL, etc.): elided in-place inside AVX-512 loop!
        fmode = 4u;
    }
    else if (!is_func && !has_ops && bcnt >= 2u && bcnt <= 8u)
    {
        // Short 2..8 token pure-constant object macro (NULL -> ((void*)0), (-1), unsigned char, long long, etc.)!
        bool simple_multi = true;
        for (uint32_t bi = 0; bi < bcnt; bi += 1)
        {
            const FastTok bt = pp->macro_toks[body_start + bi];
            const bool is_simple_int = bt.kind == FTOK_INT_LIT && bt.flags == 0;
            const bool is_kw_or_punct = (bt.kind >= 64u && bt.kind <= 121u) || (bt.kind >= 6u && bt.kind <= 51u);
            if (!is_simple_int && !is_kw_or_punct)
            {
                simple_multi = false;
                break;
            }
        }
        if (simple_multi)
        {
            fmode = 6u;
        }
    }
    else if (is_func && !has_ops)
    {
        // Check if body references ANY parameter! (Matches assert(x)->((void)(0)), testcase(x)->empty, VVA_ONLY(x)->empty!)
        bool uses_param = false;
        for (uint32_t bi = 0; bi < bcnt; bi += 1)
        {
            const FastTok bt = pp->macro_toks[body_start + bi];
            if ((bt.kind == FTOK_IDENT || bt.kind >= 64u) && bt.extra != 0) { uses_param = true; break; }
        }
        if (!uses_param)
        {
            fmode = 2u;
            // Detect glibc `assert(expr) -> (__ASSERT_VOID_CAST (0))` / `((void)0)` / `((void)(0))` pure no-op func macro
            // WITHOUT speculative macro expansion at #define time!
            const FastTok* const bt = pp->macro_toks + body_start;
            if ((bcnt == 7u && bt[0].kind == FTOK_LPAREN && bt[1].kind == FTOK_LPAREN &&
                 bt[2].kind == FTOK_KW_VOID && bt[3].kind == FTOK_RPAREN &&
                 bt[4].kind == FTOK_LPAREN && bt[5].kind == FTOK_INT_LIT && bt[5].data == 0u &&
                 bt[6].kind == FTOK_RPAREN) ||
                (bcnt == 6u && bt[0].kind == FTOK_LPAREN && bt[1].kind == FTOK_LPAREN &&
                 bt[2].kind == FTOK_KW_VOID && bt[3].kind == FTOK_RPAREN &&
                 bt[4].kind == FTOK_INT_LIT && bt[4].data == 0u && bt[5].kind == FTOK_RPAREN))
            {
                fmode = 3u;
            }
            else if (bcnt == 6u && bt[0].kind == FTOK_LPAREN && bt[1].kind == FTOK_IDENT &&
                     bt[2].kind == FTOK_LPAREN && bt[3].kind == FTOK_INT_LIT && bt[3].data == 0u &&
                     bt[4].kind == FTOK_RPAREN && bt[5].kind == FTOK_RPAREN)
            {
                // glibc's `(__ASSERT_VOID_CAST (0))` is six tokens. The test here asked for five, so no assert was
                // ever taken as the no-op it is: each of sqlite3.c's 5,327 went through the expansion stack, its body
                // a frame and __ASSERT_VOID_CAST a second one (#2850).
                // The cast's macro as it was bound when this one was defined: one defined later has a greater index
                // (a definition takes its index where it stands, though it may wait for its name), and then the macro
                // bound at the definition is gone for good, and no call takes the reduction (#3703: the body may be
                // read at the macro's first use). Its own body is read (fast_pp_define_asks).
                const uint32_t cid = pp->idents.entries[bt[1].data].macro_idx;
                if (cid != 0 && cid < own_index && pp->macros[cid].unread == 0 && pp->macros[cid].active != 0 && pp->macros[cid].is_func == 0 &&
                    pp->macros[cid].body_count == 3u)
                {
                    const FastTok* const cb = pp->macro_toks + pp->macros[cid].body_start;
                    if (cb[0].kind == FTOK_LPAREN && cb[1].kind == FTOK_KW_VOID && cb[2].kind == FTOK_RPAREN)
                    {
                        fmode = 3u;
                        fdata = cid;
                    }
                }
            }
        }
        else if (param_count == 1u && !is_variadic)
        {
            // Detect 1-param identity wrapper macro `#define ALWAYS(X) (X)` / `#define NEVER(X) (X)`!
            const FastTok* const bt = pp->macro_toks + body_start;
            if (bcnt == 3u && bt[0].kind == FTOK_LPAREN &&
                (bt[1].kind == FTOK_IDENT || bt[1].kind >= 64u) && bt[1].extra == 1u &&
                bt[2].kind == FTOK_RPAREN)
            {
                fmode = 5u;
            }
        }
    }
    return (FastMacro){
        .body_start = body_start,
        .body_count = bcnt,
        .fast_data = fdata,
        .param_count = param_count,
        .is_func = is_func ? 1u : 0u,
        .is_variadic = is_variadic ? 1u : 0u,
        .has_ops = has_ops ? 1u : 0u,
        .active = 1u,
        .fast_mode = fmode,
        .fast_kind = fkind,
        .plain_count = (uint16_t)plain_count,
        .plain_start = plain_start,
        .use_count = (uint16_t)use_count,
        .plain_subst = plain_subst ? 1u : 0u,
    };
}

// The macro whose body a definition's fast mode asks about, where that body is still unread: a function-like macro
// whose body is `(NAME (0))`, as glibc's assert's is, asks whether NAME is `(void)` (fast_pp_define_macro). 0 for none.
static uint32_t fast_pp_define_asks(const FastPP* pp, bool is_func, FastDefinition definition, uint32_t own_index)
{
    const FastTok* const bt = pp->macro_toks + definition.body_start;
    uint32_t asked = 0;
    if (is_func && !definition.has_ops && definition.body_count == 6u && bt[0].kind == FTOK_LPAREN && bt[1].kind == FTOK_IDENT && bt[1].extra == 0)
    {
        const uint32_t cid = pp->idents.entries[bt[1].data].macro_idx;
        asked = cid != 0 && cid < own_index && pp->macros[cid].unread != 0 && pp->macros[cid].is_func == 0 ? cid : 0u;
    }
    return asked;
}

// An unread macro's body read into macro_toks by the definitions' reader, from a copy of its text (macro_texts) as a
// file of its own: the text, then newlines. The reader gives the tokens it gave where the macro was defined, since a
// line's tokens are its bytes' (fast_pp_lex_window), the language's options are the unit's, and the predefines' mark
// is set as it was there. The top file's window is put aside meanwhile: the read may come in the middle of it.
static __attribute__((noinline)) bool fast_pp_macro_tokens(FastPP* pp, uint32_t index, FastDefinition* out)
{
    const FastMacroText place = pp->macro_texts[index];
    const bool is_func = pp->macros[index].is_func != 0;
    uint8_t* const copy = pp->unread_text;
    memcpy(copy, place.text, place.length);
    memset(copy + place.length, '\n', BUSTER_FMACRO_COPY_BYTES - place.length);
    FastIncludeFile body = {
        .base = copy,
        .ptr = copy,
        .end = copy + BUSTER_FMACRO_COPY_BYTES,
        .map_size = BUSTER_FMACRO_COPY_BYTES,
        .path = "<macro>",
        .path_len = 7u,
        .line = 1u,
        .serial = ++pp->file_serial,
        .tail_at = (BUSTER_FMACRO_COPY_BYTES - BUSTER_FWIN_TAIL) & ~63u,
        .scan = {
            .masks = pp->unread_masks,
            .directives = pp->unread_directives,
            .step_blocks = pp->scan_step < BUSTER_FMACRO_SCAN_BLOCKS ? pp->scan_step : BUSTER_FMACRO_SCAN_BLOCKS,
        },
    };
    const FastWindow text_window = pp->win;
    const bool in_predefines = pp->in_predefines;
    pp->win = pp->unread_window;
    pp->win.serial = 0;
    pp->in_predefines = pp->macros[index].predefined != 0;
    // The copy's scan from its first byte, where a function-like macro's '(' stands: the reader starts after it, and a
    // scan that starts inside a block reads that block a byte at a time.
    (void)fast_pp_scan_at(pp, &body, 0, false);
    const bool read = !pp->bailout && fast_pp_define_read(pp, &body, is_func, out);
    pp->in_predefines = in_predefines;
    pp->unread_window = pp->win;
    pp->win = text_window;
    return read;
}

// The macro at `index`, its body read, in place of its unread record, and its name's slot written again where the name
// is still this macro's (what an occurrence emits follows the body's fast mode).
static void fast_pp_macro_store(FastPP* pp, uint32_t index, FastMacro macro)
{
    const uint32_t name = pp->macro_texts[index].name;
    macro.language_defined = pp->macros[index].language_defined;
    macro.predefined = pp->macros[index].predefined;
    pp->macros[index] = macro;
    if (pp->idents.entries[name].macro_idx == index)
    {
        fast_pp_name_slot(pp, name);
    }
}

// Whether the comment that starts at byte `opener` of `text` is the last thing of its line, which ends at `line_end`:
// a block comment that ends in the line with spaces and tabs alone after it, or a line comment with no backslash (a
// splice would carry it on). Every byte before `line_end` has 66 readable from it.
static inline bool fast_pp_define_comment_last(const uint8_t* text, uint64_t opener, uint64_t line_end)
{
    bool last = true;
    if (text[opener + 1u] == '/')
    {
        for (uint64_t q = opener; q < line_end; q += 64u)
        {
            const uint64_t left = line_end - q;
            const uint64_t range = left < 64u ? _bzhi_u64(~UINT64_C(0), (uint32_t)left) : ~UINT64_C(0);
            last = last && (_mm512_cmpeq_epi8_mask(_mm512_loadu_si512((const void*)(text + q)), _mm512_set1_epi8('\\')) & range) == 0;
        }
    }
    else
    {
        // Its "*/", whose '/' is before the line's end; then the bytes up to that end.
        uint64_t close = line_end;
        for (uint64_t q = opener + 2u; close == line_end && q + 1u < line_end; q += 64u)
        {
            const uint64_t left = line_end - 1u - q;
            const uint64_t range = left < 64u ? _bzhi_u64(~UINT64_C(0), (uint32_t)left) : ~UINT64_C(0);
            const uint64_t closes = _mm512_cmpeq_epi8_mask(_mm512_loadu_si512((const void*)(text + q)), _mm512_set1_epi8('*')) &
                                    _mm512_cmpeq_epi8_mask(_mm512_loadu_si512((const void*)(text + q + 1u)), _mm512_set1_epi8('/')) & range;
            close = closes != 0 ? q + (uint64_t)_tzcnt_u64(closes) : close;
        }
        last = close != line_end;
        for (uint64_t q = close + 2u; last && q < line_end; q += 64u)
        {
            const uint64_t left = line_end - q;
            const uint64_t range = left < 64u ? _bzhi_u64(~UINT64_C(0), (uint32_t)left) : ~UINT64_C(0);
            const __m512i v = _mm512_loadu_si512((const void*)(text + q));
            last = ((_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8(' ')) | _mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('\t'))) & range) == range;
        }
    }
    return last;
}

// An unread object-like macro's body read where its text holds nothing or one token in a plain form, and blanks up to
// its line's end or to a comment that is the line's last thing: what fast_pp_define_plain makes of such a line, with no
// reader and no copy. False where the text is another's, which fast_pp_macro_tokens reads.
static bool fast_pp_macro_plain(FastPP* pp, uint32_t index)
{
    const FastMacroText place = pp->macro_texts[index];
    const FastPlainBody body = fast_pp_plain_body(place.text);
    const bool commented = body.stop < 63u && body.stop + 1u < place.length && place.text[body.stop] == '/' &&
                           (place.text[body.stop + 1u] == '*' || place.text[body.stop + 1u] == '/');
    bool read = false;
    if (body.form != 0 && (body.stop == place.length || (commented && fast_pp_define_comment_last(place.text, body.stop, place.length))) &&
        (body.form == 4u || pp->macro_tok_cap - pp->macro_tok_count > 16u))
    {
        const bool in_predefines = pp->in_predefines;
        pp->in_predefines = pp->macros[index].predefined != 0;
        FastTok tok = fast_tok_make(FTOK_EOF, 0, 0, 0);
        if (body.form == 4u || fast_pp_plain_token(pp, place.text + body.lead, place.text + place.length + 1u, body, &tok))
        {
            fast_pp_macro_store(pp, index, fast_pp_plain_macro(pp, body, tok));
            read = true;
        }
        pp->in_predefines = in_predefines;
    }
    return read || pp->bailout;
}

// Reads the body of the unread macro at `index` (#3703): what fast_pp_handle_define does with a definition's line after
// its name, at the macro's first use. The definition left it unread because nothing in its text is the reader's to
// refuse (fast_pp_define_unread), so a macro no text uses costs its name and its line's end. A body that asks about
// another macro's (fast_pp_define_asks) has that one read first, here and not by a nested read. A read that fails has
// left the direct path.
static __attribute__((noinline)) void fast_pp_macro_read(FastPP* pp, uint32_t index)
{
    const bool is_func = pp->macros[index].is_func != 0;
    if (is_func || !fast_pp_macro_plain(pp, index))
    {
        FastDefinition definition = { 0 };
        FastMacro macro = { .is_func = is_func ? 1u : 0u, .active = 1u };
        if (fast_pp_macro_tokens(pp, index, &definition))
        {
            const uint32_t asked = fast_pp_define_asks(pp, is_func, definition, index);
            FastDefinition other = { 0 };
            if (asked != 0 && !fast_pp_macro_plain(pp, asked) && fast_pp_macro_tokens(pp, asked, &other))
            {
                fast_pp_macro_store(pp, asked, fast_pp_define_macro(pp, pp->macro_texts[asked].name, asked, false, other));
            }
            macro = fast_pp_define_macro(pp, pp->macro_texts[index].name, index, is_func, definition);
        }
        fast_pp_macro_store(pp, index, macro);
    }
}

// A byte's part in a definition's text that may stay unread (fast_pp_define_unread), a bit a property; a byte of 128
// and more has none. test-direct checks the table against the classes it restates.
#define BUSTER_FDEFINE_RUN     0x01u   // a name's or a number's character, but '$'
#define BUSTER_FDEFINE_DIGIT   0x02u
#define BUSTER_FDEFINE_HEX     0x04u   // a to f, A to F
#define BUSTER_FDEFINE_SUFFIX  0x08u   // u, U, l, L
#define BUSTER_FDEFINE_PLAIN   0x10u   // a blank, a punctuator's character but '#', a string's quote
#define BUSTER_FDEFINE_BLANK   0x20u   // fast_char_class's horizontal whitespace
_Alignas(64) static const uint8_t fast_define_class[128] = {
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x30, 0x00, 0x30, 0x30, 0x30, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x30, 0x10, 0x10, 0x00, 0x00, 0x10, 0x10, 0x00, 0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x10,
    0x03, 0x03, 0x03, 0x03, 0x03, 0x03, 0x03, 0x03, 0x03, 0x03, 0x10, 0x10, 0x10, 0x10, 0x10, 0x10,
    0x00, 0x05, 0x05, 0x05, 0x05, 0x05, 0x05, 0x01, 0x01, 0x01, 0x01, 0x01, 0x09, 0x01, 0x01, 0x01,
    0x01, 0x01, 0x01, 0x01, 0x01, 0x09, 0x01, 0x01, 0x01, 0x01, 0x01, 0x10, 0x00, 0x10, 0x10, 0x01,
    0x00, 0x05, 0x05, 0x05, 0x05, 0x05, 0x05, 0x01, 0x01, 0x01, 0x01, 0x01, 0x09, 0x01, 0x01, 0x01,
    0x01, 0x01, 0x01, 0x01, 0x01, 0x09, 0x01, 0x01, 0x01, 0x01, 0x01, 0x10, 0x10, 0x10, 0x10, 0x00,
};

// The 64 bits of the scan's comment words from the text's byte `at` on: the words hold at's block and the one after.
static inline uint64_t fast_scan_comment_bits(const FastScan* scan, uint64_t at)
{
    const uint64_t* const m = fast_scan_words(scan, at >> 6);
    const uint32_t shift = (uint32_t)(at & 63u);
    return shift == 0 ? m[0] : (m[0] >> shift) | (m[2] << (64u - shift));
}

// Where the line that holds byte `at` of `text` ends by its bytes alone: its first newline, among the
// BUSTER_FMACRO_UNREAD_BYTES + 1 bytes from `at` and before `limit` (every byte before which has 66 readable from it),
// or `limit`. *out_text_end is where the line's own text ends: that newline, or the start of a comment that is the
// line's last thing (fast_pp_define_comment_last). *out_clean: no other "/*" or "//" stands before the newline after an
// even count of the line's quotes, so that, `at` being in code, none of the text's bytes is a comment's and the
// newline is code's, in a text that has no apostrophe and no backslash (the caller refuses one that has): its quotes
// pair as they come, a literal ends with its line, and what looks like a comment's start between two of a pair is the
// string's (a URL's "//").
static inline uint64_t fast_pp_define_line_end(const uint8_t* text, uint64_t at, uint64_t limit, bool* out_clean, uint64_t* out_text_end)
{
    uint64_t result = limit;
    uint64_t opener = UINT64_MAX;
    uint64_t in_string = 0;
    bool found = false;
    for (uint64_t q = at; !found && q < limit && q - at <= BUSTER_FMACRO_UNREAD_BYTES; q += 64u)
    {
        const __m512i v = _mm512_loadu_si512((const void*)(text + q));
        const __m512i v_next = _mm512_loadu_si512((const void*)(text + q + 1u));
        const uint64_t newline = _mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('\n'));
        const uint64_t opens = _mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('/')) &
                               (_mm512_cmpeq_epi8_mask(v_next, _mm512_set1_epi8('*')) | _mm512_cmpeq_epi8_mask(v_next, _mm512_set1_epi8('/')));
        const uint64_t quotes = _mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('"'));
        const uint64_t strings = fast_prefix_parity(quotes) ^ (UINT64_C(0) - in_string);
        found = newline != 0;
        // (The bits below the first newline: all of them where there is none.)
        const uint64_t starts = opens & ~strings & ~newline & (newline - 1u);
        opener = opener == UINT64_MAX && starts != 0 ? q + (uint64_t)_tzcnt_u64(starts) : opener;
        in_string ^= (uint64_t)__builtin_popcountll(quotes) & 1u;
        result = found ? q + (uint64_t)_tzcnt_u64(newline) : result;
    }
    const bool ended = result < limit;
    const bool commented = ended && opener != UINT64_MAX;
    *out_clean = !commented || fast_pp_define_comment_last(text, opener, result);
    *out_text_end = commented ? opener : ended ? result : limit;
    return ended ? result : limit;
}

// Whether a function-like macro's parameter list, the bytes of `v` from the '(' at its first to the ')' at `close`,
// is one the reader takes: names separated by commas, or nothing, with blanks anywhere. `names`, `commas` and `blanks`
// are those bytes' bits. Anything else is the reader's to refuse or to read: a list with "...", a comment, a number,
// a comma that no name follows, two names with no comma between, a name twice (compared here, the lists being short),
// or more than eight names.
static bool fast_pp_define_parameters(const uint8_t* text, uint32_t close, uint64_t names, uint64_t commas, uint64_t blanks, uint64_t digits)
{
    const uint64_t closing = UINT64_C(1) << close;
    const uint64_t span = (closing - 1u) & ~UINT64_C(1);
    const uint64_t scope = span | closing;
    const uint64_t name = names & span;
    const uint64_t comma = commas & span;
    const uint64_t blank = blanks & span;
    const uint64_t starts = name & ~(name << 1);
    // What stands after a name, after a comma and after the '(', past the blanks: a carry from each runs through them.
    const uint64_t name_ends = (name << 1) & ~name & scope;
    const uint64_t after_name = (name_ends | (blank + (name_ends & blank))) & ~blank & scope;
    const uint64_t comma_ends = comma << 1;
    const uint64_t after_comma = (comma_ends | (blank + (comma_ends & blank))) & ~blank & scope;
    const uint64_t after_open = (UINT64_C(2) | (blank + (UINT64_C(2) & blank))) & ~blank & scope;
    bool taken = (span & ~(name | comma | blank)) == 0 && (starts & digits) == 0 && (after_name & ~(comma | closing)) == 0 &&
                 (after_comma & ~starts) == 0 && (after_open & ~(starts | closing)) == 0 && __builtin_popcountll(starts) <= 8;
    uint32_t first[8];
    uint32_t length[8];
    uint32_t count = 0;
    uint64_t rest = taken ? starts : 0u;
    while (rest != 0)
    {
        const uint32_t at = (uint32_t)_tzcnt_u64(rest);
        rest &= rest - 1u;
        first[count] = at;
        length[count] = (uint32_t)_tzcnt_u64(~(name >> at));
        for (uint32_t k = 0; k < count; k += 1)
        {
            taken = taken && !(length[k] == length[count] && memcmp(text + first[k], text + at, length[count]) == 0);
        }
        count += 1u;
    }
    return taken;
}

// Whether the text of a definition's line after its name, the bytes [at, line_end) of `text`, may stay unread
// (fast_pp_define_unread has the rules), with the newlines among them (a comment's). `scan`: the words that say which
// of the bytes are comments', or NULL where none is. `numbers`: the numbers' forms are among the rules.
static inline __attribute__((always_inline)) bool fast_pp_define_text_stays(const FastScan* scan, const uint8_t* text, uint64_t at, uint64_t line_end, bool is_func,
                                                                           bool numbers, uint32_t* out_newlines)
{
    const __m512i v_class_lo = _mm512_load_si512((const void*)fast_define_class);
    const __m512i v_class_hi = _mm512_load_si512((const void*)(fast_define_class + 64));
    const __m512i v_sign = _mm512_set1_epi8((char)0x80);
    const __m512i v_zero = _mm512_set1_epi8('0');
    uint64_t bad = 0;
    uint64_t quotes = 0;
    uint64_t newlines = 0;
    uint64_t run_carry = 0;
    uint64_t suffix_carry = 0;
    uint64_t hex_mark_carry = 0;
    unsigned char number_carry = 0;
    unsigned char hex_carry = 0;
    const uint64_t length = line_end - at;
    for (uint64_t q = at; q < line_end; q += 64u)
    {
        const uint64_t left = line_end - q;
        const uint64_t range = left < 64u ? _bzhi_u64(~UINT64_C(0), (uint32_t)left) : ~UINT64_C(0);
        const uint64_t code = scan == NULL ? range : range & ~fast_scan_comment_bits(scan, q);
        const __m512i v = _mm512_loadu_si512((const void*)(text + q));
        const __m512i v_next = _mm512_loadu_si512((const void*)(text + q + 1u));
        const __m512i v_third = _mm512_loadu_si512((const void*)(text + q + 2u));
        const __m512i classes = _mm512_maskz_permutex2var_epi8(_mm512_testn_epi8_mask(v, v_sign), v_class_lo, v, v_class_hi);
        const uint64_t run = _mm512_test_epi8_mask(classes, _mm512_set1_epi8((char)BUSTER_FDEFINE_RUN)) & code;
        const uint64_t digit = _mm512_test_epi8_mask(classes, _mm512_set1_epi8((char)BUSTER_FDEFINE_DIGIT)) & code;
        const uint64_t blank = _mm512_test_epi8_mask(classes, _mm512_set1_epi8((char)BUSTER_FDEFINE_BLANK)) & code;
        // The "##" between two names or numbers: a run of two '#' that the byte after a run's last leads to, past
        // blanks, and that leads to a run's first the same way.
        const uint64_t hash = _mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('#')) & code;
        uint64_t pasted = 0;
        if (__builtin_expect(hash != 0, 0) && length <= 62u)
        {
            const uint64_t pair = hash & ~(hash << 1) & (hash >> 1) & ~(hash >> 2);
            const uint64_t after_run = (run & ~(run >> 1)) << 1;
            const uint64_t reached = (after_run | (blank + (after_run & blank))) & ~blank;
            const uint64_t after_pair = pair << 2;
            const uint64_t leads = (after_pair | (blank + (after_pair & blank))) & ~blank;
            pasted = hash == (pair | (pair << 1)) && (pair & ~reached) == 0 && (leads & ~run) == 0 ? hash : 0u;
        }
        bad |= _mm512_testn_epi8_mask(classes, _mm512_set1_epi8((char)(BUSTER_FDEFINE_RUN | BUSTER_FDEFINE_PLAIN))) & code & ~pasted;
        bad |= _mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('V')) & _mm512_cmpeq_epi8_mask(v_next, _mm512_set1_epi8('A')) &
               _mm512_cmpeq_epi8_mask(v_third, _mm512_set1_epi8('_')) & code;
        quotes += (uint64_t)__builtin_popcountll(_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('"')) & code);
        newlines += (uint64_t)__builtin_popcountll(_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('\n')) & range);
        if (numbers)
        {
            // The numbers: the runs that start with a digit, and of them those that start with "0x".
            const uint64_t zero = _mm512_cmpeq_epi8_mask(v, v_zero) & code;
            const uint64_t next_digit = _mm512_cmple_epu8_mask(_mm512_sub_epi8(v_next, v_zero), _mm512_set1_epi8(9));
            const uint64_t starts = run & ~((run << 1) | run_carry);
            const uint64_t number_starts = starts & digit;
            const uint64_t hex_starts = number_starts & zero & (_mm512_cmpeq_epi8_mask(v_next, _mm512_set1_epi8('x')) | _mm512_cmpeq_epi8_mask(v_next, _mm512_set1_epi8('X')));
            unsigned long long number_sum = 0;
            unsigned long long hex_sum = 0;
            number_carry = _addcarry_u64(number_carry, run, number_starts, &number_sum);
            hex_carry = _addcarry_u64(hex_carry, run, hex_starts, &hex_sum);
            const uint64_t number = run & ~number_sum;
            const uint64_t hex = run & ~hex_sum;
            const uint64_t suffix = _mm512_test_epi8_mask(classes, _mm512_set1_epi8((char)BUSTER_FDEFINE_SUFFIX)) & number;
            const uint64_t hex_digit = digit | (_mm512_test_epi8_mask(classes, _mm512_set1_epi8((char)BUSTER_FDEFINE_HEX)) & code);
            bad |= ((suffix << 1) | suffix_carry) & number & ~suffix;
            bad |= number & ~hex & ~(digit | suffix);
            bad |= hex & ~(hex_digit | suffix | (hex_starts << 1) | hex_mark_carry);
            bad |= number_starts & zero & ~hex_starts & next_digit;
            // (A floating literal of 128 bytes and more leaves: one covers a step.)
            bad |= (uint64_t)((digit | (_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('.')) & code)) == ~UINT64_C(0));
            run_carry = run >> 63;
            suffix_carry = suffix >> 63;
            hex_mark_carry = hex_starts >> 63;
        }
        if (q == at)
        {
            if (is_func)
            {
                const uint64_t closes = _mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8(')')) & range;
                const uint32_t close = (uint32_t)_tzcnt_u64(closes);
                // (A comment in the list is the reader's: its bytes are not the list's.)
                bad |= (uint64_t)(closes == 0 || (~code & (_bzhi_u64(~UINT64_C(0), close & 63u))) != 0 ||
                                  !fast_pp_define_parameters(text + q, close & 63u, run, _mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8(',')) & code, blank, digit));
            }
            else
            {
                bad |= ~blank & 1u;
            }
        }
    }
    *out_newlines = (uint32_t)newlines;
    return bad == 0 && (quotes & 1u) == 0;
}

// A definition's line after its name, at f's position, left unread (#3703): the macro is bound with its text's place
// (macro_texts) and no token of its body, which its first use reads (fast_pp_macro_read). Half of the macros a
// sqlite3.c compile defines are never used, and nearly all of a small unit's: 2,100 are defined before a unit of
// musl's own text, and 66 used.
//
// Only a line whose reading can't leave the direct path stays unread, so that a unit leaves where it did when every
// body was read at its definition. Of the line's bytes outside comments (the scan's words), 64 at a time:
//   - each is a name's or a number's character, a blank, a punctuator's character or a string's quote: no '#' (the
//     full pipeline checks what follows it), no backslash (a splice, an escape, a universal character name), no
//     apostrophe, no '$', no byte past ASCII (fast_define_class);
//   - a number is decimal digits, with no leading 0 before another digit, or 0x and hexadecimal digits, and may end
//     in u, U, l and L: the forms fast_lex_number takes without leaving. A run of digits and letters that starts with
//     a digit is found by a carry from its first byte through its run, across the 64-byte steps;
//   - no "VA_" (__VA_OPT__ and __VA_ARGS__ are the reader's to judge), and an even count of quotes: every string is
//     closed, since nothing escapes one;
//   - an object-like macro's text starts with a blank (C99 asks for one), a function-like macro's with a parameter
//     list that fast_pp_define_parameters takes.
// A "##" is taken where a name's or a number's character stands before it and after it, past blanks, in a text of one
// step: it is at neither end of the body, the full pipeline's errors, and a single '#' stays the reader's.
// False, with nothing defined, where the line is the reader's: one of those, a text of more than
// BUSTER_FMACRO_UNREAD_BYTES, a line that goes on past the scan's words or into the file's tail.
//
// The line's end and its text's are the bytes' own where no comment stands in the line but one that is its last thing
// (fast_pp_define_line_end): most lines, and the scan is asked nothing (the predefines start none). Any other line's
// end and its comments' bytes are the scan's words'.
static bool fast_pp_define_unread(FastPP* pp, FastIncludeFile* f, uint32_t name_id, bool is_func, bool language_defined)
{
    const uint8_t* const text = f->base;
    const uint64_t at = (uint64_t)(f->ptr - text);
    bool recorded = false;
    if (at < f->tail_at)
    {
        const FastScan* scan = NULL;
        bool by_bytes = false;
        uint64_t limit = f->tail_at;
        uint64_t text_end = limit;
        uint64_t line_end = fast_pp_define_line_end(text, at, limit, &by_bytes, &text_end);
        if (!by_bytes)
        {
            scan = fast_pp_scan_at(pp, f, at, false);
            const uint64_t scanned = (uint64_t)scan->end_block * 64u;
            limit = scanned < f->tail_at ? scanned : f->tail_at;
            line_end = pp->bailout ? limit : fast_scan_line_end(scan, text, at, limit);
            text_end = line_end;
        }
        const uint64_t length = line_end - at;
        if (line_end < limit && length - 1u < BUSTER_FMACRO_UNREAD_BYTES && text_end > at)
        {
            uint32_t newlines = 0;
            if (fast_pp_define_text_stays(scan, text, at, text_end, is_func, true, &newlines))
            {
                fast_pp_bind_macro(pp, name_id, (FastMacro){
                    .is_func = is_func ? 1u : 0u,
                    .active = 1u,
                    .unread = 1u,
                    .predefined = pp->in_predefines ? 1u : 0u,
                    .language_defined = language_defined ? 1u : 0u,
                    .plain_start = pp->macro_param_count,
                });
                pp->macro_texts[pp->macro_count] = (FastMacroText){ .text = f->ptr, .length = (uint32_t)length, .name = name_id };
                f->line += newlines + 1u;
                f->ptr = text + line_end + 1u;
                f->at_bol = true;
                recorded = true;
            }
        }
    }
    return recorded;
}

static __attribute__((noinline)) void fast_pp_handle_define(FastPP* pp, FastIncludeFile* f)
{
    FastTok name_tok = { 0 };
    fast_pp_directive_operand(pp, f, &name_tok);
    if (name_tok.kind != FTOK_IDENT && !(name_tok.kind >= 64u && name_tok.kind < 126u))
    {
        fast_pp_bail(pp, "bad #define name");
        return;
    }
    const uint32_t name_id = name_tok.data;
    // #3577: `defined`, __VA_ARGS__, __VA_OPT__ and the builtin macros can't be defined quietly: the full pipeline
    // refuses or warns. The definition's text starts after the name.
    const uint8_t name_kw = pp->idents.entries[name_id].pp_kw;
    if (name_kw >= FPP_KW_DEFINED && name_kw <= BUSTER_FPP_KW_LAST_BUILTIN)
    {
        fast_pp_bail(pp, "#define of a builtin name");
        return;
    }
    const uint8_t* const text = f->ptr;
    if (f->guard_state == 1u && name_id == f->guard_ident)
    {
        f->guard_state = 2u; // Confirmed #ifndef GUARD / #define GUARD!
    }
    if (pp->macro_count + 1u >= BUSTER_FPP_MAX_MACROS)
    {
        fast_pp_bail(pp, "too many macros");
        return;
    }

    const bool is_func = f->ptr < f->end && *f->ptr == '(';
    // A new name's line with nothing or one plain token after it needs no reader, and a line that the reader can't
    // refuse may stay unread until the macro is used. The main file's definitions are read where they stand, the plain
    // ones here and the others by the reader: half of the macros sqlite3.c defines are used, and a body read at its
    // first use costs more than one read here. Any other file's stay unread where they can: a unit uses few of the
    // macros its headers define (66 of 2,100 for a unit of musl's). A name defined before is the reader's: its
    // definitions are compared. The predefines' __STDC macros and __FLT_EVAL_METHOD__ are the full pipeline's builtins.
    const bool language_defined = pp->in_predefines && fast_pp_language_defined_name((const uint8_t*)pp->idents.strings + pp->idents.entries[name_id].str_offset,
                                                                                    pp->idents.entries[name_id].length);
    const bool waits = f->serial != pp->main_serial;
    if (pp->idents.entries[name_id].macro_idx == 0 &&
        ((waits && fast_pp_define_unread(pp, f, name_id, is_func, language_defined)) ||
         (!pp->bailout && !is_func && fast_pp_define_plain(pp, f, name_id, language_defined))))
    {
        return;
    }
    // The rest of the line by the reader.
    FastDefinition definition;
    if (!fast_pp_define_read(pp, f, is_func, &definition))
    {
        return;
    }
    // #3577: a macro defined again: the same definition, unless it is a builtin's, or the full pipeline's warning, which
    // a system header's line doesn't show (glibc's <stdint.h> spells the predefined __INT64_C(c) `c ## L`).
    const uint32_t previous = pp->idents.entries[name_id].macro_idx;
    if (previous != 0)
    {
        if (pp->macros[previous].language_defined != 0 ||
            (!f->is_system && !fast_pp_same_definition(pp->macros + previous, pp->macro_texts + previous, is_func, text, (uint32_t)(definition.text_end - text))))
        {
            fast_pp_bail(pp, "macro redefined");
            return;
        }
    }
    const uint32_t index = pp->macro_count + 1u;
    const uint32_t asked = fast_pp_define_asks(pp, is_func, definition, index);
    if (asked != 0)
    {
        fast_pp_macro_read(pp, asked);
    }
    fast_pp_bind_macro(pp, name_id, fast_pp_define_macro(pp, name_id, index, is_func, definition));
    const uint32_t midx = pp->macro_count;
    pp->macro_texts[midx] = (FastMacroText){ .text = text, .length = (uint32_t)(definition.text_end - text), .name = name_id };
    pp->macros[midx].language_defined = language_defined ? 1u : 0u;
    pp->macros[midx].predefined = pp->in_predefines ? 1u : 0u;
}

// The index of the definitions that wait, with twice the slots: its entries through the spare block and back, each to
// the first free slot from its own place on. False where it has all the slots it may have.
static __attribute__((noinline)) bool fast_pp_waiting_grow(FastPP* pp)
{
    const uint32_t old_slots = pp->waiting_slots;
    const bool grown = old_slots < BUSTER_FWAITING_MAX_SLOTS;
    if (grown)
    {
        uint64_t* const index = pp->waiting_index;
        uint64_t* const spare = pp->waiting_spare;
        const uint32_t mask = 2u * old_slots - 1u;
        uint32_t count = 0;
        for (uint32_t i = 0; i < old_slots; i += 1)
        {
            spare[count] = index[i];
            count += index[i] != 0 ? 1u : 0u;
        }
        // (The slots past the old ones are the arena's untouched bytes: zero.)
        memset(index, 0, (size_t)old_slots * sizeof(uint64_t));
        for (uint32_t i = 0; i < count; i += 1)
        {
            uint32_t slot = (uint32_t)(spare[i] >> 32) & mask;
            while (index[slot] != 0)
            {
                slot = (slot + 1u) & mask;
            }
            index[slot] = spare[i];
        }
        pp->waiting_slots = 2u * old_slots;
        pp->idents.waiting_mask = mask;
    }
    return grown;
}

// The "#define" lines from the one whose '#' f's position follows, for as long as each can wait for its name's first
// use (#3703): the definition takes its macro's index and its text's place (macro_texts), and nothing else of it is
// made: its name is not interned, and the index of waiting definitions has the macro under the name's hash. The names'
// table binds the macro, unread, where the name first enters it (fast_ident_find, fast_pp_definition_binds): from its
// definition on nothing asks about a name without interning it, so the name is the macro's wherever it is met, as if
// it had been bound where it was defined. A unit uses few of the macros it defines before its own text: of the 474 of
// the predefines a one-function unit uses none, and a unit of musl's uses 66 of the 2,100 its headers and the
// predefines define. A definition that waits costs its line's bytes' check; one read where it stands costs its name's
// slot and entry, its macro and its body's tokens.
//
// A line waits where it is `#define`, blanks and a name the table doesn't have yet, in any file but the main one
// (whose macros are mostly used), and its text may stay unread (fast_pp_define_unread's rules; the predefines' numbers'
// forms are not asked about: a number the direct path doesn't take leaves where its macro is first used, and one that
// nothing uses is no error to anyone, where a text's definition asks so that a unit leaves where it did). A name
// the table has (a keyword, a builtin, a name used before, an include guard's after its #ifndef) is defined where it
// stands, and so is a name that waits already: its first definition is bound, and the two are compared. Any other line
// is the directives' reader's, and the lines after it are looked at again. True where a line was taken: f's position
// is the next line's start.
static bool fast_pp_definitions_wait(FastPP* pp, FastIncludeFile* f)
{
    const uint8_t* const text = f->base;
    const uint64_t tail = f->tail_at;
    const uint8_t* p = f->ptr - 1;
    const uint8_t* const first = p;
    uint64_t* const index = pp->waiting_index;
    uint32_t lines = 0;
    bool more = index != NULL && pp->waiting_slots != 0;
    while (more)
    {
        const uint64_t start = (uint64_t)(p - text);
        const uint8_t* name = NULL;
        more = false;
        if (start + 16u < tail)
        {
            // `#define` and a blank as they are mostly spelled, or with blanks after the '#'.
            uint64_t head = 0;
            memcpy(&head, p, 8);
            const uint8_t* q = p + 1;
            while (head != UINT64_C(0x20656e6966656423) && (uint64_t)(q - text) + 8u < tail && (*q == ' ' || *q == '\t'))
            {
                q += 1;
            }
            const bool named = head == UINT64_C(0x20656e6966656423) || (memcmp(q, "define", 6) == 0 && (q[6] == ' ' || q[6] == '\t'));
            q += 7;
            while (named && (uint64_t)(q - text) < tail && (*q == ' ' || *q == '\t'))
            {
                q += 1;
            }
            name = named ? q : NULL;
        }
        uint32_t length = name != NULL && (uint64_t)(name - text) < tail && (fast_char_class[name[0]] & 2u) != 0 ? fast_ident_run16(name) : 0u;
        length = length < 16u ? length : fast_scan_ident_len(name, text + tail);
        const uint64_t at = name != NULL ? (uint64_t)(name - text) + length : tail;
        if (length != 0 && at < tail && pp->macro_count + 1u < BUSTER_FPP_MAX_MACROS && !pp->bailout)
        {
            const bool is_func = text[at] == '(';
            // The line's end and its text's, as fast_pp_define_unread has them.
            const FastScan* scan = NULL;
            bool by_bytes = false;
            uint64_t limit = tail;
            uint64_t text_end = limit;
            uint64_t line_end = fast_pp_define_line_end(text, at, limit, &by_bytes, &text_end);
            if (!by_bytes)
            {
                scan = fast_pp_scan_at(pp, f, at, false);
                const uint64_t scanned = (uint64_t)scan->end_block * 64u;
                limit = scanned < tail ? scanned : tail;
                line_end = pp->bailout ? limit : fast_scan_line_end(scan, text, at, limit);
                text_end = line_end;
            }
            uint32_t newlines = 0;
            const bool stays = line_end < limit && line_end - at <= BUSTER_FMACRO_UNREAD_BYTES &&
                               (pp->in_predefines ? fast_pp_define_text_stays(scan, text, at, text_end, is_func, false, &newlines) :
                                                    fast_pp_define_text_stays(scan, text, at, text_end, is_func, true, &newlines));
            uint64_t k0 = 0;
            uint64_t k1 = 0;
            fast_ident_key_text(name, length, &k0, &k1);
            if (stays && fast_ident_seek(&pp->idents, k0, k1, name, length) == NULL)
            {
                const uint32_t tag = (uint32_t)(fast_ident_key_hash(k0, k1) >> 32);
                uint32_t mask = pp->waiting_slots - 1u;
                uint32_t slot = tag & mask;
                bool twice = false;
                // (A name whose hash's bit is clear waits nowhere.)
                const bool maybe = ((pp->waiting_bits[(tag % BUSTER_FWAITING_BITS) >> 6] >> (tag & 63u)) & 1u) != 0;
                while (maybe && index[slot] != 0 && !twice)
                {
                    const uint8_t* const other = pp->macro_texts[(uint32_t)index[slot]].text;
                    twice = (uint32_t)(index[slot] >> 32) == tag && memcmp(other - length, name, length) == 0 && (fast_char_class[other[-(ptrdiff_t)length - 1]] & 1u) == 0;
                    slot = twice ? slot : (slot + 1u) & mask;
                }
                // (A name that waits already: this line is the reader's, whose look at the name binds the first
                // definition, and which compares the two.)
                if (!twice && (pp->waiting_count * 8u < pp->waiting_slots * 5u || fast_pp_waiting_grow(pp)))
                {
                    mask = pp->waiting_slots - 1u;
                    slot = tag & mask;
                    while (index[slot] != 0)
                    {
                        slot = (slot + 1u) & mask;
                    }
                    const uint32_t macro = ++pp->macro_count;
                    pp->macro_texts[macro] = (FastMacroText){ .text = text + at, .length = (uint32_t)(line_end - at), .name = pp->in_predefines ? BUSTER_FWAITING_PREDEFINED : 0u };
                    index[slot] = ((uint64_t)tag << 32) | macro;
                    pp->waiting_bits[(tag % BUSTER_FWAITING_BITS) >> 6] |= UINT64_C(1) << (tag & 63u);
                    pp->waiting_count += 1u;
                    // (The names' table asks the index from the first definition on: the next line's may be its name.)
                    pp->idents.waiting = index;
                    pp->idents.waiting_bits = pp->waiting_bits;
                    pp->idents.waiting_mask = mask;
                    lines += newlines + 1u;
                    p = text + line_end + 1u;
                    more = line_end + 1u < tail && *p == '#';
                }
            }
        }
    }
    const bool taken = p != first;
    if (taken)
    {
        f->line += lines;
        f->ptr = p;
        f->at_bol = true;
        pp->win.serial = 0;
    }
    return taken;
}

// Whether the macro at `index`, a definition that waits (fast_pp_definitions_wait), is the one of the name `id`, new
// to the names' table (the `len` bytes at `text`): then the macro is bound to the name, unread, as
// fast_pp_define_unread binds one, so that the name is that macro's from its first use on, as it was when its
// definition was bound where it stood.
static __attribute__((noinline)) bool fast_pp_definition_binds(FastIdentTable* t, uint32_t id, uint32_t index, const uint8_t* text, uint32_t len)
{
    FastPP* const pp = (FastPP*)(void*)((uint8_t*)t - offsetof(FastPP, idents));
    FastMacroText* const place = pp->macro_texts + index;
    const uint8_t* const after_name = place->text;
    const bool same = memcmp(after_name - len, text, len) == 0 && (fast_char_class[after_name[-(ptrdiff_t)len - 1]] & 1u) == 0;
    if (same)
    {
        const bool predefined = (place->name & BUSTER_FWAITING_PREDEFINED) != 0;
        pp->macros[index] = (FastMacro){
            .is_func = *after_name == '(' ? 1u : 0u,
            .active = 1u,
            .unread = 1u,
            .predefined = predefined ? 1u : 0u,
            .language_defined = predefined && fast_pp_language_defined_name(text, len) ? 1u : 0u,
            .plain_start = pp->macro_param_count,
        };
        place->name = id;
        t->entries[id].macro_idx = index;
        fast_ident_set_macro_bit(t, id, true);
        fast_pp_name_slot(pp, id);
    }
    return same;
}

// The tokens a condition's line may have for fast_pp_if_plain.
#define BUSTER_FIF_TOKENS 62u

// A one-character punctuator of a condition's line, by its byte: its token's kind (0: no operator of a condition, as
// '=' alone), the kind of the two-character token that the byte and '=' make (0: none a condition has), and what the
// same byte twice is: a token's kind, 0 for two tokens of one character, or BUSTER_FIF_REFUSED for a token no
// condition has ("++", "--").
#define BUSTER_FIF_REFUSED 0xffu
typedef struct FastIfOperator FastIfOperator;
struct FastIfOperator
{
    uint8_t one;
    uint8_t twice;
    uint8_t equals;
};

static const FastIfOperator fast_if_operators[128] = {
    ['('] = { FTOK_LPAREN, 0, 0 },
    [')'] = { FTOK_RPAREN, 0, 0 },
    ['!'] = { FTOK_BANG, 0, FTOK_NE },
    ['~'] = { FTOK_TILDE, 0, 0 },
    ['+'] = { FTOK_PLUS, BUSTER_FIF_REFUSED, 0 },
    ['-'] = { FTOK_MINUS, BUSTER_FIF_REFUSED, 0 },
    ['*'] = { FTOK_STAR, 0, 0 },
    ['%'] = { FTOK_PERCENT, 0, 0 },
    ['<'] = { FTOK_LT, FTOK_LSHIFT, FTOK_LE },
    ['>'] = { FTOK_GT, FTOK_RSHIFT, FTOK_GE },
    ['='] = { 0, FTOK_EQ, 0 },
    ['&'] = { FTOK_AMP, FTOK_LAND, 0 },
    ['|'] = { FTOK_PIPE, FTOK_LOR, 0 },
    ['^'] = { FTOK_CARET, 0, 0 },
    ['?'] = { FTOK_QUESTION, 0, 0 },
    [':'] = { FTOK_COLON, 0, 0 },
    [','] = { FTOK_COMMA, 0, 0 },
};

// Whether a definition waits for the name of `len` bytes at `text`, which the names' table doesn't have (`hash`: its
// key's): the index's search, and nothing bound.
static inline bool fast_pp_definition_waits(const FastPP* pp, uint64_t hash, const uint8_t* text, uint32_t len)
{
    bool waits = false;
    const uint32_t tag = (uint32_t)(hash >> 32);
    if (pp->idents.waiting != NULL && ((pp->idents.waiting_bits[(tag % BUSTER_FWAITING_BITS) >> 6] >> (tag & 63u)) & 1u) != 0)
    {
        const uint64_t* const index = pp->idents.waiting;
        const uint32_t mask = pp->idents.waiting_mask;
        uint32_t slot = tag & mask;
        while (index[slot] != 0 && !waits)
        {
            const uint8_t* const other = pp->macro_texts[(uint32_t)index[slot]].text;
            waits = (uint32_t)(index[slot] >> 32) == tag && memcmp(other - len, text, len) == 0 && (fast_char_class[other[-(ptrdiff_t)len - 1]] & 1u) == 0;
            slot = (slot + 1u) & mask;
        }
    }
    return waits;
}

// A #if's or an #elif's condition read from its line's bytes, f's position after the directive's name, and evaluated
// (#3703): no window, no reader and no expansion's frames for a line of names, `defined NAME` and `defined(NAME)`,
// integers and operators, which is what most conditions are (958 of sqlite3.c's 1,149 lines, 268 of the 301 of musl's
// headers). Each operand is the integer the reader's line, fast_pp_expand_buffer and fast_pp_eval_if_expr make of it:
//   - `defined` and its name: 1 where the name is defined. A name the names' table doesn't have is not interned for the
//     question: it is defined where a definition waits for it, which stays waiting;
//   - a name that is no macro's: 0, or 1 for C23's true; an object-like macro's whose body is one integer: that
//     integer (a macro that waits is bound and read for it);
//   - an integer: fast_lex_number's token.
// A condition that is a chain of operands, '!', "&&" and "||" is its value as the tokens come; any other is
// fast_pp_eval_if_expr's, of the tokens. A comment that ends in the line is passed, and so is a line splice that a
// blank keeps from joining two tokens. False, with f's position as it was, where the line holds anything else, which
// the reader's line decides: a function-like macro or one of another body, a builtin's name, a character constant,
// any other backslash, a comment that goes on, a punctuator that is no condition's, more tokens than
// BUSTER_FIF_TOKENS, a line in the file's last 24 bytes. True where the direct path left meanwhile.
static bool fast_pp_if_plain(FastPP* pp, FastIncludeFile* f, bool* out_value)
{
    // (The line's bytes are read a name's sixteen at most at a time: any place but the file's last 24 bytes, its
    // tail's too, whose lines no window reads.)
    const uint8_t* const limit = f->end - f->base > 24 ? f->end - 24 : f->base;
    const uint8_t* p = f->ptr;
    uint32_t spliced = 0;
    FastTok toks[BUSTER_FIF_TOKENS + 2u];
    uint32_t count = 0;
    bool plain = true;
    bool ended = false;
    // The chain's value so far: the "||" of the groups before, the "&&" of this group's operands, a '!' that waits for
    // its operand, and whether an operand is due.
    bool chain = true;
    bool due = true;
    uint32_t any = 0;
    uint32_t all = 1;
    uint32_t negate = 0;
    while (plain && !ended)
    {
        while (p < limit && (*p == ' ' || *p == '\t'))
        {
            p += 1;
        }
        const uint8_t c = p < limit ? *p : 0u;
        plain = p < limit && count < BUSTER_FIF_TOKENS && c < 128u && !pp->bailout;
        // An operand's token, where this byte starts one.
        FastTok operand = fast_tok_make(FTOK_EOF, 0, 0, 0);
        if (!plain)
        {
        }
        else if (c == '\n')
        {
            ended = true;
        }
        else if ((fast_char_class[c] & 2u) != 0)
        {
            uint32_t length = fast_ident_run16(p);
            length = length < 16u ? length : fast_scan_ident_len(p, limit);
            uint64_t head = 0;
            memcpy(&head, p, 8);
            if (length == 7u && (head & UINT64_C(0x00ffffffffffffff)) == UINT64_C(0x0064656e69666564))
            {
                // `defined NAME` or `defined ( NAME )`, the name unexpanded.
                p += 7;
                while (p < limit && (*p == ' ' || *p == '\t')) { p += 1; }
                const bool paren = p < limit && *p == '(';
                p += paren ? 1 : 0;
                while (p < limit && (*p == ' ' || *p == '\t')) { p += 1; }
                plain = p < limit && *p < 128u && (fast_char_class[*p] & 2u) != 0;
                if (plain)
                {
                    uint32_t name_length = fast_ident_run16(p);
                    name_length = name_length < 16u ? name_length : fast_scan_ident_len(p, limit);
                    uint64_t k0 = 0;
                    uint64_t k1 = 0;
                    fast_ident_key_text(p, name_length, &k0, &k1);
                    const FastNameSlot* const slot = fast_ident_seek(&pp->idents, k0, k1, p, name_length);
                    const bool defined = slot != NULL ? fast_pp_defined(pp, slot->id) : fast_pp_definition_waits(pp, fast_ident_key_hash(k0, k1), p, name_length);
                    p += name_length;
                    while (paren && p < limit && (*p == ' ' || *p == '\t')) { p += 1; }
                    // (A name that is no identifier's and no keyword's, a missing ')': the reader's to refuse.)
                    plain = (slot == NULL || slot->base_kind == FTOK_IDENT || (slot->base_kind >= 64u && slot->base_kind < 126u)) && (!paren || (p < limit && *p == ')'));
                    p += paren ? 1 : 0;
                    operand = fast_tok_make(FTOK_INT_LIT, 0, 0, defined ? 1u : 0u);
                }
            }
            else
            {
                uint64_t k0 = 0;
                uint64_t k1 = 0;
                fast_ident_key_text(p, length, &k0, &k1);
                const FastNameSlot* slot = fast_ident_seek(&pp->idents, k0, k1, p, length);
                if (slot == NULL && fast_pp_definition_waits(pp, fast_ident_key_hash(k0, k1), p, length))
                {
                    // A macro that waits: bound here, and read below.
                    slot = fast_ident_find(&pp->idents, k0, k1, p, length);
                    plain = slot != NULL;
                    if (!plain)
                    {
                        fast_pp_bail(pp, "ident table full");
                    }
                }
                const FastIdentEntry* const entry = slot != NULL ? pp->idents.entries + slot->id : NULL;
                // (A name no one has used or defined is no macro's.)
                const uint32_t truth = pp->c23 && length == 4u && memcmp(p, "true", 4) == 0 ? 1u : 0u;
                p += length;
                if (entry == NULL)
                {
                    operand = fast_tok_make(FTOK_INT_LIT, 0, 0, truth);
                }
                else if (entry->pp_kw != 0 || !(slot->base_kind == FTOK_IDENT || (slot->base_kind >= 64u && slot->base_kind < 126u)))
                {
                    plain = false;
                }
                else if (entry->macro_idx != 0)
                {
                    const uint32_t index = entry->macro_idx;
                    if (pp->macros[index].unread != 0)
                    {
                        fast_pp_macro_read(pp, index);
                    }
                    const FastMacro* const macro = pp->macros + index;
                    const FastTok body = pp->macro_toks[macro->body_start];
                    plain = macro->is_func == 0 && macro->active != 0 && macro->body_count == 1u && body.kind == FTOK_INT_LIT && !pp->bailout;
                    operand = plain ? body : operand;
                }
                else
                {
                    operand = fast_tok_make(FTOK_INT_LIT, 0, 0, truth);
                }
            }
        }
        else if (c == '\\')
        {
            // A line splice between two tokens, a blank on one of its sides (with none, the bytes before and after it
            // may be one token's): the line goes on.
            const uint32_t skip = p[1] == '\n' ? 2u : p[1] == '\r' && p[2] == '\n' ? 3u : 0u;
            plain = skip != 0 && (p[-1] == ' ' || p[-1] == '\t' || p[skip] == ' ' || p[skip] == '\t');
            p += skip;
            spliced += 1u;
        }
        else if (c >= '0' && c <= '9')
        {
            const FastLexed lexed = fast_lex_number(pp, p, f->end, 0);
            plain = lexed.tok.kind == FTOK_INT_LIT && lexed.p < limit && *lexed.p != '\'' && *lexed.p != '\\' && *lexed.p != '"';
            operand = plain ? lexed.tok : operand;
            p = lexed.p;
        }
        else if (c == '/')
        {
            // A comment that ends in the line is a blank; a line comment with a backslash may go on, as the reader
            // judges it. Any other '/' divides.
            const uint8_t next = p[1];
            if (next == '*')
            {
                const uint8_t* q = p + 2;
                while (q < limit && *q != '\n' && !(q[0] == '*' && q[1] == '/'))
                {
                    q += 1;
                }
                plain = q < limit && *q == '*';
                p = q + 2;
            }
            else if (next == '/')
            {
                const uint8_t* q = p + 2;
                while (q < limit && *q != '\n' && *q != '\\')
                {
                    q += 1;
                }
                plain = q < limit && *q == '\n';
                p = q;
            }
            else
            {
                plain = next != '=';
                chain = false;
                toks[count++] = fast_tok_make(FTOK_SLASH, 0, 0, 0);
                p += 1;
            }
        }
        else
        {
            // (A third character that could go on with two, "<<=" or ">>=", a digraph and "->" are the reader's.)
            const FastIfOperator op = fast_if_operators[c];
            const uint8_t next = p[1];
            const bool other = (c == '<' && (next == ':' || next == '%')) || (c == '%' && (next == ':' || next == '>')) || ((c == ':' || c == '-') && next == '>');
            const bool twice = next == c && op.twice != 0;
            const uint8_t kind = twice ? op.twice : next == '=' ? op.equals : other ? 0u : op.one;
            const uint32_t length = twice || next == '=' ? 2u : 1u;
            plain = kind != 0 && kind != BUSTER_FIF_REFUSED && !(length == 2u && p[2] == '=');
            // The chain's operators: a '!' before an operand, "&&" and "||" after one.
            if (kind == FTOK_BANG && due)
            {
                negate ^= 1u;
            }
            else if (kind == FTOK_LAND && !due)
            {
                due = true;
            }
            else if (kind == FTOK_LOR && !due)
            {
                any |= all;
                all = 1u;
                due = true;
            }
            else
            {
                chain = false;
            }
            toks[count++] = fast_tok_make(kind, 0, 0, 0);
            p += length;
        }
        if (operand.kind == FTOK_INT_LIT)
        {
            chain = chain && due;
            all &= (uint32_t)(fast_tok_int_val(pp, operand) != 0) ^ negate;
            negate = 0;
            due = false;
            toks[count++] = operand;
        }
    }
    const bool read = plain && ended && !pp->bailout;
    if (read)
    {
        f->ptr = p + 1;
        f->line += 1u + spliced;
        f->at_bol = true;
        *out_value = chain && !due ? (any | all) != 0 : fast_pp_eval_if_expr(pp, toks, count);
    }
    return read || pp->bailout;
}

static bool fast_pp_eval_if_line(FastPP* pp, FastIncludeFile* f)
{
    bool value = false;
    if (fast_pp_if_plain(pp, f, &value))
    {
        return value;
    }
    FastTok raw[512 + 16];
    FastTok expanded[1024];
    const uint32_t first_line = f->line;
    uint32_t rc = fast_pp_read_line(pp, f, raw, 512u);
    if (rc > 512u)
    {
        fast_pp_bail(pp, "long #if line");
        rc = 512u;
    }
    // #3734: __LINE__ in the condition is the directive's line, so the condition is expanded before the newline that
    // ends it is counted (the expansion reads no text). A condition over several physical lines (a splice, a comment
    // with a newline) would need the line of each token, which the reader doesn't keep: it leaves where it expanded one.
    const uint32_t line_uses = pp->line_uses;
    uint32_t ec = 0;
    fast_pp_expand_buffer(pp, raw, rc, expanded, 1024u, &ec, true);
    if (pp->line_uses != line_uses && f->line != first_line)
    {
        fast_pp_bail(pp, "__LINE__ in a condition over several lines");
    }
    fast_pp_skip_to_eol(pp, f);
    return !pp->bailout && fast_pp_eval_if_expr(pp, expanded, ec);
}

static __attribute__((noinline)) void fast_pp_handle_include(FastPP* pp, FastIncludeFile* f, bool is_next)
{
    f->ptr = fast_skip_hspace(f->ptr, f->end);
    char name_buf[512];
    uint32_t name_len = 0;
    bool angled = false;

    if (f->ptr < f->end && (*f->ptr == '<' || *f->ptr == '"'))
    {
        angled = *f->ptr == '<';
        const uint8_t close_ch = angled ? '>' : '"';
        f->ptr += 1;
        const uint8_t* start = f->ptr;
        while (f->ptr < f->end && *f->ptr != close_ch && *f->ptr != '\n')
        {
            f->ptr += 1;
        }
        if (f->ptr >= f->end || *f->ptr != close_ch)
        {
            fast_pp_bail(pp, "bad #include header");
            return;
        }
        name_len = (uint32_t)(f->ptr - start);
        if (name_len >= sizeof(name_buf))
        {
            fast_pp_bail(pp, "long #include path");
            return;
        }
        memcpy(name_buf, start, name_len);
        name_buf[name_len] = '\0';
        f->ptr += 1;
        // #3577: tokens after the name are the full pipeline's warning.
        fast_pp_finish_directive(pp, f);
    }
    else
    {
        // Macro-expanded #include
        FastTok raw[128];
        FastTok exp[256];
        uint32_t rc = 0;
        for (;;)
        {
            FastTok t = { 0 };
            fast_pp_read_tok(pp, f, true, &t);
            if (t.kind == FTOK_EOF) { break; }
            if (rc < 128u) { raw[rc++] = t; }
        }
        fast_pp_skip_to_eol(pp, f);
        uint32_t ec = 0;
        fast_pp_expand_buffer(pp, raw, rc, exp, 256u, &ec, false);
        if (ec == 1u && exp[0].kind == FTOK_STR_LIT && exp[0].extra == 0 && pp->lit_slices[exp[0].data].escaped == 0)
        {
            const FastLitSlice sl = pp->lit_slices[exp[0].data];
            if (sl.length < sizeof(name_buf))
            {
                memcpy(name_buf, pp->lit_bytes + sl.offset, sl.length);
                name_len = sl.length;
                name_buf[name_len] = '\0';
            }
        }
        else if (ec >= 3u && exp[0].kind == FTOK_LT && exp[ec - 1u].kind == FTOK_GT)
        {
            angled = true;
            for (uint32_t i = 1u; i + 1u < ec && name_len + 8u < sizeof(name_buf); i += 1)
            {
                // #3577: a header name spelled from its tokens as written, which blanks between them would change.
                if (((uint32_t)((exp[i].flags & BUSTER_FTOK_SPACE) != 0) | (uint32_t)((exp[i + 1u].flags & BUSTER_FTOK_SPACE) != 0) |
                     (uint32_t)(BUSTER_FAST_TOK_SPELLING_EXACT(pp, exp[i]) == 0)) != 0)
                {
                    fast_pp_bail(pp, "computed #include header name");
                }
                name_len += fast_tok_to_text(pp, exp[i], name_buf + name_len, sizeof(name_buf) - name_len);
            }
        }
        else
        {
            fast_pp_bail(pp, "computed #include failed");
            return;
        }
    }

    char resolved[1024];
    uint32_t dir_idx = 0;
    bool is_sys = false;
    int fd = -1;
    if (!fast_pp_resolve_include(pp, name_buf, name_len, angled, is_next, resolved, sizeof(resolved), &dir_idx, &is_sys, &fd))
    {
        fast_pp_bail(pp, "include file not found");
        return;
    }
    // An inclusion is as much a system header's as the file and its includer are (clang's HandleHeaderIncludeOrImport, the
    // full pipeline's pp_dependency_observe): -MD's records see it (#3592).
    if (!fast_pp_open_and_push(pp, resolved, (uint32_t)strlen(resolved), dir_idx, is_sys || f->is_system, fd, NULL))
    {
        fast_pp_bail(pp, "include open failed");
    }
}

// The operands of #line or of a line marker, its number's token read (#3577): a simple digit sequence (no suffix, no
// base, no leading 0 but for 0 itself: the full pipeline's error or warning) under 2^32, and nothing after it. A file
// name would change __FILE__, which this path doesn't follow, and a marker's flags would change the include stack:
// both are refused. The line after the number's own is the number, as clang and the full pipeline number it, and each
// line the directive goes on past that one counts (#3608: a comment over lines, a splice after the number). A splice
// right before the number, where clang's token starts a line earlier, at the backslash, is refused too.
static __attribute__((noinline)) void fast_pp_line_operands(FastPP* pp, FastIncludeFile* f, FastTok number)
{
    // The number's spelling ends where its token ended, on the line the readers have counted to.
    const uint8_t* const end = f->ptr;
    const uint32_t number_line = f->line;
    const uint8_t* s = end;
    while (s > f->base && (fast_char_class[s[-1]] & 1u) != 0)
    {
        s -= 1;
    }
    const uint32_t length = (uint32_t)(end - s);
    // Within a directive, only a splice puts a line's end right before the number.
    const bool spliced = s > f->base && (s[-1] == '\n' || s[-1] == '\r');
    bool valid = number.kind == FTOK_INT_LIT && length != 0 && length <= 10u && (s[0] != '0' || length == 1u) && !spliced;
    uint64_t value = 0;
    for (uint32_t i = 0; valid && i < length; i += 1)
    {
        valid = s[i] >= '0' && s[i] <= '9';
        value = value * 10u + (uint64_t)(s[i] - '0');
    }
    FastTok rest = { 0 };
    fast_pp_read_tok(pp, f, true, &rest);
    if (!valid || value > UINT32_MAX || rest.kind != FTOK_EOF)
    {
        fast_pp_bail(pp, "#line or line marker the direct path doesn't take");
    }
    else
    {
        fast_pp_finish_directive(pp, f);
        // finish_directive counted the newline that ends the directive, and the readers each one before it.
        uint32_t next = (uint32_t)value;
        if (f->line != number_line)
        {
            next += f->line - number_line - 1u;
        }
        f->line = next;
    }
}

static __attribute__((noinline)) void fast_pp_handle_directive(FastPP* pp, FastIncludeFile* f)
{
    // A file's definitions before the main one's wait for their names' first use where they can.
    if (f->serial != pp->main_serial && fast_pp_definitions_wait(pp, f))
    {
        return;
    }
    // The directive's name from the text's bytes, or by the token reader where they aren't a name in its plain form.
    uint32_t pkw = fast_pp_directive_keyword(f);
    if (pkw == 0)
    {
        FastTok kw_tok = { 0 };
        fast_pp_read_tok(pp, f, true, &kw_tok);
        if (kw_tok.kind == FTOK_EOF)
        {
            fast_pp_skip_to_eol(pp, f);
            return; // null directive '#'
        }
        if (kw_tok.kind != FTOK_IDENT && !(kw_tok.kind >= 64u && kw_tok.kind < 126u))
        {
            // #line-marker `# 123 "file"` in preprocessed files
            if (kw_tok.kind == FTOK_INT_LIT)
            {
                fast_pp_line_operands(pp, f, kw_tok);
                return;
            }
            fast_pp_bail(pp, "invalid directive");
            return;
        }
        pkw = pp->idents.entries[kw_tok.data].pp_kw;
    }
    if (pkw != FPP_KW_IFNDEF && pkw != FPP_KW_DEFINE && pkw != FPP_KW_ENDIF && f->guard_state == 0)
    {
        f->guard_state = 3u;
    }

    switch (pkw)
    {
        case FPP_KW_DEFINE:
            fast_pp_handle_define(pp, f);
            break;
        case FPP_KW_UNDEF:
        {
            // #3577: a name, not a builtin's (`defined`, __LINE__, a predefined __STDC macro, ...), and nothing after it;
            // anything else is the full pipeline's error or warning.
            FastTok nt = { 0 };
            fast_pp_directive_operand(pp, f, &nt);
            const bool named = nt.kind == FTOK_IDENT || (nt.kind >= 64u && nt.kind < 126u);
            const uint8_t nk = named ? pp->idents.entries[nt.data].pp_kw : 0u;
            const uint32_t previous = named ? pp->idents.entries[nt.data].macro_idx : 0u;
            if (!named || (nk >= FPP_KW_DEFINED && nk <= BUSTER_FPP_KW_LAST_BUILTIN) || pp->macros[previous].language_defined != 0)
            {
                fast_pp_bail(pp, "#undef the full pipeline diagnoses");
                break;
            }
            pp->idents.entries[nt.data].macro_idx = 0;
            fast_ident_set_macro_bit(&pp->idents, nt.data, false);
            fast_pp_name_slot(pp, nt.data);
            fast_pp_finish_directive(pp, f);
        } break;
        case FPP_KW_INCLUDE:
            fast_pp_handle_include(pp, f, false);
            break;
        case FPP_KW_INCLUDE_NEXT:
            fast_pp_handle_include(pp, f, true);
            break;
        case FPP_KW_IF:
        case FPP_KW_IFDEF:
        case FPP_KW_IFNDEF:
        {
            if (pp->cond_depth >= BUSTER_FPP_MAX_CONDS)
            {
                fast_pp_bail(pp, "cond stack overflow");
                break;
            }
            bool cond = false;
            bool is_guard = false;
            if (pkw == FPP_KW_IF)
            {
                cond = fast_pp_eval_if_line(pp, f);
            }
            else
            {
                FastTok nt = { 0 };
                fast_pp_directive_operand(pp, f, &nt);
                if (nt.kind != FTOK_IDENT && !(nt.kind >= 64u && nt.kind < 126u))
                {
                    fast_pp_bail(pp, "bad #ifdef name");
                    break;
                }
                const bool defined = fast_pp_defined(pp, nt.data);
                cond = pkw == FPP_KW_IFDEF ? defined : !defined;
                if (pkw == FPP_KW_IFNDEF && f->guard_state == 0 && pp->cond_depth == f->cond_base)
                {
                    f->guard_ident = nt.data;
                    f->guard_state = 1u;
                    is_guard = true;
                }
                fast_pp_finish_directive(pp, f);
            }
            pp->conds[pp->cond_depth++] = (FastCondFrame){
                .active = cond ? 1u : 0u,
                .taken = cond ? 1u : 0u,
                .saw_else = 0u,
                .is_guard = is_guard ? 1u : 0u,
            };
        } break;
        case FPP_KW_ELIF:
        case FPP_KW_ELIFDEF:
        case FPP_KW_ELIFNDEF:
        case FPP_KW_ELSE:
        {
            if (pp->cond_depth <= f->cond_base)
            {
                fast_pp_bail(pp, "stray #else/#elif");
                break;
            }
            FastCondFrame* cf = pp->conds + (pp->cond_depth - 1u);
            if (cf->is_guard) { f->guard_state = 3u; cf->is_guard = 0; }
            if (cf->saw_else) { fast_pp_bail(pp, "duplicate #else"); break; }
            // #3577: #elifdef and #elifndef before C23 are the full pipeline's warning; #else takes nothing after it.
            if ((pkw == FPP_KW_ELIFDEF || pkw == FPP_KW_ELIFNDEF) && !pp->c23) { fast_pp_bail(pp, "#elifdef before C23"); break; }
            if (pkw == FPP_KW_ELSE) { cf->saw_else = 1u; }
            // Since we were in an active branch, the new branch is definitely inactive!
            cf->active = 0;
            if (pkw == FPP_KW_ELSE)
            {
                fast_pp_finish_directive(pp, f);
            }
            else if (pkw == FPP_KW_ELIF)
            {
                fast_pp_skip_to_eol(pp, f);
            }
            else
            {
                FastTok nt = { 0 };
                fast_pp_directive_operand(pp, f, &nt);
                if (nt.kind != FTOK_IDENT && !(nt.kind >= 64u && nt.kind < 126u)) { fast_pp_bail(pp, "bad #elifdef name"); break; }
                fast_pp_finish_directive(pp, f);
            }
        } break;
        case FPP_KW_ENDIF:
        {
            if (pp->cond_depth <= f->cond_base)
            {
                fast_pp_bail(pp, "stray #endif");
                break;
            }
            const FastCondFrame cf = pp->conds[--pp->cond_depth];
            if (cf.is_guard && f->guard_state == 2u)
            {
                f->guard_state = 4u; // Closed outer include guard!
            }
            fast_pp_finish_directive(pp, f);
        } break;
        case FPP_KW_LINE:
        {
            FastTok lt = { 0 };
            fast_pp_read_tok(pp, f, true, &lt);
            fast_pp_line_operands(pp, f, lt);
        } break;
        case FPP_KW_PRAGMA:
        {
            FastTok pt = { 0 };
            fast_pp_read_tok(pp, f, true, &pt);
            // #3577: the pragmas the full pipeline knows it acts on or reports (c_check_ignored_pragma.c: unroll, pack,
            // align, comment, omp, acc, message, GCC's, clang's and STDC's, ...), but for once and GCC system_header outside
            // the main file (in it, its warnings) and the predefines' push_macro, which this path does; an unknown one it
            // ignores (-Wunknown-pragmas isn't on by default), its line's literals lexed (fast_pp_skip_to_eol, #3603).
            if (pt.kind == FTOK_IDENT && pp->idents.entries[pt.data].pp_kw == FPP_KW_ONCE)
            {
                if (f->serial == pp->main_serial) { fast_pp_bail(pp, "#pragma once in the main file"); break; }
                FastGuardEntry* ge = fast_guard_lookup(pp, f->path, f->path_len, true);
                if (ge != NULL) { ge->once = 1u; }
                if (ge != NULL && pp->dependency_records != NULL)
                {
                    pp->guard_dependencies[ge - pp->guards] = (pp->guard_dependencies[ge - pp->guards] & BUSTER_FPP_SYSTEM_PRAGMA) | f->dependency;
                }
                fast_pp_finish_directive(pp, f);
            }
            else if (pt.kind == FTOK_IDENT)
            {
                const char* s = pp->idents.strings + pp->idents.entries[pt.data].str_offset;
                if (strcmp(s, "GCC") == 0)
                {
                    FastTok pt2 = { 0 };
                    fast_pp_read_tok(pp, f, true, &pt2);
                    const char* s2 = BUSTER_FTOK_IS_NAME(pt2.kind) ?
                                     pp->idents.strings + pp->idents.entries[pt2.data].str_offset : "";
                    if (strcmp(s2, "system_header") == 0 && f->serial != pp->main_serial)
                    {
                        // The rest of the file is a system header, and so are the files it includes from here and the
                        // file's later inclusions (-MD's records, #3592).
                        f->is_system = true;
                        FastGuardEntry* const ge = pp->dependency_records != NULL ? fast_guard_lookup(pp, f->path, f->path_len, true) : NULL;
                        if (ge != NULL)
                        {
                            pp->guard_dependencies[ge - pp->guards] = BUSTER_FPP_SYSTEM_PRAGMA | f->dependency;
                        }
                        fast_pp_finish_directive(pp, f);
                    }
                    else
                    {
                        fast_pp_bail(pp, "semantic pragma");
                    }
                }
                else if (strcmp(s, "push_macro") == 0 && f->path != NULL && strcmp(f->path, "<predefines>") == 0)
                {
                    fast_pp_skip_to_eol(pp, f);
                }
                else if (fast_pp_pragma_known(s))
                {
                    fast_pp_bail(pp, "semantic pragma");
                }
                else
                {
                    fast_pp_skip_to_eol(pp, f);
                }
            }
            else
            {
                fast_pp_skip_to_eol(pp, f);
            }
        } break;
        case FPP_KW_ERROR:
        case FPP_KW_WARNING:
        case FPP_KW_EMBED:
            fast_pp_bail(pp, "error/warning/embed directive");
            break;
        default:
            fast_pp_bail(pp, "unknown directive");
            break;
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// Main fused lex + preprocess loop: fills pp->out with the entire preprocessed token stream (or streams chunks)

static bool fast_pp_init(FastPP* pp, FastArena* arena, FastArena* scratch, bool small)
{
    // The owner places this state in fresh zero-filled arena storage.
    pp->arena = arena;
    pp->scratch = scratch;
    bool ok = fast_ident_init(&pp->idents, arena, small);
    if (ok)
    {
        pp->out_cap = 1024u * 1024u;
        pp->num_cap = 32768u;
        pp->lit_bytes_cap = UINT64_C(512) * 1024u;
        pp->lit_cap = 32768u;
        pp->macro_tok_cap = 128u * 1024u;
        pp->macro_param_cap = 2u * pp->macro_tok_cap;
        pp->exp_cap = 32768u;
        pp->arg_cap = 16384u;

        pp->out_kind = (uint8_t*)fast_arena_alloc(arena, (uint64_t)pp->out_cap + 64u, 64);
        pp->out_data = (uint32_t*)fast_arena_alloc(arena, ((uint64_t)pp->out_cap + 64u) * sizeof(uint32_t), 64);
        pp->num_pool = (uint64_t*)fast_arena_alloc(arena, (uint64_t)pp->num_cap * sizeof(uint64_t), 64);
        pp->lit_bytes = (char*)fast_arena_alloc(arena, pp->lit_bytes_cap, 64);
        pp->lit_slices = (FastLitSlice*)fast_arena_alloc(arena, (uint64_t)pp->lit_cap * sizeof(FastLitSlice), 64);
        pp->lit_coded = (uint64_t*)fast_arena_alloc(arena, (uint64_t)pp->lit_cap / 8u, 64);
        pp->macros = (FastMacro*)fast_arena_alloc(arena, (uint64_t)BUSTER_FPP_MAX_MACROS * sizeof(FastMacro), 64);
        pp->macro_texts = (FastMacroText*)fast_arena_alloc(arena, (uint64_t)BUSTER_FPP_MAX_MACROS * sizeof(FastMacroText), 64);
        pp->macro_toks = (FastTok*)fast_arena_alloc(arena, (uint64_t)pp->macro_tok_cap * sizeof(FastTok), 64);
        pp->macro_params = (uint32_t*)fast_arena_alloc(arena, (uint64_t)pp->macro_param_cap * sizeof(uint32_t), 64);
        pp->mapped_cap = 4096u;
        pp->mapped_bases = (const uint8_t**)fast_arena_alloc(arena, (uint64_t)pp->mapped_cap * sizeof(const uint8_t*), 64);
        pp->mapped_sizes = (uint64_t*)fast_arena_alloc(arena, (uint64_t)pp->mapped_cap * sizeof(uint64_t), 64);
        pp->exp_buf = (FastTok*)fast_arena_alloc(scratch, (uint64_t)pp->exp_cap * sizeof(FastTok), 64);
        pp->arg_buf = (FastTok*)fast_arena_alloc(scratch, (uint64_t)pp->arg_cap * sizeof(FastTok), 64);
        pp->call_stack = (FastMacroCall*)fast_arena_alloc(scratch, (uint64_t)BUSTER_FPP_MAX_CALLS * sizeof(FastMacroCall), 64);
        pp->win.kinds = (uint8_t*)fast_arena_alloc(scratch, BUSTER_FWIN_REGION_BYTES, 64);
        pp->win.lens = pp->win.kinds == NULL ? NULL : pp->win.kinds + BUSTER_FWIN_LENS_OFFSET;
        pp->win.ekinds = pp->win.kinds == NULL ? NULL : pp->win.kinds + BUSTER_FWIN_EKINDS_OFFSET;
        pp->win.flags = pp->win.kinds == NULL ? NULL : pp->win.kinds + BUSTER_FWIN_FLAGS_OFFSET;
        pp->win.starts = pp->win.kinds == NULL ? NULL : (uint16_t*)(void*)(pp->win.kinds + BUSTER_FWIN_STARTS_OFFSET);
        pp->win.data = pp->win.kinds == NULL ? NULL : (uint32_t*)(void*)(pp->win.kinds + BUSTER_FWIN_DATA_OFFSET);
        pp->scan_step = BUSTER_FSCAN_STEP_BLOCKS;
        // (No page of these is touched before a macro's body is read at its first use.)
        pp->unread_window.kinds = (uint8_t*)fast_arena_alloc(scratch, BUSTER_FWIN_REGION_BYTES, 64);
        pp->unread_window.lens = pp->unread_window.kinds == NULL ? NULL : pp->unread_window.kinds + BUSTER_FWIN_LENS_OFFSET;
        pp->unread_window.ekinds = pp->unread_window.kinds == NULL ? NULL : pp->unread_window.kinds + BUSTER_FWIN_EKINDS_OFFSET;
        pp->unread_window.flags = pp->unread_window.kinds == NULL ? NULL : pp->unread_window.kinds + BUSTER_FWIN_FLAGS_OFFSET;
        pp->unread_window.starts = pp->unread_window.kinds == NULL ? NULL : (uint16_t*)(void*)(pp->unread_window.kinds + BUSTER_FWIN_STARTS_OFFSET);
        pp->unread_window.data = pp->unread_window.kinds == NULL ? NULL : (uint32_t*)(void*)(pp->unread_window.kinds + BUSTER_FWIN_DATA_OFFSET);
        pp->unread_text = (uint8_t*)fast_arena_alloc(scratch, BUSTER_FMACRO_COPY_BYTES, 64);
        pp->unread_masks = (uint64_t*)fast_arena_alloc(scratch, (2u * (uint64_t)BUSTER_FMACRO_SCAN_BLOCKS + 2u) * 2u * sizeof(uint64_t), 64);
        pp->unread_directives = (uint32_t*)fast_arena_alloc(scratch, (uint64_t)BUSTER_FSCAN_DIRECTIVES * sizeof(uint32_t), 64);
        pp->waiting_index = (uint64_t*)fast_arena_alloc(scratch, (uint64_t)BUSTER_FWAITING_MAX_SLOTS * sizeof(uint64_t), 64);
        pp->waiting_spare = (uint64_t*)fast_arena_alloc(scratch, (uint64_t)BUSTER_FWAITING_MAX_SLOTS / 2u * sizeof(uint64_t), 64);
        pp->waiting_bits = (uint64_t*)fast_arena_alloc(scratch, BUSTER_FWAITING_BITS / 8u, 64);
        pp->waiting_slots = pp->waiting_index != NULL && pp->waiting_spare != NULL && pp->waiting_bits != NULL ? BUSTER_FWAITING_SLOTS : 0u;

        ok = pp->out_kind != NULL && pp->out_data != NULL && pp->num_pool != NULL && pp->lit_bytes != NULL &&
             pp->lit_slices != NULL && pp->lit_coded != NULL && pp->macros != NULL && pp->macro_texts != NULL && pp->macro_toks != NULL && pp->macro_params != NULL &&
             pp->mapped_bases != NULL && pp->mapped_sizes != NULL &&
             pp->exp_buf != NULL && pp->arg_buf != NULL && pp->call_stack != NULL &&
             pp->win.kinds != NULL && pp->win.starts != NULL && pp->win.lens != NULL &&
             pp->unread_window.kinds != NULL && pp->unread_text != NULL && pp->unread_masks != NULL && pp->unread_directives != NULL;
    }
    return ok;
}

// The language mode's part of the preprocessor (#3592): `c23` (C23's `true` in #if, typeof a keyword), `strict_iso`
// (-std=cNN: clang's comma rule without GNU's extensions), `trigraphs` (a file with one leaves the direct path),
// `raw_strings` (a raw string literal leaves it, #3600: 1 its R and LR forms, 2 also u8R, uR and UR), and
// without GNU's keywords asm, and typeof before C23, as identifiers (c_intern.c's c_name_is_keyword), their slots
// written again (fast_pp_name_slot).
static void fast_pp_set_language(FastPP* pp, bool c23, bool strict_iso, bool no_gnu_keywords, bool trigraphs, uint8_t raw_strings)
{
    pp->c23 = c23;
    pp->strict_iso = strict_iso;
    pp->trigraphs = trigraphs;
    pp->raw_strings = raw_strings;
    if (no_gnu_keywords)
    {
        const uint32_t id = fast_ident_intern_cstr(&pp->idents, "asm");
        pp->idents.entries[id].kw_kind = 0;
        fast_pp_name_slot(pp, id);
    }
    if (no_gnu_keywords && !c23)
    {
        const uint32_t id = fast_ident_intern_cstr(&pp->idents, "typeof");
        pp->idents.entries[id].kw_kind = 0;
        fast_pp_name_slot(pp, id);
    }
}

static void fast_pp_add_dir(FastPP* pp, const char* dir, bool is_system)
{
    if (pp->dir_count < BUSTER_FPP_MAX_DIRS && dir != NULL && dir[0] != '\0')
    {
        const uint32_t idx = pp->dir_count++;
        pp->dirs[idx] = dir;
        pp->dir_lens[idx] = (uint32_t)strlen(dir);
        pp->dir_is_system[idx] = is_system ? 1u : 0u;
    }
}

// 128-byte ASCII -> FastTokKind LUT for 1-uop Zen 5 AVX-512 vpermi2b classification!
// Whitespace/control -> 0; [A-Za-z_$] -> FTOK_IDENT; [0-9] -> FTOK_INT_LIT; a quote -> its literal's kind; punctuators
// -> their 1-char FastTokKind.
_Alignas(64) static const uint8_t fast_ascii_to_kind[128] = {
    ['!'] = FTOK_BANG,
    ['"'] = FTOK_STR_LIT,
    ['#'] = FTOK_HASH,
    ['$'] = FTOK_IDENT,
    ['%'] = FTOK_PERCENT,
    ['&'] = FTOK_AMP,
    ['\''] = FTOK_CHAR_LIT,
    ['('] = FTOK_LPAREN,
    [')'] = FTOK_RPAREN,
    ['*'] = FTOK_STAR,
    ['+'] = FTOK_PLUS,
    [','] = FTOK_COMMA,
    ['-'] = FTOK_MINUS,
    ['.'] = FTOK_DOT,
    ['/'] = FTOK_SLASH,
    ['0'] = FTOK_INT_LIT, ['1'] = FTOK_INT_LIT, ['2'] = FTOK_INT_LIT, ['3'] = FTOK_INT_LIT, ['4'] = FTOK_INT_LIT,
    ['5'] = FTOK_INT_LIT, ['6'] = FTOK_INT_LIT, ['7'] = FTOK_INT_LIT, ['8'] = FTOK_INT_LIT, ['9'] = FTOK_INT_LIT,
    [':'] = FTOK_COLON,
    [';'] = FTOK_SEMI,
    ['<'] = FTOK_LT,
    ['='] = FTOK_ASSIGN,
    ['>'] = FTOK_GT,
    ['?'] = FTOK_QUESTION,
    ['A'] = FTOK_IDENT, ['B'] = FTOK_IDENT, ['C'] = FTOK_IDENT, ['D'] = FTOK_IDENT, ['E'] = FTOK_IDENT, ['F'] = FTOK_IDENT,
    ['G'] = FTOK_IDENT, ['H'] = FTOK_IDENT, ['I'] = FTOK_IDENT, ['J'] = FTOK_IDENT, ['K'] = FTOK_IDENT, ['L'] = FTOK_IDENT,
    ['M'] = FTOK_IDENT, ['N'] = FTOK_IDENT, ['O'] = FTOK_IDENT, ['P'] = FTOK_IDENT, ['Q'] = FTOK_IDENT, ['R'] = FTOK_IDENT,
    ['S'] = FTOK_IDENT, ['T'] = FTOK_IDENT, ['U'] = FTOK_IDENT, ['V'] = FTOK_IDENT, ['W'] = FTOK_IDENT, ['X'] = FTOK_IDENT,
    ['Y'] = FTOK_IDENT, ['Z'] = FTOK_IDENT,
    ['['] = FTOK_LBRACKET,
    [']'] = FTOK_RBRACKET,
    ['^'] = FTOK_CARET,
    ['_'] = FTOK_IDENT,
    ['a'] = FTOK_IDENT, ['b'] = FTOK_IDENT, ['c'] = FTOK_IDENT, ['d'] = FTOK_IDENT, ['e'] = FTOK_IDENT, ['f'] = FTOK_IDENT,
    ['g'] = FTOK_IDENT, ['h'] = FTOK_IDENT, ['i'] = FTOK_IDENT, ['j'] = FTOK_IDENT, ['k'] = FTOK_IDENT, ['l'] = FTOK_IDENT,
    ['m'] = FTOK_IDENT, ['n'] = FTOK_IDENT, ['o'] = FTOK_IDENT, ['p'] = FTOK_IDENT, ['q'] = FTOK_IDENT, ['r'] = FTOK_IDENT,
    ['s'] = FTOK_IDENT, ['t'] = FTOK_IDENT, ['u'] = FTOK_IDENT, ['v'] = FTOK_IDENT, ['w'] = FTOK_IDENT, ['x'] = FTOK_IDENT,
    ['y'] = FTOK_IDENT, ['z'] = FTOK_IDENT,
    ['{'] = FTOK_LBRACE,
    ['|'] = FTOK_PIPE,
    ['}'] = FTOK_RBRACE,
    ['~'] = FTOK_TILDE,
};

// What the stream takes of a token: its kind and data there (an integer's kind by its value and suffix, a floating
// literal's value read, a float's bits), and whether it is emitted at all. A token the full pipeline diagnoses, or
// whose type this path doesn't model, leaves the direct path here (#3577).
static inline bool fast_pp_stream_token(FastPP* pp, FastTok tok, uint8_t* out_kind, uint32_t* out_data)
{
    bool emitted = true;
    uint8_t kind = tok.kind;
    uint32_t data = tok.data;
    if (kind == FTOK_INT_LIT)
    {
        const uint8_t fl = tok.flags;
        if ((fl & (BUSTER_FTOK_UNSIGNED | BUSTER_FTOK_LONG | BUSTER_FTOK_LONGLONG | BUSTER_FTOK_IN_POOL)) != 0 || data > (uint32_t)INT32_MAX)
        {
            const uint64_t v = fast_tok_int_val(pp, tok);
            const bool u = (fl & BUSTER_FTOK_UNSIGNED) != 0;
            const bool is_l = (fl & (BUSTER_FTOK_LONG | BUSTER_FTOK_LONGLONG)) != 0;
            const bool is_hex = (fl & BUSTER_FTOK_HEX) != 0;
            if (!is_l && !u && v <= (uint64_t)INT32_MAX)
            {
                kind = FTOK_INT_LIT;
                data = (uint32_t)v;
            }
            else if (!is_l && (u || is_hex) && v <= UINT32_MAX)
            {
                kind = FTOK_INT_U32;
                data = (uint32_t)v;
            }
            else if (!u && (!is_hex || v <= (uint64_t)INT64_MAX) && v <= (uint64_t)INT64_MAX)
            {
                kind = FTOK_INT_I64;
                data = (fl & BUSTER_FTOK_IN_POOL) != 0 ? tok.data : fast_pp_add_num(pp, v);
            }
            else
            {
                kind = FTOK_INT_U64;
                data = (fl & BUSTER_FTOK_IN_POOL) != 0 ? tok.data : fast_pp_add_num(pp, v);
            }
        }
    }
    else if (kind == FTOK_FLOAT_LIT)
    {
        if (__builtin_expect(data == BUSTER_FFLOAT_UNREAD, 0))
        {
            // A predefined macro's floating literal, read where it is first used (#3592).
            const FastTok read = fast_float_read(pp, tok);
            kind = read.kind;
            data = read.data;
            if (kind == FTOK_BAD_LITERAL)
            {
                fast_pp_bail(pp, "literal the full pipeline diagnoses");
            }
        }
        if ((tok.flags & BUSTER_FTOK_LONG) != 0)
        {
            kind = FTOK_FLOAT32;
            double d = 0.0;
            memcpy(&d, &pp->num_pool[data], 8);
            const float f = (float)d;
            uint32_t fb = 0;
            memcpy(&fb, &f, 4);
            data = fb;
        }
        else if ((tok.flags & BUSTER_FTOK_LONGLONG) != 0)
        {
            kind = FTOK_FLOAT80;
        }
    }
    else if (__builtin_expect(kind == FTOK_BAD_LITERAL, 0))
    {
        fast_pp_bail(pp, "literal the full pipeline diagnoses");
    }
    else if (__builtin_expect(((uint32_t)(kind == FTOK_CHAR_LIT) & ((uint32_t)tok.flags / BUSTER_FTOK_SPELLED)) & 1u, 0))
    {
        // #3577: a char16_t, char32_t or (C23) unsigned char constant, typed int here.
        const char first = pp->lit_bytes[pp->lit_slices[tok.extra].offset];
        if (first == 'u' || first == 'U')
        {
            fast_pp_bail(pp, "character constant of a type other than int");
        }
    }
    else if (kind == FTOK_STR_LIT && tok.extra >= 1u && (tok.extra <= 3u || pp->c23))
    {
        // L, u and U strings, and (#3716) C23's u8 strings, whose type is char8_t's (unsigned char) array where the
        // generator's would be plain char's: another value for a byte of 128 and more, and -Wpointer-sign.
        fast_pp_bail(pp, tok.extra <= 3u ? "wide string literal" : "C23 u8 string literal");
        emitted = false;
    }
    *out_kind = kind;
    *out_data = data;
    return emitted;
}

static inline void fast_pp_emit_soa(FastPP* pp, FastTok tok)
{
    if (__builtin_expect(pp->out_count >= pp->out_cap, 0))
    {
        fast_pp_bail(pp, "out overflow");
    }
    else
    {
        uint8_t kind = FTOK_EOF;
        uint32_t data = 0;
        if (fast_pp_stream_token(pp, tok, &kind, &data))
        {
            const uint32_t idx = pp->out_count++;
            pp->out_kind[idx] = kind;
            pp->out_data[idx] = data;
        }
    }
}

// AVX-512 64-byte balanced-paren skipper for 0-param-use function-like macros (assert(...), testcase(...), VVA_ONLY(...)).
// Returns pointer right after closing ')' on fast-path success, or NULL if quotes/comments/arg-mismatch require fallback!
// A '#' is a fallback too (#3717): one that starts a line is a directive among the arguments, which the token reader
// the general path takes them with refuses; one that doesn't stands in no argument C code writes.
static inline const uint8_t* fast_pp_skip_unused_call_args(const uint8_t* p, const uint8_t* end, uint32_t* io_line,
                                                           uint16_t param_count, bool is_variadic)
{
    uint32_t line = *io_line;
    while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n'))
    {
        if (*p == '\n') { line += 1u; }
        p += 1;
    }
    if (p >= end || *p != '(') { return NULL; }
    p += 1;
    // A zero-parameter call cannot contain even a token that would expand to nothing (#3601). The comma counter
    // below cannot prove this. Only its immediate ')' takes this shortcut; spaces and comments use the exact reader.
    if (!is_variadic && param_count == 0 && (p >= end || *p != ')')) { return NULL; }
    const __m512i v_lp = _mm512_set1_epi8('(');
    const __m512i v_rp = _mm512_set1_epi8(')');
    const __m512i v_cm = _mm512_set1_epi8(',');
    const __m512i v_dq = _mm512_set1_epi8('"');
    const __m512i v_sq = _mm512_set1_epi8('\'');
    const __m512i v_sl = _mm512_set1_epi8('/');
    const __m512i v_bs = _mm512_set1_epi8('\\');
    const __m512i v_hash = _mm512_set1_epi8('#');
    const __m512i v_nl = _mm512_set1_epi8('\n');

    int32_t depth = 1;
    uint32_t commas = 0;
    while (p < end)
    {
        const uint32_t avail = (uint32_t)(end - p) >= 64u ? 64u : (uint32_t)(end - p);
        const __mmask64 valid = avail == 64u ? ~UINT64_C(0) : ((UINT64_C(1) << avail) - 1u);
        const __m512i v = avail == 64u ? _mm512_loadu_si512((const void*)p) : _mm512_maskz_loadu_epi8(valid, p);
        const uint64_t m_spec = (uint64_t)(
            _mm512_mask_cmpeq_epi8_mask(valid, v, v_dq) |
            _mm512_mask_cmpeq_epi8_mask(valid, v, v_sq) |
            _mm512_mask_cmpeq_epi8_mask(valid, v, v_sl) |
            _mm512_mask_cmpeq_epi8_mask(valid, v, v_bs) |
            _mm512_mask_cmpeq_epi8_mask(valid, v, v_hash));
        const uint64_t m_lp = (uint64_t)_mm512_mask_cmpeq_epi8_mask(valid, v, v_lp);
        const uint64_t m_rp = (uint64_t)_mm512_mask_cmpeq_epi8_mask(valid, v, v_rp);
        const uint64_t m_cm = (uint64_t)_mm512_mask_cmpeq_epi8_mask(valid, v, v_cm);
        const uint64_t m_nl = (uint64_t)_mm512_mask_cmpeq_epi8_mask(valid, v, v_nl);
        uint64_t ev = m_lp | m_rp | m_cm | m_spec;
        while (ev != 0)
        {
            const uint32_t b = (uint32_t)__builtin_ctzll(ev);
            ev &= ev - 1u;
            const uint64_t bit = UINT64_C(1) << b;
            if ((m_spec & bit) != 0) { return NULL; } // string/char/comment/backslash/'#' -> general fallback!
            if ((m_lp & bit) != 0) { depth += 1; }
            else if ((m_rp & bit) != 0)
            {
                depth -= 1;
                if (depth == 0)
                {
                    if (param_count > 0 && (is_variadic ? commas + 1u < param_count : commas + 1u != param_count)) { return NULL; }
                    if (!is_variadic && param_count == 0 && commas > 0) { return NULL; }
                    const uint64_t nl_before = m_nl & (b == 0 ? 0u : ((UINT64_C(1) << b) - 1u));
                    *io_line = line + (uint32_t)__builtin_popcountll(nl_before);
                    return p + b + 1u;
                }
            }
            else if (depth == 1)
            {
                commas += 1u;
            }
        }
        line += (uint32_t)__builtin_popcountll(m_nl);
        p += avail;
    }
    return NULL;
}

// ---------------------------------------------------------------------------------------------------------------------
// The window: the 64-byte loop writes raw tokens, and its readers take them (FastWindow, #2850)

// A punctuator's length in bytes by its kind.
static const uint8_t fast_punct_len[64] = {
    [FTOK_LPAREN] = 1, [FTOK_RPAREN] = 1, [FTOK_LBRACE] = 1, [FTOK_RBRACE] = 1, [FTOK_LBRACKET] = 1, [FTOK_RBRACKET] = 1,
    [FTOK_SEMI] = 1, [FTOK_COMMA] = 1, [FTOK_DOT] = 1, [FTOK_ARROW] = 2, [FTOK_ELLIPSIS] = 3, [FTOK_QUESTION] = 1,
    [FTOK_COLON] = 1, [FTOK_TILDE] = 1, [FTOK_BANG] = 1, [FTOK_INC] = 2, [FTOK_DEC] = 2, [FTOK_PLUS] = 1, [FTOK_MINUS] = 1,
    [FTOK_STAR] = 1, [FTOK_SLASH] = 1, [FTOK_PERCENT] = 1, [FTOK_AMP] = 1, [FTOK_PIPE] = 1, [FTOK_CARET] = 1,
    [FTOK_LSHIFT] = 2, [FTOK_RSHIFT] = 2, [FTOK_LT] = 1, [FTOK_LE] = 2, [FTOK_GT] = 1, [FTOK_GE] = 2, [FTOK_EQ] = 2,
    [FTOK_NE] = 2, [FTOK_LAND] = 2, [FTOK_LOR] = 2, [FTOK_ASSIGN] = 1, [FTOK_ADD_ASSIGN] = 2, [FTOK_SUB_ASSIGN] = 2,
    [FTOK_MUL_ASSIGN] = 2, [FTOK_DIV_ASSIGN] = 2, [FTOK_MOD_ASSIGN] = 2, [FTOK_AND_ASSIGN] = 2, [FTOK_OR_ASSIGN] = 2,
    [FTOK_XOR_ASSIGN] = 2, [FTOK_SHL_ASSIGN] = 3, [FTOK_SHR_ASSIGN] = 3, [FTOK_HASH] = 1, [FTOK_HASHHASH] = 2,
};

// Moves f's text position forward to `target`, with its line: the bulk emitter leaves both behind while it takes the
// window's tokens, and brings them up where something reads them (a directive, a macro's expansion, fast_lex_one).
static inline void fast_pp_sync_file(FastIncludeFile* f, const uint8_t* target)
{
    if (f->ptr < target)
    {
        f->line += fast_count_newlines(f->ptr, target);
        f->ptr = target;
    }
}

// The punctuators of two characters by three tables: the first character's class times eight, the second character's
// class, and the pair's kind by the two classes (0 where the two characters are no punctuator). "##" has no class: its
// first character is one the lexer's rare branch looks at anyway.
_Alignas(64) static const uint8_t fast_pair_first[128] = {
    ['-'] = 1 << 3, ['+'] = 2 << 3, ['*'] = 3 << 3, ['%'] = 4 << 3, ['&'] = 5 << 3, ['|'] = 6 << 3, ['^'] = 7 << 3,
    ['<'] = 8 << 3, ['>'] = 9 << 3, ['='] = 10 << 3, ['!'] = 11 << 3, ['/'] = 12 << 3,
};

_Alignas(64) static const uint8_t fast_pair_second[128] = {
    ['='] = 1, ['>'] = 2, ['-'] = 3, ['+'] = 4, ['&'] = 5, ['|'] = 6, ['<'] = 7,
};

_Alignas(64) static const uint8_t fast_pair_kind[128] = {
    [(1 << 3) | 2] = FTOK_ARROW, [(1 << 3) | 3] = FTOK_DEC, [(1 << 3) | 1] = FTOK_SUB_ASSIGN,
    [(2 << 3) | 4] = FTOK_INC, [(2 << 3) | 1] = FTOK_ADD_ASSIGN,
    [(3 << 3) | 1] = FTOK_MUL_ASSIGN,
    [(4 << 3) | 1] = FTOK_MOD_ASSIGN,
    [(5 << 3) | 5] = FTOK_LAND, [(5 << 3) | 1] = FTOK_AND_ASSIGN,
    [(6 << 3) | 6] = FTOK_LOR, [(6 << 3) | 1] = FTOK_OR_ASSIGN,
    [(7 << 3) | 1] = FTOK_XOR_ASSIGN,
    [(8 << 3) | 7] = FTOK_LSHIFT, [(8 << 3) | 1] = FTOK_LE,
    [(9 << 3) | 2] = FTOK_RSHIFT, [(9 << 3) | 1] = FTOK_GE,
    [(10 << 3) | 1] = FTOK_EQ,
    [(11 << 3) | 1] = FTOK_NE,
    [(12 << 3) | 1] = FTOK_DIV_ASSIGN,
};

// A character's class for the window's lexer, one bit a property (a byte of 128 and more has the class of a byte with
// no token of its own): fast_lex_one's whitespace; a literal's quote; a byte whose token the lexer's rare branch
// decides ('#', which is "#" or half of "##") or leaves to fast_lex_one (a backslash, and every character with no
// token kind); an identifier's or a number's character; and a '.'. test-direct checks it against fast_ascii_to_kind
// and fast_char_class.
#define BUSTER_FCLASS_SPACE    0x01u
#define BUSTER_FCLASS_QUOTE    0x02u
#define BUSTER_FCLASS_HARD     0x04u
#define BUSTER_FCLASS_RUN      0x08u
#define BUSTER_FCLASS_DOT      0x10u
_Alignas(64) static const uint8_t fast_lex_class[128] = {
    0x04, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04, 0x01, 0x01, 0x01, 0x01, 0x01, 0x04, 0x04,
    0x04, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04,
    0x01, 0x00, 0x02, 0x04, 0x08, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x10, 0x00,
    0x08, 0x08, 0x08, 0x08, 0x08, 0x08, 0x08, 0x08, 0x08, 0x08, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x04, 0x08, 0x08, 0x08, 0x08, 0x08, 0x08, 0x08, 0x08, 0x08, 0x08, 0x08, 0x08, 0x08, 0x08, 0x08,
    0x08, 0x08, 0x08, 0x08, 0x08, 0x08, 0x08, 0x08, 0x08, 0x08, 0x08, 0x00, 0x04, 0x00, 0x00, 0x08,
    0x04, 0x08, 0x08, 0x08, 0x08, 0x08, 0x08, 0x08, 0x08, 0x08, 0x08, 0x08, 0x08, 0x08, 0x08, 0x08,
    0x08, 0x08, 0x08, 0x08, 0x08, 0x08, 0x08, 0x08, 0x08, 0x08, 0x08, 0x00, 0x00, 0x00, 0x00, 0x04,
};

_Alignas(64) static const uint8_t fast_iota64_plus1[64] = {
    1,  2,  3,  4,  5,  6,  7,  8,  9,  10, 11, 12, 13, 14, 15, 16,
    17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32,
    33, 34, 35, 36, 37, 38, 39, 40, 41, 42, 43, 44, 45, 46, 47, 48,
    49, 50, 51, 52, 53, 54, 55, 56, 57, 58, 59, 60, 61, 62, 63, 64,
};

// The class of the byte after each byte, for the window's lexer: the second character's class in a two-character
// punctuator (fast_pair_second's, the low three bits), whether it goes on with an identifier's or a number's run
// (BUSTER_FCLASS_RUN), whether it makes a '.' before it a number's or an ellipsis's (a digit or a '.', in
// BUSTER_FCLASS_DOT's place), and whether a run that ends before it is fast_lex_one's (BUSTER_FNEXT_AFTER: a quote,
// which the run may prefix, or a backslash, which may splice it). test-direct checks it against the tables it restates.
#define BUSTER_FNEXT_AFTER     0x20u
_Alignas(64) static const uint8_t fast_lex_next_class[128] = {
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x20, 0x00, 0x08, 0x00, 0x05, 0x20, 0x00, 0x00, 0x00, 0x04, 0x00, 0x03, 0x10, 0x00,
    0x18, 0x18, 0x18, 0x18, 0x18, 0x18, 0x18, 0x18, 0x18, 0x18, 0x00, 0x00, 0x07, 0x01, 0x02, 0x00,
    0x00, 0x08, 0x08, 0x08, 0x08, 0x08, 0x08, 0x08, 0x08, 0x08, 0x08, 0x08, 0x08, 0x08, 0x08, 0x08,
    0x08, 0x08, 0x08, 0x08, 0x08, 0x08, 0x08, 0x08, 0x08, 0x08, 0x08, 0x00, 0x20, 0x00, 0x00, 0x08,
    0x00, 0x08, 0x08, 0x08, 0x08, 0x08, 0x08, 0x08, 0x08, 0x08, 0x08, 0x08, 0x08, 0x08, 0x08, 0x08,
    0x08, 0x08, 0x08, 0x08, 0x08, 0x08, 0x08, 0x08, 0x08, 0x08, 0x08, 0x00, 0x06, 0x00, 0x00, 0x00,
};

// How far ahead of the block it lexes the window's lexer asks for the text: a step of the scan (into the first-level
// cache; the second level's and two steps ahead measured 0.3 M cycles worse).
#define BUSTER_FWIN_AHEAD      (BUSTER_FSCAN_STEP_BLOCKS * 64u)

// How a window's lexing ended (fast_window_lex).
#define BUSTER_FLEX_LIMIT      0u   // at the limit, with the token before it whole
#define BUSTER_FLEX_FULL       1u   // the window is full, or its span is: the text goes on at the end it gives
#define BUSTER_FLEX_CUT        2u   // the last token that started goes on past the limit: the end is its first byte
#define BUSTER_FLEX_CUT_FULL   3u   // ... past the window's capacity or span

typedef struct FastWindowEnd FastWindowEnd;
struct FastWindowEnd
{
    uint64_t end;            // the first byte past what the window covers
    uint32_t count;
    uint32_t how;            // BUSTER_FLEX_*
};

// Lexes the text's bytes [from, limit) into the window's raw arrays (kinds, lens, starts, the starts from `from`'s
// block's first byte), from pass A's words for those bytes' blocks and one pair more (`words`: at `from`'s block's).
// `from` is a token's first byte or stands between tokens. The limit is a place no token crosses (a directive's '#', a
// line's end) or a block's first byte, and every block has 65 readable bytes from its first. The window ends at the
// limit, when it is full, or BUSTER_FWIN_SPAN from its origin, and never inside a token: one that goes on is left to
// the next window, from its first byte. `last` is the text's last byte (the text itself where it is empty).
//
// 64 bytes a step on the text's own grid, and no block stops: a comment's bytes are blanks and a literal is one token,
// from its opening quote to its tail's last byte, so nothing is decided on a '/' or a quote. A block does no branch on
// its tokens but a rare one, and reads nothing back from the window (a 64-byte store that crosses a cache line does
// not forward to a load on Zen 5): what crosses its end is carried in registers, a token that goes on (its first
// byte's offset and its place in the window; its length is written when its end is found). A byte's class and the
// class of the byte after it are a lookup each, from the block's bytes and from the bytes one further on: the runs'
// ends, the '.' that fast_lex_one takes and the two-character punctuators' second characters come from the second
// without a shift across the block's end. The punctuators are a lookup by the two characters' classes. The tokens'
// kinds, first bytes and last bytes are three compresses: a token's last byte is a run's last, a literal's tail's
// last, a punctuator's only or a pair's second, so the n-th last byte is the n-th token's and a length is the
// difference.
//
// The rare branch: where two pair candidates touch ("<<=", "a+++b") or one is at the last byte, the candidates at even
// places of each run of them are taken (the longest match from the left) and what fast_lex_one lexes is marked; a '.'
// before a digit or a '.' (a number's, an ellipsis's); a '#', which is "#" or with the next one "##"; a backslash and
// a byte with no token kind; and a run that ends before a quote or a backslash, whose token may be a literal's prefix,
// a number with a digit separator, or a spliced name (fast_lex_one's: it reads the literal with its prefix).
static BUSTER_DIRECT_HOT FastWindowEnd fast_window_lex(FastWindow* w, const uint8_t* text, const uint64_t* words, uint64_t from, uint64_t limit, const uint8_t* last)
{
    // The window's arrays are one region (fast_pp_init): one register addresses the three.
    uint8_t* const wk = w->kinds;
    uint8_t* const wl = wk + BUSTER_FWIN_LENS_OFFSET;
    uint16_t* const ws = (uint16_t*)(void*)(wk + BUSTER_FWIN_STARTS_OFFSET);
    const __m512i v_kind_lo = _mm512_load_si512((const void*)(fast_ascii_to_kind));
    const __m512i v_kind_hi = _mm512_load_si512((const void*)(fast_ascii_to_kind + 64));
    const __m512i v_class_lo = _mm512_load_si512((const void*)(fast_lex_class));
    const __m512i v_class_hi = _mm512_load_si512((const void*)(fast_lex_class + 64));
    const __m512i v_next_lo = _mm512_load_si512((const void*)(fast_lex_next_class));
    const __m512i v_next_hi = _mm512_load_si512((const void*)(fast_lex_next_class + 64));
    const __m512i v_first_lo = _mm512_load_si512((const void*)(fast_pair_first));
    const __m512i v_first_hi = _mm512_load_si512((const void*)(fast_pair_first + 64));
    const __m512i v_pair_lo = _mm512_load_si512((const void*)(fast_pair_kind));
    const __m512i v_pair_hi = _mm512_load_si512((const void*)(fast_pair_kind + 64));
    const __m512i v_iota = _mm512_load_si512((const void*)fast_iota64);
    const __m512i v_iota1 = _mm512_load_si512((const void*)fast_iota64_plus1);
    const __m512i v_sign_bit = _mm512_set1_epi8((char)0x80);
    const __m512i v_space_bit = _mm512_set1_epi8((char)BUSTER_FCLASS_SPACE);
    const __m512i v_quote_bit = _mm512_set1_epi8((char)BUSTER_FCLASS_QUOTE);
    const __m512i v_hard_bit = _mm512_set1_epi8((char)BUSTER_FCLASS_HARD);
    const __m512i v_run_bit = _mm512_set1_epi8((char)BUSTER_FCLASS_RUN);
    const __m512i v_dot_bit = _mm512_set1_epi8((char)BUSTER_FCLASS_DOT);
    const __m512i v_after_bit = _mm512_set1_epi8((char)BUSTER_FNEXT_AFTER);
    const __m512i v_second_bits = _mm512_set1_epi8(7);
    const uint64_t even_bits = UINT64_C(0x5555555555555555);
    const uint64_t top_bit = UINT64_C(1) << 63;
    // A slot past the window's tokens for the stores that have nothing to write.
    const uint32_t spare = BUSTER_FWIN_CAPACITY + 127u;
    const uint64_t base = from & ~UINT64_C(63);
    const uint64_t span_end = base + BUSTER_FWIN_SPAN;
    const uint64_t* m = words;
    uint64_t block = base;
    uint64_t live = ~UINT64_C(0) << (from & 63u);
    uint32_t n = 0;
    // What crosses a block's end.
    uint64_t run_carry = 0;       // the block's first byte goes on with the run of the byte before
    uint64_t open_in = 0;         // the last token that started hasn't ended
    uint32_t open_index = spare;  // ... its place in the window
    uint64_t open_start = from;   // ... and its first byte

    while (block < limit && n + 64u <= BUSTER_FWIN_CAPACITY && block < span_end)
    {
        // The text a scan's step ahead, asked for while this block's tokens are made: pass A is the text's first
        // reader, and reads faster than memory delivers; here the wait is behind work (#3703's record: 0.9 M cycles
        // of sqlite3.c's front). Never past the text's last byte: a header is shorter than a step, and an address
        // with no page behind it is a walk of the page tables that finds none, for every block.
        const uint8_t* const ahead = text + block + BUSTER_FWIN_AHEAD;
        _mm_prefetch((const char*)(ahead < last ? ahead : last), _MM_HINT_T0);
        if (limit - block < 64u)
        {
            live &= ~(~UINT64_C(0) << (limit - block));
        }
        // A block whose bytes here are all comments' holds no token and ends none (no token goes on into a comment):
        // its words say so, and its text isn't read. A third of the blocks sqlite3.c's windows read (#3703's record).
        if ((~m[0] & live) == 0 && open_in == 0)
        {
            run_carry = 0;
            block += 64u;
            m += 2;
            live = ~UINT64_C(0);
            continue;
        }
        const __m512i v = _mm512_loadu_si512((const void*)(text + block));
        const __m512i v1 = _mm512_loadu_si512((const void*)(text + block + 1u));
        // The tables are indexed by seven bits: a byte of 128 and more has no kind and no class of its own (it is
        // fast_lex_one's below), and none as the byte after another.
        const uint64_t ascii = _mm512_testn_epi8_mask(v, v_sign_bit);
        const __m512i kinds_raw = _mm512_maskz_permutex2var_epi8(ascii, v_kind_lo, v, v_kind_hi);
        const __m512i classes = _mm512_maskz_permutex2var_epi8(ascii, v_class_lo, v, v_class_hi);
        const __m512i next_classes = _mm512_maskz_permutex2var_epi8(_mm512_testn_epi8_mask(v1, v_sign_bit), v_next_lo, v1, v_next_hi);
        const __m512i first_classes = _mm512_maskz_permutex2var_epi8(ascii, v_first_lo, v, v_first_hi);
        __m512i pair_kinds = _mm512_permutex2var_epi8(v_pair_lo, _mm512_ternarylogic_epi32(first_classes, next_classes, v_second_bits, 0xf8), v_pair_hi);
        const uint64_t comment = m[0];
        const uint64_t tail = m[1];
        const uint64_t tail_after = m[3] & 1u;
        const uint64_t code = ~comment & ~tail & live;
        const uint64_t tails = tail & live;
        const uint64_t solid = _mm512_testn_epi8_mask(classes, v_space_bit) & code;
        const uint64_t runs = _mm512_test_epi8_mask(classes, v_run_bit) & code;
        const uint64_t quotes = _mm512_test_epi8_mask(classes, v_quote_bit) & code;
        const uint64_t hard = (_mm512_test_epi8_mask(classes, v_hard_bit) | ~ascii) & code;
        const uint64_t run_goes_on = runs & _mm512_test_epi8_mask(next_classes, v_run_bit);
        const uint64_t puncts = solid & ~runs & ~quotes;
        uint64_t candidates = _mm512_test_epi8_mask(pair_kinds, pair_kinds) & puncts;
        const uint64_t dots = _mm512_test_epi8_mask(_mm512_and_si512(classes, next_classes), v_dot_bit) & code;
        const uint64_t prefixes = runs & _mm512_test_epi8_mask(next_classes, v_after_bit);
        uint64_t pairs = candidates;
        uint64_t scalars = hard | dots;
        if (__builtin_expect(((candidates & ((candidates >> 1) | top_bit)) | scalars) != 0, 0))
        {
            // A '#' is its own token, or with a '#' right after it "##": a candidate like the tables' pairs.
            const uint64_t hashes = _mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('#')) & code;
            if (hashes != 0)
            {
                const uint64_t doubled = hashes & _mm512_cmpeq_epi8_mask(v1, _mm512_set1_epi8('#'));
                pair_kinds = _mm512_mask_mov_epi8(pair_kinds, doubled, _mm512_set1_epi8(FTOK_HASHHASH));
                candidates |= doubled;
                scalars &= ~hashes;
            }
            // A taken pair uses up the next candidate's first character: of each run of candidates, the ones at even
            // places from its start. A pair before a candidate (the third character may go on with it) and a pair at
            // the last byte (its second and third characters are not in this block: the next block lexes them as its
            // own tokens, which fast_pp_window_pass passes or lexes again after this one) are fast_lex_one's.
            const uint64_t candidate_starts = candidates & ~(candidates << 1);
            const uint64_t from_even = candidates & ~(candidates + (candidate_starts & even_bits));
            pairs = (from_even & even_bits) | (candidates & ~from_even & ~even_bits);
            scalars |= pairs & ((candidates >> 1) | top_bit);
        }
        // A token starts at a byte of code that is no space, no run's byte after another and no pair's second
        // character, and ends at one that is no run's byte before another, no pair's first character and no quote with
        // a tail after it, or at a tail's last byte. The first end is the token's that came from the blocks before.
        const uint64_t tail_follows = (tail >> 1) | (tail_after << 63);
        const uint64_t tok_starts = solid & ~((runs & ((runs << 1) | run_carry)) | (pairs << 1));
        const uint64_t tok_ends = (solid & ~(run_goes_on | pairs | (quotes & tail_follows))) | (tails & ~tail_follows);
        const uint64_t own_ends = tok_ends & (tok_ends - open_in);
        // The token that came from the blocks before ends here, and its length is known (or it goes on: the length so
        // far, written again by the block that ends it). A length past a byte is 0, a literal's; a run so long is
        // fast_lex_one's.
        const uint64_t carried_len = block + _tzcnt_u64(tok_ends) + 1u - open_start;
        wl[open_in != 0 ? open_index : spare] = (uint8_t)(carried_len <= 255u ? carried_len : 0u);
        if (__builtin_expect((carried_len & (UINT64_C(0) - run_carry)) > 255u, 0))
        {
            wk[open_index] = BUSTER_FWIN_SCALAR;
        }

        const uint32_t m_count = (uint32_t)__builtin_popcountll(tok_starts);
        const __m512i comp_kinds = _mm512_maskz_compress_epi8(tok_starts, _mm512_mask_blend_epi8(pairs, kinds_raw, pair_kinds));
        const __m512i comp_pos = _mm512_maskz_compress_epi8(tok_starts, v_iota);
        const __m512i comp_ends = _mm512_maskz_compress_epi8(own_ends, v_iota1);
        _mm512_storeu_si512((void*)(wk + n), comp_kinds);
        _mm512_storeu_si512((void*)(wl + n), _mm512_sub_epi8(comp_ends, comp_pos));
        const __m512i v_offset = _mm512_set1_epi16((short)(block - base));
        _mm512_storeu_si512((void*)(ws + n), _mm512_add_epi16(v_offset, _mm512_cvtepu8_epi16(_mm512_castsi512_si256(comp_pos))));
        if (__builtin_expect(m_count > 32u, 0))
        {
            _mm512_storeu_si512((void*)(ws + n + 32u), _mm512_add_epi16(v_offset, _mm512_cvtepu8_epi16(_mm512_extracti64x4_epi64(comp_pos, 1))));
        }
        if (__builtin_expect((scalars | prefixes) != 0, 0))
        {
            // Marked, with the bytes it has as the window splits the text: a pair's two, any other's one.
            uint64_t rest = scalars & tok_starts;
            while (rest != 0)
            {
                const uint32_t bit = (uint32_t)__builtin_ctzll(rest);
                const uint32_t idx = n + (uint32_t)__builtin_popcountll(tok_starts & _bzhi_u64(~UINT64_C(0), bit));
                wk[idx] = BUSTER_FWIN_SCALAR;
                wl[idx] = (uint8_t)(1u + (uint32_t)((pairs >> bit) & 1u));
                rest &= rest - 1u;
            }
            // A run that ends before a quote or a backslash: its token, which started in this block (the last start at
            // or before the run's last byte) or came from the block before.
            rest = prefixes;
            while (rest != 0)
            {
                const uint32_t bit = (uint32_t)__builtin_ctzll(rest);
                const uint64_t before = tok_starts & _bzhi_u64(~UINT64_C(0), bit + 1u) & runs;
                const uint64_t gap = ~runs & _bzhi_u64(~UINT64_C(0), bit);
                const bool here = before != 0 && (63u - (uint32_t)_lzcnt_u64(before)) >= (gap != 0 ? 64u - (uint32_t)_lzcnt_u64(gap) : 0u);
                const uint32_t idx = here ? n + (uint32_t)__builtin_popcountll(tok_starts & _bzhi_u64(~UINT64_C(0), bit + 1u)) - 1u : open_index;
                wk[idx] = BUSTER_FWIN_SCALAR;
                rest &= rest - 1u;
            }
        }

        // What crosses into the next block: whether the last byte's run goes on, and the last token that started, if
        // it hasn't ended (a run that goes on, a literal whose tail does).
        const uint64_t open_out = ((run_goes_on | ((quotes | tails) & tail_follows)) >> 63);
        open_start = tok_starts != 0 ? block + 63u - _lzcnt_u64(tok_starts) : open_start;
        open_index = tok_starts != 0 ? n + m_count - 1u : open_index;
        run_carry = run_goes_on >> 63;
        open_in = open_out;
        n += m_count;
        block += 64u;
        m += 2;
        live = ~UINT64_C(0);
    }

    const bool reached = block >= limit;
    FastWindowEnd result = { .end = reached ? limit : block, .count = n, .how = reached ? BUSTER_FLEX_LIMIT : BUSTER_FLEX_FULL };
    // A window never ends inside a token: one that goes on is lexed again by the next window.
    if (open_in != 0)
    {
        result = (FastWindowEnd){ .end = open_start, .count = open_index, .how = reached ? BUSTER_FLEX_CUT : BUSTER_FLEX_CUT_FULL };
    }
    return result;
}

// Where the directive's line that holds byte `from` ends, by the scan's words: the first newline at or after `from`
// and before `limit` that is code and that no line splice takes ('\\' '\n', '\\' '\r' '\n': fast_lex_one's). `limit`
// where the line goes on to it. A block comment's newlines are its bytes, and so is the newline of a line comment that
// a splice carries on. Every block before `limit` has 64 readable bytes.
static uint64_t fast_scan_line_end(const FastScan* scan, const uint8_t* text, uint64_t from, uint64_t limit)
{
    const __m512i v_newline = _mm512_set1_epi8('\n');
    uint64_t result = limit;
    uint64_t block = from & ~UINT64_C(63);
    uint64_t live = ~UINT64_C(0) << (from & 63u);
    bool found = false;
    while (!found && block < limit)
    {
        const uint64_t* const m = fast_scan_words(scan, block >> 6);
        uint64_t newlines = _mm512_cmpeq_epi8_mask(_mm512_loadu_si512((const void*)(text + block)), v_newline) & ~m[0] & ~m[1] & live;
        if (limit - block < 64u)
        {
            newlines &= ~(~UINT64_C(0) << (limit - block));
        }
        while (!found && newlines != 0)
        {
            const uint64_t at = block + (uint64_t)__builtin_ctzll(newlines);
            const uint64_t before = at - ((at != 0 && text[at - 1u] == '\r') ? 1u : 0u);
            found = !(before != 0 && text[before - 1u] == '\\');
            result = found ? at : result;
            newlines &= newlines - 1u;
        }
        block += 64u;
        live = ~UINT64_C(0);
    }
    return result;
}

// Lexes a window of f's text from `p`: to the next directive line, the scan's end or the file's tail, and for a line's
// window (`line_mode`) to the newline that ends the line, as fast_lex_one's stop_at_eol does. `fresh`: `p` is a reader's
// place, between tokens (a file's ptr), which the scan is asked about; else the window goes on where the last one
// ended (its lex_ptr). Its tokens are fast_lex_one's tokens of the same text, byte for byte, or are marked as
// fast_lex_one's (BUSTER_FWIN_SCALAR), which the readers lex there:
//   - a '.' before a digit or a '.', a two-character punctuator before a character that could go on with it ("<<=",
//     ">>=") or at a block's last byte, an identifier or number of more than 255 bytes, a backslash (a splice between
//     tokens, a stray one), a byte that is neither ASCII nor a C character, an identifier or a number right before a
//     quote or a backslash (a literal's prefix, a digit separator, a spliced name);
//   - a number before a '.' or with an exponent's sign is a plain run here, and its readers look at the byte after it;
//   - a literal is a token whatever it holds, and its own lexer refuses what the direct path doesn't take.
// A token that no window holds whole (it is longer than a scan's step, or than a window's span) stops the window
// before it for fast_lex_one (BUSTER_FWIN_STOP_SCALAR).
static BUSTER_DIRECT_HOT void fast_pp_lex_window(FastPP* pp, FastIncludeFile* f, const uint8_t* p, bool line_mode, bool fresh)
{
    FastWindow* const w = &pp->win;
    const uint8_t* const text = f->base;
    const uint64_t size = (uint64_t)(f->end - text);
    const uint64_t at = (uint64_t)(p - text);
    FastScan* const scan = &f->scan;
    FastWindowEnd lexed = { .end = at, .count = 0, .how = BUSTER_FLEX_LIMIT };
    uint32_t stop = BUSTER_FWIN_STOP_SCALAR;
    bool cut = false;
    bool covered;
    if (fresh)
    {
        (void)fast_pp_scan_at(pp, f, at, f->at_bol);
        covered = true;
    }
    else
    {
        // A token cut at the scan's end needs the blocks after it before it is lexed again.
        covered = fast_pp_scan_on(pp, f, at, w->cut);
    }
    if (pp->bailout)
    {
        stop = BUSTER_FWIN_STOP_BAIL;
    }
    else if (covered)
    {
        bool directive = false;
        uint64_t limit = fast_scan_limit(scan, size, at, &directive);
        const uint64_t scanned = (uint64_t)scan->end_block * 64u;
        stop = directive ? BUSTER_FWIN_STOP_DIRECTIVE : BUSTER_FWIN_STOP_CAPACITY;
        if (limit >= f->tail_at)
        {
            limit = f->tail_at;
            stop = BUSTER_FWIN_STOP_TAIL;
        }
        if (line_mode)
        {
            const uint64_t line_end = fast_scan_line_end(scan, text, at, limit);
            stop = line_end < limit ? BUSTER_FWIN_STOP_EOL : stop;
            limit = line_end;
        }
        if (at < limit)
        {
            lexed = fast_window_lex(w, text, fast_scan_words(scan, at >> 6), at, limit, text + (size != 0 ? size - 1u : 0u));
        }
        if (lexed.how == BUSTER_FLEX_FULL)
        {
            stop = BUSTER_FWIN_STOP_CAPACITY;
        }
        else if (lexed.how == BUSTER_FLEX_CUT && stop == BUSTER_FWIN_STOP_CAPACITY && limit == scanned && !scan->ended)
        {
            // The token goes on in the blocks the scan takes next.
            cut = true;
        }
        else if (lexed.how == BUSTER_FLEX_CUT && stop == BUSTER_FWIN_STOP_TAIL)
        {
            // It reaches into the file's tail: fast_lex_one's, from its first byte.
        }
        else if (lexed.how != BUSTER_FLEX_LIMIT)
        {
            // Past the window's span, or past a place no token crosses: the tokens before it, then fast_lex_one.
            stop = lexed.count != 0 ? BUSTER_FWIN_STOP_CAPACITY : BUSTER_FWIN_STOP_SCALAR;
        }
    }
    w->count = lexed.count;
    w->pos = 0;
    w->origin = (uint32_t)(at & ~UINT64_C(63));
    w->serial = f->serial;
    w->generation += 1u;
    w->lex_ptr = text + lexed.end;
    w->stop = (uint8_t)stop;
    w->line_mode = line_mode;
    w->resolved = false;
    w->cut = cut;
}

// Passes the window's tokens that start before the file's byte `offset`. False where the last of them goes on past it:
// what moved the position there split the text another way than the window (fast_lex_one takes "<<=" where the window
// has "<<" and "=="; a pair at a block's last byte takes the first byte of the next block's pair), and the text is lexed
// again from the position. A string has no length here: whatever passed its first byte took it whole.
static inline bool fast_pp_window_pass(FastWindow* w, uint32_t offset)
{
    const uint32_t count = w->count;
    const uint16_t* const starts = w->starts;
    const uint32_t rel = offset > w->origin ? offset - w->origin : 0u;
    uint32_t i = w->pos;
    bool whole = true;
    while (i < count && starts[i] < rel)
    {
        i += 1u;
    }
    if (i > w->pos)
    {
        const uint32_t last = i - 1u;
        const uint32_t kind = w->kinds[last];
        uint32_t length = 1u;
        if (kind > FTOK_STR_LIT && kind < 64u)
        {
            length = fast_punct_len[kind];
        }
        else if (kind != FTOK_STR_LIT)
        {
            length = w->lens[last];
        }
        whole = starts[last] + length <= rel;
    }
    w->pos = i;
    return whole;
}

// Moves the window's place to the first token at or after f's text position, or drops the window where the position
// is past it, inside one of its tokens, or it is another file's.
static inline bool fast_pp_window_seek(FastPP* pp, const FastIncludeFile* f)
{
    FastWindow* const w = &pp->win;
    const bool covers = w->serial == f->serial && f->ptr <= w->lex_ptr && fast_pp_window_pass(w, (uint32_t)(f->ptr - f->base));
    if (!covers)
    {
        w->serial = 0;
    }
    return covers;
}

// The window's token `t` as fast_lex_one gives it, with `flags`; `*out_end` is where its text ends.
static FastTok fast_pp_window_tok(FastPP* pp, const FastIncludeFile* f, uint32_t t, uint32_t flags, const uint8_t** out_end)
{
    const FastWindow* const w = &pp->win;
    const uint8_t* const s = f->base + w->origin + w->starts[t];
    const uint32_t kind = w->kinds[t];
    const uint32_t len = w->lens[t];
    FastTok tok;
    const uint8_t* text_end = s + len;
    if (kind == FTOK_IDENT)
    {
        uint8_t ident_kind = FTOK_IDENT;
        const uint32_t id = fast_ident_lookup(&pp->idents, s, len, &ident_kind);
        if (__builtin_expect(id == 0, 0))
        {
            fast_pp_bail(pp, "ident table full");
            tok = fast_tok_make(FTOK_EOF, flags, 0, 0);
            text_end = f->end;
        }
        else
        {
            tok = fast_tok_make(ident_kind, flags, 0, id);
        }
    }
    else if (kind == FTOK_INT_LIT)
    {
        const FastLexed lexed = fast_lex_number(pp, s, f->end, flags);
        tok = lexed.tok;
        text_end = lexed.p;
    }
    else if (kind == FTOK_STR_LIT)
    {
        const FastLexed lexed = fast_lex_string(pp, s, f->end, flags, 0);
        tok = lexed.tok;
        text_end = lexed.p;
    }
    else if (kind == FTOK_CHAR_LIT)
    {
        const FastLexed lexed = fast_lex_char(pp, s, f->end, flags, 0);
        tok = lexed.tok;
        text_end = lexed.p;
    }
    else
    {
        tok = fast_tok_make(kind, flags, 0, 0);
        text_end = s + fast_punct_len[kind & 63u];
    }
    *out_end = text_end;
    return tok;
}

// Whether the number whose run of digits and letters is s[0..len) goes on past it, as fast_lex_number takes it: a '.'
// follows, or a sign after an exponent's letter.
static inline bool fast_number_goes_on(const uint8_t* s, uint32_t len)
{
    const uint8_t after = s[len];
    const uint8_t last = s[len - 1u] | 0x20u;
    return after == '.' || ((after == '+' || after == '-') && (last == 'e' || last == 'p'));
}

// The first of the window's tokens t0 to t1 that fast_pp_window_convert can't take, or t1: a token the window left to
// fast_lex_one, a string longer than its length byte holds, and a number that goes on past its run (fast_lex_number
// takes the '.' or the exponent's sign after it, which are the window's next tokens).
static uint32_t fast_pp_window_limit(const FastWindow* w, const uint8_t* base, uint32_t t0, uint32_t t1)
{
    const __m512i v_string = _mm512_set1_epi8(FTOK_STR_LIT);
    const __m512i v_number = _mm512_set1_epi8(FTOK_INT_LIT);
    uint32_t limit = t1;
    for (uint32_t t = t0; t < limit; t += 64u)
    {
        const __m512i kinds = _mm512_loadu_si512((const void*)(w->kinds + t));
        const __m512i lens = _mm512_loadu_si512((const void*)(w->lens + t));
        const __mmask64 live = _bzhi_u64(~UINT64_C(0), limit - t < 64u ? limit - t : 64u);
        uint64_t refused = (_mm512_testn_epi8_mask(kinds, kinds) | (_mm512_cmpeq_epi8_mask(kinds, v_string) & _mm512_testn_epi8_mask(lens, lens))) & live;
        uint64_t numbers = _mm512_cmpeq_epi8_mask(kinds, v_number) & live & (_blsi_u64(refused) - 1u);
        while (numbers != 0)
        {
            const uint32_t k = (uint32_t)__builtin_ctzll(numbers);
            numbers &= numbers - 1u;
            if (fast_number_goes_on(base + w->origin + w->starts[t + k], w->lens[t + k]))
            {
                refused |= UINT64_C(1) << k;
                numbers = 0;
            }
        }
        limit = refused != 0 ? t + (uint32_t)__builtin_ctzll(refused) : limit;
    }
    return limit;
}

// The window's tokens t0 to t1 (none of them one fast_pp_window_limit refuses) as fast_lex_one gives them, into `out`
// (room for 15 more), each with BUSTER_FTOK_SPACE where text stands between it and the token before it: blanks, a
// comment, a newline (before the first, the text from *io_end; *io_end is set to where the last ends). No token gets
// BUSTER_FTOK_BOL: the directives and the macro calls that take these tokens never ask (fast_pp_single_token asks
// fast_lex_one's own token). Sixteen tokens at a time: their ends from the window's starts and lengths (a punctuator's
// by its kind), the gaps by comparing each start with the end before it, and the tokens' kinds and flags made in
// registers and stored whole; then the tokens with data, the identifiers to look up and the literals to convert, a
// loop over their lanes.
static void fast_pp_window_convert(FastPP* pp, const FastIncludeFile* f, uint32_t t0, uint32_t t1, const uint8_t** io_end, FastTok* out)
{
    const FastWindow* const w = &pp->win;
    const uint8_t* const base = f->base;
    const __m512i v_punct_len = _mm512_loadu_si512((const void*)fast_punct_len);
    const __m512i v_space = _mm512_set1_epi64((int64_t)BUSTER_FTOK_SPACE << 8);
    const __m128i v_one = _mm_set1_epi8(1);
    const __m128i v_sized_max = _mm_set1_epi8(FTOK_STR_LIT - 1);
    const __m512i v_origin = _mm512_set1_epi32((int32_t)w->origin);
    __m512i v_ends = _mm512_set1_epi32((int32_t)(*io_end - base));
    for (uint32_t t = t0; t < t1; t += 16u)
    {
        const uint32_t lanes = t1 - t < 16u ? t1 - t : 16u;
        const __m128i kinds = _mm_loadu_si128((const __m128i*)(w->kinds + t));
        const __m128i lens = _mm_loadu_si128((const __m128i*)(w->lens + t));
        const __m512i starts = _mm512_add_epi32(v_origin, _mm512_cvtepu16_epi32(_mm256_loadu_si256((const __m256i*)(const void*)(w->starts + t))));
        // Identifiers, numbers and literals (kinds 1 to 5) have the window's length.
        const __mmask16 sized = _mm_cmple_epu8_mask(_mm_sub_epi8(kinds, v_one), v_sized_max);
        const __m128i punct_len = _mm512_castsi512_si128(_mm512_permutexvar_epi8(_mm512_castsi128_si512(kinds), v_punct_len));
        const __m512i ends = _mm512_add_epi32(starts, _mm512_cvtepu8_epi32(_mm_mask_blend_epi8(sized, punct_len, lens)));
        const uint32_t space = (uint32_t)_mm512_cmpneq_epi32_mask(starts, _mm512_alignr_epi32(ends, v_ends, 15));
        const __m512i low = _mm512_cvtepu8_epi64(kinds);
        const __m512i high = _mm512_cvtepu8_epi64(_mm_unpackhi_epi64(kinds, kinds));
        const __m512i low_tokens = _mm512_mask_or_epi64(low, (__mmask8)space, low, v_space);
        const __m512i high_tokens = _mm512_mask_or_epi64(high, (__mmask8)(space >> 8), high, v_space);
        // 32-byte stores: a token is read back soon, and Zen 5 forwards a 64-byte store to a narrower load only inside
        // one of its halves and its first cache line.
        FastTok* const o = out + (t - t0);
        _mm256_storeu_si256((__m256i*)(void*)o, _mm512_castsi512_si256(low_tokens));
        _mm256_storeu_si256((__m256i*)(void*)(o + 4), _mm512_extracti64x4_epi64(low_tokens, 1));
        _mm256_storeu_si256((__m256i*)(void*)(o + 8), _mm512_castsi512_si256(high_tokens));
        _mm256_storeu_si256((__m256i*)(void*)(o + 12), _mm512_extracti64x4_epi64(high_tokens, 1));
        uint32_t work = (uint32_t)sized & _bzhi_u32(0xffffu, lanes);
        while (work != 0)
        {
            const uint32_t k = (uint32_t)__builtin_ctz(work);
            work &= work - 1u;
            const uint32_t ti = t + k;
            const uint8_t* const s = base + w->origin + w->starts[ti];
            const uint32_t kind = w->kinds[ti];
            const uint32_t flags = ((space >> k) & 1u) * BUSTER_FTOK_SPACE;
            FastTok tok;
            if (kind == FTOK_IDENT && w->resolved && w->ekinds[ti] == FTOK_IDENT && w->flags[ti] == 0)
            {
                // A plain identifier of a window whose names are resolved: what it emits is itself, its data its id
                // (a keyword's or a macro's name emits something else, or stops the stream: the lookup's below).
                tok = fast_tok_make(FTOK_IDENT, flags, 0, w->data[ti]);
            }
            else if (kind == FTOK_IDENT)
            {
                uint8_t ident_kind = FTOK_IDENT;
                const uint32_t id = fast_ident_lookup(&pp->idents, s, w->lens[ti], &ident_kind);
                if (__builtin_expect(id == 0, 0))
                {
                    fast_pp_bail(pp, "ident table full");
                }
                tok = fast_tok_make(ident_kind, flags, 0, id);
            }
            else if (kind == FTOK_INT_LIT)
            {
                tok = fast_lex_number(pp, s, f->end, flags).tok;
            }
            else if (kind == FTOK_STR_LIT)
            {
                tok = fast_lex_string(pp, s, f->end, flags, 0).tok;
            }
            else
            {
                tok = fast_lex_char(pp, s, f->end, flags, 0).tok;
            }
            o[k] = tok;
        }
        // The last token's end, which the next sixteen's first gap starts from.
        v_ends = _mm512_permutexvar_epi32(_mm512_set1_epi32((int32_t)(lanes - 1u)), ends);
    }
    *io_end = base + (uint32_t)_mm_cvtsi128_si32(_mm512_castsi512_si128(v_ends));
}

// A function-like macro's call whose '(' is the window's token `lparen`, its arguments taken from the window in bulk:
// where the window has the ')' that closes the call and none of the tokens before it is one fast_pp_window_convert
// refuses, the tokens between are converted into exp_buf and the call's arguments (cf->arg_starts, cf->arg_counts,
// *out_arg_count) are their stretches between the commas at depth 1 (a variadic macro's first param_count of them),
// as fast_pp_run_calls's collection splits them. The ')' is the first token at depth 0 (fast_paren_depths). Returns
// that ')''s index, or 0 where the call isn't taken here and nothing was converted.
static uint32_t fast_pp_window_args(FastPP* pp, const FastIncludeFile* f, uint32_t lparen, const FastMacro* m, FastMacroCall* cf,
                                    uint32_t* out_arg_count)
{
    const FastWindow* const w = &pp->win;
    const uint32_t first = lparen + 1u;
    const uint32_t count = w->count;
    const uint32_t base_used = pp->exp_used;
    const __m512i v_lparen = _mm512_set1_epi8(FTOK_LPAREN);
    const __m512i v_rparen = _mm512_set1_epi8(FTOK_RPAREN);
    const __m512i v_comma = _mm512_set1_epi8(FTOK_COMMA);
    uint32_t depth = 1u;
    uint32_t close = 0;
    uint32_t arg_count = 0;
    uint32_t arg_start = 0;
    bool taken = true;
    for (uint32_t b = first; taken && close == 0 && b < count; b += 64u)
    {
        const uint64_t live = _bzhi_u64(~UINT64_C(0), count - b < 64u ? count - b : 64u);
        const __m512i kinds = _mm512_loadu_si512((const void*)(w->kinds + b));
        const uint64_t closing = fast_call_block(_mm512_cmpeq_epi8_mask(kinds, v_lparen), _mm512_cmpeq_epi8_mask(kinds, v_rparen),
                                                 _mm512_cmpeq_epi8_mask(kinds, v_comma), live, &depth, m, cf, base_used, b - first,
                                                 &arg_start, &arg_count);
        taken = closing != UINT64_MAX;
        close = taken && closing != 0 ? b + (uint32_t)__builtin_ctzll(closing) : 0u;
    }
    const uint32_t span = close - first;
    taken = taken && close != 0 && fast_pp_window_limit(w, f->base, first, close) == close && base_used + span + 16u <= pp->exp_cap;
    if (taken)
    {
        *out_arg_count = fast_call_last_arg(cf, base_used, span, arg_start, arg_count);
        const uint8_t* end = f->base + w->origin + w->starts[lparen] + 1u;
        fast_pp_window_convert(pp, f, first, close, &end, pp->exp_buf + base_used);
        pp->exp_used = base_used + span;
    }
    return taken ? close : 0u;
}

// Whether the window holds the ')' that closes the '(' that is its token `lparen` (#3717): a window ends at a line's
// first '#', so then no directive stands between them. The ')' is the first token at depth 0, 64 tokens at a time: a
// block with no '(' before its first ')' at depth 1 (most calls) needs no prefix sum (fast_paren_depths); a depth the
// bytes can't count says no.
static inline bool fast_pp_window_closes(const FastWindow* w, uint32_t lparen)
{
    const __m512i v_lparen = _mm512_set1_epi8(FTOK_LPAREN);
    const __m512i v_rparen = _mm512_set1_epi8(FTOK_RPAREN);
    const uint32_t count = w->count;
    uint32_t depth = 1u;
    uint64_t closing = 0;
    for (uint32_t b = lparen + 1u; closing == 0 && depth < 64u && b < count; b += 64u)
    {
        const uint64_t live = _bzhi_u64(~UINT64_C(0), count - b < 64u ? count - b : 64u);
        const __m512i kinds = _mm512_loadu_si512((const void*)(w->kinds + b));
        const uint64_t opens = _mm512_cmpeq_epi8_mask(kinds, v_lparen) & live;
        const uint64_t closes = _mm512_cmpeq_epi8_mask(kinds, v_rparen) & live;
        closing = _blsi_u64(closes);
        if (depth != 1u || (opens & (closing - 1u)) != 0)
        {
            const __m512i depths = fast_paren_depths(opens, closes, depth);
            closing = _blsi_u64(_mm512_testn_epi8_mask(depths, depths) & closes);
            depth = (uint32_t)(int32_t)(int8_t)_mm_extract_epi8(_mm512_extracti32x4_epi32(depths, 3), 15);
        }
    }
    return closing != 0;
}

// The rest of a directive's line into `out` (room for `capacity` tokens and 15 more): the tokens fast_pp_read_tok
// would give one at a time up to the line's end, the window's in bulk (fast_pp_window_convert) and fast_pp_read_tok's
// where the window has none to give (a token it left to fast_lex_one, a splice, the window's end). Returns how many
// tokens the line has, or capacity + 1 where it has more.
static uint32_t fast_pp_read_line(FastPP* pp, FastIncludeFile* f, FastTok* out, uint32_t capacity)
{
    FastWindow* const w = &pp->win;
    uint32_t n = 0;
    bool done = false;
    while (!done)
    {
        // A line's window ends where the line does: its tokens are the line's.
        if (fast_pp_window_seek(pp, f) && w->line_mode && w->pos < w->count)
        {
            const uint32_t t0 = w->pos;
            const uint32_t limit = fast_pp_window_limit(w, f->base, t0, w->count);
            const uint32_t t1 = limit - t0 <= capacity - n ? limit : t0 + (capacity - n);
            if (t1 > t0)
            {
                const uint8_t* end = f->ptr;
                fast_pp_window_convert(pp, f, t0, t1, &end, out + n);
                n += t1 - t0;
                w->pos = t1;
                fast_pp_sync_file(f, end);
                f->at_bol = false;
            }
            // The line's end, where the window took it all: fast_pp_read_tok's end of the line.
            done = t1 == w->count && w->stop == BUSTER_FWIN_STOP_EOL;
            if (done)
            {
                fast_pp_sync_file(f, w->lex_ptr);
            }
        }
        if (!done)
        {
            FastTok tok;
            fast_pp_read_tok(pp, f, true, &tok);
            if (tok.kind != FTOK_EOF)
            {
                if (n < capacity)
                {
                    out[n] = tok;
                }
                n += 1u;
            }
            done = tok.kind == FTOK_EOF || n > capacity || pp->bailout;
        }
    }
    return n;
}

// The next token of f's text for the directives and for a macro call's arguments: fast_lex_one's token and its state
// after it (f->ptr, f->line, f->at_bol), from the window where the bytes before the token are horizontal space (and
// newlines, for a reader that crosses lines). fast_lex_one lexes it where they hold a comment or a splice, and
// wherever the window stops.
static BUSTER_DIRECT_HOT void fast_pp_read_tok(FastPP* pp, FastIncludeFile* f, bool stop_at_eol, FastTok* out_tok)
{
    FastWindow* const w = &pp->win;
    bool lexed_here = false;
    bool done = false;
    while (!done)
    {
        if (fast_pp_window_seek(pp, f))
        {
            if (w->pos < w->count)
            {
                const uint32_t t = w->pos;
                const uint8_t* const s = f->base + w->origin + w->starts[t];
                const uint8_t* gap = f->ptr;
                uint32_t flags = f->at_bol ? BUSTER_FTOK_BOL : 0u;
                uint32_t newlines = 0;
                bool plain = true;
                bool at_eol = false;
                while (gap < s)
                {
                    const uint8_t c = *gap;
                    if (c == '\n')
                    {
                        if (stop_at_eol)
                        {
                            at_eol = true;
                            break;
                        }
                        newlines += 1u;
                        flags |= BUSTER_FTOK_SPACE | BUSTER_FTOK_BOL;
                    }
                    else if ((fast_char_class[c] & 8u) != 0)
                    {
                        flags |= BUSTER_FTOK_SPACE;
                    }
                    else
                    {
                        plain = false;
                        break;
                    }
                    gap += 1;
                }
                if (at_eol)
                {
                    f->ptr = gap;
                    *out_tok = fast_tok_make(FTOK_EOF, 0, 0, 0);
                    return;
                }
                if (plain && w->kinds[t] != BUSTER_FWIN_SCALAR)
                {
                    const uint8_t* text_end = s;
                    f->line += newlines;
                    *out_tok = fast_pp_window_tok(pp, f, t, flags, &text_end);
                    if (w->kinds[t] == FTOK_STR_LIT)
                    {
                        // Its line splices, as fast_lex_one counts them.
                        f->line += fast_count_newlines(s, text_end);
                    }
                    f->ptr = text_end;
                    f->at_bol = false;
                    w->pos = t + 1u;
                    return;
                }
                done = true;
            }
            else if (w->stop == BUSTER_FWIN_STOP_CAPACITY)
            {
                fast_pp_lex_window(pp, f, w->lex_ptr, w->line_mode, false);
                lexed_here = true;
            }
            else if (w->stop == BUSTER_FWIN_STOP_EOL && stop_at_eol)
            {
                // Nothing but space and comments up to the newline that ends the line.
                fast_pp_sync_file(f, w->lex_ptr);
                *out_tok = fast_tok_make(FTOK_EOF, 0, 0, 0);
                return;
            }
            else
            {
                done = true;
            }
        }
        else if (!lexed_here && (uint64_t)(f->ptr - f->base) < f->tail_at)
        {
            fast_pp_lex_window(pp, f, f->ptr, stop_at_eol, true);
            lexed_here = true;
        }
        else
        {
            done = true;
        }
    }
    f->ptr = fast_lex_one(pp, f->ptr, f->end, &f->line, &f->at_bol, stop_at_eol, out_tok);
}

// Goes on at byte `p` of f's text after a macro's name or its arguments: in the window where it reaches that far, or
// with a new one from `p`, where no line starts.
static inline void fast_pp_window_goto(FastPP* pp, FastIncludeFile* f, const uint8_t* p)
{
    FastWindow* const w = &pp->win;
    if (!(w->serial == f->serial && p <= w->lex_ptr && fast_pp_window_pass(w, (uint32_t)(p - f->base))))
    {
        fast_pp_sync_file(f, p);
        f->ptr = p;
        f->at_bol = false;
        w->serial = 0;
    }
}

// A macro's name at the window's place, the tokens before it emitted: what the macro's kind asks for. Returns true
// when the drain's loop has to go on (an expansion's frames wait, or the compile bailed out).
static __attribute__((noinline)) bool fast_pp_window_macro(FastPP* pp, FastIncludeFile* f, uint32_t id, uint8_t kind)
{
    FastWindow* const w = &pp->win;
    const uint32_t t = w->pos;
    const uint8_t* const end = f->end;
    const uint8_t* const after_name = f->base + w->origin + w->starts[t] + w->lens[t];
    const uint32_t out_limit = pp->out_cap - 64u;
    const uint32_t fmidx = pp->idents.entries[id].macro_idx;
    w->pos = t + 1u;
    if (fmidx != 0)
    {
        const FastMacro* fm = pp->macros + fmidx;
        if (__builtin_expect(fm->unread != 0, 0))
        {
            fast_pp_macro_read(pp, fmidx);
            if (pp->bailout)
            {
                return true;
            }
        }
        const uint8_t fmode = fm->fast_mode;
        // An empty object macro (SQLITE_API): its name goes.
        if (fmode == 4u)
        {
            return false;
        }
        // A one-parameter identity wrapper (ALWAYS(x) is (x)): its name goes, and `(x)` is the window's next tokens.
        // Its `(` is the macro's (data 1, as the #define marks one, for -Wparentheses-equality, #3577): the window's
        // next token, or the next window's first. Only where the window holds the call's `)` (#3717): a directive
        // among the argument's tokens would act before the call's end, after the names before it were replaced, and
        // the general path's reader makes the unit leave at one.
        if (fmode == 5u)
        {
            const uint8_t* q = after_name;
            while (q < end && (*q == ' ' || *q == '\t')) { q += 1; }
            if (q < end && *q == '(' && fast_pp_window_closes(w, t + 1u))
            {
                if (t + 1u < w->count && w->resolved)
                {
                    w->data[t + 1u] = 1u;
                }
                else
                {
                    pp->identity_paren = true;
                }
                return false;
            }
        }
        // A short constant object macro (NULL is ((void*)0)): its body's tokens.
        if (fmode == 6u && pp->out_count + fm->body_count < out_limit)
        {
            const FastTok* const bt = pp->macro_toks + fm->body_start;
            uint32_t out_count = pp->out_count;
            for (uint32_t bi = 0; bi < fm->body_count; bi += 1)
            {
                pp->out_kind[out_count] = bt[bi].kind;
                pp->out_data[out_count] = bt[bi].data;
                out_count += 1u;
            }
            pp->out_count = out_count;
            return false;
        }
        // A function-like macro whose body names no parameter (assert, testcase): its arguments are skipped by the
        // parentheses' count, and no token of them is lexed.
        if (fmode == 2u || fmode == 3u)
        {
            uint32_t skip_line = 0;
            const uint8_t* after_args = fast_pp_skip_unused_call_args(after_name, end, &skip_line, fm->param_count, fm->is_variadic != 0);
            if (after_args != NULL)
            {
                if (fm->body_count == 0)
                {
                    fast_pp_window_goto(pp, f, after_args);
                    return false;
                }
                // The object-like cast macro can be redefined between definition and invocation.
                if (fmode == 3u && (fm->fast_data == 0 ||
                    pp->idents.entries[pp->macro_toks[fm->body_start + 1u].data].macro_idx == fm->fast_data))
                {
                    // A trailing semicolon can also end a comma or conditional expression.
                    // Only an entire expression statement can be reduced to an empty statement.
                    const uint8_t prev = pp->out_count == 0 ? FTOK_EOF : pp->out_kind[pp->out_count - 1u];
                    const bool statement = prev == FTOK_LBRACE || prev == FTOK_RBRACE || prev == FTOK_SEMI ||
                                           prev == FTOK_KW_ELSE || prev == FTOK_KW_DO;
                    const uint8_t* q = after_args;
                    while (q < end && (*q == ' ' || *q == '\t')) { q += 1; }
                    if (statement && q < end && *q == ';')
                    {
                        fast_pp_window_goto(pp, f, q);
                        return false;
                    }
                    if (pp->out_count + 6u < out_limit)
                    {
                        static const uint8_t v0_k[6] = { FTOK_LPAREN, FTOK_LPAREN, FTOK_KW_VOID, FTOK_RPAREN, FTOK_INT_LIT, FTOK_RPAREN };
                        static const uint32_t v0_d[6] = { 0, 0, 0, 0, 0, 0 };
                        memcpy(pp->out_kind + pp->out_count, v0_k, 6);
                        memcpy(pp->out_data + pp->out_count, v0_d, 24);
                        pp->out_count += 6u;
                        fast_pp_window_goto(pp, f, after_args);
                        return false;
                    }
                }
                // A constant body: its tokens through the expansion stack, the arguments unread.
                fast_pp_sync_file(f, after_args);
                f->at_bol = false;
                if (pp->expand_depth < BUSTER_FPP_MAX_EXPAND && pp->hide_count < BUSTER_FPP_MAX_HIDE)
                {
                    pp->hide_ids[pp->hide_count++] = id;
                    pp->expand[pp->expand_depth++] = (FastExpandFrame){
                        .toks = pp->macro_toks + fm->body_start,
                        .pos = 0,
                        .count = fm->body_count,
                        .macro_ident = id,
                        .saved_scratch = pp->exp_used,
                    };
                    return true;
                }
            }
        }
    }

    // Any other macro: the expansion engine's. A function-like macro's arguments come from the window in bulk where
    // it has the whole call (fast_pp_window_args), and through fast_pp_read_tok otherwise.
    if (f->ptr <= after_name)
    {
        fast_pp_sync_file(f, after_name);
    }
    f->ptr = after_name;
    f->at_bol = false;
    FastTok rep = fast_tok_make(FTOK_EOF, 0, 0, 0);
    const FastTok mtok = fast_tok_make(kind, 0, 0, id);
    bool is_func = false;
    bool expanded = fast_pp_try_expand_nonfunc(pp, mtok, false, &rep, &is_func);
    if (!expanded && is_func)
    {
        const uint32_t lparen = t + 1u;
        FastMacroCall* const root = fast_pp_call_start(pp, mtok, 0, true);
        uint32_t arg_count = 0;
        const uint32_t close = lparen < w->count && w->kinds[lparen] == FTOK_LPAREN ?
                               fast_pp_window_args(pp, f, lparen, pp->macros + fmidx, root, &arg_count) : 0u;
        if (close != 0)
        {
            // The text goes on after the ')', with its line: the prescans and the body may ask for __LINE__.
            fast_pp_sync_file(f, f->base + w->origin + w->starts[close] + 1u);
            w->pos = close + 1u;
            expanded = fast_pp_call_collected(pp, root, pp->macros + fmidx, arg_count, arg_count > 1u || root->arg_counts[0] != 0) &&
                       fast_pp_run_calls(pp, &rep);
        }
        else if (fast_pp_consume_lparen(pp, false, 0, true))
        {
            expanded = fast_pp_run_calls(pp, &rep);
        }
    }
    if (expanded)
    {
        if (rep.kind != FTOK_EOF)
        {
            fast_pp_emit_soa(pp, rep);
        }
        if (pp->expand_depth == 0 && !pp->bailout)
        {
            fast_pp_window_goto(pp, f, f->ptr);
            f->at_bol = false;
            return false;
        }
        return true;
    }
    // A function-like macro's name without its '(': the identifier itself.
    pp->out_kind[pp->out_count] = kind;
    pp->out_data[pp->out_count] = id;
    pp->out_count += 1u;
    fast_pp_window_goto(pp, f, f->ptr);
    f->at_bol = false;
    return pp->bailout;
}

// One token of f's text by fast_lex_one, and what the drain does with it: the file's end, a directive, a macro's name.
// The data of the `for` or `while` whose first byte is f's text at `at` (BUSTER_FTOK_PLACED, #3667). Out of line: its
// caller is fast_lex_one's token, which is rare (the window's names take their places from their slots).
static __attribute__((cold, noinline)) uint32_t fast_pp_placed(const FastPP* pp, const FastIncludeFile* f, const uint8_t* at)
{
    const uint32_t other = BUSTER_FTOK_PLACED | ((uint32_t)f->is_system * BUSTER_FTOK_PLACED_SYSTEM) | ((uint32_t)(uintptr_t)at & BUSTER_FTOK_PLACED_ADDRESS);
    const uint32_t main = BUSTER_FTOK_PLACED | BUSTER_FTOK_PLACED_MAIN | ((uint32_t)(at - f->base) & BUSTER_FTOK_PLACED_OFFSET);
    return f->serial == pp->main_serial ? main : other;
}

static void fast_pp_single_token(FastPP* pp, FastIncludeFile* f)
{
    FastTok tok = { 0 };
    f->ptr = fast_lex_one(pp, f->ptr, f->end, &f->line, &f->at_bol, false, &tok);
    // An identity macro's name was the last window's last token, and this is the token after it: its '(' is the
    // macro's (fast_pp_window_macro), by this lexer as by the next window's.
    if (__builtin_expect(pp->identity_paren, 0))
    {
        if (tok.kind == FTOK_LPAREN)
        {
            tok.data = 1u;
        }
        pp->identity_paren = false;
    }
    if (tok.kind == FTOK_EOF)
    {
        fast_pp_pop_file(pp);
    }
    else if (tok.kind == FTOK_HASH && (tok.flags & BUSTER_FTOK_BOL) != 0)
    {
        fast_pp_handle_directive(pp, f);
    }
    else
    {
        bool expanded = false;
        if (f->guard_state == 0 || f->guard_state == 4u)
        {
            f->guard_state = 3u;
        }
        if (BUSTER_FTOK_IS_NAME(tok.kind) && fast_ident_is_macro(&pp->idents, tok.data))
        {
            FastTok rep = { 0 };
            if (fast_pp_try_expand(pp, tok, false, &rep))
            {
                if (rep.kind != FTOK_EOF) { fast_pp_emit_soa(pp, rep); }
                expanded = true;
            }
        }
        if (!expanded)
        {
            // `for` or `while`: its place, as the window's names have it (#3667). fast_lex_one has lexed it whole.
            if (__builtin_expect(tok.kind == FTOK_KW_WHILE || tok.kind == FTOK_KW_FOR, 0))
            {
                tok.data = fast_pp_placed(pp, f, f->ptr - (tok.kind == FTOK_KW_WHILE ? 5u : 3u));
            }
            fast_pp_emit_soa(pp, tok);
        }
    }
}

// The window's next token is fast_lex_one's, and the tokens before it are emitted: lexed and handled as the drain's
// own tokens are, and the window goes on after it. Whether a line starts at it is the scan's to say: a line splice at
// a line's start is such a token, and the '#' after it a directive's. Returns true when the drain's loop has to go on
// instead (an expansion's frames wait, the file ended, the window is dropped, the compile bailed out).
static __attribute__((noinline)) bool fast_pp_window_scalar(FastPP* pp, FastIncludeFile* f)
{
    FastWindow* const w = &pp->win;
    const uint32_t depth = pp->file_depth;
    const uint32_t generation = w->generation;
    const uint8_t* const at = f->base + w->origin + w->starts[w->pos];
    bool leave = true;
    fast_pp_sync_file(f, at);
    f->at_bol = fast_scan_line_start(&f->scan, f->base, (uint64_t)(at - f->base));
    fast_pp_single_token(pp, f);
    if (pp->file_depth != depth)
    {
        w->serial = 0;
    }
    else if (pp->expand_depth == 0 && !pp->bailout && w->generation == generation)
    {
        leave = !fast_pp_window_seek(pp, f);
    }
    return leave;
}

// One to eight decimal digits with no leading zero (or a lone digit), or "0x" and one to eight hexadecimal digits:
// their value and their token's kind as fast_pp_emit_soa gives them, and true. Both readings are made and one is taken:
// which of the two a number is isn't a branch. Sixteen bytes are readable at `p`.
static inline __attribute__((always_inline)) bool fast_window_number(const uint8_t* p, uint32_t len, uint8_t* kind, uint32_t* value)
{
    uint64_t w0;
    uint64_t w1;
    memcpy(&w0, p, 8);
    memcpy(&w1, p + 8, 8);
    // Decimal: the digits left-padded with zeroes, then adjacent pairs and groups of four reduced.
    const uint32_t decimal_len = len <= 8u ? len : 8u;
    const uint64_t padded = (w0 ^ UINT64_C(0x3030303030303030)) << ((8u - decimal_len) * 8u);
    const __m128i digits = _mm_cvtsi64_si128((long long)padded);
    const __m128i pairs = _mm_maddubs_epi16(digits, _mm_set1_epi16(0x010a));
    const __m128i groups = _mm_madd_epi16(pairs, _mm_set1_epi32(0x00010064));
    const uint64_t both = (uint64_t)_mm_cvtsi128_si64(groups);
    const uint32_t decimal = (uint32_t)both * 10000u + (uint32_t)(both >> 32);
    const uint32_t decimal_ok = (uint32_t)(len - 1u <= 7u) & (uint32_t)(_mm_cmpgt_epu8_mask(digits, _mm_set1_epi8(9)) == 0) &
                                ((uint32_t)((w0 & 0xffu) != '0') | (uint32_t)(len == 1u));
    // Hexadecimal: the digits after "0x", left-padded with zero nibbles, both letter cases.
    const uint32_t hex_len = len - 3u <= 7u ? len : 10u;
    const uint64_t text = (w0 >> 16) | (w1 << 48);
    const uint64_t raw = text << ((10u - hex_len) * 8u);
    const __m128i bytes = _mm_cvtsi64_si128((long long)raw);
    const __m128i digit = _mm_sub_epi8(bytes, _mm_set1_epi8('0'));
    const __m128i letter = _mm_sub_epi8(_mm_or_si128(bytes, _mm_set1_epi8(0x20)), _mm_set1_epi8('a'));
    const __mmask16 live = (__mmask16)((0xffu << (10u - hex_len)) & 0xffu);
    const __mmask16 alpha = _mm_cmpgt_epu8_mask(digit, _mm_set1_epi8(9)) & live;
    const __m128i nibbles = _mm_maskz_mov_epi8(live, _mm_mask_add_epi8(digit, alpha, letter, _mm_set1_epi8(10)));
    const __m128i hex_pairs = _mm_maddubs_epi16(nibbles, _mm_set1_epi16(0x0110));
    const __m128i halves = _mm_madd_epi16(hex_pairs, _mm_set1_epi32(0x00010100));
    const uint64_t hex_both = (uint64_t)_mm_cvtsi128_si64(halves);
    const uint32_t hex = ((uint32_t)hex_both << 16) | (uint32_t)(hex_both >> 32);
    const uint32_t hex_ok = (uint32_t)(len - 3u <= 7u) & (uint32_t)((w0 & 0xdfffu) == 0x5830u) & (uint32_t)(_mm_mask_cmpgt_epu8_mask(alpha, letter, _mm_set1_epi8(5)) == 0);
    *value = decimal_ok != 0 ? decimal : hex;
    *kind = (uint8_t)(((decimal_ok != 0) | (hex <= (uint32_t)INT32_MAX)) ? FTOK_INT_LIT : FTOK_INT_U32);
    return (decimal_ok | hex_ok) != 0;
}

// What the window's tokens from its place on emit, before any of them is emitted (FastWindow's ekinds, flags, data):
//   - a punctuator its kind, no data and no flag; a literal its kind and BUSTER_FWIN_FLAG_LITERAL (its own lexer makes
//     its data where the stream reaches it, so that the pools fill in the stream's order); a token the lexer left to
//     fast_lex_one BUSTER_FWIN_FLAG_SCALAR;
//   - a number its value where it is a plain decimal or hexadecimal one (fast_window_number), else the literal's flag,
//     and fast_lex_one's where it goes on past its run (a '.', an exponent's sign);
//   - a name what its slot holds (fast_pp_name_slot): the loop over a chunk's names makes no call and has no branch
//     on a name. A name of up to 16 bytes is two masked words, its bucket's two slots are compared as words, and the
//     slot that holds it gives the token's three stores. First the chunk's keys and buckets, each bucket's line asked
//     for, then the compares: a lookup that waits for its line holds its place in the reorder buffer, and only a
//     handful fit there (#3703's record: 3% of the front). A name the bucket doesn't hold (its first occurrence, or a
//     third name of a bucket) and a longer name are set aside by an unconditional store of their place and a
//     conditional step, and done after the chunk by the full lookup, in the text's order, so that new names take
//     their IdentIds in that order.
// The window's arrays are one region and the table's slots a pointer of this function's own: a loop with a call in it,
// or with a store of a byte through a pointer it has to load again, keeps its state on the stack.
static BUSTER_DIRECT_HOT void fast_pp_window_resolve(FastPP* pp, const FastIncludeFile* f)
{
    FastWindow* const w = &pp->win;
    FastIdentTable* const table = &pp->idents;
    uint8_t* const restrict region = w->kinds;
    const uint8_t* const text = f->base + w->origin;
    const uint32_t first = w->pos;
    const uint32_t n = w->count;
    // A `for`'s or a `while`'s place (fast_pp_placed): the main file's offset, or the address's low bits.
    const bool in_main = f->serial == pp->main_serial;
    const uint32_t place_or = in_main ? BUSTER_FTOK_PLACED | BUSTER_FTOK_PLACED_MAIN : BUSTER_FTOK_PLACED | ((uint32_t)f->is_system * BUSTER_FTOK_PLACED_SYSTEM);
    const uint32_t place_and = in_main ? BUSTER_FTOK_PLACED_OFFSET : BUSTER_FTOK_PLACED_ADDRESS;
    const uint32_t place_add = in_main ? w->origin : (uint32_t)(uintptr_t)text;
    const __m512i v_ident = _mm512_set1_epi8(FTOK_IDENT);
    const __m512i v_number = _mm512_set1_epi8(FTOK_INT_LIT);
    const __m512i v_string = _mm512_set1_epi8(FTOK_STR_LIT);
    const __m512i v_char = _mm512_set1_epi8(FTOK_CHAR_LIT);
    const __m512i v_scalar_flag = _mm512_set1_epi8((char)BUSTER_FWIN_FLAG_SCALAR);
    const __m512i v_literal_flag = _mm512_set1_epi8((char)BUSTER_FWIN_FLAG_LITERAL);
    const __m512i v_zero = _mm512_setzero_si512();
    for (uint32_t c = first; c < n; c += 64u)
    {
        const __m512i kinds = _mm512_loadu_si512((const void*)(region + c));
        const uint64_t live = _bzhi_u64(~UINT64_C(0), n - c < 64u ? n - c : 64u);
        uint64_t names = _mm512_cmpeq_epi8_mask(kinds, v_ident) & live;
        uint64_t numbers = _mm512_cmpeq_epi8_mask(kinds, v_number) & live;
        const uint64_t literals = _mm512_cmpeq_epi8_mask(kinds, v_string) | _mm512_cmpeq_epi8_mask(kinds, v_char);
        // Every token's kind as it is, its flag by its kind, and no data: the loops below write the names' and the
        // numbers'.
        _mm512_storeu_si512((void*)(region + BUSTER_FWIN_EKINDS_OFFSET + c), kinds);
        _mm512_storeu_si512((void*)(region + BUSTER_FWIN_FLAGS_OFFSET + c),
                            _mm512_mask_mov_epi8(_mm512_maskz_mov_epi8(_mm512_testn_epi8_mask(kinds, kinds), v_scalar_flag), literals, v_literal_flag));
        _mm512_storeu_si512((void*)(region + BUSTER_FWIN_DATA_OFFSET + 4u * (size_t)c), v_zero);
        _mm512_storeu_si512((void*)(region + BUSTER_FWIN_DATA_OFFSET + 4u * (size_t)c + 64u), v_zero);
        _mm512_storeu_si512((void*)(region + BUSTER_FWIN_DATA_OFFSET + 4u * (size_t)c + 128u), v_zero);
        _mm512_storeu_si512((void*)(region + BUSTER_FWIN_DATA_OFFSET + 4u * (size_t)c + 192u), v_zero);

        while (numbers != 0)
        {
            const uint32_t i = c + (uint32_t)__builtin_ctzll(numbers);
            numbers &= numbers - 1u;
            uint16_t start;
            memcpy(&start, region + BUSTER_FWIN_STARTS_OFFSET + 2u * (size_t)i, 2);
            const uint32_t len = region[BUSTER_FWIN_LENS_OFFSET + i];
            const uint8_t* const p = text + start;
            uint8_t kind = FTOK_INT_LIT;
            uint32_t value = 0;
            if (__builtin_expect(fast_number_goes_on(p, len), 0))
            {
                region[BUSTER_FWIN_FLAGS_OFFSET + i] = BUSTER_FWIN_FLAG_SCALAR;
            }
            else if (__builtin_expect(fast_window_number(p, len, &kind, &value), 1))
            {
                region[BUSTER_FWIN_EKINDS_OFFSET + i] = kind;
                memcpy(region + BUSTER_FWIN_DATA_OFFSET + 4u * (size_t)i, &value, 4);
            }
            else
            {
                region[BUSTER_FWIN_FLAGS_OFFSET + i] = BUSTER_FWIN_FLAG_LITERAL;
            }
        }

        const FastNameSlot* const slots = table->slots;
        const uint32_t bucket_shift = table->bucket_shift;
        uint64_t keys0[64];
        uint64_t keys1[64];
        const FastNameSlot* pairs[64];
        uint32_t places[64];
        uint32_t aside[64];
        uint32_t count = 0;
        uint32_t aside_count = 0;
        while (names != 0)
        {
            const uint32_t i = c + (uint32_t)__builtin_ctzll(names);
            names &= names - 1u;
            uint16_t start;
            memcpy(&start, region + BUSTER_FWIN_STARTS_OFFSET + 2u * (size_t)i, 2);
            const uint32_t len = region[BUSTER_FWIN_LENS_OFFSET + i];
            const uint8_t* const p = text + start;
            uint64_t w0;
            uint64_t w1;
            memcpy(&w0, p, 8);
            memcpy(&w1, p + 8, 8);
            const uint64_t k0 = _bzhi_u64(w0, len * 8u);
            const uint64_t k1 = _bzhi_u64(w1, (len > 8u ? len - 8u : 0u) * 8u);
            const FastNameSlot* const pair = slots + 2u * (size_t)(fast_ident_key_hash(k0, k1) >> bucket_shift);
            _mm_prefetch((const char*)pair, _MM_HINT_T0);
            keys0[count] = k0;
            keys1[count] = k1;
            pairs[count] = pair;
            places[count] = i;
            count += 1u;
        }
        for (uint32_t j = 0; j < count; j += 1)
        {
            const uint32_t i = places[j];
            const uint64_t k0 = keys0[j];
            const uint64_t k1 = keys1[j];
            const FastNameSlot* const pair = pairs[j];
            uint16_t start;
            memcpy(&start, region + BUSTER_FWIN_STARTS_OFFSET + 2u * (size_t)i, 2);
            const uint32_t len = region[BUSTER_FWIN_LENS_OFFSET + i];
            const uint64_t miss0 = (pair[0].k0 ^ k0) | (pair[0].k1 ^ k1);
            const uint64_t miss1 = (pair[1].k0 ^ k0) | (pair[1].k1 ^ k1);
            const FastNameSlot* const slot = pair + (miss0 != 0);
            // (One test of both words' non-zero bits: two tests would be two branches, and which slot holds a name is
            // a coin's toss.)
            const uint32_t missed = (uint32_t)(((miss0 | (UINT64_C(0) - miss0)) & (miss1 | (UINT64_C(0) - miss1))) >> 63);
            aside[aside_count] = i;
            aside_count += missed | (uint32_t)(len > 16u);
            const uint32_t data = slot->data | (slot->placed & (place_or | ((place_add + start) & place_and)));
            region[BUSTER_FWIN_EKINDS_OFFSET + i] = slot->kind;
            memcpy(region + BUSTER_FWIN_DATA_OFFSET + 4u * (size_t)i, &data, 4);
            region[BUSTER_FWIN_FLAGS_OFFSET + i] = slot->flags;
        }
        for (uint32_t a = 0; a < aside_count; a += 1)
        {
            const uint32_t i = aside[a];
            const uint32_t start = w->starts[i];
            const uint32_t len = w->lens[i];
            const uint8_t* const p = text + start;
            uint64_t k0;
            uint64_t k1;
            if (len <= 16u)
            {
                uint64_t w0;
                uint64_t w1;
                memcpy(&w0, p, 8);
                memcpy(&w1, p + 8, 8);
                k0 = _bzhi_u64(w0, len * 8u);
                k1 = _bzhi_u64(w1, (len > 8u ? len - 8u : 0u) * 8u);
            }
            else
            {
                fast_ident_long_key(p, len, &k0, &k1);
            }
            // A long name its bucket holds (sqlite3.c's names of 17 bytes and more are a sixteenth of its names'
            // occurrences): its two words there and its bytes in the table's text, by one compare of up to 64.
            const FastNameSlot* slot = NULL;
            if (len - 17u <= 47u)
            {
                const FastNameSlot* const pair = table->slots + 2u * (size_t)(fast_ident_key_hash(k0, k1) >> table->bucket_shift);
                const FastNameSlot* const held = pair[0].k0 == k0 && pair[0].k1 == k1 ? pair : pair[1].k0 == k0 && pair[1].k1 == k1 ? pair + 1 : NULL;
                if (held != NULL)
                {
                    const FastIdentEntry* const entry = table->entries + held->id;
                    const __mmask64 bytes = _bzhi_u64(~UINT64_C(0), len);
                    const __mmask64 differ = _mm512_mask_cmpneq_epi8_mask(bytes, _mm512_maskz_loadu_epi8(bytes, (const void*)p),
                                                                          _mm512_maskz_loadu_epi8(bytes, (const void*)(table->strings + entry->str_offset)));
                    slot = entry->length == len && differ == 0 ? held : NULL;
                }
            }
            if (slot == NULL)
            {
                // (The table may grow here: the next chunk takes its slots anew.)
                slot = fast_ident_find(table, k0, k1, p, len);
            }
            if (__builtin_expect(slot == NULL, 0))
            {
                fast_pp_bail(pp, "ident table full");
                w->ekinds[i] = FTOK_IDENT;
                w->data[i] = 0;
                w->flags[i] = 0;
            }
            else
            {
                w->ekinds[i] = slot->kind;
                w->data[i] = slot->data | (slot->placed & (place_or | ((place_add + start) & place_and)));
                w->flags[i] = slot->flags;
            }
        }
    }
    // An identity macro's name was the last window's last token: this window's first, its '(', is the macro's (#3577).
    if (__builtin_expect(pp->identity_paren, 0))
    {
        if (first < n && w->kinds[first] == FTOK_LPAREN)
        {
            w->data[first] = 1u;
        }
        pp->identity_paren = false;
    }
    w->resolved = true;
}

// The window's literals among the 64 tokens from `first` on (`literals`: their bits), in order: each one's kind and
// data as its own lexer and fast_pp_emit_soa make them, written where the emitter copies them from. A literal the
// direct path doesn't take leaves it there.
static __attribute__((noinline)) void fast_pp_window_literals(FastPP* pp, const FastIncludeFile* f, uint32_t first, uint64_t literals)
{
    FastWindow* const w = &pp->win;
    const uint8_t* const text = f->base + w->origin;
    uint64_t rest = literals;
    while (rest != 0)
    {
        const uint32_t t = first + (uint32_t)__builtin_ctzll(rest);
        rest &= rest - 1u;
        const uint8_t* const s = text + w->starts[t];
        const uint32_t kind = w->kinds[t];
        const FastLexed lexed = kind == FTOK_STR_LIT ? fast_lex_string(pp, s, f->end, 0, 0) :
                                kind == FTOK_CHAR_LIT ? fast_lex_char(pp, s, f->end, 0, 0) : fast_lex_number(pp, s, s + w->lens[t], 0);
        uint8_t stream_kind = FTOK_EOF;
        uint32_t stream_data = 0;
        (void)fast_pp_stream_token(pp, lexed.tok, &stream_kind, &stream_data);
        w->ekinds[t] = stream_kind;
        w->data[t] = stream_data;
    }
}

// The window's token at its place stops the stream's own tokens (`flag`, its flags' events), the tokens before it
// emitted: fast_lex_one's token, or a macro's name, whose kind of macro says what follows (fast_pp_window_macro). A
// one-token macro whose token is a name is that token unless the name is a macro's now. Returns true when the drain's
// loop has to go on.
static __attribute__((noinline)) bool fast_pp_window_event(FastPP* pp, FastIncludeFile* f, uint32_t flag)
{
    FastWindow* const w = &pp->win;
    const uint32_t t = w->pos;
    bool leave;
    if ((flag & BUSTER_FWIN_FLAG_SCALAR) != 0)
    {
        leave = fast_pp_window_scalar(pp, f);
    }
    else if ((flag & BUSTER_FSLOT_CHECK) != 0 && !fast_ident_is_macro(&pp->idents, w->data[t]))
    {
        pp->out_kind[pp->out_count] = w->ekinds[t];
        pp->out_data[pp->out_count] = w->data[t];
        pp->out_count += 1u;
        w->pos = t + 1u;
        leave = false;
    }
    else if ((flag & BUSTER_FSLOT_CHECK) != 0)
    {
        // The macro's own name again: its slot gave its token's.
        uint8_t kind = FTOK_IDENT;
        const uint32_t id = fast_ident_lookup(&pp->idents, f->base + w->origin + w->starts[t], w->lens[t], &kind);
        leave = fast_pp_window_macro(pp, f, id, kind);
    }
    else
    {
        leave = fast_pp_window_macro(pp, f, w->data[t], w->ekinds[t]);
    }
    return leave;
}

// Emits the window's tokens from its place on. The flags are scanned 64 a compare, and the tokens up to the first one
// that stops the stream's own are copied, 64 kinds and their data whatever the count (what is past it is written
// again by what follows: most runs are shorter, and a loop by their length is a mispredicted branch each); the
// literals among them have their values made first, in order. An empty macro's name goes; any other flagged token is
// fast_pp_window_event's, which says where the window goes on.
static BUSTER_DIRECT_HOT void fast_pp_emit_window(FastPP* pp, FastIncludeFile* f)
{
    FastWindow* const w = &pp->win;
    if (!w->resolved)
    {
        fast_pp_window_resolve(pp, f);
    }
    uint8_t* const out_kind = pp->out_kind;
    uint32_t* const out_data = pp->out_data;
    const uint8_t* const ekinds = w->ekinds;
    const uint8_t* const flags = w->flags;
    const uint32_t* const data = w->data;
    const uint32_t out_limit = pp->out_cap - 64u;
    const uint32_t generation = w->generation;
    const __m512i v_events = _mm512_set1_epi8((char)BUSTER_FWIN_FLAG_EVENT);
    const __m512i v_literal = _mm512_set1_epi8((char)BUSTER_FWIN_FLAG_LITERAL);
    const uint32_t n = w->count;
    uint32_t out_count = pp->out_count;
    uint32_t t = w->pos;
    bool leave = pp->bailout;

    // Tokens that are no directive's: the file's include guard no longer covers the whole file.
    if (f->guard_state == 0 || f->guard_state == 4u)
    {
        f->guard_state = 3u;
    }

    while (t < n && out_count < out_limit && !leave)
    {
        const __m512i fl = _mm512_loadu_si512((const void*)(flags + t));
        const uint32_t left = n - t < 64u ? n - t : 64u;
        const uint64_t events = _mm512_test_epi8_mask(fl, v_events) & _bzhi_u64(~UINT64_C(0), left);
        const uint32_t run = events != 0 ? (uint32_t)__builtin_ctzll(events) : left;
        const uint64_t literals = _mm512_test_epi8_mask(fl, v_literal) & _bzhi_u64(~UINT64_C(0), run);
        if (__builtin_expect(literals != 0, 0))
        {
            fast_pp_window_literals(pp, f, t, literals);
        }
        _mm512_storeu_si512((void*)(out_kind + out_count), _mm512_loadu_si512((const void*)(ekinds + t)));
        _mm512_storeu_si512((void*)(out_data + out_count), _mm512_loadu_si512((const void*)(data + t)));
        _mm512_storeu_si512((void*)(out_data + out_count + 16u), _mm512_loadu_si512((const void*)(data + t + 16u)));
        _mm512_storeu_si512((void*)(out_data + out_count + 32u), _mm512_loadu_si512((const void*)(data + t + 32u)));
        _mm512_storeu_si512((void*)(out_data + out_count + 48u), _mm512_loadu_si512((const void*)(data + t + 48u)));
        out_count += run;
        t += run;
        if (events != 0)
        {
            const uint32_t flag = flags[t];
            if ((flag & BUSTER_FSLOT_DROP) != 0)
            {
                t += 1u;
            }
            else
            {
                w->pos = t;
                pp->out_count = out_count;
                leave = fast_pp_window_event(pp, f, flag);
                out_count = pp->out_count;
                // The window as the event left it, or another one, which the drain's loop takes from its start.
                leave = leave || w->serial != f->serial || w->generation != generation;
                t = w->pos;
            }
        }
        leave = leave || pp->bailout;
    }
    if (w->generation == generation)
    {
        w->pos = t;
    }
    pp->out_count = out_count;
}

// ---------------------------------------------------------------------------------------------------------------------
// The text of a conditional group that is not taken: nothing in it is lexed, and no byte of it read but by pass A.
// fast_pp_skip_group walks the scan's list of directive lines for the one that ends the group, a '#' at a time, and
// counts the lines it passes.
//
// Returns the directive (FPP_KW_ELIF, ELSE, ENDIF, ELIFDEF, ELIFNDEF) with f->ptr just after its keyword, or 0 where
// the file ends first.
//
// What the scan's reading settles: where comments and literals are (a '#' in one is no line's), and the '#' that are
// the first of their lines by the text's rule. What the walk adds, as the full pipeline reads a skipped group:
//   - a line that a splice with blanks before its newline joins to the line before it starts no directive unless that
//     line held nothing but blanks and comments (fast_scan_group_line_start);
//   - a directive's name read past a comment (`#/**/else`) or a splice (`#el\` + newline + `se`, `#\` + newline +
//     `endif`) that would be another conditional than the one the walk reads leaves the direct path (#3577), and so does
//     a backslash and a blank after a name or the '#' that start no splice;
//   - C23: an apostrophe the scan read as a constant's where the full pipeline may read a digit separator, with
//     something after it on its line that a literal hides (fast_scan_suspect), leaves the direct path;
//   - a nested #else or #elif after its group's #else, an #elifdef or #elifndef before C23 and a depth past 63 are the
//     full pipeline's diagnostics.
// A universal character name's backslash outside comments and literals, a raw string literal and a comment the file's
// end cuts leave the direct path wherever they stand, as the scan finds them.
// f->at_bol is false after a directive; where the file ends first the compile fails and nothing reads it.

// Whether the '#' at `at`, the first of its line by the scan's list, is so for a skipped group's reader: the line
// before it may end in a line splice with blanks between the backslash and the newline ("\r\n" and "\n\r" one newline:
// fast_skip_splices), which the list's rule takes for a line's end.
static bool fast_scan_group_line_start(const FastScan* scan, const uint8_t* text, const uint8_t* end, uint64_t at)
{
    const uint64_t lower = scan->lower;
    uint64_t q = at;
    bool decided = false;
    bool start = true;
    while (!decided)
    {
        if (q <= lower)
        {
            decided = true;
        }
        else
        {
            q -= 1u;
            const uint8_t c = text[q];
            const uint64_t comment = (fast_scan_words(scan, q >> 6)[0] >> (q & 63u)) & 1u;
            if (comment == 0 && (fast_char_class[c] & 8u) == 0)
            {
                // The newline that starts the line (the list's rule found it so). A backslash before it and blanks,
                // in code, whose splices pass this newline joins the line before: the walk goes on before it.
                uint64_t b = q;
                while (b > lower && (fast_char_class[text[b - 1u]] & 8u) != 0)
                {
                    b -= 1u;
                }
                const bool backslash = c == '\n' && b > lower && text[b - 1u] == '\\' &&
                                       (((fast_scan_words(scan, (b - 1u) >> 6)[0] | fast_scan_words(scan, (b - 1u) >> 6)[1]) >> ((b - 1u) & 63u)) & 1u) == 0;
                if (backslash && fast_skip_splices(text + b - 1u, end) > text + q)
                {
                    q = b - 1u;
                    start = fast_scan_line_start(scan, text, q);
                    decided = !start;
                }
                else
                {
                    decided = true;
                }
            }
        }
    }
    return start;
}

// Whether a doubt of the scan (fast_scan_suspect) stands in the bytes [from, to).
static __attribute__((cold, noinline)) bool fast_scan_doubt_in(const FastScan* scan, uint64_t from, uint64_t to)
{
    bool found = scan->doubt_count > BUSTER_FSCAN_DOUBTS;
    for (uint32_t i = 0; !found && i < scan->doubt_count; i += 1)
    {
        found = scan->doubts[i] >= from && scan->doubts[i] < to;
    }
    return found;
}

static BUSTER_DIRECT_HOT uint8_t fast_pp_skip_group(FastPP* pp, FastIncludeFile* f)
{
    const uint8_t* const text = f->base;
    const uint8_t* const end = f->end;
    const uint64_t size = (uint64_t)(end - text);
    const uint64_t first = (uint64_t)(f->ptr - text);
    uint64_t at = first;
    uint32_t nested = 0;
    uint8_t found_kw = 0;
    // #3577: a nested group's #else seen (a bit for each depth, 1 to 63; deeper is refused), and what the full pipeline
    // diagnoses in a skipped group: a nested #else or #elif after its group's #else, an #elifdef or #elifndef before C23.
    uint64_t nested_else = 0;
    uint32_t skipped_bad = 0;
    FastScan* const scan = fast_pp_scan_at(pp, f, at, f->at_bol);
    bool done = pp->bailout;
    while (!done)
    {
        bool directive = false;
        const uint64_t limit = fast_scan_limit(scan, size, at, &directive);
        if (directive)
        {
            scan->directive_next += 1u;
            at = limit + 1u;
            // A name that starts with another letter than a conditional's ('i', 'e') is no conditional, whatever line
            // splice goes on it: most of a skipped group's directives are #define's, and nothing of them is read past
            // that letter.
            const uint8_t* const after_hash = fast_skip_hspace(text + limit + 1u, end);
            const uint8_t initial = after_hash < end ? *after_hash : 0u;
            const bool other = (fast_char_class[initial] & 1u) != 0 && initial != 'i' && initial != 'e';
            if (!other && fast_scan_group_line_start(scan, text, end, limit))
            {
                const uint8_t* next = after_hash;
                // A name's first character, or a '/' that may start a comment before it (#3577), which the name test
                // takes too: no name is scanned there, and the comment is checked for the conditional after it.
                if (next < end && (fast_char_class[*next] & 18u) != 0)
                {
                    uint32_t len = 0;
                    while (len < 9u && next + len < end && (fast_char_class[next[len]] & 1u) != 0)
                    {
                        len += 1u;
                    }
                    if (__builtin_expect(len == 0, 0))
                    {
                        fast_check_commented_directive(pp, next, end);
                    }
                    const uint8_t kw = (uint8_t)fast_conditional_keyword(next, len);
                    next += len;
                    skipped_bad |= ((uint32_t)(kw == FPP_KW_ELIFDEF) | (uint32_t)(kw == FPP_KW_ELIFNDEF)) & (uint32_t)!pp->c23;
                    if (kw == FPP_KW_IF || kw == FPP_KW_IFDEF || kw == FPP_KW_IFNDEF)
                    {
                        nested += 1u;
                        skipped_bad |= (uint32_t)(nested > 63u);
                        nested_else &= ~(UINT64_C(1) << (nested & 63u));
                    }
                    else if (kw == FPP_KW_ENDIF)
                    {
                        if (nested == 0) { found_kw = kw; done = true; }
                        else { nested -= 1u; }
                    }
                    else if (nested == 0 && (kw == FPP_KW_ELSE || kw == FPP_KW_ELIF || kw == FPP_KW_ELIFDEF || kw == FPP_KW_ELIFNDEF))
                    {
                        found_kw = kw;
                        done = true;
                    }
                    else if (kw != 0)
                    {
                        // A nested #else or #elif: after its group's #else, the full pipeline's error.
                        const uint64_t level = UINT64_C(1) << (nested & 63u);
                        skipped_bad |= (uint32_t)((nested_else & level) != 0);
                        nested_else |= level & (UINT64_C(0) - (uint64_t)(kw == FPP_KW_ELSE));
                    }
                }
                // A backslash right after the name, or after the '#' and its blanks, before a newline or a blank: a
                // line splice there may go on the name (#3577), and one that starts none leaves.
                if (__builtin_expect(!done && next + 1 < end && next[0] == '\\' && (next[1] == '\n' || (fast_char_class[next[1]] & 8u) != 0), 0))
                {
                    uint32_t unused_lines = 0;
                    (void)fast_skip_line_splices(pp, text, next, end, &unused_lines);
                }
                if (done)
                {
                    fast_pp_sync_file(f, next);
                    f->ptr = next;
                }
                done = done || pp->bailout;
            }
        }
        else
        {
            // No directive line is left among the scanned bytes: their lines are counted while they are near, and the
            // scan goes on. Where the file has no more, the group has no end.
            fast_pp_sync_file(f, text + limit);
            at = limit;
            if (__builtin_expect(scan->doubt_count != 0, 0) && fast_scan_doubt_in(scan, first, limit))
            {
                fast_pp_bail(pp, "quote after a name or number in a skipped group");
            }
            done = pp->bailout || scan->ended || limit >= size || !fast_pp_scan_on(pp, f, limit, false) || pp->bailout;
        }
    }
    if (__builtin_expect(scan->doubt_count != 0, 0) && found_kw != 0 && fast_scan_doubt_in(scan, first, (uint64_t)(f->ptr - text)))
    {
        fast_pp_bail(pp, "quote after a name or number in a skipped group");
    }
    if (found_kw == 0 && !pp->bailout)
    {
        fast_pp_bail(pp, "unterminated #if");
    }
    if (skipped_bad != 0)
    {
        fast_pp_bail(pp, "skipped group the full pipeline diagnoses");
    }
    f->at_bol = false;
    return found_kw;
}

// The preprocessor's loop: an expansion's pending tokens first, then the top file's text, a window of raw tokens at a
// time (FastWindow). A window's tokens are emitted in bulk; a directive, a token the window leaves to fast_lex_one and
// a file's last bytes are handled where the window ends.
static BUSTER_DIRECT_HOT bool fast_pp_drain(FastPP* pp)
{
    while ((pp->file_depth > 0 || pp->expand_depth > 0) && !pp->bailout)
    {
        if (__builtin_expect(pp->expand_depth > 0, 0))
        {
            FastExpandFrame* ef = pp->expand + (pp->expand_depth - 1u);
            {
                // The frame's tokens up to a macro's name, with the frame's place and the output's count in registers:
                // an expansion's tokens are a quarter of sqlite3.c's, and this loop's iteration went through memory for
                // both. A number's and a literal's kinds are fast_pp_emit_soa's to settle.
                const FastTok* const toks = ef->toks;
                const uint64_t* const macro_bits = pp->idents.macro_bits;
                uint8_t* const out_kind = pp->out_kind;
                uint32_t* const out_data = pp->out_data;
                const uint32_t count = ef->count;
                const uint32_t out_cap = pp->out_cap;
                uint32_t pos = ef->pos;
                uint32_t out_count = pp->out_count;
                bool stop = false;
                while (pos < count && !stop)
                {
                    const FastTok tok = toks[pos];
                    const uint32_t kind = tok.kind;
                    if (BUSTER_FTOK_IS_NAME(kind) && (macro_bits[tok.data >> 6] & (UINT64_C(1) << (tok.data & 63u))) != 0)
                    {
                        stop = true;
                    }
                    else if (kind - FTOK_INT_LIT <= FTOK_STR_LIT - FTOK_INT_LIT || out_count >= out_cap)
                    {
                        pp->out_count = out_count;
                        fast_pp_emit_soa(pp, tok);
                        out_count = pp->out_count;
                        pos += 1u;
                        stop = pp->bailout;
                    }
                    else
                    {
                        out_kind[out_count] = (uint8_t)kind;
                        out_data[out_count] = tok.data;
                        out_count += 1u;
                        pos += 1u;
                    }
                }
                ef->pos = pos;
                pp->out_count = out_count;
                if (pp->bailout)
                {
                    break;
                }
            }
            if (ef->pos >= ef->count)
            {
                if (ef->macro_ident != 0 && pp->hide_count > 0) { pp->hide_count -= 1u; }
                pp->expand_depth -= 1u;
                if (pp->expand_depth == 0) { pp->exp_used = 0; pp->arg_used = 0; }
                else if (ef->saved_scratch != UINT32_MAX && ef->saved_scratch < pp->exp_used) { pp->exp_used = ef->saved_scratch; }
                continue;
            }
            const FastTok tok = ef->toks[ef->pos++];
            if (BUSTER_FTOK_IS_NAME(tok.kind) && fast_ident_is_macro(&pp->idents, tok.data))
            {
                FastTok rep = { 0 };
                if (fast_pp_try_expand(pp, tok, false, &rep))
                {
                    if (rep.kind != FTOK_EOF) { fast_pp_emit_soa(pp, rep); }
                    continue;
                }
            }
            fast_pp_emit_soa(pp, tok);
            continue;
        }

        FastIncludeFile* f = pp->files + (pp->file_depth - 1u);

        if (__builtin_expect(pp->cond_depth > f->cond_base && pp->conds[pp->cond_depth - 1u].active == 0, 0))
        {
            const uint8_t kw = fast_pp_skip_group(pp, f);
            if (pp->bailout) { break; }
            FastCondFrame* cf = pp->conds + (pp->cond_depth - 1u);
            // #3577: #endif and #else take nothing after them (the full pipeline's warning).
            if (kw == FPP_KW_ENDIF)
            {
                if (cf->is_guard && f->guard_state == 2u) { f->guard_state = 4u; }
                pp->cond_depth -= 1u;
                fast_pp_finish_directive(pp, f);
            }
            else if (kw == FPP_KW_ELSE)
            {
                if (cf->is_guard) { f->guard_state = 3u; cf->is_guard = 0; }
                if (cf->saw_else) { fast_pp_bail(pp, "duplicate #else"); break; }
                cf->saw_else = 1u;
                if (!cf->taken) { cf->active = 1u; cf->taken = 1u; }
                fast_pp_finish_directive(pp, f);
            }
            else if (kw == FPP_KW_ELIF || kw == FPP_KW_ELIFDEF || kw == FPP_KW_ELIFNDEF)
            {
                // #3577: a line splice after the name may make it another; after #endif's and #else's, the letters that
                // would go on the name are the extra tokens fast_pp_finish_directive leaves at.
                if (__builtin_expect(f->ptr < f->end && *f->ptr == '\\', 0))
                {
                    fast_check_spliced_directive(pp, f->base, f->ptr, f->end);
                    if (pp->bailout) { break; }
                }
                if (cf->is_guard) { f->guard_state = 3u; cf->is_guard = 0; }
                if (cf->saw_else) { fast_pp_bail(pp, "#elif after #else"); break; }
                if (!cf->taken)
                {
                    bool cond = false;
                    if (kw == FPP_KW_ELIF) { cond = fast_pp_eval_if_line(pp, f); }
                    else
                    {
                        // #3577: a name and nothing after it, or the full pipeline's error or warning.
                        FastTok nt = { 0 };
                        fast_pp_directive_operand(pp, f, &nt);
                        if (nt.kind != FTOK_IDENT && !(nt.kind >= 64u && nt.kind < 126u)) { fast_pp_bail(pp, "bad #elifdef name"); break; }
                        const bool def = fast_pp_defined(pp, nt.data);
                        cond = kw == FPP_KW_ELIFDEF ? def : !def;
                        fast_pp_finish_directive(pp, f);
                    }
                    if (cond) { cf->active = 1u; cf->taken = 1u; }
                }
                else if (kw == FPP_KW_ELIF)
                {
                    fast_pp_skip_to_eol(pp, f);
                }
                else
                {
                    FastTok nt = { 0 };
                    fast_pp_directive_operand(pp, f, &nt);
                    if (nt.kind != FTOK_IDENT && !(nt.kind >= 64u && nt.kind < 126u)) { fast_pp_bail(pp, "bad #elifdef name"); break; }
                    fast_pp_finish_directive(pp, f);
                }
            }
            continue;
        }

        // The window that covers f's position, or a new one from there: what stands between f's position and the next
        // directive line of the scan's list. A directive that only blanks and comments stand before needs no window
        // (2,709 of the 6,741 stretches of a sqlite3.c compile, and 1,108 of the 1,183 of a unit of musl's: the lines
        // between two directives of a header are blank or a comment's).
        FastWindow* const w = &pp->win;
        const bool room = pp->out_count + 64u < pp->out_cap;
        const uint64_t at = (uint64_t)(f->ptr - f->base);
        if (!fast_pp_window_seek(pp, f) && at < f->tail_at && room)
        {
            // A directive's '#' where the reader stands, at its line's start, needs no scan to be found: the predefines
            // are nothing but such lines, and a line that its handler reads from its bytes asks the scan nothing.
            if (f->at_bol && *f->ptr == '#')
            {
                f->ptr += 1;
                f->at_bol = false;
                fast_pp_handle_directive(pp, f);
                continue;
            }
            FastScan* const scan = fast_pp_scan_at(pp, f, at, f->at_bol);
            if (pp->bailout)
            {
                break;
            }
            bool directive = false;
            const uint64_t limit = fast_scan_limit(scan, (uint64_t)(f->end - f->base), at, &directive);
            uint32_t newlines = 0;
            if (directive && limit < f->tail_at && fast_scan_blank(scan, f->base, at, limit, &newlines))
            {
                f->line += newlines;
                f->ptr = f->base + limit + 1;
                f->at_bol = false;
                fast_pp_handle_directive(pp, f);
                continue;
            }
            fast_pp_lex_window(pp, f, f->ptr, false, true);
        }
        if (w->serial == f->serial)
        {
            if (w->pos < w->count && !w->line_mode)
            {
                if (room)
                {
                    fast_pp_emit_window(pp, f);
                    continue;
                }
                // The output is nearly full: a token at a time from the window's next one, up to the overflow's bailout.
                const uint8_t* const next = f->base + w->origin + w->starts[w->pos];
                fast_pp_sync_file(f, next);
                f->at_bol = fast_scan_line_start(&f->scan, f->base, (uint64_t)(next - f->base));
                w->serial = 0;
            }
            else if (w->stop == BUSTER_FWIN_STOP_CAPACITY && !w->line_mode)
            {
                // (Whatever room the output has: a window's end may be a comment's byte, where fast_lex_one can't go on.)
                fast_pp_lex_window(pp, f, w->lex_ptr, false, false);
                continue;
            }
            else
            {
                // The window's end: f's position there, and what stopped the lexing. The file's tail is fast_lex_one's
                // from its first byte that is no comment's: a comment that crosses into it started in the window.
                const uint32_t stop = w->line_mode ? BUSTER_FWIN_STOP_SCALAR : w->stop;
                if (!w->line_mode)
                {
                    const uint64_t window_end = (uint64_t)(w->lex_ptr - f->base);
                    fast_pp_sync_file(f, f->base + (stop == BUSTER_FWIN_STOP_TAIL ? fast_pp_scan_past_comment(pp, f, window_end) : window_end));
                }
                w->serial = 0;
                if (stop == BUSTER_FWIN_STOP_DIRECTIVE)
                {
                    f->ptr += 1;
                    f->at_bol = false;
                    fast_pp_handle_directive(pp, f);
                    continue;
                }
                if (pp->bailout)
                {
                    break;
                }
                // fast_lex_one's token, or the file's tail: whether a line starts there is the scan's to say, where it
                // has read the bytes before.
                if (!w->line_mode && f->scan.valid && (uint64_t)(f->ptr - f->base) >= f->scan.lower && (uint64_t)(f->ptr - f->base) <= (uint64_t)f->scan.end_block * 64u)
                {
                    f->at_bol = fast_scan_line_start(&f->scan, f->base, (uint64_t)(f->ptr - f->base));
                }
            }
        }

        // A file's last bytes, and a token the window leaves to fast_lex_one.
        fast_pp_single_token(pp, f);
    }
    // A bailout can leave mapped parents below a buffered include.
    while (pp->file_depth != 0) { fast_pp_pop_file(pp); }
    return !pp->bailout;
}

static bool fast_pp_run_buffer(FastPP* pp, const char* name, const char* bytes, uint64_t len)
{
    bool ok = fast_pp_push_memory(pp, name, (const uint8_t*)bytes, len, UINT32_MAX, false, false);
    if (ok)
    {
        ok = fast_pp_drain(pp);
    }
    return ok;
}

// Runs the file at `path` to its end: the main file (`is_main`), or one before it (the predefines file, a system header's
// as the full pipeline reads it, or an -include file, which `is_system` is when the search found it in a system directory).
static bool fast_pp_run_file(FastPP* pp, const char* path, bool is_main, bool is_system, int fd, const struct stat* opened_stat)
{
    pp->base_file = path;
    bool ok = fast_pp_open_and_push(pp, path, (uint32_t)strlen(path), UINT32_MAX, is_system, fd, opened_stat);
    if (ok && is_main)
    {
        // The main file's push, and -MD's record of it (#3592), which a guard of an -include file may have skipped.
        pp->main_serial = pp->file_depth != 0 ? pp->files[pp->file_depth - 1u].serial : 0u;
        pp->main_text = pp->file_depth != 0 ? pp->files[pp->file_depth - 1u].base : NULL;
        pp->main_text_end = pp->file_depth != 0 ? pp->files[pp->file_depth - 1u].end : NULL;
        pp->dependency_main = pp->dependency_last;
    }
    if (ok)
    {
        ok = fast_pp_drain(pp);
        if (ok && pp->out_count < pp->out_cap)
        {
            pp->out_kind[pp->out_count] = FTOK_EOF;
            pp->out_data[pp->out_count] = 0;
        }
    }
    return ok;
}

#endif
